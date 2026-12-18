#include "LocalStore.h"

#include "Storage.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutex>
#include <QPointer>
#include <QStandardPaths>

#include <sqlite3.h>

namespace rowan {
namespace {

const char kSchema[] =
    "CREATE TABLE IF NOT EXISTS history ("
    " id INTEGER PRIMARY KEY, connection_id TEXT, database TEXT, sql_text TEXT,"
    " ran_at INTEGER, duration_ms INTEGER, row_count INTEGER, error TEXT);"
    "CREATE INDEX IF NOT EXISTS history_recent ON history (connection_id, ran_at DESC);"
    "CREATE TABLE IF NOT EXISTS tabs ("
    " id TEXT PRIMARY KEY, connection_id TEXT, title TEXT, has_custom_title INTEGER,"
    " sql_text TEXT, cursor_position INTEGER, sort_order INTEGER, saved_query_id INTEGER,"
    " updated_at INTEGER, closed_at INTEGER, pane INTEGER NOT NULL DEFAULT 0);"
    "CREATE INDEX IF NOT EXISTS tabs_connection ON tabs (connection_id, closed_at);"
    "CREATE TABLE IF NOT EXISTS saved_queries ("
    " id INTEGER PRIMARY KEY, connection_id TEXT, folder TEXT, name TEXT, sql_text TEXT,"
    " created_at INTEGER, updated_at INTEGER);";

// Early builds named these columns differently.
const char kMigrateHistory[] =
    "ALTER TABLE history RENAME COLUMN connection TO connection_id;"
    "ALTER TABLE history RENAME COLUMN sql TO sql_text;"
    "ALTER TABLE history RENAME COLUMN elapsed_ms TO duration_ms;"
    "ALTER TABLE history RENAME COLUMN rows TO row_count;"
    "DROP INDEX IF EXISTS history_recent;";

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

constexpr int kBusyTimeoutMs = 5000;  // how long a write waits on another process holding the file

// Closes the statement however the block ends.
class Statement {
public:
    Statement(sqlite3* db, const char* sql) { rc_ = sqlite3_prepare_v2(db, sql, -1, &st_, nullptr); }
    ~Statement() { sqlite3_finalize(st_); }
    Statement(const Statement&) = delete;

    void bind(int index, const QString& text) {
        const QByteArray bytes = text.toUtf8();
        sqlite3_bind_text(st_, index, bytes.constData(), int(bytes.size()), SQLITE_TRANSIENT);
    }
    void bind(int index, qint64 value) { sqlite3_bind_int64(st_, index, value); }
    void bindNull(int index) { sqlite3_bind_null(st_, index); }
    bool step() {
        if (!st_) return false;  // didn't prepare; rc() says why
        rc_ = sqlite3_step(st_);
        return rc_ == SQLITE_ROW;
    }
    void reset() { sqlite3_reset(st_); }
    int rc() const { return rc_; }  // the last prepare or step

    QString text(int index) {
        return QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st_, index)));
    }
    qint64 integer(int index) { return sqlite3_column_int64(st_, index); }

private:
    sqlite3_stmt* st_ = nullptr;
    int rc_ = SQLITE_OK;
};

TabRecord readTab(Statement& st) {
    TabRecord tab;
    tab.id = st.text(0);
    tab.connection = st.text(1);
    tab.title = st.text(2);
    tab.hasCustomTitle = st.integer(3) != 0;
    tab.sql = st.text(4);
    tab.cursor = int(st.integer(5));
    tab.sortOrder = int(st.integer(6));
    tab.savedQueryId = st.integer(7);
    tab.pane = int(st.integer(8));
    tab.file = st.text(9);
    return tab;
}

constexpr auto kTabColumns =
    "id, connection_id, title, has_custom_title, sql_text, cursor_position, sort_order, saved_query_id, pane, file";

// Called on the store's thread. The context can go on the UI thread at any moment,
// so it's checked there, not here, and the call is posted to the app instead.
template <typename Result, typename Done>
void deliver(QPointer<QObject> context, Done done, Result result) {
    QCoreApplication* app = QCoreApplication::instance();
    if (!app) return;
    QMetaObject::invokeMethod(app, [context, done = std::move(done), result = std::move(result)] {
        if (context) done(result);
    }, Qt::QueuedConnection);
}

}  // namespace

struct LocalStore::Db {
    sqlite3* handle = nullptr;
    QString path;

    void close() {
        if (handle) sqlite3_close(handle);
        handle = nullptr;
    }

    ~Db() {
        if (handle) sqlite3_close(handle);
    }

    bool columnExists(const char* table, const char* column) {
        Statement st(handle, (QByteArray("PRAGMA table_info(") + table + ")").constData());
        while (st.step())
            if (st.text(1) == QLatin1String(column)) return true;
        return false;
    }

    std::function<void(const QString&)> onProblem;  // tells the UI, on its thread

    static bool damaged(int rc) { return (rc & 0xff) == SQLITE_CORRUPT || (rc & 0xff) == SQLITE_NOTADB; }

    // A damaged file goes aside, kept for whoever wants to look, and a fresh one starts.
    void recover() {
        close();
        const QString aside = path + QStringLiteral(".damaged-") +
                              QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        if (!QFile::rename(path, aside)) {
            // Held open, most likely by another Rowan: left as it is, and nothing is saved until restart.
            if (onProblem)
                onProblem(QObject::tr("Rowan's history and tabs file %1 is damaged and couldn't be set aside, so "
                                      "history and tabs aren't being saved. Close other copies of Rowan and restart it.")
                              .arg(QDir::toNativeSeparators(path)));
            return;
        }
        // The write-ahead log may hold the newest writes: it goes with the file, under its new name.
        QFile::rename(path + QStringLiteral("-wal"), aside + QStringLiteral("-wal"));
        QFile::remove(path + QStringLiteral("-wal"));
        QFile::remove(path + QStringLiteral("-shm"));
        if (onProblem)
            onProblem(QObject::tr("Rowan's history and tabs file was damaged, so it was set aside as %1 and a new one "
                                  "started. Query history and closed tabs from before are in the old file.")
                          .arg(QDir::toNativeSeparators(aside)));
        openFile();
    }

    // The result of a step or exec: a damaged file is set aside, anything else is logged.
    void checked(int rc, const char* what) {
        if (rc == SQLITE_OK || rc == SQLITE_DONE || rc == SQLITE_ROW) return;
        qWarning("history store: %s failed: %s", what, handle ? sqlite3_errmsg(handle) : sqlite3_errstr(rc));
        if (damaged(rc)) recover();
    }

    void open(const QString& file) {
        path = file;
        QDir().mkpath(QFileInfo(path).absolutePath());
        if (openFile() == Opened::Damaged) recover();
    }

    enum class Opened { Ok, Damaged, Failed };
    Opened openFile() {
        if (sqlite3_open(path.toUtf8().constData(), &handle) != SQLITE_OK) {
            const int rc = handle ? sqlite3_errcode(handle) : SQLITE_CANTOPEN;
            close();
            return damaged(rc) ? Opened::Damaged : Opened::Failed;
        }
        // Another Rowan writing at the same moment waits its turn rather than losing the write.
        sqlite3_busy_timeout(handle, kBusyTimeoutMs);
        const int wal = sqlite3_exec(handle, "PRAGMA journal_mode = WAL;", nullptr, nullptr, nullptr);
        bool sound = !damaged(wal);
        if (sound) {
            Statement check(handle, "PRAGMA quick_check");
            sound = !check.step() || check.text(0) == QLatin1String("ok");
            if (damaged(check.rc())) sound = false;
        }
        if (!sound) {
            close();
            return Opened::Damaged;
        }
        if (columnExists("history", "connection"))
            sqlite3_exec(handle, kMigrateHistory, nullptr, nullptr, nullptr);
        const int schema = sqlite3_exec(handle, kSchema, nullptr, nullptr, nullptr);
        if (damaged(schema)) {
            close();
            return Opened::Damaged;
        }
        checked(schema, "creating tables");
        // Split panes came later: a store from before has every tab in the workspace's own pane.
        if (!columnExists("tabs", "pane"))
            sqlite3_exec(handle, "ALTER TABLE tabs ADD COLUMN pane INTEGER NOT NULL DEFAULT 0;", nullptr, nullptr, nullptr);
        // And files later still: a tab is linked to a .sql file by its path.
        if (!columnExists("tabs", "file"))
            sqlite3_exec(handle, "ALTER TABLE tabs ADD COLUMN file TEXT;", nullptr, nullptr, nullptr);
        return Opened::Ok;
    }
};

LocalStore::LocalStore(QString path, QObject* parent) : QObject(parent), db_(std::make_shared<Db>()), path_(path) {
    queue_.setMaxThreadCount(1);  // one worker keeps writes in order
    queue_.setExpiryTimeout(-1);
    QPointer<LocalStore> self(this);
    db_->onProblem = [self](const QString& message) {
        if (!self) return;  // the store waits for its worker, so it's alive while this runs
        QMetaObject::invokeMethod(self.data(), [self, message] {
            if (!self) return;
            self->problem_ = message;
            emit self->problemFound(message);
        }, Qt::QueuedConnection);
    };
    queue_.start([db = db_, path = std::move(path)] { db->open(path); });
}

void LocalStore::moveTo(const QString& path) {
    if (QDir::cleanPath(path).compare(QDir::cleanPath(path_), Qt::CaseInsensitive) == 0) return;
    path_ = path;
    queue_.start([db = db_, path] {
        const QString from = db->path;
        db->close();  // closing checkpoints the WAL into the file
        QDir().mkpath(QFileInfo(path).absolutePath());
        if (!QFile::exists(path) && QFile::exists(from) && !QFile::rename(from, path) && QFile::copy(from, path)) QFile::remove(from);
        db->open(path);
    });
}

LocalStore::~LocalStore() { queue_.waitForDone(); }

QString LocalStore::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
           QStringLiteral("/history.sqlite");
}

LocalStore& LocalStore::instance() {
    static LocalStore store(storage::historyPath());
    return store;
}

void LocalStore::flush() { queue_.waitForDone(); }

void LocalStore::addHistory(const HistoryEntry& e) {
    queue_.start([db = db_, e] {
        if (!db->handle) return;
        int rc = SQLITE_OK;
        {
            Statement st(db->handle,
                         "INSERT INTO history (connection_id, database, sql_text, ran_at, duration_ms,"
                         " row_count, error) VALUES (?, ?, ?, ?, ?, ?, ?)");
            st.bind(1, e.connection);
            st.bind(2, e.database);
            st.bind(3, e.sql);
            st.bind(4, e.ranAt);
            st.bind(5, qint64(e.elapsedMs));
            st.bind(6, e.rows);
            st.bind(7, e.error);
            st.step();
            rc = st.rc();
        }
        // Checked once the statement is done with, so a damaged file can be closed and set aside.
        db->checked(rc, "saving history");
        if (!db->handle) return;
        {
            Statement trim(db->handle,
                           "DELETE FROM history WHERE id NOT IN (SELECT id FROM history ORDER BY ran_at DESC LIMIT ?)");
            trim.bind(1, qint64(kKeepHistory));
            trim.step();
            rc = trim.rc();
        }
        db->checked(rc, "trimming history");
    });
}

void LocalStore::searchHistory(const QString& connection, const QString& text, int limit, QObject* context,
                               std::function<void(const QList<HistoryEntry>&)> done) {
    QPointer<QObject> guard(context);
    queue_.start([db = db_, connection, text, limit, guard, done = std::move(done)] {
        QList<HistoryEntry> out;
        if (db->handle) {
            Statement st(db->handle,
                         "SELECT id, connection_id, database, sql_text, ran_at, duration_ms, row_count, error"
                         " FROM history WHERE connection_id = ? AND sql_text LIKE ? ESCAPE '\\'"
                         " ORDER BY ran_at DESC, id DESC LIMIT ?");
            QString pattern = text;
            pattern.replace(u'\\', QStringLiteral("\\\\")).replace(u'%', QStringLiteral("\\%")).replace(u'_', QStringLiteral("\\_"));
            st.bind(1, connection);
            st.bind(2, QLatin1Char('%') + pattern + QLatin1Char('%'));
            st.bind(3, qint64(limit));
            while (st.step())
                out.append({st.integer(0), st.text(1), st.text(2), st.text(3), st.integer(4), int(st.integer(5)),
                            st.integer(6), st.text(7)});
        }
        deliver(guard, done, out);
    });
}

void LocalStore::saveTabs(const QList<TabRecord>& tabs) {
    queue_.start([db = db_, tabs] {
        if (!db->handle) return;
        int rc = sqlite3_exec(db->handle, "BEGIN", nullptr, nullptr, nullptr);
        if (rc != SQLITE_OK) {
            db->checked(rc, "saving tabs");
            return;
        }
        {
            Statement st(db->handle,
                         "INSERT INTO tabs (id, connection_id, title, has_custom_title, sql_text,"
                         " cursor_position, sort_order, saved_query_id, updated_at, closed_at, pane, file)"
                         " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, NULL, ?, ?)"
                         " ON CONFLICT(id) DO UPDATE SET title = excluded.title, pane = excluded.pane,"
                         " connection_id = excluded.connection_id,"
                         " has_custom_title = excluded.has_custom_title, sql_text = excluded.sql_text,"
                         " cursor_position = excluded.cursor_position, sort_order = excluded.sort_order,"
                         " saved_query_id = excluded.saved_query_id, updated_at = excluded.updated_at,"
                         " file = excluded.file");
            for (const TabRecord& tab : tabs) {
                st.reset();
                st.bind(1, tab.id);
                st.bind(2, tab.connection);
                st.bind(3, tab.title);
                st.bind(4, qint64(tab.hasCustomTitle));
                st.bind(5, tab.sql);
                st.bind(6, qint64(tab.cursor));
                st.bind(7, qint64(tab.sortOrder));
                st.bind(8, tab.savedQueryId);
                st.bind(9, now());
                st.bind(10, qint64(tab.pane));
                st.bind(11, tab.file);
                st.step();
                if (st.rc() != SQLITE_DONE && rc == SQLITE_OK) rc = st.rc();
            }
            if (st.rc() != SQLITE_OK && st.rc() != SQLITE_DONE && rc == SQLITE_OK) rc = st.rc();  // didn't prepare
        }
        // All of them or none, so a failure can't leave half the tabs saved.
        const int end = sqlite3_exec(db->handle, rc == SQLITE_OK ? "COMMIT" : "ROLLBACK", nullptr, nullptr, nullptr);
        db->checked(rc == SQLITE_OK ? end : rc, "saving tabs");
    });
}

void LocalStore::loadTabs(const QString& connection, QObject* context,
                          std::function<void(const QList<TabRecord>&)> done, int pane, const QString& adoptFrom) {
    QPointer<QObject> guard(context);
    queue_.start([db = db_, connection, pane, adoptFrom, guard, done = std::move(done)] {
        QList<TabRecord> out;
        if (db->handle && !adoptFrom.isEmpty() && adoptFrom != connection) {
            // Every pane's, open and closed, in one go: the first pane to load takes them all.
            Statement move(db->handle, "UPDATE tabs SET connection_id = ? WHERE connection_id = ?");
            move.bind(1, connection);
            move.bind(2, adoptFrom);
            move.step();
        }
        if (db->handle) {
            const QByteArray sql = QByteArray("SELECT ") + kTabColumns +
                                   " FROM tabs WHERE connection_id = ? AND pane = ? AND closed_at IS NULL ORDER BY sort_order, rowid";  // ties (an old bug left some) keep one order
            Statement st(db->handle, sql.constData());
            st.bind(1, connection);
            st.bind(2, qint64(pane));
            while (st.step()) out.append(readTab(st));
        }
        deliver(guard, done, out);
    });
}

void LocalStore::closeTab(const TabRecord& tab) {
    saveTabs({tab});
    queue_.start([db = db_, tab] {
        if (!db->handle) return;
        {
            Statement st(db->handle, "UPDATE tabs SET closed_at = ? WHERE id = ?");
            st.bind(1, now());
            st.bind(2, tab.id);
            st.step();
        }
        Statement trim(db->handle,
                       "DELETE FROM tabs WHERE connection_id = ?1 AND closed_at IS NOT NULL AND id NOT IN"
                       " (SELECT id FROM tabs WHERE connection_id = ?1 AND closed_at IS NOT NULL"
                       "  ORDER BY closed_at DESC LIMIT ?2)");
        trim.bind(1, tab.connection);
        trim.bind(2, qint64(kKeepClosedTabs));
        trim.step();
    });
}

void LocalStore::forgetTab(const QString& id) {
    queue_.start([db = db_, id] {
        if (!db->handle) return;
        Statement st(db->handle, "DELETE FROM tabs WHERE id = ?");
        st.bind(1, id);
        st.step();
    });
}

void LocalStore::reopenTab(const QString& connection, QObject* context,
                           std::function<void(std::optional<TabRecord>)> done) {
    QPointer<QObject> guard(context);
    queue_.start([db = db_, connection, guard, done = std::move(done)] {
        std::optional<TabRecord> out;
        if (db->handle) {
            {
                const QByteArray sql = QByteArray("SELECT ") + kTabColumns +
                                       " FROM tabs WHERE connection_id = ? AND closed_at IS NOT NULL"
                                       " ORDER BY closed_at DESC, updated_at DESC LIMIT 1";
                Statement st(db->handle, sql.constData());
                st.bind(1, connection);
                if (st.step()) out = readTab(st);
            }
            if (out) {
                Statement st(db->handle, "UPDATE tabs SET closed_at = NULL WHERE id = ?");
                st.bind(1, out->id);
                st.step();
            }
        }
        deliver(guard, done, out);
    });
}

void LocalStore::legacySavedQueries(QObject* context, std::function<void(const QList<LegacyQuery>&)> done) {
    QPointer<QObject> guard(context);
    queue_.start([db = db_, guard, done = std::move(done)] {
        QList<LegacyQuery> out;
        if (db->handle) {
            Statement st(db->handle, "SELECT id, connection_id, folder, name, sql_text FROM saved_queries ORDER BY id");
            while (st.step()) out.append({st.integer(0), st.text(1), st.text(2), st.text(3), st.text(4)});
        }
        deliver(guard, done, out);
    });
}

void LocalStore::linkTabsToFiles(const QHash<qint64, QString>& paths) {
    queue_.start([db = db_, paths] {
        if (!db->handle) return;
        Statement st(db->handle, "UPDATE tabs SET file = ?, saved_query_id = 0 WHERE saved_query_id = ?");
        for (auto it = paths.begin(); it != paths.end(); ++it) {
            st.reset();
            st.bind(1, it.value());
            st.bind(2, it.key());
            st.step();
        }
    });
}

void LocalStore::relinkTabs(const QString& from, const QString& to) {
    queue_.start([db = db_, from, to] {
        if (!db->handle) return;
        // The file itself, or anything in the folder.
        Statement st(db->handle,
                     "UPDATE tabs SET file = ?2 || substr(file, length(?1) + 1)"
                     " WHERE file = ?1 COLLATE NOCASE OR substr(file, 1, length(?1) + 1) = ?1 || '/' COLLATE NOCASE");
        st.bind(1, from);
        st.bind(2, to);
        st.step();
    });
}

void LocalStore::deleteHistory(qint64 id) {
    queue_.start([db = db_, id] {
        if (!db->handle) return;
        Statement st(db->handle, "DELETE FROM history WHERE id = ?");
        st.bind(1, id);
        st.step();
    });
}

void LocalStore::clearHistory(const QString& connection) {
    queue_.start([db = db_, connection] {
        if (!db->handle) return;
        Statement st(db->handle, "DELETE FROM history WHERE connection_id = ?");
        st.bind(1, connection);
        st.step();
    });
}

}  // namespace rowan
