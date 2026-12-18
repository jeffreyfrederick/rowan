#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QProcess>
#include <QStringList>

#include <memory>

class QTemporaryDir;

#include "Types.h"

namespace rowan::backup {

// One pg_dump and pg_restore pair, for one PostgreSQL major.
struct DumpTool {
    int major = 0;
    QString version;  // "17.5"
    QString dump;     // full paths
    QString restore;
};

// Every pair Rowan can find, newest first, one per major: the folder in
// ROWAN_PG_TOOLS, then the bundled pgtools/<major> folders beside the app, then
// PATH and the usual install folders. Runs each tool once for its version, so it
// blocks; call it off the UI thread.
QList<DumpTool> findTools();
// The tool for a server: its own major, else the newest, which reads older
// servers. -1 when every tool is older than the server, which pg_dump refuses.
int pickTool(const QList<DumpTool>& tools, int serverMajor);
int serverMajor(const QString& version);  // from ServerInfo::version, "PostgreSQL 17"

// The option menus, and what a new backup or restore starts with.
QStringList backupOptions();
QStringList restoreOptions();
QString defaultBackupOptions();   // --format=custom
QString defaultRestoreOptions();  // --single-transaction
// The options field split like a shell would: spaces, with quotes kept together.
QStringList splitOptions(const QString& text);

enum class Format { Plain, Custom, Directory, Tar };
Format formatOf(const QStringList& options);
// .dump, .tar, .sql or .sql.gz; empty for a directory.
QString extensionFor(Format format, bool gzip);
// File name patterns: {connection}, {database}, {date}, {time}.
QString defaultNamePattern();
QString expandName(const QString& pattern, const QString& connection, const QString& database, const QDateTime& at);

// What a file to restore is. pg_restore reads the archives; plain SQL goes elsewhere.
enum class Archive { Missing, Custom, Tar, Directory, PlainSql, GzipSql };
Archive archiveOf(const QString& path);

// Where the tool connects, and as whom.
struct Target {
    ConnectionProfile profile;
    QString password;
    QString database;
    int tunnelPort = 0;        // over SSH, the tunnel's local port
    QString trustedRoots;      // CA bundle for verify-ca and verify-full when the profile names none
};

struct Job {
    QString program;
    QStringList arguments;
    QHash<QString, QString> environment;  // added to the app's own
    // The tools take their arguments in the ANSI code page, so a path outside it
    // goes as a name relative to here, or through standard input.
    QString workingDirectory;
    QString standardInput;
    // A backup is written to partial, beside output, and moved over it only once
    // the tool succeeds; a failed or cancelled one leaves output as it was.
    QString output;
    QString partial;
    // Certificates outside the code page, copied where the tool can name them;
    // kept until the run ends, then deleted.
    std::shared_ptr<QTemporaryDir> copies;
};

// Whether the tools can be handed this path as an argument.
bool fitsCodePage(const QString& path);

// pg_dump into file. gzip compresses a plain dump; other formats compress already.
Job backupJob(const DumpTool& tool, const Target& target, const QStringList& options, const QString& file, bool gzip);
// pg_restore from file into the target's database.
Job restoreJob(const DumpTool& tool, const Target& target, const QStringList& options, const QString& file);
// The command as a person would type it, password left out, for the log.
QString describe(const Job& job);

// One run of a tool, its output line by line. The UI thread never waits on it.
class Run : public QObject {
    Q_OBJECT
public:
    explicit Run(QObject* parent = nullptr);
    ~Run() override;

    void start(const Job& job);
    void cancel();
    bool isRunning() const;
    bool wasCancelled() const { return cancelled_; }
    // Kept until the run ends, like the SSH tunnel it goes through.
    void keepAlive(std::shared_ptr<void> held) { held_ = std::move(held); }

signals:
    void output(const QString& line);
    // ok when the tool exited cleanly; else why, from its last error line.
    void finished(bool ok, const QString& error);

private:
    void read();
    void done(int code, QProcess::ExitStatus status);

    QProcess* process_ = nullptr;
    QByteArray partial_;
    QString lastError_;
    bool cancelled_ = false;
    std::shared_ptr<void> held_;
    std::shared_ptr<QTemporaryDir> copies_;
    QString output_;   // a backup's file
    QString written_;  // where it's written until the tool is done
    bool settle(bool ok, QString* error);
};

}  // namespace rowan::backup
