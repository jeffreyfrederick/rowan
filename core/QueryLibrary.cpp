#include "QueryLibrary.h"

#include "Storage.h"
#include "tools/Encoding.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QMutex>
#include <QPointer>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStringConverter>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>

namespace rowan {
namespace {

constexpr int kWatchDebounceMs = 400;
constexpr int kOwnWriteQuietMs = 1000;  // the watcher hears our own writes for a moment
constexpr int kMaxNameLength = 120;
constexpr qint64 kMaxListBytes = 4 * 1024 * 1024;  // the Queries list shows a bigger file's start only
const char kEverywhereMarker[] = "*";

QString norm(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

bool samePath(const QString& a, const QString& b) { return norm(a).compare(norm(b), Qt::CaseInsensitive) == 0; }

bool isUnder(const QString& path, const QString& dir) {
    const QString d = norm(dir) + u'/';
    return norm(path).startsWith(d, Qt::CaseInsensitive);
}

// Segments made safe one at a time; empty segments dropped.
QString safeFolder(const QString& folder) {
    QStringList parts;
    for (const QString& part : QString(folder).replace(u'\\', u'/').split(u'/', Qt::SkipEmptyParts))
        if (!part.trimmed().isEmpty()) parts.append(QueryLibrary::safeName(part));
    return parts.join(u'/');
}

// --- sidecar: keywords and created dates, keyed by the path inside the place ---

struct Meta {
    QStringList keywords;
    qint64 created = 0;
};

QHash<QString, Meta> readSidecar(const QString& root) {
    QHash<QString, Meta> out;
    QFile file(root + u'/' + QLatin1String(QueryLibrary::kSidecar));
    if (!file.open(QIODevice::ReadOnly)) return out;
    const QJsonObject queries = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("queries")).toObject();
    for (auto it = queries.begin(); it != queries.end(); ++it) {
        const QJsonObject o = it.value().toObject();
        Meta meta;
        for (const QJsonValue& k : o.value(QStringLiteral("keywords")).toArray()) meta.keywords.append(k.toString());
        meta.created = qint64(o.value(QStringLiteral("created")).toDouble());
        out.insert(it.key(), meta);
    }
    return out;
}

void writeSidecar(const QString& root, const QHash<QString, Meta>& metas) {
    QJsonObject queries;
    for (auto it = metas.begin(); it != metas.end(); ++it) {
        QJsonObject o;
        if (!it.value().keywords.isEmpty()) o.insert(QStringLiteral("keywords"), QJsonArray::fromStringList(it.value().keywords));
        if (it.value().created) o.insert(QStringLiteral("created"), double(it.value().created));
        queries.insert(it.key(), o);
    }
    QSaveFile file(root + u'/' + QLatin1String(QueryLibrary::kSidecar));
    if (!file.open(QIODevice::WriteOnly)) return;
    QJsonObject top;
    top.insert(QStringLiteral("queries"), queries);
    file.write(QJsonDocument(top).toJson(QJsonDocument::Indented));
    file.commit();
}

QString keyOf(const QString& root, const QString& path) { return QDir(root).relativeFilePath(norm(path)); }

// --- files ---

// How a file's text is stored, so a save writes it back the same way.
struct Format {
    QStringConverter::Encoding encoding = QStringConverter::Utf8;
    QString codePage;  // an 8-bit one, like "windows-1252", instead of encoding
    bool bom = false;
    bool crlf = false;
};

// 8-bit text: every byte means something in Latin-1, so it's the last resort.
QString decodeCodePage(const QByteArray& bytes, Format* format) {
    for (const QString& name : {encoding::legacyCodePage(), QStringLiteral("ISO-8859-1")}) {
        encoding::Decoder decoder;
        QString text, error;
        if (decoder.open(name, &error) && decoder.decode(bytes, text, true, &error)) {
            format->codePage = name;
            return text;
        }
    }
    format->codePage = QStringLiteral("ISO-8859-1");
    return QString::fromLatin1(bytes);
}

// A BOM says; otherwise UTF-8 when the bytes are valid UTF-8, else the user's code
// page (Windows-1252 on most Western systems), as Notepad and VS Code guess it.
QString decodeText(const QByteArray& bytes, Format* format) {
    *format = {};
    QString text;
    if (bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        format->encoding = bytes.startsWith("\xFF\xFE") ? QStringConverter::Utf16LE : QStringConverter::Utf16BE;
        format->bom = true;
        QStringDecoder decoder(format->encoding);
        text = decoder.decode(bytes);
    } else {
        format->bom = bytes.startsWith("\xEF\xBB\xBF");
        QStringDecoder utf8(QStringConverter::Utf8);
        text = utf8.decode(bytes);
        if (utf8.hasError()) text = decodeCodePage(bytes, format);
    }
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    // Mostly \r\n: written back that way.
    const qsizetype crlf = text.count(QLatin1String("\r\n"));
    format->crlf = crlf > 0 && crlf * 2 >= text.count(u'\n');
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    return text;
}

QByteArray encodeText(const QString& sql, const Format& format) {
    QString text = sql;
    if (format.crlf) text.replace(QLatin1String("\n"), QLatin1String("\r\n"));
    if (!format.codePage.isEmpty()) {
        // A character the code page can't hold stops the encoder; UTF-8 keeps it rather than a '?'.
        encoding::Encoder encoder;
        QByteArray bytes;
        QString error;
        if (encoder.open(format.codePage, &error) && encoder.encode(text, bytes, &error)) return bytes;
        return text.toUtf8();
    }
    QStringEncoder encoder(format.encoding, format.bom ? QStringConverter::Flag::WriteBom : QStringConverter::Flag::Default);
    return encoder.encode(text);
}

// What Rowan knows of a file: how it's stored, as of which stamp, so a save doesn't
// read the whole old file again to find out; and the stamp its own last write left.
struct Known {
    Format format;
    QueryLibrary::FileStamp stamp;
    QueryLibrary::FileStamp ownWrite;
};
QMutex knownMutex;
QHash<QString, Known>& known() {
    static QHash<QString, Known> files;
    return files;
}
QString knownKey(const QString& path) { return norm(path).toLower(); }  // Windows paths ignore case

void noteFormat(const QString& path, const Format& format, const QueryLibrary::FileStamp& stamp) {
    QMutexLocker lock(&knownMutex);
    Known& k = known()[knownKey(path)];
    k.format = format;
    k.stamp = stamp;
}

QString writeText(const QString& path, const QString& sql, QueryLibrary::FileStamp* written = nullptr) {
    // A file that's there keeps its encoding, BOM and line ends; a new one is UTF-8 with \n.
    // They're worked out once per version of the file, then remembered.
    Format format;
    const QueryLibrary::FileStamp before = QueryLibrary::stampOf(path);
    bool remembered = false;
    if (!before.isNull()) {
        QMutexLocker lock(&knownMutex);
        const auto it = known().constFind(knownKey(path));
        if (it != known().cend() && it->stamp == before) {
            format = it->format;
            remembered = true;
        }
    }
    if (!before.isNull() && !remembered)
        if (QFile existing(path); existing.open(QIODevice::ReadOnly)) decodeText(existing.readAll(), &format);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return file.errorString();
    file.write(encodeText(sql, format));
    if (!file.commit()) return file.errorString();
    const QueryLibrary::FileStamp after = QueryLibrary::stampOf(path);
    {
        QMutexLocker lock(&knownMutex);
        known()[knownKey(path)] = {format, after, after};
    }
    if (written) *written = after;
    return {};
}

QString uniquePath(const QString& dir, const QString& name, const QString& except = {}) {
    QString path = dir + u'/' + name + QStringLiteral(".sql");
    for (int n = 2; QFileInfo::exists(path) && !(!except.isEmpty() && samePath(path, except)); ++n)
        path = dir + u'/' + name + QStringLiteral(" %1.sql").arg(n);
    return path;
}

// A rename that also works when only the letters' case changes.
bool renamePath(const QString& from, const QString& to) {
    const auto rename = [](const QString& a, const QString& b) {
        return QFileInfo(a).isDir() ? QDir().rename(a, b) : QFile::rename(a, b);
    };
    if (samePath(from, to)) {
        if (from == to) return true;
        const QString step = from + QStringLiteral(".renaming");
        return rename(from, step) && rename(step, to);
    }
    return rename(from, to);
}

QString markerOf(const QString& dir) {
    QFile file(dir + u'/' + QLatin1String(QueryLibrary::kMarker));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

// A connection's folder, found by its marker; made on first use, named after it.
// placeFor() asks on the UI thread while a listing asks on the worker: one at a time,
// or each would find no folder yet, both would make one, and queries saved in one
// would be listed from the other.
QMutex placeMutex;
QString ensurePlace(const QString& root, const QString& connection, const QString& name) {
    QMutexLocker lock(&placeMutex);
    const QString marker = connection.isEmpty() ? QString::fromLatin1(kEverywhereMarker) : connection;
    QDir dir(root);
    for (const QString& sub : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (markerOf(dir.filePath(sub)) == marker) return norm(dir.filePath(sub));
    const QString base = QueryLibrary::safeName(connection.isEmpty() ? QStringLiteral("All Connections")
                                                                     : (name.isEmpty() ? connection : name));
    QString path = dir.filePath(base);
    for (int n = 2; QFileInfo::exists(path); ++n) path = dir.filePath(base + QStringLiteral(" %1").arg(n));
    QDir().mkpath(path);
    QFile file(path + u'/' + QLatin1String(QueryLibrary::kMarker));
    if (file.open(QIODevice::WriteOnly)) file.write(marker.toUtf8());
    return norm(path);
}

// The place a path is in: a shared folder, or a folder right under the root.
QString placeRootOf(const QString& path, const QString& root, const QStringList& shared) {
    for (const QString& s : shared)
        if (isUnder(path, s)) return norm(s);
    if (!isUnder(path, root)) return {};
    const QString inside = QDir(norm(root)).relativeFilePath(norm(path));
    return norm(root + u'/' + inside.section(u'/', 0, 0));
}

// Anything in a folder whose name starts with a dot, like .git, is left out.
bool hidden(const QString& rel) {
    const QStringList parts = rel.split(u'/');
    return std::any_of(parts.begin(), parts.end(), [](const QString& part) { return part.startsWith(u'.'); });
}

void scanPlace(const QString& root, QueryListing* out) {
    const QHash<QString, Meta> metas = readSidecar(root);
    QStringList folders;
    QDirIterator dirs(root, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (dirs.hasNext()) {
        const QString rel = QDir(root).relativeFilePath(dirs.next());
        if (!hidden(rel)) folders.append(rel);
    }
    folders.sort(Qt::CaseInsensitive);
    out->folders.insert(root, folders);
    QDirIterator files(root, {QStringLiteral("*.sql")}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QFileInfo info(files.next());
        const QString rel = QDir(root).relativeFilePath(info.absoluteFilePath());
        if (hidden(rel)) continue;
        SavedQuery q;
        q.path = norm(info.absoluteFilePath());
        q.root = root;
        q.folder = rel.contains(u'/') ? rel.section(u'/', 0, -2) : QString();
        q.name = info.completeBaseName();
        if (info.size() <= kMaxListBytes) {
            q.sql = QueryLibrary::readSql(q.path);
        } else {
            q.sql = QueryLibrary::previewSql(q.path, kMaxListBytes);
            q.complete = false;
        }
        q.modified = info.lastModified();
        const Meta meta = metas.value(rel);
        q.keywords = meta.keywords;
        q.created = meta.created ? QDateTime::fromMSecsSinceEpoch(meta.created) : info.birthTime();
        if (!q.created.isValid()) q.created = q.modified;
        out->queries.append(q);
    }
}

// Called on the file thread. The context can go on the UI thread at any moment, so
// it's checked there, not here, and the call is posted to the app instead.
template <typename Result, typename Fn>
void deliver(QPointer<QObject> context, Fn done, Result result) {
    QCoreApplication* app = QCoreApplication::instance();
    if (!app || !done) return;
    QMetaObject::invokeMethod(app, [context, done = std::move(done), result = std::move(result)] {
        if (context) done(result);
    }, Qt::QueuedConnection);
}

void deliverDone(QPointer<QObject> context, QueryLibrary::Done done, const QString& path, const QString& error) {
    QCoreApplication* app = QCoreApplication::instance();
    if (!app || !done) return;
    QMetaObject::invokeMethod(app, [context, done = std::move(done), path, error] {
        if (context) done(path, error);
    }, Qt::QueuedConnection);
}

}  // namespace

QueryLibrary::QueryLibrary(QString root, QObject* parent)
    : QObject(parent), root_(norm(root)), watcher_(new QFileSystemWatcher(this)), debounce_(new QTimer(this)) {
    queue_.setMaxThreadCount(1);  // one worker keeps writes in order
    queue_.setExpiryTimeout(-1);
    debounce_->setSingleShot(true);
    debounce_->setInterval(kWatchDebounceMs);
    connect(debounce_, &QTimer::timeout, this, &QueryLibrary::changed);
    const auto heard = [this] {
        if (QDateTime::currentMSecsSinceEpoch() >= quietUntil_) debounce_->start();
    };
    connect(watcher_, &QFileSystemWatcher::directoryChanged, this, heard);
    connect(watcher_, &QFileSystemWatcher::fileChanged, this, heard);
}

QueryLibrary::~QueryLibrary() { queue_.waitForDone(); }

QString QueryLibrary::defaultRoot() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/Queries");
}

QueryLibrary& QueryLibrary::instance() {
    static QueryLibrary library(QSettings().value(QStringLiteral("queries/root"), storage::queriesRoot()).toString());
    return library;
}

void QueryLibrary::flush() { queue_.waitForDone(); }

void QueryLibrary::setRoot(const QString& root) {
    if (samePath(root, root_)) return;
    root_ = norm(root);
    QSettings().setValue(QStringLiteral("queries/root"), root_);
    emit changed();
}

QStringList QueryLibrary::sharedFolders() const { return QSettings().value(QStringLiteral("queries/shared")).toStringList(); }

void QueryLibrary::addSharedFolder(const QString& path) {
    QStringList shared = sharedFolders();
    for (const QString& s : shared)
        if (samePath(s, path)) return;
    shared.append(norm(path));
    QSettings().setValue(QStringLiteral("queries/shared"), shared);
    emit changed();
}

void QueryLibrary::removeSharedFolder(const QString& path) {
    QStringList shared = sharedFolders();
    shared.erase(std::remove_if(shared.begin(), shared.end(), [&](const QString& s) { return samePath(s, path); }),
                 shared.end());
    QSettings().setValue(QStringLiteral("queries/shared"), shared);
    emit changed();
}

QueryLibrary::Sort QueryLibrary::sort() const {
    const int sort = QSettings().value(QStringLiteral("queries/sort"), 0).toInt();
    return sort >= 0 && sort <= int(Sort::Modified) ? Sort(sort) : Sort::Name;
}

void QueryLibrary::setSort(Sort sort) {
    if (sort == this->sort()) return;
    QSettings().setValue(QStringLiteral("queries/sort"), int(sort));
    emit changed();
}

bool QueryLibrary::autosave() const { return QSettings().value(QStringLiteral("queries/autosave"), true).toBool(); }

void QueryLibrary::setAutosave(bool on) {
    if (on == autosave()) return;
    QSettings().setValue(QStringLiteral("queries/autosave"), on);
    emit autosaveChanged(on);
}

bool QueryLibrary::contains(const QString& path) const {
    if (path.isEmpty()) return false;
    if (isUnder(path, root_)) return true;
    const QStringList shared = sharedFolders();
    return std::any_of(shared.begin(), shared.end(), [&](const QString& s) { return isUnder(path, s); });
}

QString QueryLibrary::placeFor(const QString& connection, const QString& connectionName) {
    return ensurePlace(root_, connection, connectionName);
}

void QueryLibrary::list(const QString& connection, const QString& connectionName, QObject* context,
                        std::function<void(const QueryListing&)> done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([root = root_, shared = sharedFolders(), connection, connectionName, guard, self, done = std::move(done)] {
        QueryListing out;
        QDir().mkpath(root);
        const QString own = ensurePlace(root, connection, connectionName);
        out.places.append({QueryPlace::Connection, own, connectionName});
        if (!connection.isEmpty()) out.places.append({QueryPlace::Everywhere, ensurePlace(root, {}, {}), {}});
        for (const QString& s : shared)
            if (QFileInfo(s).isDir()) out.places.append({QueryPlace::Shared, norm(s), QFileInfo(s).fileName()});
        for (const QueryPlace& place : std::as_const(out.places)) scanPlace(place.root, &out);
        if (self)
            QMetaObject::invokeMethod(self.data(), [self, out] { if (self) self->watch(out); }, Qt::QueuedConnection);
        deliver(guard, done, out);
    });
}

void QueryLibrary::watch(const QueryListing& listing) {
    QStringList wanted;
    for (const QueryPlace& place : listing.places) {
        wanted.append(place.root);
        for (const QString& folder : listing.folders.value(place.root)) wanted.append(place.root + u'/' + folder);
    }
    for (const SavedQuery& q : listing.queries) wanted.append(q.path);
    const QStringList had = watcher_->directories() + watcher_->files();
    QStringList drop;
    for (const QString& path : had)
        if (!wanted.contains(path)) drop.append(path);
    if (!drop.isEmpty()) watcher_->removePaths(drop);
    QStringList add;
    for (const QString& path : wanted)
        if (!had.contains(path)) add.append(path);
    if (!add.isEmpty()) watcher_->addPaths(add);
}

void QueryLibrary::afterWrite(const QStringList&) {
    quietUntil_ = QDateTime::currentMSecsSinceEpoch() + kOwnWriteQuietMs;
    emit changed();
}

void QueryLibrary::create(const QString& root, const QString& folder, const QString& name, const QString& sql,
                          const QStringList& keywords, QObject* context, Done done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([root = norm(root), folder, name, sql, keywords, guard, self, done = std::move(done)] {
        const QString sub = safeFolder(folder);
        const QString dir = sub.isEmpty() ? root : root + u'/' + sub;
        const QString path = uniquePath(dir, safeName(name));
        const QString error = writeText(path, sql);
        if (error.isEmpty()) {
            QHash<QString, Meta> metas = readSidecar(root);
            metas.insert(keyOf(root, path), {keywords, QDateTime::currentMSecsSinceEpoch()});
            writeSidecar(root, metas);
        }
        if (self) QMetaObject::invokeMethod(self.data(), [self] { if (self) self->afterWrite(); }, Qt::QueuedConnection);
        deliverDone(guard, done, error.isEmpty() ? norm(path) : QString(), error);
    });
}

void QueryLibrary::write(const QString& path, const QString& sql, QObject* context, Done done) {
    save(path, sql, {}, context, [done = std::move(done)](const Saved& saved) {
        if (done) done(saved.path, saved.error);
    });
}

void QueryLibrary::save(const QString& path, const QString& sql, const FileStamp& expected, QObject* context,
                        std::function<void(const Saved&)> done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([path, sql, expected, guard, self, done = std::move(done)] {
        Saved out;
        out.path = path;
        if (!expected.isNull()) {
            // Changed since it was read, and not by Rowan's own last save: someone else's.
            const FileStamp now = stampOf(path);
            FileStamp own;
            {
                QMutexLocker lock(&knownMutex);
                own = known().value(knownKey(path)).ownWrite;
            }
            if (now != expected && (own.isNull() || now != own)) {
                out.conflict = true;
                out.stamp = now;
                out.error = QObject::tr("The file changed on disk since Rowan read it.");
                deliver(guard, std::move(done), out);
                return;
            }
        }
        out.error = writeText(path, sql, &out.stamp);
        // Just the text: the listing isn't redone for every autosave.
        if (self)
            QMetaObject::invokeMethod(self.data(), [self] {
                if (self) self->quietUntil_ = QDateTime::currentMSecsSinceEpoch() + kOwnWriteQuietMs;
            }, Qt::QueuedConnection);
        deliver(guard, std::move(done), out);
    });
}

void QueryLibrary::read(const QString& path, QObject* context, std::function<void(const SqlFile&)> done) {
    QPointer<QObject> guard(context);
    queue_.start([path, guard, done = std::move(done)] { deliver(guard, std::move(done), readSqlFile(path)); });
}

void QueryLibrary::edit(const QString& path, const QString& name, const QString& folder, const QStringList& keywords,
                        const QString& sql, QObject* context, Done done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([root = root_, shared = sharedFolders(), path = norm(path), name, folder, keywords, sql, guard, self,
                  done = std::move(done)] {
        const QString place = placeRootOf(path, root, shared);
        if (place.isEmpty()) {
            deliverDone(guard, done, {}, QStringLiteral("not a saved query"));
            return;
        }
        const QString sub = safeFolder(folder);
        const QString dir = sub.isEmpty() ? place : place + u'/' + sub;
        QDir().mkpath(dir);
        const QString to = norm(uniquePath(dir, safeName(name), path));
        // Text first, then the name: both steps are atomic, so the new name never holds the old text.
        QString error;
        if (!sql.isNull()) error = writeText(path, sql);  // null keeps the text
        if (error.isEmpty() && (!samePath(to, path) || to != path)) {
            if (!renamePath(path, to)) error = QStringLiteral("couldn't rename the file");
        }
        const QString now = error.isEmpty() ? to : path;
        QHash<QString, Meta> metas = readSidecar(place);
        Meta meta = metas.take(keyOf(place, path));
        meta.keywords = keywords;
        if (!meta.created) meta.created = QFileInfo(now).birthTime().toMSecsSinceEpoch();
        metas.insert(keyOf(place, now), meta);
        writeSidecar(place, metas);
        if (self)
            QMetaObject::invokeMethod(self.data(), [self, path, now] {
                if (!self) return;
                if (path != now) emit self->moved(path, now);
                self->afterWrite();
            }, Qt::QueuedConnection);
        deliverDone(guard, done, now, error);
    });
}

void QueryLibrary::move(const QString& path, const QString& root, const QString& folder, QObject* context, Done done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([libraryRoot = root_, shared = sharedFolders(), path = norm(path), target = norm(root), folder, guard, self,
                  done = std::move(done)] {
        const QString from = placeRootOf(path, libraryRoot, shared);
        const QString sub = safeFolder(folder);
        const QString dir = sub.isEmpty() ? target : target + u'/' + sub;
        QDir().mkpath(dir);
        const QString to = norm(uniquePath(dir, QFileInfo(path).completeBaseName(), path));
        if (samePath(to, path)) {
            deliverDone(guard, done, path, {});
            return;
        }
        QString error;
        if (!renamePath(path, to)) error = QStringLiteral("couldn't move the file");
        if (error.isEmpty() && !from.isEmpty()) {
            QHash<QString, Meta> fromMetas = readSidecar(from);
            const Meta meta = fromMetas.take(keyOf(from, path));
            if (samePath(from, target)) {
                fromMetas.insert(keyOf(target, to), meta);
                writeSidecar(from, fromMetas);
            } else {
                writeSidecar(from, fromMetas);
                QHash<QString, Meta> toMetas = readSidecar(target);
                toMetas.insert(keyOf(target, to), meta);
                writeSidecar(target, toMetas);
            }
        }
        if (self && error.isEmpty())
            QMetaObject::invokeMethod(self.data(), [self, path, to] {
                if (!self) return;
                emit self->moved(path, to);
                self->afterWrite();
            }, Qt::QueuedConnection);
        deliverDone(guard, done, error.isEmpty() ? to : path, error);
    });
}

void QueryLibrary::remove(const QString& path) {
    QPointer<QueryLibrary> self(this);
    queue_.start([root = root_, shared = sharedFolders(), path = norm(path), self] {
        const QString place = placeRootOf(path, root, shared);
        if (!QFile::moveToTrash(path)) QFile::remove(path);
        if (!place.isEmpty()) {
            QHash<QString, Meta> metas = readSidecar(place);
            if (metas.remove(keyOf(place, path))) writeSidecar(place, metas);
        }
        if (self)
            QMetaObject::invokeMethod(self.data(), [self, path] {
                if (!self) return;
                emit self->removed(path);
                self->afterWrite();
            }, Qt::QueuedConnection);
    });
}

void QueryLibrary::rename(const QString& path, const QString& name, QObject* context, Done done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([root = root_, shared = sharedFolders(), path = norm(path), name, guard, self, done = std::move(done)] {
        const QString to = norm(uniquePath(QFileInfo(path).absolutePath(), safeName(name), path));
        if (to == path) {
            deliverDone(guard, done, path, {});
            return;
        }
        if (!renamePath(path, to)) {
            deliverDone(guard, done, path, QStringLiteral("couldn't rename the file"));
            return;
        }
        if (const QString place = placeRootOf(path, root, shared); !place.isEmpty()) {
            QHash<QString, Meta> metas = readSidecar(place);
            if (metas.contains(keyOf(place, path))) {
                metas.insert(keyOf(place, to), metas.take(keyOf(place, path)));
                writeSidecar(place, metas);
            }
        }
        if (self)
            QMetaObject::invokeMethod(self.data(), [self, path, to] {
                if (!self) return;
                emit self->moved(path, to);
                self->afterWrite();
            }, Qt::QueuedConnection);
        deliverDone(guard, done, to, {});
    });
}

QStringList QueryLibrary::recentFiles() {
    QStringList out;
    for (const QString& path : QSettings().value(QStringLiteral("files/recent")).toStringList())
        if (QFileInfo::exists(path)) out.append(path);
    return out;
}

void QueryLibrary::noteRecentFile(const QString& path) {
    QStringList recent = QSettings().value(QStringLiteral("files/recent")).toStringList();
    recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const QString& p) { return samePath(p, path); }),
                 recent.end());
    recent.prepend(norm(path));
    QSettings().setValue(QStringLiteral("files/recent"), recent.mid(0, kRecentFiles));
}

void QueryLibrary::createFolder(const QString& root, const QString& folder, QObject* context, Done done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([root = norm(root), folder, guard, self, done = std::move(done)] {
        const QString sub = safeFolder(folder);
        QString path = root + u'/' + sub;
        for (int n = 2; QFileInfo::exists(path); ++n) path = root + u'/' + sub + QStringLiteral(" %1").arg(n);
        const bool made = !sub.isEmpty() && QDir().mkpath(path);
        if (self) QMetaObject::invokeMethod(self.data(), [self] { if (self) self->afterWrite(); }, Qt::QueuedConnection);
        deliverDone(guard, done, made ? norm(path) : QString(), made ? QString() : QStringLiteral("couldn't make the folder"));
    });
}

// Windows won't rename or delete a folder while it's watched.
void QueryLibrary::unwatch(const QString& dir) {
    QStringList drop;
    for (const QString& path : watcher_->directories() + watcher_->files())
        if (samePath(path, dir) || isUnder(path, dir)) drop.append(path);
    if (!drop.isEmpty()) watcher_->removePaths(drop);
}

void QueryLibrary::renameFolder(const QString& root, const QString& folder, const QString& name) {
    unwatch(norm(root + u'/' + folder));
    QPointer<QueryLibrary> self(this);
    queue_.start([root = norm(root), folder, name, self] {
        const QString from = norm(root + u'/' + folder);
        const QString parent = QFileInfo(from).absolutePath();
        const QString to = norm(parent + u'/' + safeName(name));
        if (samePath(from, to) && from == to) return;
        if (!renamePath(from, to)) return;
        const QString oldPrefix = keyOf(root, from) + u'/';
        const QString newPrefix = keyOf(root, to) + u'/';
        QHash<QString, Meta> metas = readSidecar(root), updated;
        for (auto it = metas.begin(); it != metas.end(); ++it)
            updated.insert(it.key().startsWith(oldPrefix) ? newPrefix + it.key().mid(oldPrefix.size()) : it.key(), it.value());
        writeSidecar(root, updated);
        if (self)
            QMetaObject::invokeMethod(self.data(), [self, from, to] {
                if (!self) return;
                emit self->moved(from, to);
                self->afterWrite();
            }, Qt::QueuedConnection);
    });
}

void QueryLibrary::removeFolder(const QString& root, const QString& folder) {
    unwatch(norm(root + u'/' + folder));
    QPointer<QueryLibrary> self(this);
    queue_.start([root = norm(root), folder, self] {
        const QString dir = norm(root + u'/' + folder);
        if (folder.trimmed().isEmpty() || !isUnder(dir, root)) return;
        if (!QFile::moveToTrash(dir)) QDir(dir).removeRecursively();
        const QString prefix = keyOf(root, dir) + u'/';
        QHash<QString, Meta> metas = readSidecar(root);
        for (auto it = metas.begin(); it != metas.end();)
            it = it.key().startsWith(prefix) ? metas.erase(it) : std::next(it);
        writeSidecar(root, metas);
        if (self)
            QMetaObject::invokeMethod(self.data(), [self, dir] {
                if (!self) return;
                emit self->removed(dir);
                self->afterWrite();
            }, Qt::QueuedConnection);
    });
}

void QueryLibrary::migrate(const QList<LegacyQuery>& legacy, const QHash<QString, QString>& names, QObject* context,
                           std::function<void(const QHash<qint64, QString>&)> done) {
    QPointer<QObject> guard(context);
    QPointer<QueryLibrary> self(this);
    queue_.start([root = root_, legacy, names, guard, self, done = std::move(done)] {
        QHash<qint64, QString> paths;
        QDir().mkpath(root);
        QHash<QString, QHash<QString, Meta>> metas;
        for (const LegacyQuery& q : legacy) {
            const QString place = ensurePlace(root, q.connection, names.value(q.connection));
            const QString sub = safeFolder(q.folder);
            const QString path = norm(uniquePath(sub.isEmpty() ? place : place + u'/' + sub, safeName(q.name)));
            if (!writeText(path, q.sql).isEmpty()) continue;
            if (!metas.contains(place)) metas.insert(place, readSidecar(place));
            metas[place].insert(keyOf(place, path), {{}, QDateTime::currentMSecsSinceEpoch()});
            paths.insert(q.id, path);
        }
        for (auto it = metas.begin(); it != metas.end(); ++it) writeSidecar(it.key(), it.value());
        if (self && !paths.isEmpty())
            QMetaObject::invokeMethod(self.data(), [self, paths] {
                if (!self) return;
                emit self->migrated(paths);
                self->afterWrite();
            }, Qt::QueuedConnection);
        deliver(guard, done, paths);
    });
}

QString QueryLibrary::safeName(const QString& name) {
    QString out;
    for (const QChar c : name.trimmed()) {
        if (c.unicode() < 0x20 || QStringLiteral("\\/:*?\"<>|").contains(c)) out += u'-';
        else out += c;
    }
    out = out.left(kMaxNameLength);
    while (out.endsWith(u'.') || out.endsWith(u' ')) out.chop(1);
    while (out.startsWith(u'.')) out.remove(0, 1);  // a leading dot would hide it
    if (out.isEmpty()) out = QStringLiteral("Untitled");
    return notDevice(out);
}

bool QueryLibrary::isDeviceName(const QString& name) {
    // Windows opens the device for these, whatever the extension: con.sql is the console.
    static const QStringList devices = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "COM0", "COM1", "COM2", "COM3",
                                        "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT0", "LPT1", "LPT2", "LPT3",
                                        "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    QString base = QFileInfo(name).fileName().section(u'.', 0, 0).trimmed().toUpper();
    // COM¹ and friends, with superscript digits, are devices too.
    base.replace(QChar(0x00B9), u'1').replace(QChar(0x00B2), u'2').replace(QChar(0x00B3), u'3');
    return devices.contains(base);
}

QString QueryLibrary::notDevice(const QString& name) {
    if (!isDeviceName(name)) return name;
    // Windows reads the part before the first dot, so the mark goes there: con.x is con_.x.
    QString out = name;
    const qsizetype dot = out.indexOf(u'.');
    out.insert(dot < 0 ? out.size() : dot, u'_');
    return out;
}

QueryLibrary::FileStamp QueryLibrary::stampOf(const QString& path) {
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) return {};
    return {info.size(), info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch()};
}

QueryLibrary::SqlFile QueryLibrary::readSqlFile(const QString& path) {
    SqlFile out;
    // Taken first: a change made while reading then shows as a change, never as read.
    out.stamp = stampOf(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        out.error = file.errorString();
        out.exists = QFileInfo::exists(path);
        return out;
    }
    if (file.size() > kMaxOpenBytes) {
        out.error = QObject::tr("The file is %1 MB; Rowan opens .sql files up to %2 MB.")
                        .arg(file.size() / (1024 * 1024))
                        .arg(kMaxOpenBytes / (1024 * 1024));
        return out;
    }
    const QByteArray bytes = file.readAll();
    if (bytes.size() != file.size()) {
        out.error = file.errorString().isEmpty() ? QObject::tr("The file couldn't be read in full.") : file.errorString();
        return out;
    }
    Format format;
    out.text = decodeText(bytes, &format);
    out.ok = true;
    noteFormat(path, format, out.stamp);
    out.crlf = format.crlf;
    out.bom = format.bom;
    out.encoding = !format.codePage.isEmpty()                    ? format.codePage
                   : format.encoding == QStringConverter::Utf16LE ? QStringLiteral("UTF-16LE")
                   : format.encoding == QStringConverter::Utf16BE ? QStringLiteral("UTF-16BE")
                                                                  : QStringLiteral("UTF-8");
    return out;
}

QString QueryLibrary::readSql(const QString& path) { return readSqlFile(path).text; }

QString QueryLibrary::previewSql(const QString& path, qint64 bytes) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QByteArray head = file.read(bytes);
    // Cut at a line end, so the cut can't split a character and make the encoding look wrong.
    if (!file.atEnd() && !head.startsWith("\xFF\xFE") && !head.startsWith("\xFE\xFF")) {
        const qsizetype line = head.lastIndexOf('\n');
        if (line > 0) head.truncate(line + 1);
    }
    Format format;
    return decodeText(head, &format);
}

}  // namespace rowan
