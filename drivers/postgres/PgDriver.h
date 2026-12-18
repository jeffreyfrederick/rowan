#pragma once

#include <QHash>
#include <memory>
#include <mutex>

#include <QSet>

#include "IDriver.h"
#include "tools/Encoding.h"

struct pg_conn;
struct pg_result;
namespace rowan { class SshTunnel; }
struct pg_cancel;

namespace rowan {

// One line on what to do about a failed connect, or empty when there's no advice.
QString connectHint(const ConnectionProfile& profile, const QString& error);

class PgDriver : public IDriver {
public:
    PgDriver() = default;
    ~PgDriver() override;

    bool connect(const ConnectParams& params, ServerInfo* info, QString* error) override;
    void disconnect() override;
    QStringList listDatabases(QString* error) override;
    QList<SchemaInfo> listSchemas(QString* error, const QString& only = {}) override;
    TableDescription describeTable(const TableRef& table) override;
    TableStructure describeStructure(const TableRef& table) override;
    QString objectSource(const TableRef& object, SourceKind kind, const QString& arguments, QString* error) override;
    Catalog loadCatalog() override;
    QStringList searchPath() override;
    PageResult fetchPage(const PageRequest& request) override;
    // The libpq this app runs with, like "17.2", for build info.
    static QString clientVersion();
    // The CA bundle verify-ca and verify-full use when a profile names none; the
    // backup tools get it too, so they trust what the app trusts.
    static QString trustedRoots();
    QString streamTable(const PageRequest& request, const RowSink& sink);
    QString readTable(const PageRequest& request, const RowSink& sink) override;
    QueryResult runStatement(const QString& sql, int limit, const Row& params = {}) override;
    QString execute(const QString& sql) override;
    QString copyIn(const QString& sql, const std::function<int(QByteArray& chunk)>& next) override;
    QueryResult fetchCursor(const QString& cursor, int limit) override;
    void closeCursors() override;
    void closeCursor(const QString& cursor) override;
    void setDeferredSettle(bool on) override { deferSettle_ = on; }
    bool settle() override;
    void queueSetting(const QString& sql) override { pendingSettings_.append(sql); }
    QList<ParamStatement> changeStatements(const QList<TableChanges>& changes) const override;
    CommitResult commitChanges(const QList<ParamStatement>& statements) override;
    void cancel() override;
    bool isAlive(QString* error) override;
    QString pageSql(const PageRequest& request) const override;
    QList<DdlStep> schemaStatements(const SchemaChanges& changes) const override;
    qint64 countRows(const PageRequest& request, QString* error) override;

private:
    pg_conn* conn_ = nullptr;
    // The server's notices for the statement running now; only the worker touches it.
    QStringList notices_;
    // View Using Encoding: the bytes come unconverted and are read with this.
    std::unique_ptr<encoding::Decoder> viewDecoder_;
    static void onNotice(void* driver, const pg_result* result);
    std::mutex cancelMutex_;
    pg_cancel* cancel_ = nullptr;
    std::shared_ptr<SshTunnel> tunnel_;  // held while connected through SSH

    // Where a result's rows come from, by table oid, for this connection's session.
    struct Source {
        TableRef table;
        bool isTable = false;
        QHash<int, QString> names;  // attnum to name
        QList<ColumnInfo> columns;  // the table's, with its key
    };
    QHash<unsigned, Source> sources_;
    void findSource(QueryResult* out);
    QString materializedViewScript(const QString& name, const QString& body, const QString& oid, bool populated,
                                   const QString& comment, const QString& owner);
    QueryResult runTyped(const QString& sql, int limit, const Row& params, const QList<unsigned>& types);
    QueryResult runPlain(const QString& sql, int limit, const Row& params = {}, const QList<unsigned>& types = {});
    QueryResult fetchRows(const QString& cursor, int limit);
    void finishCursor(const QString& cursor);
    const QSet<QString>& keywords();

    QSet<QString> keywords_;

    QStringList cursors_;      // open on the server
    QHash<QString, QString> cursorQueries_;  // each one's query, for the comment its FETCH carries
    QSet<QString> held_;       // WITH HOLD ones: outlive their transaction, hold no locks
    bool ownTransaction_ = false;  // begun here to declare a cursor, not by the user
    void forgetCursor(const QString& cursor);
    void endReading(bool keepHeld);
    QString settleCursor(QueryResult* out = nullptr);
    QString unsettled_;        // held, declared, its transaction not yet committed
    bool deferSettle_ = false;
    QHash<QString, QString> lost_;  // held ones whose commit failed, with why
    int nextCursor_ = 0;
    QStringList pendingSettings_;  // queued SETs, run once the session is idle
    bool readOnly_ = false;        // the connection is read-only; statements undoing it are refused
    void applySettings();
};

}  // namespace rowan
