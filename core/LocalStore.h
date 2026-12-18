#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QThreadPool>

#include <functional>
#include <memory>
#include <optional>

#include "QueryLibrary.h"

namespace rowan {

struct HistoryEntry {
    qint64 id = 0;
    QString connection;
    QString database;
    QString sql;
    qint64 ranAt = 0;  // ms since epoch
    int elapsedMs = 0;
    qint64 rows = -1;
    QString error;
};

struct TabRecord {
    QString id;
    QString connection;
    QString title;
    bool hasCustomTitle = false;
    QString sql;
    int cursor = 0;
    int sortOrder = 0;
    qint64 savedQueryId = 0;  // before saved queries were files; read once, to link the tab to its file
    int pane = 0;             // which split pane holds it; 0 is the workspace's own
    QString file;             // the .sql file it's linked to, a saved query's or one opened; empty for scratch
};

// The app's local SQLite file: open tabs, saved queries and history. One writer
// runs in order off the calling thread, so a newer autosave can't lose to an older
// one. Results come back on the context object's thread.
class LocalStore : public QObject {
    Q_OBJECT
public:
    static constexpr int kKeepHistory = 5000;
    static constexpr int kKeepClosedTabs = 20;

    explicit LocalStore(QString path = defaultPath(), QObject* parent = nullptr);
    ~LocalStore() override;

    static QString defaultPath();
    static LocalStore& instance();

    // Settings > Connections: history and open tabs move with the Queries/History folder.
    // The file goes along unless one is there already, which is then used. Writes
    // queued before stay in order on the one worker.
    QString path() const { return path_; }
    void moveTo(const QString& path);

    void addHistory(const HistoryEntry& entry);
    void deleteHistory(qint64 id);
    void clearHistory(const QString& connection);
    void searchHistory(const QString& connection, const QString& text, int limit, QObject* context,
                       std::function<void(const QList<HistoryEntry>&)> done);

    void saveTabs(const QList<TabRecord>& tabs);
    // One pane's open tabs.
    // adoptFrom: tabs saved under an older key (the connection alone) move to this one first.
    void loadTabs(const QString& connection, QObject* context,
                  std::function<void(const QList<TabRecord>&)> done, int pane = 0, const QString& adoptFrom = {});
    void closeTab(const TabRecord& tab);   // keeps it for reopening
    void forgetTab(const QString& id);     // nothing worth keeping
    void reopenTab(const QString& connection, QObject* context,
                   std::function<void(std::optional<TabRecord>)> done);

    // Saved queries from before they were files, every connection's, for moving once.
    void legacySavedQueries(QObject* context, std::function<void(const QList<LegacyQuery>&)> done);
    // Tabs linked to an old saved query now link to its file.
    void linkTabsToFiles(const QHash<qint64, QString>& paths);
    // A file or folder moved: closed tabs kept for reopening follow it.
    void relinkTabs(const QString& from, const QString& to);

    void flush();  // waits for queued writes, for shutdown

    // The file was damaged and set aside, a fresh one started: what to tell the user.
    // Empty when all is well; problemFound() says it when it happens.
    QString problem() const { return problem_; }

signals:
    void problemFound(const QString& message);

private:
    QString problem_;
    struct Db;
    std::shared_ptr<Db> db_;
    QString path_;
    QThreadPool queue_;
};

}  // namespace rowan
