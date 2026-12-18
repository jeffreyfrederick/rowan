#pragma once

#include <functional>

#include "SchemaChange.h"
#include "Types.h"

namespace rowan {

// One database connection. Everything but cancel() runs on the session's worker
// thread; cancel() may be called from any thread.
class IDriver {
public:
    virtual ~IDriver() = default;

    virtual bool connect(const ConnectParams& params, ServerInfo* info, QString* error) = 0;
    virtual void disconnect() = 0;
    virtual QStringList listDatabases(QString* error) = 0;
    // Every schema; with only set, the items of that one alone, the rest by name.
    virtual QList<SchemaInfo> listSchemas(QString* error, const QString& only = {}) = 0;
    virtual TableDescription describeTable(const TableRef& table) = 0;
    virtual TableStructure describeStructure(const TableRef& table) = 0;
    // An object's source, ready to edit and run: CREATE OR REPLACE … for views,
    // functions and procedures; CREATE … for sequences and types. For a function,
    // arguments are its argument types, which tell overloads apart.
    virtual QString objectSource(const TableRef& object, SourceKind kind, const QString& arguments, QString* error) = 0;
    // Everything autocomplete needs, in one go.
    virtual Catalog loadCatalog() = 0;
    // current_schemas(true): where unqualified names resolve, for this session.
    virtual QStringList searchPath() = 0;
    virtual PageResult fetchPage(const PageRequest& request) = 0;
    // Every row the request selects, a batch at a time, without holding them.
    // The sink returns false to stop early. Returns the error, if any.
    using RowSink = std::function<bool(const QList<Row>& rows)>;
    virtual QString readTable(const PageRequest& request, const RowSink& sink) = 0;
    // Runs one statement, returning at most limit rows. params bind to $1, $2, ...
    virtual QueryResult runStatement(const QString& sql, int limit, const Row& params = {}) = 0;
    virtual QueryResult fetchCursor(const QString& cursor, int limit) = 0;
    virtual void closeCursors() = 0;
    // Just this one result's cursor; the others stay open.
    virtual void closeCursor(const QString& cursor) { (void)cursor; }
    // A result with more to come can finish on the server after its first page is
    // shown. While deferred, runStatement leaves that to settle(), which can take
    // as long as the whole query and stops on cancel. False when the rest was lost.
    virtual void setDeferredSettle(bool on) { (void)on; }
    virtual bool settle() { return true; }
    // Pure, so it's safe from any thread; Pending Changes shows exactly this.
    // One statement per row change, per table: deletes, updates, then inserts,
    // so a failed statement points back at its row.
    virtual QList<ParamStatement> changeStatements(const QList<TableChanges>& changes) const = 0;
    // All or nothing, in one transaction.
    virtual CommitResult commitChanges(const QList<ParamStatement>& statements) = 0;
    virtual void cancel() = 0;
    // Staged structure edits as statements, in a safe order. Pure.
    virtual QList<DdlStep> schemaStatements(const SchemaChanges& changes) const {
        (void)changes;
        return {};
    }
    // Every row the request's filter lets through; -1 with the error when it fails.
    virtual qint64 countRows(const PageRequest& request, QString* error) {
        (void)request;
        if (error) *error = QStringLiteral("Counting isn't supported");
        return -1;
    }
    // The SELECT a page request runs, values written in. For showing only.
    virtual QString pageSql(const PageRequest& request) const {
        (void)request;
        return {};
    }
    // A session setting changed in Settings, like SET statement_timeout. It takes effect
    // before the next statement once no transaction is open, so open result cursors
    // stay open and a ROLLBACK can't undo it.
    virtual void queueSetting(const QString& sql) { runStatement(sql, 0); }
    // A statement as is, its rows dropped, outside any cursor: imports run scripts this way.
    virtual QString execute(const QString& sql) { return runStatement(sql, 0).error; }
    // COPY … FROM STDIN, its data from next: it fills chunk and returns 1, 0 at the
    // end, or -1 to give up, which abandons the COPY. The error, or empty.
    virtual QString copyIn(const QString& sql, const std::function<int(QByteArray& chunk)>& next) {
        (void)sql;
        (void)next;
        return QStringLiteral("COPY isn't supported");
    }
    // Whether the connection still answers; false with the reason when it's gone.
    virtual bool isAlive(QString* error) {
        (void)error;
        return true;
    }
};

}  // namespace rowan
