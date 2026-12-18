#include "tools/Backup.h"

#include "QueryLibrary.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <optional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace rowan::backup {

namespace {

constexpr int kVersionWaitMs = 5000;
constexpr char kConnectTimeoutSeconds[] = "10";
constexpr int kGzipLevel = 6;
constexpr qint64 kTarMagicAt = 257;  // where "ustar" sits in a tar header

#ifdef Q_OS_WIN
const QString kExe = QStringLiteral(".exe");
#else
const QString kExe;
#endif

// "pg_dump (PostgreSQL) 17.5" and the like.
QString versionOf(const QString& program) {
    QProcess process;
    process.start(program, {QStringLiteral("--version")});
    if (!process.waitForFinished(kVersionWaitMs)) {
        process.kill();
        process.waitForFinished();
        return {};
    }
    static const QRegularExpression number(QStringLiteral("(\\d+)(?:\\.(\\d+))?"));
    const QRegularExpressionMatch m = number.match(QString::fromLocal8Bit(process.readAllStandardOutput()));
    return m.hasMatch() ? m.captured(0) : QString();
}

// A folder holding both tools, or nothing.
std::optional<DumpTool> toolIn(const QString& folder) {
    const QString dump = QDir(folder).filePath(QStringLiteral("pg_dump") + kExe);
    const QString restore = QDir(folder).filePath(QStringLiteral("pg_restore") + kExe);
    if (!QFileInfo(dump).isExecutable() || !QFileInfo(restore).isExecutable()) return std::nullopt;
    const QString version = versionOf(dump);
    if (version.isEmpty()) return std::nullopt;
    return DumpTool{version.section(u'.', 0, 0).toInt(), version, QDir::cleanPath(dump), QDir::cleanPath(restore)};
}

// A folder of tools, or a folder of per-major folders of them.
QStringList foldersUnder(const QString& root) {
    QStringList out{root};
    for (const QString& sub : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        out.append(QDir(root).filePath(sub));
        out.append(QDir(root).filePath(sub + QStringLiteral("/bin")));
    }
    return out;
}

bool verifies(const QString& sslMode) {
    return sslMode == QLatin1String("verify-ca") || sslMode == QLatin1String("verify-full");
}

QString shortPath(const QString& path);

// The tools read PGSSLROOTCERT and the rest in the ANSI code page too, so a
// certificate outside it goes by its 8.3 path, or else as a copy in a temporary
// folder that is.
QString pathForTool(Job& job, const QString& path, const QString& copyName) {
    const QString native = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (fitsCodePage(native)) return native;
    if (const QString brief = shortPath(native); !brief.isEmpty() && fitsCodePage(brief)) return brief;
    if (!job.copies) {
        job.copies = std::make_shared<QTemporaryDir>(QDir(QDir::tempPath()).filePath(QStringLiteral("rowan-certs-XXXXXX")));
        if (!job.copies->isValid()) return native;
    }
    QString folder = QDir::toNativeSeparators(job.copies->path());
    if (!fitsCodePage(folder)) folder = shortPath(folder);
    const QString copy = QDir(job.copies->path()).filePath(copyName);
    if (folder.isEmpty() || !fitsCodePage(folder) || !QFile::copy(path, copy)) return native;  // else the tool says it can't read it
    QFile::setPermissions(copy, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return QDir::toNativeSeparators(QDir(folder).filePath(copyName));
}

// Host, port, user and the rest, the same for both tools.
void connectTo(Job& job, const Target& target) {
    const ConnectionProfile& p = target.profile;
    const QString host = p.host.isEmpty() ? QStringLiteral("localhost") : p.host;
    job.arguments << QStringLiteral("--host=") + host
                  << QStringLiteral("--port=") + QString::number(target.tunnelPort > 0 ? target.tunnelPort : p.port);
    if (!p.user.isEmpty()) job.arguments << QStringLiteral("--username=") + p.user;
    // Never a console prompt: there's no console, and it would wait forever.
    job.arguments << QStringLiteral("--no-password");
    // Over SSH the tool dials the tunnel, but the name stays for verify-full.
    if (target.tunnelPort > 0) job.environment.insert(QStringLiteral("PGHOSTADDR"), QStringLiteral("127.0.0.1"));
    if (!target.password.isEmpty()) job.environment.insert(QStringLiteral("PGPASSWORD"), target.password);
    if (!p.sslMode.isEmpty()) job.environment.insert(QStringLiteral("PGSSLMODE"), p.sslMode);
    const QString roots = !p.sslRootCert.isEmpty() ? p.sslRootCert : verifies(p.sslMode) ? target.trustedRoots : QString();
    if (!roots.isEmpty()) job.environment.insert(QStringLiteral("PGSSLROOTCERT"), pathForTool(job, roots, QStringLiteral("root.crt")));
    if (!p.sslCert.isEmpty()) {
        job.environment.insert(QStringLiteral("PGSSLCERT"), pathForTool(job, p.sslCert, QStringLiteral("client.crt")));
        if (!p.sslKey.isEmpty()) job.environment.insert(QStringLiteral("PGSSLKEY"), pathForTool(job, p.sslKey, QStringLiteral("client.key")));
    }
    job.environment.insert(QStringLiteral("PGAPPNAME"), QStringLiteral("Rowan"));
    job.environment.insert(QStringLiteral("PGCONNECT_TIMEOUT"), QString::fromLatin1(kConnectTimeoutSeconds));
}

}  // namespace

QList<DumpTool> findTools() {
    QStringList folders;
    if (const QString env = qEnvironmentVariable("ROWAN_PG_TOOLS"); !env.isEmpty()) folders += foldersUnder(env);
    folders += foldersUnder(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("pgtools")));
    for (const QString& onPath : {QStandardPaths::findExecutable(QStringLiteral("pg_dump"))})
        if (!onPath.isEmpty()) folders.append(QFileInfo(onPath).absolutePath());
#ifdef Q_OS_WIN
    for (const QString& base : {qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramW6432")})
        if (!base.isEmpty()) folders += foldersUnder(QDir(base).filePath(QStringLiteral("PostgreSQL")));
#else
    folders += foldersUnder(QStringLiteral("/usr/lib/postgresql"));
    folders += {QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/local/bin")};
#endif
    QList<DumpTool> tools;
    QSet<int> majors;
    QSet<QString> seen;
    for (const QString& folder : std::as_const(folders)) {
        const QString clean = QDir::cleanPath(folder).toLower();
        if (seen.contains(clean)) continue;
        seen.insert(clean);
        const std::optional<DumpTool> tool = toolIn(folder);
        if (!tool || majors.contains(tool->major)) continue;  // the first found for a major wins
        majors.insert(tool->major);
        tools.append(*tool);
    }
    std::sort(tools.begin(), tools.end(), [](const DumpTool& a, const DumpTool& b) { return a.major > b.major; });
    return tools;
}

int pickTool(const QList<DumpTool>& tools, int serverMajor) {
    int newest = -1;
    for (int i = 0; i < tools.size(); ++i) {
        if (tools[i].major == serverMajor) return i;
        if (newest < 0 || tools[i].major > tools[newest].major) newest = i;
    }
    if (newest >= 0 && (serverMajor <= 0 || tools[newest].major >= serverMajor)) return newest;
    return -1;
}

int serverMajor(const QString& version) {
    static const QRegularExpression number(QStringLiteral("(\\d+)"));
    const QRegularExpressionMatch m = number.match(version);
    return m.hasMatch() ? m.captured(1).toInt() : 0;
}

QStringList backupOptions() {
    return {QStringLiteral("--format=custom"), QStringLiteral("--format=plain"), QStringLiteral("--format=tar"),
            QStringLiteral("--format=directory"), QStringLiteral("--data-only"), QStringLiteral("--schema-only"),
            QStringLiteral("--clean"), QStringLiteral("--if-exists"), QStringLiteral("--create"),
            QStringLiteral("--no-owner"), QStringLiteral("--no-privileges"), QStringLiteral("--inserts"),
            QStringLiteral("--column-inserts")};
}

QStringList restoreOptions() {
    return {QStringLiteral("--single-transaction"), QStringLiteral("--clean"), QStringLiteral("--if-exists"),
            QStringLiteral("--create"), QStringLiteral("--exit-on-error"), QStringLiteral("--no-owner"),
            QStringLiteral("--no-privileges"), QStringLiteral("--data-only"), QStringLiteral("--schema-only")};
}

QString defaultBackupOptions() { return QStringLiteral("--format=custom"); }
QString defaultRestoreOptions() { return QStringLiteral("--single-transaction"); }

QStringList splitOptions(const QString& text) {
    QStringList out;
    QString word;
    QChar quote;
    bool inWord = false;
    for (const QChar c : text) {
        if (!quote.isNull()) {
            if (c == quote) quote = QChar();
            else word += c;
        } else if (c == u'"' || c == u'\'') {
            quote = c;
            inWord = true;
        } else if (c.isSpace()) {
            if (inWord) out.append(word);
            word.clear();
            inWord = false;
        } else {
            word += c;
            inWord = true;
        }
    }
    if (inWord) out.append(word);
    return out;
}

Format formatOf(const QStringList& options) {
    QString value;
    for (int i = 0; i < options.size(); ++i) {
        const QString& o = options[i];
        if (o.startsWith(QLatin1String("--format="))) value = o.mid(9);
        else if ((o == u"-F" || o == u"--format") && i + 1 < options.size()) value = options[i + 1];
        else if (o.startsWith(QLatin1String("-F")) && o.size() > 2) value = o.mid(2);
    }
    value = value.toLower();
    if (value.startsWith(u'c')) return Format::Custom;
    if (value.startsWith(u'd')) return Format::Directory;
    if (value.startsWith(u't')) return Format::Tar;
    return Format::Plain;  // pg_dump's own default
}

QString extensionFor(Format format, bool gzip) {
    switch (format) {
    case Format::Custom: return QStringLiteral(".dump");
    case Format::Tar: return QStringLiteral(".tar");
    case Format::Directory: return {};
    case Format::Plain: break;
    }
    return gzip ? QStringLiteral(".sql.gz") : QStringLiteral(".sql");
}

QString defaultNamePattern() { return QStringLiteral("{database}_{date}_{time}"); }

QString expandName(const QString& pattern, const QString& connection, const QString& database, const QDateTime& at) {
    QString name = pattern;
    name.replace(QLatin1String("{connection}"), connection)
        .replace(QLatin1String("{database}"), database)
        .replace(QLatin1String("{date}"), at.toString(QStringLiteral("yyyy-MM-dd")))
        .replace(QLatin1String("{time}"), at.toString(QStringLiteral("HH-mm-ss")));
    // What Windows won't take in a file name.
    static const QRegularExpression banned(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]"));
    name.replace(banned, QStringLiteral("_"));
    name = name.trimmed();
    name = QueryLibrary::notDevice(name);  // con.dump would be the console
    return name.isEmpty() ? QStringLiteral("backup") : name;
}

Archive archiveOf(const QString& path) {
    const QFileInfo info(path);
    if (info.isDir()) return QFileInfo(QDir(path).filePath(QStringLiteral("toc.dat"))).exists() ? Archive::Directory : Archive::Missing;
    if (info.fileName().compare(QLatin1String("toc.dat"), Qt::CaseInsensitive) == 0) return Archive::Directory;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return Archive::Missing;
    const QByteArray head = file.read(kTarMagicAt + 5);
    if (head.startsWith("PGDMP")) return Archive::Custom;
    if (head.mid(kTarMagicAt, 5) == "ustar") return Archive::Tar;
    if (head.startsWith("\x1f\x8b")) return Archive::GzipSql;
    return Archive::PlainSql;
}

bool fitsCodePage(const QString& path) {
#ifdef Q_OS_WIN
    BOOL lossy = FALSE;
    const std::wstring wide = path.toStdWString();
    const int size = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.c_str(), int(wide.size()), nullptr, 0, nullptr, &lossy);
    return size > 0 || wide.empty() ? !lossy : false;
#else
    Q_UNUSED(path);
    return true;
#endif
}

namespace {
// The whole 8.3 path, when the volume keeps those names; else empty.
QString shortPath(const QString& path) {
#ifdef Q_OS_WIN
    const std::wstring wide = QDir::toNativeSeparators(path).toStdWString();
    wchar_t buffer[MAX_PATH];
    const DWORD n = GetShortPathNameW(wide.c_str(), buffer, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    return QString::fromWCharArray(buffer, int(n));
#else
    Q_UNUSED(path);
    return {};
#endif
}

// The file's 8.3 name, when the volume keeps them; else empty.
QString shortName(const QString& path) {
#ifdef Q_OS_WIN
    const std::wstring wide = QDir::toNativeSeparators(path).toStdWString();
    wchar_t buffer[MAX_PATH];
    const DWORD n = GetShortPathNameW(wide.c_str(), buffer, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    return QFileInfo(QString::fromWCharArray(buffer, int(n))).fileName();
#else
    Q_UNUSED(path);
    return {};
#endif
}
}  // namespace

Job backupJob(const DumpTool& tool, const Target& target, const QStringList& options, const QString& file, bool gzip) {
    Job job;
    job.program = tool.dump;
    connectTo(job, target);
    job.arguments << QStringLiteral("--verbose") << options;
    if (gzip && formatOf(options) == Format::Plain) job.arguments << QStringLiteral("--compress=%1").arg(kGzipLevel);
    // Written beside the file under a plain name, from its folder, then moved into place.
    const QFileInfo info(file);
    job.output = info.absoluteFilePath();
    job.workingDirectory = info.absolutePath();
    const QString partial = QStringLiteral(".rowan-%1.partial").arg(QRandomGenerator::global()->generate64(), 16, 16, QLatin1Char('0'));
    job.partial = QDir(job.workingDirectory).filePath(partial);
    job.arguments << QStringLiteral("--file=") + partial << QStringLiteral("--dbname=") + target.database;
    return job;
}

Job restoreJob(const DumpTool& tool, const Target& target, const QStringList& options, const QString& file) {
    Job job;
    job.program = tool.restore;
    connectTo(job, target);
    job.arguments << QStringLiteral("--verbose") << options << QStringLiteral("--dbname=") + target.database;
    // A directory archive is the folder, though its toc.dat may be what was picked.
    QString source = file;
    if (QFileInfo(file).fileName().compare(QLatin1String("toc.dat"), Qt::CaseInsensitive) == 0) source = QFileInfo(file).absolutePath();
    if (fitsCodePage(QFileInfo(source).absoluteFilePath())) {
        job.arguments << QDir::toNativeSeparators(source);
        return job;
    }
    // Outside the code page: from inside its folder, by a name the tool can take.
    const QFileInfo info(source);
    if (info.isDir()) {
        job.workingDirectory = info.absoluteFilePath();
        job.arguments << QStringLiteral(".");
        return job;
    }
    job.workingDirectory = info.absolutePath();
    const QString name = fitsCodePage(info.fileName()) ? info.fileName() : shortName(info.absoluteFilePath());
    if (!name.isEmpty() && fitsCodePage(name)) job.arguments << name;
    else job.standardInput = info.absoluteFilePath();  // pg_restore reads an archive from stdin with no file named
    return job;
}

QString describe(const Job& job) {
    QStringList parts{QFileInfo(job.program).completeBaseName()};
    for (const QString& a : job.arguments) parts.append(a.contains(u' ') ? u'"' + a + u'"' : a);
    return parts.join(u' ');
}

// --- Run ------------------------------------------------------------------

Run::Run(QObject* parent) : QObject(parent) {}

Run::~Run() {
    if (process_ && process_->state() != QProcess::NotRunning) {
        process_->disconnect(this);
        process_->kill();
        process_->waitForFinished();
    }
    QString ignored;
    settle(false, &ignored);
}

void Run::start(const Job& job) {
    cancelled_ = false;
    lastError_.clear();
    partial_.clear();
    delete process_;
    process_ = new QProcess(this);
    process_->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (auto it = job.environment.cbegin(); it != job.environment.cend(); ++it) env.insert(it.key(), it.value());
    process_->setProcessEnvironment(env);
    connect(process_, &QProcess::readyRead, this, &Run::read);
    connect(process_, &QProcess::finished, this, &Run::done);
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        QString ignored;
        settle(false, &ignored);
        emit finished(false, tr("%1 couldn't start: %2").arg(QFileInfo(process_->program()).fileName(), process_->errorString()));
        held_.reset();
    });
    output_ = job.output;
    written_ = job.partial;
    copies_ = job.copies;
    if (!job.workingDirectory.isEmpty()) process_->setWorkingDirectory(job.workingDirectory);
    if (!job.standardInput.isEmpty()) process_->setStandardInputFile(job.standardInput);
    process_->start(job.program, job.arguments);
}

// A finished backup moves over the file it replaces; anything else is thrown away,
// and the file that was there stays as it was.
bool Run::settle(bool ok, QString* error) {
    const QString written = std::exchange(written_, {});
    if (written.isEmpty() || output_.isEmpty()) return true;
    const QFileInfo info(written);
    if (!ok) {
        if (info.isDir()) QDir(written).removeRecursively();
        else QFile::remove(written);
        return true;
    }
    const QFileInfo old(output_);
#ifdef Q_OS_WIN
    // A file is swapped in one step, so the old backup is never gone before the new one is there.
    if (!info.isDir() && !old.isDir()) {
        if (MoveFileExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(written).utf16()),
                        reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(output_).utf16()),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        *error = tr("The backup is done, but %1 couldn't be replaced. It's saved as %2.")
                     .arg(QDir::toNativeSeparators(output_), QDir::toNativeSeparators(written));
        return false;
    }
#endif
    if (old.exists() && !(old.isDir() ? QDir(output_).removeRecursively() : QFile::remove(output_))) {
        *error = tr("The backup is done, but %1 couldn't be replaced. It's saved as %2.")
                     .arg(QDir::toNativeSeparators(output_), QDir::toNativeSeparators(written));
        return false;
    }
    if (!QDir().rename(written, output_)) {
        *error = tr("The backup is done, but couldn't be named %1. It's saved as %2.")
                     .arg(QDir::toNativeSeparators(output_), QDir::toNativeSeparators(written));
        return false;
    }
    return true;
}

void Run::cancel() {
    if (!isRunning()) return;
    cancelled_ = true;
    process_->kill();
}

bool Run::isRunning() const { return process_ && process_->state() != QProcess::NotRunning; }

void Run::read() {
    partial_ += process_->readAll();
    qsizetype end;
    while ((end = partial_.indexOf('\n')) >= 0) {
        const QString line = QString::fromLocal8Bit(partial_.left(end)).trimmed();
        partial_.remove(0, end + 1);
        if (line.isEmpty()) continue;
        if (line.contains(QLatin1String("error:")) || line.startsWith(QLatin1String("FATAL")) ||
            line.contains(QLatin1String("errors ignored on restore")))
            lastError_ = line;
        emit output(line);
    }
}

void Run::done(int code, QProcess::ExitStatus status) {
    if (!partial_.isEmpty()) {
        partial_ += '\n';
        read();
    }
    held_.reset();
    copies_.reset();
    const bool ok = !cancelled_ && status == QProcess::NormalExit && code == 0;
    // The partial file is a name of Rowan's, so an error about it says which folder.
    const QString partialName = QFileInfo(written_).fileName();
    if (!ok && !written_.isEmpty() && lastError_.contains(partialName)) {
        const QString reason = lastError_.section(QStringLiteral(": "), -1);
        lastError_ = tr("%1 couldn't write in %2: %3")
                         .arg(QFileInfo(process_->program()).completeBaseName(),
                              QDir::toNativeSeparators(QFileInfo(written_).absolutePath()), reason);
    }
    QString moveError;
    if (!settle(ok, &moveError)) {
        emit finished(false, moveError);
        return;
    }
    if (cancelled_) {
        emit finished(false, tr("Cancelled"));
        return;
    }
    if (ok) {
        emit finished(true, {});
        return;
    }
    emit finished(false, lastError_.isEmpty() ? tr("%1 stopped with code %2").arg(QFileInfo(process_->program()).completeBaseName()).arg(code)
                                              : lastError_);
}

}  // namespace rowan::backup
