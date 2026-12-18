#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThreadPool>

#include <functional>
#include <memory>

class QFileSystemWatcher;
class QTimer;

namespace rowan {

// Where saved queries live: a connection's own folder, the folder every connection
// shares, or a folder added from elsewhere, like a team's synced one.
struct QueryPlace {
    enum Kind { Connection, Everywhere, Shared };
    Kind kind = Connection;
    QString root;   // the folder, absolute
    QString title;  // a shared folder's own name; the others are named by the sidebar
};

// A saved query is a .sql file; its path is who it is.
struct SavedQuery {
    QString path;
    QString root;    // its place's folder
    QString folder;  // inside the place: "" at the top, "Reports/Monthly" nested
    QString name;    // the file's name without .sql
    QStringList keywords;
    QString sql;
    bool complete = true;  // false when the file is too big to list whole and sql is its start
    QDateTime created;
    QDateTime modified;
};

struct QueryListing {
    QList<QueryPlace> places;
    QList<SavedQuery> queries;
    QHash<QString, QStringList> folders;  // per place root: every folder in it, empty ones too
};

// A saved query from before they were files, read once to move it.
struct LegacyQuery {
    qint64 id = 0;
    QString connection;  // empty means every connection
    QString folder;
    QString name;
    QString sql;
};

// Saved queries as plain .sql files, so they can be
// opened elsewhere and a folder can be shared with a team. Keywords and created
// dates sit in a small sidecar beside them. Disk work runs in order on one worker,
// since a shared folder may be on a slow drive; results come back on the context's
// thread. Edits from outside Rowan are noticed and announced as changed().
class QueryLibrary : public QObject {
    Q_OBJECT
public:
    enum class Sort { Name, Created, Modified };
    using Done = std::function<void(const QString& path, const QString& error)>;

    explicit QueryLibrary(QString root = defaultRoot(), QObject* parent = nullptr);
    ~QueryLibrary() override;

    static QString defaultRoot();
    static QueryLibrary& instance();
    static constexpr const char* kSidecar = ".rowan-queries.json";
    static constexpr const char* kMarker = ".rowan-connection";

    QString root() const { return root_; }
    void setRoot(const QString& root);  // where places are made from now on
    // Stops watching what's under dir: Windows won't rename or delete a folder while it's watched.
    void unwatch(const QString& dir);
    QStringList sharedFolders() const;
    void addSharedFolder(const QString& path);
    void removeSharedFolder(const QString& path);
    Sort sort() const;
    void setSort(Sort sort);
    // Edits in a saved query's tab are written back as they're made (Auto
    // Save Queries, on by default).
    bool autosave() const;
    void setAutosave(bool on);

    // A connection's places: its own, every connection's, then the shared folders.
    // Its own folder is made, named after it, the first time it's needed.
    void list(const QString& connection, const QString& connectionName, QObject* context,
              std::function<void(const QueryListing&)> done);
    // The folder a connection's queries go in; empty connection for every connection's.
    QString placeFor(const QString& connection, const QString& connectionName);
    bool contains(const QString& path) const;  // in the root or a shared folder

    void create(const QString& root, const QString& folder, const QString& name, const QString& sql,
                const QStringList& keywords, QObject* context, Done done);
    void write(const QString& path, const QString& sql, QObject* context = nullptr, Done done = {});
    // Name, folder, keywords and text at once, as the edit sheet saves them. A null sql
    // leaves the file's text as it is.
    void edit(const QString& path, const QString& name, const QString& folder, const QStringList& keywords,
              const QString& sql, QObject* context, Done done);
    void move(const QString& path, const QString& root, const QString& folder, QObject* context = nullptr, Done done = {});
    void remove(const QString& path);  // to the Recycle Bin
    // A new name in the same folder; keywords stay. Works for any .sql file.
    void rename(const QString& path, const QString& name, QObject* context = nullptr, Done done = {});
    void createFolder(const QString& root, const QString& folder, QObject* context = nullptr, Done done = {});
    void renameFolder(const QString& root, const QString& folder, const QString& name);
    void removeFolder(const QString& root, const QString& folder);  // and what's in it, to the Recycle Bin

    // Once: saved queries kept in SQLite become files. names maps connection ids to
    // names for their folders; done gets each old id's new path.
    void migrate(const QList<LegacyQuery>& legacy, const QHash<QString, QString>& names, QObject* context,
                 std::function<void(const QHash<qint64, QString>&)> done);

    // A name Windows takes as a file name: no \ / : * ? " < > |, no trailing dot or
    // space, not a device name like CON.
    static QString safeName(const QString& name);
    static bool isDeviceName(const QString& name);  // CON, NUL, COM1 and the rest, with any extension
    static QString notDevice(const QString& name);  // con.x as con_.x; any other name as it is
    // A .sql file's whole text, with \n line ends. The encoding comes from a BOM, else
    // UTF-8 when it's valid, else the user's code page; saving over it with write()
    // keeps that encoding, the BOM and \r\n line ends. Files over kMaxOpenBytes aren't
    // read: ok is false and error says why, never a cut copy.
    // What a file was when read or written: a later save compares it with the file
    // to tell whether someone else changed it meanwhile.
    struct FileStamp {
        qint64 size = -1;
        qint64 modified = 0;  // ms since the epoch
        bool isNull() const { return size < 0; }
        bool operator==(const FileStamp&) const = default;
    };
    static FileStamp stampOf(const QString& path);
    struct SqlFile {
        QString text;
        bool ok = false;
        bool exists = true;  // false when there's no file at the path
        QString error;
        QString encoding;  // "UTF-8", "UTF-16LE", "UTF-16BE" or a code page like "windows-1252"
        bool bom = false;
        bool crlf = false;
        FileStamp stamp;
    };
    static constexpr qint64 kMaxOpenBytes = 64 * 1024 * 1024;
    static SqlFile readSqlFile(const QString& path);
    // readSqlFile on the worker, in order with the writes; done runs on context's thread.
    void read(const QString& path, QObject* context, std::function<void(const SqlFile&)> done);
    struct Saved {
        QString path;
        QString error;
        bool conflict = false;  // changed by someone else since expected: nothing was written
        FileStamp stamp;        // the file as written
    };
    // write(), refusing to write over a file that changed since expected, when that
    // was neither expected nor Rowan's own last write to it. A null expected writes anyway.
    void save(const QString& path, const QString& sql, const FileStamp& expected, QObject* context,
              std::function<void(const Saved&)> done);
    static QString readSql(const QString& path);  // readSqlFile's text: empty when it couldn't be read
    // The start of a file, for a list; never for saving back.
    static QString previewSql(const QString& path, qint64 bytes);
    void flush();

signals:
    void changed();
    void moved(const QString& from, const QString& to);  // a file, or a folder with what's in it
    void removed(const QString& path);                   // a file, or a folder
    void autosaveChanged(bool on);
    void migrated(const QHash<qint64, QString>& paths);  // old saved query ids, now files

public:
    // Files opened or saved lately, newest first, for File > Open Recent.
    static QStringList recentFiles();
    static void noteRecentFile(const QString& path);
    static constexpr int kRecentFiles = 10;

private:
    void afterWrite(const QStringList& changedPaths = {});
    void watch(const QueryListing& listing);
    QString root_;
    QThreadPool queue_;
    QFileSystemWatcher* watcher_;
    QTimer* debounce_;
    qint64 quietUntil_ = 0;  // our own writes aren't news
};

}  // namespace rowan
