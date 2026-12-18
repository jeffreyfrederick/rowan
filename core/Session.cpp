#include "Session.h"

#include <QTimer>

#include "SessionDefaults.h"
#include "StatementLog.h"
#include "tunnel/SshTunnel.h"

#include <QElapsedTimer>
#include <QThreadPool>

#include "Export.h"

namespace rowan {

// How often a connection over SSH checks whether a tunnel has lost its server: a
// counter read, so it costs nothing until one has.
constexpr int kTunnelWatchMs = 1000;

// Shared between the UI thread, the worker and cancel tasks.
struct JobState {
    std::atomic<quint64> generation{0};
    std::atomic<quint64> running{0};  // generation + 1 of the page in flight; 0 when idle
    std::atomic<bool> userCancelled{false};
    std::atomic<bool> scripting{false};  // a user's run is on the server
    std::atomic<bool> exportCancelled{false};
    std::atomic<bool> importCancelled{false};
};

// Lives on the worker thread and owns the driver's blocking calls.
class SessionWorker : public QObject {
    Q_OBJECT
public:
    SessionWorker(std::shared_ptr<IDriver> driver, std::shared_ptr<JobState> state)
        : driver_(std::move(driver)), state_(std::move(state)) {}

    ~SessionWorker() override { driver_->disconnect(); }

public slots:
    void open(const rowan::ConnectParams& params) {
        ServerInfo info;
        QString error;
        if (driver_->connect(params, &info, &error)) emit opened(info);
        else emit openFailed(error);
    }

    // A session setting changed in Settings; nothing to report back.
    void applySetting(const QString& sql) { driver_->queueSetting(sql); }

    void execute(const QString& sql) {
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        emit executed(sql, driver_->runStatement(sql, 0).error);
    }

    void collect(const rowan::PageRequest& request, quint64 token) {
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        QList<Row> rows;
        const QString error = driver_->readTable(request, [&](const QList<Row>& batch) {
            rows += batch;
            return true;
        });
        emit collected(token, rows, error);
    }

    void countRows(const rowan::PageRequest& request, quint64 token) {
        QString error;
        const qint64 rows = driver_->countRows(request, &error);
        emit rowsCounted(token, rows, error);
    }

    void ping() {
        QString error;
        const bool alive = driver_->isAlive(&error);
        emit pinged(alive, error);
    }

    void loadDatabases() {
        QString error;
        const QStringList names = driver_->listDatabases(&error);
        emit databasesReady(names, error);
    }

    void loadSchemas(const QString& only) {
        QString error;
        const QList<SchemaInfo> schemas = driver_->listSchemas(&error, only);
        emit schemasReady(schemas, error);
    }

    void describe(const rowan::TableRef& table) { emit described(driver_->describeTable(table)); }
    void structure(const rowan::TableRef& table) { emit structureReady(driver_->describeStructure(table)); }
    void source(const rowan::TableRef& object, int kind, const QString& arguments) {
        QString error;
        const QString text = driver_->objectSource(object, rowan::SourceKind(kind), arguments, &error);
        emit sourceReady(object, text, error);
    }
    void catalog() { emit catalogReady(std::make_shared<const Catalog>(driver_->loadCatalog())); }

    // Rows go to disk as they arrive; only a batch is ever held.
    void exportRows(const rowan::ExportRequest& request) {
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        QElapsedTimer timer;
        timer.start();
        ExportResult out;
        out.path = request.path;
        ExportWriter writer(request);
        QString writeError;
        const auto sink = [&](const QList<Row>& rows) {
            if (state_->exportCancelled.load()) return false;
            if (!writer.write(rows, &writeError)) return false;
            emit exportProgress(writer.rows());
            return true;
        };
        QString error;
        if (!writer.open(&writeError)) {
            // nothing to read
        } else if (!request.table.table.name.isEmpty()) {
            error = driver_->readTable(request.table, sink);
        } else if (sink(request.rows)) {
            QString cursor = request.cursor;
            while (!cursor.isEmpty()) {
                const QueryResult more = driver_->fetchCursor(cursor, pageSize());
                if (!more.error.isEmpty()) {
                    error = more.error;
                    break;
                }
                if (!sink(more.rows)) break;
                cursor = more.hasMore ? more.cursor : QString();
            }
        }
        out.cancelled = state_->exportCancelled.exchange(false);
        out.rows = writer.rows();
        if (out.cancelled) writer.cancel();
        else if (!writeError.isEmpty()) out.error = writeError;
        else if (!error.isEmpty()) out.error = error;
        if (!out.cancelled && out.error.isEmpty() && !writer.commit(&writeError)) out.error = writeError;
        if (!out.error.isEmpty()) writer.cancel();
        out.elapsedMs = int(timer.elapsed());
        emit exported(out);
    }

    // Progress at most every so often, so a fast file doesn't flood the UI thread.
    void importFile(const rowan::import::Request& request) {
        constexpr int kProgressMs = 100;
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        driver_->closeCursors();
        QElapsedTimer since;
        since.start();
        const rowan::import::Result result = rowan::import::run(*driver_, request, [&](qint64 done, qint64 bytes, qint64 size) {
            if (state_->importCancelled.load()) return false;
            if (since.elapsed() >= kProgressMs) {
                emit importProgress(done, bytes, size);
                since.restart();
            }
            return true;
        });
        state_->importCancelled.store(false);
        emit imported(result);
    }

    void exportItems(const rowan::exportjob::Plan& plan) {
        constexpr int kProgressMs = 100;
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        driver_->closeCursors();
        QElapsedTimer since;
        since.start();
        int lastDone = -1;
        const rowan::exportjob::Result result = rowan::exportjob::run(*driver_, plan, [&](int done, qint64 rows) {
            if (state_->exportCancelled.load()) return false;
            if (done != lastDone || since.elapsed() >= kProgressMs) {
                emit itemsProgress(done, rows);
                lastDone = done;
                since.restart();
            }
            return true;
        });
        state_->exportCancelled.store(false);
        emit itemsExported(result);
    }

    // Stops at the first error, as a psql script with ON_ERROR_STOP would.
    void runScript(int runId, const QList<rowan::SqlStatement>& statements, bool stopOnError) {
        // The user's statements are Data; a refresh Rowan makes for itself is Meta.
        const StatementLog::As kind(quietRun_ ? StatementLog::Kind::Meta : StatementLog::Kind::Data);
        state_->scripting.store(true);
        // A run closes the results left open before it. A refresh on a timer closes
        // only its own earlier ones: whatever else is open here stays, Load More and all.
        if (quietRun_) {
            for (const QString& cursor : std::as_const(quietCursors_)) driver_->closeCursor(cursor);
        } else {
            driver_->closeCursors();
        }
        quietCursors_.clear();
        driver_->setDeferredSettle(true);
        for (int i = 0; i < statements.size(); ++i) {
            if (state_->userCancelled.load()) break;
            QueryResult result = driver_->runStatement(statements[i].text, pageSize(), statements[i].params);
            result.runId = runId;
            result.index = i;
            result.sql = statements[i].written.isEmpty() ? statements[i].text : statements[i].written;
            if (result.errorOffset >= 0) result.errorOffset += statements[i].offset;
            const bool failed = !result.error.isEmpty();
            if (quietRun_ && result.hasMore && !result.cursor.isEmpty()) quietCursors_.append(result.cursor);
            emit statementFinished(result);
            // The first page is up; the rest of a big result is read in while it's
            // looked at, and an error there stops the script like any other.
            const bool settled = driver_->settle();
            if ((failed || !settled) && stopOnError) break;
        }
        driver_->setDeferredSettle(false);
        state_->userCancelled.store(false);
        state_->scripting.store(false);
        // A SET search_path in the script changes what names mean; completion follows.
        if (!quietRun_) {
            const StatementLog::As meta(StatementLog::Kind::Meta);
            const QStringList path = driver_->searchPath();
            if (!path.isEmpty()) emit searchPathReady(path);
        }
        emit runFinished(runId);
    }

    // A run Rowan makes for itself, like a refresh on a timer: Meta in the console,
    // and no search_path asked after it, since no editor completes from this connection.
    void runInBackground(int runId, const QList<rowan::SqlStatement>& statements, bool stopOnError) {
        quietRun_ = true;
        runScript(runId, statements, stopOnError);
        quietRun_ = false;
    }

    void commit(const QList<rowan::ParamStatement>& statements) {
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        emit committed(driver_->commitChanges(statements));
    }

    void loadMore(int runId, int index, const QString& cursor) {
        const StatementLog::As data(StatementLog::Kind::Data);  // the user's own
        QueryResult result = driver_->fetchCursor(cursor, pageSize());
        result.runId = runId;
        result.index = index;
        emit moreLoaded(result);
    }

    void fetchPage(const rowan::PageRequest& request) {
        if (request.generation < state_->generation.load()) return;  // superseded while queued
        state_->running.store(request.generation + 1);
        const StatementLog::As data(StatementLog::Kind::Data);  // the rows the user opened
        PageResult result = driver_->fetchPage(request);
        // A cancel aimed at the previous page can land just after this one starts.
        if (!result.error.isEmpty() && result.error.contains(QLatin1String("canceling statement")) &&
            !state_->userCancelled.load() && request.generation == state_->generation.load())
            result = driver_->fetchPage(request);
        state_->running.store(0);
        state_->userCancelled.store(false);
        if (result.generation < state_->generation.load()) return;
        emit pageReady(result);

    }

signals:
    void pinged(bool alive, const QString& error);
    void rowsCounted(quint64 token, qint64 rows, const QString& error);
    void collected(quint64 token, const QList<rowan::Row>& rows, const QString& error);
    void opened(const rowan::ServerInfo& info);
    void openFailed(const QString& error);
    void databasesReady(const QStringList& names, const QString& error);
    void executed(const QString& sql, const QString& error);
    void schemasReady(const QList<rowan::SchemaInfo>& schemas, const QString& error);
    void described(const rowan::TableDescription& description);
    void structureReady(const rowan::TableStructure& structure);
    void sourceReady(const rowan::TableRef& object, const QString& source, const QString& error);
    void catalogReady(std::shared_ptr<const rowan::Catalog> catalog);
    void pageReady(const rowan::PageResult& result);
    void statementFinished(const rowan::QueryResult& result);
    void runFinished(int runId);
    void searchPathReady(const QStringList& path);
    void moreLoaded(const rowan::QueryResult& result);
    void committed(const rowan::CommitResult& result);
    void exportProgress(qint64 rows);
    void exported(const rowan::ExportResult& result);
    void importProgress(qint64 done, qint64 bytes, qint64 size);
    void imported(const rowan::import::Result& result);
    void itemsProgress(int done, qint64 rows);
    void itemsExported(const rowan::exportjob::Result& result);

private:
    std::shared_ptr<IDriver> driver_;
    std::shared_ptr<JobState> state_;
    bool quietRun_ = false;  // inside runInBackground
    QStringList quietCursors_;  // what the last of those left open
};

Session::Session(const DriverFactory& factory, QObject* parent)
    : QObject(parent),
      thread_(new QThread),
      driver_(factory()),
      state_(std::make_shared<JobState>()) {
    qRegisterMetaType<ConnectParams>();
    qRegisterMetaType<ServerInfo>();
    qRegisterMetaType<TableRef>();
    qRegisterMetaType<PageRequest>();
    qRegisterMetaType<PageResult>();
    qRegisterMetaType<TableDescription>();
    qRegisterMetaType<QList<SchemaInfo>>();
    qRegisterMetaType<QueryResult>();
    qRegisterMetaType<QList<SqlStatement>>();
    qRegisterMetaType<CommitResult>();
    qRegisterMetaType<QList<ParamStatement>>();
    qRegisterMetaType<TableStructure>();
    qRegisterMetaType<std::shared_ptr<const Catalog>>();
    qRegisterMetaType<ExportRequest>();
    qRegisterMetaType<ExportResult>();
    qRegisterMetaType<rowan::import::Request>();
    qRegisterMetaType<rowan::import::Result>();
    qRegisterMetaType<rowan::exportjob::Plan>();
    qRegisterMetaType<rowan::exportjob::Result>();

    worker_ = new SessionWorker(driver_, state_);
    worker_->moveToThread(thread_);

    connect(this, &Session::openRequested, worker_, &SessionWorker::open);
    connect(this, &Session::databasesRequested, worker_, &SessionWorker::loadDatabases);
    connect(this, &Session::schemasRequested, worker_, &SessionWorker::loadSchemas);
    connect(this, &Session::describeRequested, worker_, &SessionWorker::describe);
    connect(this, &Session::structureRequested, worker_, &SessionWorker::structure);
    connect(this, &Session::sourceRequested, worker_, &SessionWorker::source);
    connect(this, &Session::catalogRequested, worker_, &SessionWorker::catalog);
    connect(this, &Session::exportRequested, worker_, &SessionWorker::exportRows);
    connect(this, &Session::importRequested, worker_, &SessionWorker::importFile);
    connect(this, &Session::itemsRequested, worker_, &SessionWorker::exportItems);
    connect(this, &Session::pageRequested, worker_, &SessionWorker::fetchPage);
    connect(this, &Session::scriptRequested, worker_, &SessionWorker::runScript);
    connect(this, &Session::backgroundScriptRequested, worker_, &SessionWorker::runInBackground);
    connect(this, &Session::moreRequested, worker_, &SessionWorker::loadMore);
    connect(this, &Session::commitRequested, worker_, &SessionWorker::commit);
    connect(this, &Session::settingRequested, worker_, &SessionWorker::applySetting);
    connect(this, &Session::executeRequested, worker_, &SessionWorker::execute);
    connect(this, &Session::pingRequested, worker_, &SessionWorker::ping);
    connect(this, &Session::countRequested, worker_, &SessionWorker::countRows);
    connect(this, &Session::collectRequested, worker_, &SessionWorker::collect);
    connect(worker_, &SessionWorker::collected, this, &Session::collected);
    connect(worker_, &SessionWorker::rowsCounted, this, &Session::rowsCounted);
    connect(worker_, &SessionWorker::pinged, this, [this](bool alive, const QString& error) {
        pinging_ = false;
        if (alive) {
            answered();
            return;
        }
        if (!opened_) return;
        opened_ = false;
        lost_ = true;
        keepAlive_->stop();
        emit connectionLost(error);
    });
    // Anything the server answers after a lost signal says it wasn't gone after all.
    connect(worker_, &SessionWorker::pageReady, this, [this](const rowan::PageResult& r) {
        if (r.error.isEmpty()) answered();
    });
    connect(worker_, &SessionWorker::statementFinished, this, [this](const rowan::QueryResult& r) {
        if (r.error.isEmpty()) answered();
    });
    stall_ = new QTimer(this);
    stall_->setSingleShot(true);
    connect(stall_, &QTimer::timeout, this, [this] { emit queryStalled(stall_->interval() / 1000); });
    connect(worker_, &SessionWorker::runFinished, stall_, &QTimer::stop);
    keepAlive_ = new QTimer(this);
    keepAlive_->setInterval(SessionDefaults::instance().keepAliveMs());
    connect(keepAlive_, &QTimer::timeout, this, &Session::ping);
    connect(&SessionDefaults::instance(), &SessionDefaults::keepAliveChanged, this, [this](int ms) {
        keepAlive_->setInterval(ms);
        if (ms == 0) keepAlive_->stop();
        else if (opened_) keepAlive_->start();
    });
    connect(worker_, &SessionWorker::executed, this, &Session::executed);
    connect(&SessionDefaults::instance(), &SessionDefaults::statementTimeoutChanged, this, [this](int ms) {
        if (opened_) emit settingRequested(QStringLiteral("SET statement_timeout = %1").arg(ms));
    });
    tunnelWatch_ = new QTimer(this);
    tunnelWatch_->setInterval(kTunnelWatchMs);
    connect(tunnelWatch_, &QTimer::timeout, this, [this] {
        const int lost = SshTunnel::lostCount();
        if (lost == tunnelsLost_ || !opened_) return;
        tunnelsLost_ = lost;
        ping();  // one of them may have been this connection's
    });
    connect(this, &Session::opened, this, [this] {
        opened_ = true;
        lost_ = false;
        if (keepAlive_->interval() > 0) keepAlive_->start();
        tunnelsLost_ = SshTunnel::lostCount();
        if (overSsh_) tunnelWatch_->start();
        else tunnelWatch_->stop();
    });

    connect(worker_, &SessionWorker::opened, this, &Session::opened);
    connect(worker_, &SessionWorker::openFailed, this, &Session::openFailed);
    connect(worker_, &SessionWorker::databasesReady, this, &Session::databasesReady);
    connect(worker_, &SessionWorker::schemasReady, this, &Session::schemasReady);
    connect(worker_, &SessionWorker::described, this, &Session::described);
    connect(worker_, &SessionWorker::structureReady, this, &Session::structureReady);
    connect(worker_, &SessionWorker::sourceReady, this, &Session::sourceReady);
    connect(worker_, &SessionWorker::catalogReady, this, &Session::catalogReady);
    connect(worker_, &SessionWorker::exportProgress, this, &Session::exportProgress);
    connect(worker_, &SessionWorker::exported, this, &Session::exported);
    connect(worker_, &SessionWorker::importProgress, this, &Session::importProgress);
    connect(worker_, &SessionWorker::imported, this, &Session::imported);
    connect(worker_, &SessionWorker::itemsProgress, this, &Session::itemsProgress);
    connect(worker_, &SessionWorker::itemsExported, this, &Session::itemsExported);
    connect(worker_, &SessionWorker::pageReady, this, &Session::pageReady);
    connect(worker_, &SessionWorker::statementFinished, this, &Session::statementFinished);
    connect(worker_, &SessionWorker::runFinished, this, &Session::runFinished);
    connect(worker_, &SessionWorker::searchPathReady, this, &Session::searchPathReady);
    connect(worker_, &SessionWorker::moreLoaded, this, &Session::moreLoaded);
    connect(worker_, &SessionWorker::committed, this, &Session::committed);

    // Teardown happens on the thread itself, so closing a window never waits on
    // a query or a slow disconnect.
    QThread* thread = thread_;
    connect(thread, &QThread::finished, worker_, &QObject::deleteLater);
    connect(worker_, &QObject::destroyed, thread, &QObject::deleteLater, Qt::DirectConnection);
    thread_->start();
}

void Session::collect(const PageRequest& request, quint64 token) { emit collectRequested(request, token); }

void Session::countRows(const PageRequest& request, quint64 token) {
    state_->userCancelled.store(false);
    emit countRequested(request, token);
}

QString Session::pageSql(const PageRequest& request) const { return driver_->pageSql(request); }

void Session::answered() {
    if (!std::exchange(lost_, false)) return;
    opened_ = true;
    if (keepAlive_->interval() > 0) keepAlive_->start();
    emit connectionBack();
}

void Session::ping() {
    if (pinging_ || !opened_) return;
    pinging_ = true;
    emit pingRequested();
}

Session::~Session() {
    invalidatePages();
    // A run left going would carry on on the server after the window is gone.
    if (state_->scripting.load()) cancel();
    thread_->quit();
}

void Session::open(const ConnectParams& params) {
    overSsh_ = params.profile.ssh.enabled;
    emit openRequested(params);
}
void Session::loadDatabases() { emit databasesRequested(); }
void Session::execute(const QString& sql) { emit executeRequested(sql); }
void Session::loadSchemas(const QString& only) { emit schemasRequested(only); }
void Session::describe(const TableRef& table) { emit describeRequested(table); }
void Session::describeStructure(const TableRef& table) { emit structureRequested(table); }
void Session::loadSource(const TableRef& object, rowan::SourceKind kind, const QString& arguments) {
    emit sourceRequested(object, int(kind), arguments);
}
void Session::loadCatalog() { emit catalogRequested(); }

void Session::exportRows(const ExportRequest& request) {
    state_->exportCancelled.store(false);
    emit exportRequested(request);
}

// Stops at the next batch; the cancel cuts short a statement still running.
void Session::cancelExport() {
    state_->exportCancelled.store(true);
    QThreadPool::globalInstance()->start([driver = driver_] { driver->cancel(); });
}

void Session::exportItems(const rowan::exportjob::Plan& plan) {
    state_->exportCancelled.store(false);
    emit itemsRequested(plan);
}

void Session::importFile(const rowan::import::Request& request) {
    state_->importCancelled.store(false);
    emit importRequested(request);
}

// Stops at the next piece; the cancel cuts short a statement still running.
void Session::cancelImport() {
    state_->importCancelled.store(true);
    QThreadPool::globalInstance()->start([driver = driver_] { driver->cancel(); });
}

void Session::fetchPage(PageRequest request) {
    request.generation = state_->generation.load();
    emit pageRequested(request);
}

void Session::runScript(int runId, const QList<SqlStatement>& statements, bool stopOnError) {
    state_->userCancelled.store(false);
    if (const int ms = SessionDefaults::instance().queryTimeoutMs(); ms > 0) {
        stall_->setInterval(ms);
        stall_->start();
    }
    emit scriptRequested(runId, statements, stopOnError);
}

void Session::runInBackground(int runId, const QList<SqlStatement>& statements, bool stopOnError) {
    state_->userCancelled.store(false);
    emit backgroundScriptRequested(runId, statements, stopOnError);
}

void Session::loadMore(int runId, int index, const QString& cursor) {
    emit moreRequested(runId, index, cursor);
}

QList<DdlStep> Session::schemaStatements(const SchemaChanges& changes) const { return driver_->schemaStatements(changes); }

QList<ParamStatement> Session::statementsFor(const QList<TableChanges>& changes) const {
    return driver_->changeStatements(changes);
}

void Session::commit(const QList<ParamStatement>& statements) { emit commitRequested(statements); }

quint64 Session::invalidatePages() {
    const quint64 next = state_->generation.fetch_add(1) + 1;
    QThreadPool::globalInstance()->start([driver = driver_, state = state_] {
        const quint64 running = state->running.load();
        if (running != 0 && running - 1 < state->generation.load()) driver->cancel();
    });
    return next;
}

// PQcancel opens its own socket and blocks, so it can't run on the UI thread.
void Session::cancel() {
    state_->userCancelled.store(true);
    QThreadPool::globalInstance()->start([driver = driver_] { driver->cancel(); });
}

}  // namespace rowan

#include "Session.moc"
