#pragma once

#include <QObject>
#include <QThread>

#include <atomic>
#include <functional>
#include <memory>

#include "IDriver.h"
#include "SqlScript.h"
#include "Types.h"
#include "tools/ExportJob.h"
#include "tools/Import.h"

class QTimer;

namespace rowan {

class SessionWorker;
struct JobState;

// UI-thread face of one connection. Jobs go down as queued signals and results
// come back the same way, so no call here ever blocks.
class Session : public QObject {
    Q_OBJECT
public:
    using DriverFactory = std::function<std::shared_ptr<IDriver>()>;

    explicit Session(const DriverFactory& factory, QObject* parent = nullptr);
    ~Session() override;

    void open(const ConnectParams& params);
    void loadDatabases();
    void loadSchemas(const QString& only = {});
    void describe(const TableRef& table);
    void describeStructure(const TableRef& table);
    void loadSource(const TableRef& object, rowan::SourceKind kind, const QString& arguments);
    void loadCatalog();
    // Exports on this session's thread. Progress and the result come back as signals.
    void exportRows(const ExportRequest& request);
    void cancelExport();
    // A file into the database on this session's thread; progress, then imported.
    void importFile(const rowan::import::Request& request);
    void cancelImport();
    // The export wizard's tables and views, on this session's thread; cancelExport stops it.
    void exportItems(const rowan::exportjob::Plan& plan);
    void fetchPage(PageRequest request);
    // stopOnError ends the run at the first failure (Return on Error); otherwise the
    // error is reported and the next statements run.
    void runScript(int runId, const QList<rowan::SqlStatement>& statements, bool stopOnError = false);
    // The same, for a run Rowan makes for itself (a refresh on a timer, a list it shows):
    // Meta in the console, and no search_path read after it. Answers with the same signals.
    void runInBackground(int runId, const QList<rowan::SqlStatement>& statements, bool stopOnError = false);
    void loadMore(int runId, int index, const QString& cursor);
    QList<rowan::ParamStatement> statementsFor(const QList<rowan::TableChanges>& changes) const;
    QList<rowan::DdlStep> schemaStatements(const rowan::SchemaChanges& changes) const;
    void commit(const QList<rowan::ParamStatement>& statements);
    // One statement outside any transaction, like CREATE DATABASE; executed says how it went.
    void execute(const QString& sql);

    // Drops queued pages and cancels a running one that is now stale. Returns the
    // new generation. Never touches work started after this call.
    quint64 invalidatePages();
    void cancel();
    // Asks the server whether it's still there; connectionLost says when it isn't.
    // The keep-alive timer calls it while the connection is idle.
    void ping();
    // An exact count under the request's filter; rowsCounted answers with this token.
    void countRows(const PageRequest& request, quint64 token);
    // Every row a request reads, up to its limit, into memory; collected answers.
    void collect(const PageRequest& request, quint64 token);
    // The SQL a page request runs, from the driver, without the server.
    QString pageSql(const PageRequest& request) const;

signals:
    void opened(const rowan::ServerInfo& info);
    void openFailed(const QString& error);
    void databasesReady(const QStringList& names, const QString& error);
    void schemasReady(const QList<rowan::SchemaInfo>& schemas, const QString& error);
    void described(const rowan::TableDescription& description);
    void structureReady(const rowan::TableStructure& structure);
    void sourceReady(const rowan::TableRef& object, const QString& source, const QString& error);
    // Shared and never changed once made, so every tab can hold the same one.
    void catalogReady(std::shared_ptr<const rowan::Catalog> catalog);
    void exportProgress(qint64 rows);
    void exported(const rowan::ExportResult& result);
    void importProgress(qint64 done, qint64 bytes, qint64 size);
    void imported(const rowan::import::Result& result);
    void itemsProgress(int done, qint64 rows);
    void itemsExported(const rowan::exportjob::Result& result);
    void pageReady(const rowan::PageResult& result);
    void statementFinished(const rowan::QueryResult& result);
    void runFinished(int runId);
    void searchPathReady(const QStringList& path);  // after each run, for that tab's completion
    void moreLoaded(const rowan::QueryResult& result);
    void committed(const rowan::CommitResult& result);
    void executed(const QString& sql, const QString& error);
    void connectionLost(const QString& error);
    // After connectionLost, the server answered again: it wasn't gone after all.
    void connectionBack();
    void rowsCounted(quint64 token, qint64 rows, const QString& error);
    void collected(quint64 token, const QList<rowan::Row>& rows, const QString& error);
    // A run has had no answer for the query timeout; once per run.
    void queryStalled(int seconds);

    // Internal: crosses to the worker thread.
    void openRequested(const rowan::ConnectParams& params);
    void databasesRequested();
    void schemasRequested(const QString& only);
    void describeRequested(const rowan::TableRef& table);
    void structureRequested(const rowan::TableRef& table);
    void sourceRequested(const rowan::TableRef& object, int kind, const QString& arguments);
    void catalogRequested();
    void exportRequested(const rowan::ExportRequest& request);
    void importRequested(const rowan::import::Request& request);
    void itemsRequested(const rowan::exportjob::Plan& plan);
    void pageRequested(const rowan::PageRequest& request);
    void scriptRequested(int runId, const QList<rowan::SqlStatement>& statements, bool stopOnError);
    void backgroundScriptRequested(int runId, const QList<rowan::SqlStatement>& statements, bool stopOnError);
    void moreRequested(int runId, int index, const QString& cursor);
    void commitRequested(const QList<rowan::ParamStatement>& statements);
    void settingRequested(const QString& sql);
    void executeRequested(const QString& sql);
    void pingRequested();
    void countRequested(const rowan::PageRequest& request, quint64 token);
    void collectRequested(const rowan::PageRequest& request, quint64 token);

private:
    QThread* thread_;
    SessionWorker* worker_;
    std::shared_ptr<IDriver> driver_;
    std::shared_ptr<JobState> state_;
    bool opened_ = false;  // settings go to a live connection only
    bool pinging_ = false;  // one ping at a time, however long the worker is busy
    bool lost_ = false;     // a ping failed, and nothing has answered since
    void answered();
    QTimer* keepAlive_;
    // Over SSH: a tunnel that lost its server says so at once, and this looks again
    // then rather than at the next keep-alive.
    QTimer* tunnelWatch_;
    int tunnelsLost_ = 0;
    bool overSsh_ = false;
    QTimer* stall_;  // the query timeout, while a run is out
};

}  // namespace rowan
