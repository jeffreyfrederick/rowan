#pragma once

#include <QRegularExpression>
#include <QThread>

#include <atomic>
#include <mutex>

#include "IDriver.h"
#include "PgDdl.h"
#include "PgSql.h"

// Simulated server for offline runs: a 5M row table with realistic latency, plus
// a table without a key and a view that blocks until cancelled.
class FakeDriver : public rowan::IDriver {
public:
    QString lastSchemaFilter;  // what the last listSchemas was narrowed to
    static constexpr qint64 kOrders = 5000000;
    static constexpr int kLatencyMs = 8;
    static constexpr int kSlowMs = 30000;

    std::atomic<int>* pagesServed = nullptr;
    std::atomic<int> pageDelayMs{0};     // a slow server, for a sort that takes a while
    std::atomic<bool> shortPages{false}; // rows deleted elsewhere: each page comes back half full

    rowan::ServerInfo server;  // what connect reports, e.g. its encryption
    rowan::ConnectParams lastParams;

    std::atomic<int> connectDelayMs{0};  // a slow server, for Test's Stop
    QString connectError;                // set: connect fails with it

    bool connect(const rowan::ConnectParams& params, rowan::ServerInfo* info, QString* error) override {
        if (const int delay = connectDelayMs.load(); delay > 0) QThread::msleep(delay);
        lastParams = params;
        if (refuse) {  // the server is down
            if (error) *error = QStringLiteral("connection to server at \"127.0.0.1\", port 5432 failed: Connection refused");
            return false;
        }
        if (!connectError.isEmpty()) {
            if (error) *error = connectError;
            return false;
        }
        dead = false;  // a new connection
        *info = server;
        info->version = QStringLiteral("PostgreSQL 17");
        if (!info->backendPid) info->backendPid = 4103;  // the process list's third session
        return true;
    }
    void disconnect() override {}

    QStringList listDatabases(QString*) override {
        std::lock_guard lock(databasesMutex);
        return databases;
    }
    QStringList databases{"demo", "postgres"};
    std::mutex databasesMutex;
    QStringList executed;  // database statements, as run
    QList<int> stopped;    // server processes cancelled or ended from the process list
    QList<rowan::PageRequest> searched;  // Search in Database's counts, table by table

    QList<rowan::TableInfo> moreTables;  // listed in public as well; set before connecting
    QList<rowan::SchemaInfo> listSchemas(QString* error, const QString& only = {}) override {
        if (dead) {  // the server ended this connection; only a new one answers
            if (error) *error = QStringLiteral("server closed the connection unexpectedly");
            return {};
        }
        using Kind = rowan::TableInfo::Kind;
        lastSchemaFilter = only;
        QList<rowan::SchemaInfo> all = {{"public",
                 {{{"public", "orders"}, Kind::Table, kOrders, 734003200, "One row per checkout"},
                  {{"public", "audit_log"}, Kind::Table, 2500, 401408},
                  {{"public", "slow_view"}, Kind::View, -1}}},
                {"billing", {{{"billing", "invoices"}, Kind::Table, 310}}},
                {"pg_catalog", {{{"pg_catalog", "pg_class"}, Kind::Table, 420}}, true}};
        all[0].tables.append(moreTables);
        if (!only.isEmpty())
            for (rowan::SchemaInfo& schema : all)
                if (schema.name != only) {
                    schema.tables.clear();
                    schema.loaded = false;
                }
        return all;
    }

    rowan::TableDescription describeTable(const rowan::TableRef& table) override {
        rowan::TableDescription out;
        out.table = table;
        if (lost) {  // as a backend the server ended answers
            out.error = QStringLiteral("server closed the connection unexpectedly");
            return out;
        }
        if (table.name == u"slow_view") {
            out.columns = {{"slept", "text"}};
        } else if (table.name == u"audit_log") {
            out.columns = {{"at", "timestamptz"}, {"message", "text"}};
            out.columns[0].timestamp = true;
        } else {
            out.columns = {{"id", "bigint", true, true, true, false},
                           {"status", "text", true},
                           {"total", "numeric(10,2)", false, false, true, false},
                           {"paid", "boolean", true, false, false, true},
                           {"note", "text"}};
            out.columns[0].identity = true;                     // identity: numbered by the server
            out.columns[1].defaultExpr = "'pending'::text";     // NOT NULL with a default
            // paid is NOT NULL without one, so a new row must set it.
        }
        if (table.name != u"slow_view") out.rowOrder = {QStringLiteral("ctid")};  // a view has none
        return out;
    }

    QString objectSource(const rowan::TableRef& object, rowan::SourceKind kind, const QString& arguments, QString* error) override {
        if (kind == rowan::SourceKind::Sequence)
            return QStringLiteral("CREATE SEQUENCE %1.%2\n    AS bigint;").arg(object.schema, object.name);
        if (kind == rowan::SourceKind::Type)
            return QStringLiteral("CREATE TYPE %1.%2 AS ENUM ('pending', 'paid');").arg(object.schema, object.name);
        if (kind == rowan::SourceKind::Function)
            return QStringLiteral("CREATE OR REPLACE FUNCTION %1.%2(%3)\n RETURNS trigger\n LANGUAGE plpgsql\nAS $function$\nBEGIN\n  RETURN NEW;\nEND\n$function$;")
                .arg(object.schema, object.name, arguments);
        if (object.name != u"slow_view") {
            if (error) *error = QStringLiteral("%1 no longer exists.").arg(object.name);
            return {};
        }
        return QStringLiteral("CREATE OR REPLACE VIEW %1.%2 AS\n SELECT pg_sleep(30) AS slept;").arg(object.schema, object.name);
    }

    rowan::TableStructure describeStructure(const rowan::TableRef& table) override {
        using Kind = rowan::ConstraintInfo::Kind;
        rowan::TableStructure out;
        out.table = table;
        out.columns = describeTable(table).columns;
        if (table.name == u"slow_view") {
            out.kind = rowan::TableInfo::Kind::View;
            out.ddl = rowan::pgsql::tableDdl(out, {"SELECT pg_sleep(30) AS slept;"}, {});
            return out;
        }
        if (table.name == u"orders") {
            out.comment = QStringLiteral("One row per checkout");
            out.columns[4].comment = QStringLiteral("Free text from support");
            out.indexes = {{"orders_pkey", "id", "btree", true, true, true, {},
                            "CREATE UNIQUE INDEX orders_pkey ON public.orders USING btree (id)", {"id"}},
                           {"orders_status_idx", "status", "btree", false, false, false, "status <> 'refunded'",
                            "CREATE INDEX orders_status_idx ON public.orders USING btree (status) WHERE (status <> 'refunded'::text)",
                            {"status"}}};
            rowan::ConstraintInfo status{"orders_status_fk", Kind::ForeignKey,
                                         "FOREIGN KEY (status) REFERENCES statuses(name) ON UPDATE CASCADE", {"status"}};
            status.references = QStringLiteral("public.statuses");
            status.target = {QStringLiteral("public"), QStringLiteral("statuses")};
            status.referencedColumns = {QStringLiteral("name")};
            status.onDelete = QStringLiteral("NO ACTION");
            status.onUpdate = QStringLiteral("CASCADE");
            out.constraints = {{"orders_pkey", Kind::PrimaryKey, "PRIMARY KEY (id)", {"id"}}, status,
                               {"orders_total_check", Kind::Check, "CHECK (total >= 0::numeric)", {"total"}}};
            out.referencedBy = {{"audit_log_order_fk", Kind::ForeignKey,
                                 "FOREIGN KEY (order_id) REFERENCES orders(id)", {"id"}, "audit_log", {"public", "audit_log"}}};
        } else if (table.name == u"audit_log") {
            out.constraints = {{"audit_log_order_fk", Kind::ForeignKey, "FOREIGN KEY (order_id) REFERENCES orders(id)",
                                {"message"}}};
            out.partitionKey = QStringLiteral("RANGE (message)");
        }
        out.ddl = rowan::pgsql::tableDdl(out, {}, {});
        return out;
    }

    // A script that sets search_path changes what the next one sees, as on a server.
    QStringList searchPath() override {
        ++searchPathReads;
        return path;
    }
    std::atomic<int> searchPathReads{0};
    QList<rowan::CatalogTable> addedTables;  // made since connecting, under databasesMutex
    QStringList path = {"pg_catalog", "public"};

    rowan::Catalog loadCatalog() override {
        rowan::Catalog out;
        out.schemas = {"billing", "public"};
        out.searchPath = searchPath();
        out.foreignKeys = {{"orders_customer_fk", {"public", "orders"}, {"customer"}, {"public", "customers"}, {"id"}}};
        const QString filter = lastSchemaFilter;  // the catalog's read isn't the sidebar's
        const QList<rowan::SchemaInfo> everything = listSchemas(nullptr);
        lastSchemaFilter = filter;
        for (const rowan::SchemaInfo& schema : everything) {
            if (schema.system) continue;
            for (const rowan::TableInfo& info : schema.tables) {
                rowan::CatalogTable table{info.ref, info.kind, {}};
                for (const rowan::ColumnInfo& column : describeTable(info.ref).columns)
                    table.columns.append({column.name, column.typeName, column.primaryKey});
                out.tables.append(table);
            }
        }
        out.tables.append({{"public", "Order Items"}, rowan::TableInfo::Kind::Table, {{"id", "bigint"}, {"order_id", "bigint"}}});
        out.tables.append({{"public", "customers"}, rowan::TableInfo::Kind::Table, {{"id", "bigint"}, {"name", "text"}}});
        {
            std::lock_guard lock(databasesMutex);
            out.tables.append(addedTables);
        }
        out.functions = {{"pg_catalog", "count", "\"any\"", "bigint"},
                         {"pg_catalog", "coalesce_text", "text, text", "text"},
                         {"pg_catalog", "left", "text, integer", "text"},
                         {"pg_catalog", "lower", "text", "text"},
                         {"pg_catalog", "now", "", "timestamp with time zone"},
                         {"public", "order_total", "order_id bigint, with_tax boolean DEFAULT true", "numeric"}};
        out.triggerFunctions = {{"public", "touch_row", "", "trigger"}};
        out.procedures = {{"public", "archive_orders", "before date", ""}};
        out.sequences = {{"public", "orders_id_seq", "orders.id"}};
        out.userTypes = {{"public", "order_status", "enum"}};
        out.keywords = {"and", "as", "by", "delete", "from", "group", "insert", "into", "join", "left", "limit",
                        "on", "or", "order", "select", "set", "table", "update", "user", "values", "where", "with"};
        out.reserved = {"and", "as", "from", "group", "into", "join", "limit", "on", "or", "order", "select",
                        "table", "user", "where", "with"};
        return out;
    }

    // Streams the same rows the pages show, a batch at a time.
    QList<rowan::PageRequest> reads;  // every export read, as asked
    QString readTable(const rowan::PageRequest& request, const RowSink& sink) override {
        reads.append(request);
        // A limit caps it, as on a server: a page export, or Copy Column Values' cap.
        const qint64 all = request.table.name == u"orders" ? exportRows : 2500;
        const qint64 total = request.limit > 0 ? qMin<qint64>(request.limit, all) : all;
        constexpr int kBatch = 1000;
        for (qint64 start = 0; start < total; start += kBatch) {
            QList<rowan::Row> rows;
            for (qint64 index = start + 1; index <= qMin(total, start + kBatch); ++index) {
                rowan::Row row;
                for (const QString& column : request.columns) row.append(cellFor(column, index, index));
                rows.append(row);
            }
            if (exportDelayMs) QThread::msleep(exportDelayMs);
            if (!sink(rows)) return {};
        }
        return {};
    }
    qint64 exportRows = 2500;  // orders is 5M; exports read only this many
    int exportDelayMs = 0;

    // The last page asked for, to see what the filters sent.
    std::mutex requestMutex;
    rowan::PageRequest lastRequest;
    rowan::PageRequest lastPage() {
        std::lock_guard lock(requestMutex);
        return lastRequest;
    }
    std::atomic<int> countDelayMs{0};
    qint64 countRows(const rowan::PageRequest& r, QString*) override {
        cancelled_ = false;  // as on a server, a cancel sent before the count began doesn't reach it
        for (int waited = 0; waited < countDelayMs; waited += 10) {
            if (cancelled_) {
                cancelled_ = false;
                return -1;
            }
            QThread::msleep(10);
        }
        if (r.table.name == u"empty" || (!r.where.isEmpty() && r.where.conditions.first().value == u"zzzz")) return 0;
        // Search in Database: "paid" turns up in orders and billing's invoices only.
        if (!r.where.isEmpty() && r.where.conditions.first().target == rowan::FilterCondition::Target::AnyColumn &&
            r.where.conditions.first().value == u"paid") {
            std::lock_guard lock(databasesMutex);
            searched.append(r);
            if (r.table.name == u"orders") return 321;
            if (r.table.name == u"invoices") return 17;
            if (r.table.name == u"daily_paid") return 5;  // a table made after connecting, in its own schema
            return 0;
        }
        if (!r.where.isEmpty()) return 1234;
        if (r.table.name == u"few") return 3;  // room below its rows
        return r.table.name == u"orders" ? kOrders : 2500;
    }
    QList<rowan::DdlStep> schemaStatements(const rowan::SchemaChanges& changes) const override {
        return rowan::pgsql::schemaStatements(changes);
    }
    QString pageSql(const rowan::PageRequest& r) const override {
        return rowan::pgsql::displaySql(rowan::pgsql::pageStatement(r));
    }

    rowan::PageResult fetchPage(const rowan::PageRequest& r) override {
        {
            std::lock_guard lock(requestMutex);
            lastRequest = r;
        }
        rowan::PageResult out;
        out.page = r.page;
        out.generation = r.generation;
        if (r.table.name == u"slow_view") {
            for (int waited = 0; waited < kSlowMs && !cancelled_.exchange(false); waited += 10)
                QThread::msleep(10);
            out.error = QStringLiteral("ERROR:  canceling statement due to user request");
            return out;
        }
        QThread::msleep(kLatencyMs + pageDelayMs);
        if (pagesServed) ++*pagesServed;
        // "empty" has no rows, and the filter "zzzz" matches none.
        const qint64 total = r.table.name == u"empty" || (!r.where.isEmpty() && r.where.conditions.first().value == u"zzzz") ? 0
                             : r.table.name == u"orders"                     ? kOrders
                             : r.table.name == u"few"                        ? 3
                                                                             : 2500;
        const bool sortedDesc = !r.ascending;
        const qint64 start = r.offset;  // the model always sends the position
        for (int i = 0; i < r.limit; ++i) {
            const qint64 index = start + i + 1;
            if (index > total || (shortPages && i >= r.limit / 2)) break;
            const qint64 id = sortedDesc ? total - index + 1 : index;
            rowan::Row row;
            for (const QString& column : r.columns) row.append(cellFor(column, id, index));
            out.rows.append(row);
        }
        out.elapsedMs = kLatencyMs;
        return out;
    }

    // Imports: statements as sent, COPY with its data; a COPY into a table named
    // import_fails is refused, as a server would on a bad value.
    QStringList importSent;
    QByteArray copied;
    QString execute(const QString& sql) override {
        importSent.append(sql);
        return {};
    }
    QString copyIn(const QString& sql, const std::function<int(QByteArray&)>& next) override {
        importSent.append(sql);
        QByteArray chunk;
        int step;
        do {
            chunk.clear();
            step = next(chunk);
            copied += chunk;
        } while (step > 0);
        if (step < 0) return QStringLiteral("Stopped");
        if (sql.contains(QLatin1String("import_fails"))) return QStringLiteral("ERROR:  invalid input syntax for type integer: \"x\"\nCONTEXT:  COPY import_fails, line 2");
        return {};
    }

    rowan::QueryResult runStatement(const QString& sql, int limit, const rowan::Row& params = {}) override {
        rowan::QueryResult out;
        if (lost) {
            out.error = QStringLiteral("no connection to the server");
            return out;
        }
        // DO $$ BEGIN RAISE NOTICE 'text'; END $$: each one's notice, as the server sends it.
        if (sql.contains(QStringLiteral("RAISE NOTICE"))) {
            static const QRegularExpression notice(QStringLiteral(R"re(RAISE NOTICE '([^']*)')re"));
            for (auto it = notice.globalMatch(sql); it.hasNext();) out.notices.append(QStringLiteral("NOTICE:  ") + it.next().captured(1));
            out.commandTag = QStringLiteral("DO");
            out.elapsedMs = kLatencyMs;
            return out;
        }
        if (sql.contains(QStringLiteral("aclexplode"))) {
            out.columns = {{"kind", "text"}, {"schema", "name"}, {"table", "name"}, {"column", "name"}, {"privilege", "text"}};
            if (params.value(0) == u"app")
                out.rows = {{"schema", "public", QString(), QString(), "USAGE"}, {"table", "public", "orders", QString(), "SELECT"}};
            return out;
        }
        // Bound values come back as one row, a column a parameter, so tests can see them.
        if (!params.isEmpty()) {
            {
                std::lock_guard lock(databasesMutex);
                executed.append(sql);
            }
            QThread::msleep(kLatencyMs);
            for (int i = 0; i < params.size(); ++i) out.columns.append({QStringLiteral("$%1").arg(i + 1), "text"});
            out.rows = {params};
            out.elapsedMs = kLatencyMs;
            return out;
        }
        // CREATE, ALTER … RENAME TO and DROP DATABASE, on the list listDatabases gives.
        static const QRegularExpression create(QStringLiteral(R"re(^CREATE DATABASE "([^"]+)")re"));
        static const QRegularExpression rename(QStringLiteral(R"re(^ALTER DATABASE "([^"]+)" RENAME TO "([^"]+)")re"));
        static const QRegularExpression drop(QStringLiteral(R"re(^DROP DATABASE "([^"]+)")re"));
        if (sql.contains(QStringLiteral(" DATABASE "))) {
            std::lock_guard lock(databasesMutex);
            executed.append(sql);
            if (const auto m = create.match(sql); m.hasMatch()) {
                if (databases.contains(m.captured(1))) out.error = QStringLiteral("ERROR:  database already exists");
                else databases.append(m.captured(1));
            } else if (const auto r = rename.match(sql); r.hasMatch()) {
                databases.replaceInStrings(QRegularExpression(QStringLiteral("^") + QRegularExpression::escape(r.captured(1)) + QStringLiteral("$")), r.captured(2));
            } else if (const auto d = drop.match(sql); d.hasMatch()) {
                databases.removeAll(d.captured(1));
            }
            return out;
        }
        // User management: three roles, and app's grants.
        if (sql.contains(QStringLiteral("FROM pg_roles r WHERE"))) {
            out.columns = {{"rolname", "name"}, {"rolcanlogin", "bool"}, {"rolsuper", "bool"}, {"rolcreatedb", "bool"},
                           {"rolcreaterole", "bool"}, {"rolreplication", "bool"}, {"rolbypassrls", "bool"},
                           {"rolinherit", "bool"}, {"rolconnlimit", "int4"}, {"rolvaliduntil", "text"}, {"memberof", "text"}};
            out.rows = {{"app", "t", "f", "f", "f", "f", "f", "t", "-1", QString(), "readers"},
                        {"postgres", "t", "t", "t", "t", "t", "t", "t", "-1", QString(), QString()},
                        {"readers", "f", "f", "f", "f", "f", "f", "t", "-1", QString(), QString()}};
            return out;
        }
        // The process list: three sessions at work, until one is cancelled or ended.
        if (sql.contains(QStringLiteral("FROM pg_stat_activity"))) {
            std::lock_guard lock(databasesMutex);
            out.columns = {{"pid", "integer"}, {"datname", "name"}, {"usename", "name"}, {"application_name", "text"},
                           {"client_addr", "text"}, {"query_start", "timestamptz"}, {"state", "text"}, {"query", "text"}};
            // Newest first, as the real query's ORDER BY query_start DESC gives them.
            const QList<std::pair<int, QString>> running{{4103, "VACUUM FULL audit_log"},
                                                         {4102, "UPDATE orders SET paid = true"},
                                                         {4101, "SELECT pg_sleep(600)"}};
            for (const auto& [pid, query] : running)
                if (!stopped.contains(pid))
                    out.rows.append({QString::number(pid), "demo", "app", "Rowan", "127.0.0.1",
                                     QStringLiteral("2026-11-06 10:0%1:00+00").arg(pid - 4100), "active", query});
            return out;
        }
        static const QRegularExpression kill(QStringLiteral(R"re(^SELECT (pg_cancel_backend|pg_terminate_backend)\((\d+)\)$)re"));
        if (const auto k = kill.match(sql); k.hasMatch()) {
            std::lock_guard lock(databasesMutex);
            executed.append(sql);
            // False, as the server says, for a process that's gone or never was.
            const int pid = k.captured(2).toInt();
            const bool running = (pid == 4101 || pid == 4102 || pid == 4103) && !stopped.contains(pid);
            if (running) stopped.append(pid);
            out.columns = {{k.captured(1), "boolean"}};
            out.rows = {{running ? "t" : "f"}};
            return out;
        }
        if (sql.startsWith(QStringLiteral("SET search_path TO "), Qt::CaseInsensitive)) {
            path = QStringList{"pg_catalog"} + sql.mid(19).split(u',', Qt::SkipEmptyParts).replaceInStrings(" ", "");
            out.commandTag = QStringLiteral("SET");
            return out;
        }
        QThread::msleep(kLatencyMs);
        if (sql.contains(QStringLiteral("generate_series"))) {
            seriesSent = 0;
            // A row limit from the run bar goes on as a last line, LIMIT n.
            static const QRegularExpression lastLimit(QStringLiteral(R"(\nLIMIT (\d+)$)"));
            const QRegularExpressionMatch capped = lastLimit.match(sql);
            seriesRows = capped.hasMatch() ? qMin(kSeriesRows, capped.captured(1).toInt()) : kSeriesRows;
            return seriesPage(limit);
        }
        // pg_sleep(n) sleeps n tenths of a second here, to keep tests quick.
        if (const qsizetype at = sql.indexOf(QStringLiteral("pg_sleep(")); at >= 0)
            QThread::msleep(100 * sql.mid(at + 9).section(u')', 0, 0).toInt());
        // A misspelt column, with the parts Postgres sends apart.
        if (const qsizetype at = sql.indexOf(QStringLiteral("stauts")); at >= 0) {
            out.errorMessage = QStringLiteral("column \"stauts\" does not exist");
            out.errorHint = QStringLiteral("Perhaps you meant to reference the column \"orders.status\".");
            out.errorCode = QStringLiteral("42703");
            out.error = QStringLiteral("ERROR:  ") + out.errorMessage + QStringLiteral("\nHINT:  ") + out.errorHint;
            out.errorOffset = int(at);
            return out;
        }
        if (sql.contains(QStringLiteral("SELEC "))) {
            out.error = QStringLiteral("ERROR:  syntax error at or near \"SELEC\"");
            out.errorCode = QStringLiteral("42601");
            out.errorOffset = int(sql.indexOf(QStringLiteral("SELEC ")));
            return out;
        }
        // A :name left in, as query params off send it: Postgres can't read it.
        static const QRegularExpression colonName(QStringLiteral(R"((?<![:\w]):[A-Za-z_])"));
        if (const QRegularExpressionMatch m = colonName.match(sql); m.hasMatch()) {
            out.errorMessage = QStringLiteral("syntax error at or near \":\"");
            out.errorCode = QStringLiteral("42601");
            out.error = QStringLiteral("ERROR:  ") + out.errorMessage;
            out.errorOffset = int(m.capturedStart());
            return out;
        }
        out.columns = {{"id", "bigint", true, false, true, false}, {"name", "text"}};
        if (!sql.contains(QStringLiteral("WHERE false"))) out.rows = {{"1", "first"}, {"2", QString()}};
        // id and paid from orders: every required column, so rows can be duplicated too.
        if (sql.contains(QStringLiteral("SELECT id, paid FROM orders"))) {
            out.columns = {{"id", "bigint", true, false, true, false}, {"paid", "boolean"}};
            out.columns[1].boolean = true;
            out.rows = {{"1", "t"}, {"2", "f"}};
            out.source = {QStringLiteral("public"), QStringLiteral("orders")};
            out.sourceColumns = describeTable(out.source).columns;
            out.sourceIndex = {0, 3};
            out.elapsedMs = kLatencyMs;
            return out;
        }
        // From orders: id is the table's key, so the rows can be edited; name is computed.
        if (sql.contains(QStringLiteral("FROM orders"))) {
            out.source = {QStringLiteral("public"), QStringLiteral("orders")};
            out.sourceColumns = describeTable(out.source).columns;
            out.sourceIndex = {0, -1};
        } else if (sql.contains(QStringLiteral("FROM audit_log"))) {
            out.readOnly = QStringLiteral("public.audit_log has no primary key, so its rows are read-only.");
        }
        out.elapsedMs = kLatencyMs;
        return out;
    }
    // generate_series: 2,500 numbered rows a page at a time, for paging and Chart All Rows.
    static constexpr int kSeriesRows = 2500;
    int seriesSent = 0;
    int seriesRows = kSeriesRows;  // fewer under a LIMIT
    rowan::QueryResult seriesPage(int limit) {
        rowan::QueryResult out;
        out.columns = {{"n", "integer"}, {"half", "integer"}};
        out.columns[0].numeric = out.columns[1].numeric = true;
        for (int i = 0; i < limit && seriesSent < seriesRows; ++i, ++seriesSent)
            out.rows.append({QString::number(seriesSent), QString::number(seriesSent / 2)});
        // As a cursor does: a full page says there may be more, even when the next is empty.
        out.hasMore = seriesSent < seriesRows || (seriesRows < kSeriesRows && out.rows.size() == limit);
        out.cursor = out.hasMore ? QStringLiteral("series") : QString();
        return out;
    }
    rowan::QueryResult fetchCursor(const QString& cursor, int limit) override {
        return cursor == u"series" ? seriesPage(limit) : rowan::QueryResult{};
    }
    void closeCursors() override {}
    QList<rowan::ParamStatement> changeStatements(const QList<rowan::TableChanges>& changes) const override {
        QList<rowan::ParamStatement> out;
        for (const rowan::TableChanges& table : changes) {
            for (qsizetype i = 0; i < table.deletes.size() + table.updates.size() + table.inserts.size(); ++i)
                out.append({QStringLiteral("-- change on %1").arg(table.table.name), {}, -1});
        }
        return out;
    }
    // What the last commit sent, to see the SQL a test staged.
    QStringList committed;
    std::mutex committedMutex;
    QStringList lastCommit() {
        std::lock_guard lock(committedMutex);
        return committed;
    }
    rowan::CommitResult commitChanges(const QList<rowan::ParamStatement>& statements) override {
        {
            std::lock_guard lock(committedMutex);
            committed.clear();
            for (const rowan::ParamStatement& st : statements) committed.append(st.sql);
        }
        rowan::CommitResult out;
        out.statements = int(statements.size());
        if (failCommit) {
            out.error = QStringLiteral("ERROR:  simulated failure");
            out.failedStatement = failAt;
        }
        return out;
    }
    bool failCommit = false;
    int failAt = 0;

    void cancel() override {
        cancelled_ = true;
        ++cancels;
    }
    std::atomic<int> cancels{0};  // every cancel sent, the ones nothing was running for too
    // Set to drop the connection, as a server restart would.
    std::atomic<bool> lost{false};
    std::atomic<bool> refuse{false};  // set to turn new connections away
    std::atomic<bool> dead{false};    // set: the open connection is gone, until the next connect
    bool isAlive(QString* error) override {
        if (lost && error) *error = QStringLiteral("server closed the connection unexpectedly");
        return !lost;
    }

private:
    static QString cellFor(const QString& column, qint64 id, qint64) {
        if (column == u"id") return QString::number(id);
        if (column == u"status") {
            static const char* states[] = {"paid", "shipped", "refunded", "pending"};
            return QString::fromLatin1(states[id % 4]);
        }
        if (column == u"total")
            return id % 50 == 0 ? QString() : QString::number(id % 50000 / 100.0, 'f', 2);
        if (column == u"paid") return id % 3 ? QStringLiteral("t") : QStringLiteral("f");
        if (column == u"note") return id % 11 == 0 ? QString() : QStringLiteral("note %1").arg(id);
        if (column == u"at") return QStringLiteral("2026-11-01 09:00:00.077821-06");
        return QStringLiteral("event %1").arg(id);
    }

    std::atomic<bool> cancelled_{false};
};
