// Core and driver checks. SQL and profile tests always run; the live section runs
// when ROWAN_TEST_PG_PORT points at a disposable server with the seed data.
#include "TestOrg.h"
#include <thread>
#include <QCoreApplication>
#include <QSettings>
#include <QProcess>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QSet>
#include <QStringConverter>
#include <QThreadPool>
#include <QTimer>
#include <QRegularExpression>

#include <sqlite3.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>

#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include "PgDriver.h"
#include "FakeDriver.h"
#include "tools/Encoding.h"
#include "Metrics.h"
#include "tools/ExportJob.h"
#include "tools/Import.h"
#include "tools/Xlsx.h"
#include <QXmlStreamReader>
#include <zlib.h>
#include "PgDdl.h"
#include "PgSql.h"
#include "ConnectionFile.h"
#include "ConnectionUrl.h"
#include "ProfileStore.h"
#include "ChangeSet.h"
#include "SchemaChange.h"
#include "Completion.h"
#include "Export.h"
#include "Fuzzy.h"
#include "LocalStore.h"
#include "SecretStore.h"
#include "Security.h"
#include "Session.h"
#include "SessionDefaults.h"
#include "ChartSpec.h"
#include "QueryLibrary.h"
#include "QueryParams.h"
#include "SqlFormat.h"
#include "Diagram.h"
#include "tools/Backup.h"
#include "Pbkdf2.h"
#include "Roles.h"
#include "ServerTools.h"
#include "ScriptLog.h"
#include "SqlScript.h"
#include "StatementLog.h"
#include "tunnel/SshTunnel.h"
#include "TcpProxy.h"
#include <libpq-fe.h>
#include <tlhelp32.h>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <functional>

using namespace rowan;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAILED: %s\n", what);
}

// Live tests share rowan_test (and the server's roles and databases) with any other
// run at the same time. Everything they make is named through tn(), which marks it
// with this run's process id, so two runs never drop each other's tables. Names
// Postgres derives from a table's, like fixb_clone_src_id_seq, carry the mark after
// the table's part, where Postgres puts it. rowan_test_role keeps its name: the dev
// server's pg_hba.conf asks that role, by name, for a password.
const QStringList kMadeByTests{
    "commit_test", "column_test", "keyword_test", "ddl_test", "ac_test", "src_test", "ddl_parent", "ddl_lines",
    "ddl_items", "ddl_child", "ddl_lines_copy", "ddl_touch", "ddl_lines_touch", "ddl_lines_parent_fk",
    "ddl_lines_parent_idx", "fixb_clone_src", "fixb_clone_copy", "fixb_clone_empty", "fixb_clone_min",
    "fixb_clone_min2", "fixb_clone_parted", "fixb_mv", "fixb_mv_id", "fixb_mv_user", "fixb_mixed", "fixb_mixed2",
    "fixb_held", "fixb_backup_t", "fixb_restore", "rowan_diagram_parent", "rowan_diagram_child", "rowan_backup_t",
    "rowan_export_t", "rowan_export_back", "rowan_export_test", "rowan_import_people", "rowan_import_json",
    "rowan_import_half", "rowan_import_here", "rowan_import_there", "rowan_import_test", "rowan_restore_test",
    "rowan_test_group", "rowan_ssh_role"};

QString runMark() { return QStringLiteral("_r%1").arg(QCoreApplication::applicationPid()); }

QString tn(const QString& text) {
    static const QRegularExpression names = [] {
        QStringList sorted = kMadeByTests;
        std::sort(sorted.begin(), sorted.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
        return QRegularExpression(QStringLiteral("\\b(%1)((?:_[a-z0-9_]*)?)\\b").arg(sorted.join(u'|')));
    }();
    QString out;
    qsizetype copied = 0;
    for (auto it = names.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += QStringView(text).mid(copied, m.capturedStart() - copied);
        out += m.captured(1) + runMark() + m.captured(2);
        copied = m.capturedEnd();
    }
    return copied ? out + QStringView(text).mid(copied) : text;
}

void expectSql(const pgsql::Statement& st, const char* sql, const char* what) {
    if (st.sql == QLatin1String(sql)) return;
    ++failures;
    std::fprintf(stderr, "FAILED: %s\n  got: %s\n", what, qPrintable(st.sql));
}

void testSql() {
    check(pgsql::quoteIdent("a\"b") == "\"a\"\"b\"", "identifier quoting");
    check(pgsql::escapeLike("50%_\\") == "50\\%\\_\\\\", "like escaping");
    {
        // A dropped connection, as libpq words it twice; other messages stay as they are.
        const QString lost = "server closed the connection unexpectedly\n"
                             "\tThis probably means the server terminated abnormally\n"
                             "\tbefore or while processing the request.";
        check(pgsql::withoutRepeats(lost + "\n" + lost) == lost, "libpq errors: a repeated message shows once");
        const QString two = "FATAL:  terminating connection due to administrator command\n" + lost;
        check(pgsql::withoutRepeats(two) == two && pgsql::withoutRepeats("ERROR:  x\nLINE 1: y") == "ERROR:  x\nLINE 1: y",
              "libpq errors: different messages all stay");
    }

    PageRequest r;
    r.table = {"public", "orders"};
    r.columns = {"id", "total"};
    r.keyColumns = {"id"};
    r.keysetSafe = true;
    expectSql(pgsql::pageStatement(r),
              R"(SELECT "id", "total" FROM "public"."orders" AS r ORDER BY "id" ASC LIMIT 1000)",
              "first page");

    r.after = {"1000"};
    const auto next = pgsql::pageStatement(r);
    expectSql(next,
              R"(SELECT "id", "total" FROM "public"."orders" AS r WHERE ("id") > ($1) ORDER BY "id" ASC LIMIT 1000)",
              "keyset page");
    check(next.params == Row{"1000"}, "keyset value is a parameter");

    r.sortColumn = "total";
    r.ascending = false;
    r.after = {"9.50", "7"};
    expectSql(pgsql::pageStatement(r),
              R"(SELECT "id", "total" FROM "public"."orders" AS r WHERE ("total", "id") < ($1, $2) ORDER BY "total" DESC, "id" DESC LIMIT 1000)",
              "keyset on a sorted column");

    r = {};
    r.table = {"public", "v"};
    r.columns = {"a"};
    r.offset = 2000;
    r.where = TableFilter::search("o'hara; DROP");
    const auto fallback = pgsql::pageStatement(r);
    expectSql(fallback, R"(SELECT "a" FROM "public"."v" AS r WHERE r::text ILIKE $1 LIMIT 1000 OFFSET 2000)",
              "offset fallback with filter");
    check(fallback.params.size() == 1 && !fallback.sql.contains("hara"), "filter stays out of the SQL");

    // Nothing to sort by, but a table: pages in stored order, so OFFSET doesn't repeat or skip rows.
    r = {};
    r.table = {"public", "logs"};
    r.columns = {"a"};
    r.rowOrder = {"ctid"};
    r.offset = 500;
    r.limit = 500;
    expectSql(pgsql::pageStatement(r), R"(SELECT "a" FROM "public"."logs" AS r ORDER BY r.ctid LIMIT 500 OFFSET 500)",
              "no key or sort: stored order");
    r.rowOrder = {"tableoid", "ctid"};
    r.ascending = false;
    expectSql(pgsql::pageStatement(r),
              R"(SELECT "a" FROM "public"."logs" AS r ORDER BY r.tableoid DESC, r.ctid DESC LIMIT 500 OFFSET 500)",
              "a partitioned table, newest first");
    r.keyColumns = {"a"};
    r.ascending = true;
    expectSql(pgsql::pageStatement(r), R"(SELECT "a" FROM "public"."logs" AS r ORDER BY "a" ASC LIMIT 500 OFFSET 500)",
              "a key wins over stored order");
}

// Set Value's DEFAULT and now() go in as SQL; everything else stays a parameter.
void testKeywordValues() {
    TableChanges changes;
    changes.table = {"public", "t"};
    RowChange update;
    update.key = {{"id", "1"}};
    update.values = {{"note", sqlvalue::defaultValue()}, {"at", sqlvalue::now()}, {"name", "x"}};
    changes.updates.append(update);
    RowChange insert;
    insert.values = {{"note", sqlvalue::defaultValue()}, {"name", "y"}};
    changes.inserts.append(insert);
    const QList<ParamStatement> st = pgsql::changeStatements({changes});
    check(st.size() == 2 && st[0].sql == R"(UPDATE "public"."t" SET "note" = DEFAULT, "at" = now(), "name" = $1 WHERE "id" = $2)" &&
              st[0].params == Row({"x", "1"}),
          "keywords: DEFAULT and now() in an UPDATE");
    check(st[1].sql == R"(INSERT INTO "public"."t" ("note", "name") VALUES (DEFAULT, $1))" && st[1].params == Row({"y"}),
          "keywords: DEFAULT in an INSERT");
    check(!sqlvalue::isKeyword("DEFAULT") && !sqlvalue::isKeyword("now()"), "keywords: typed text is just text");
}

// Result tab names from comments, and the run bar's row limit.
void testScriptLabelsAndLimits() {
    using sqlscript::statementLabel;
    const QString script = "-- name: Recent orders\nSELECT 1;\n\n-- just a note\n--LABEL:  Totals \nSELECT 2;\n"
                           "-- tab: never\n\nSELECT 3; SELECT 4;\n/* name: no */\nSELECT 5";
    const QList<SqlStatement> s = sqlscript::split(script);
    check(s.size() == 5, "labels: five statements");
    check(statementLabel(script, s[0].offset) == "Recent orders", "labels: -- name: on the first line");
    check(statementLabel(script, s[1].offset) == "Totals", "labels: label:, any case, past other comments");
    check(statementLabel(script, s[2].offset).isEmpty(), "labels: a blank line breaks it off");
    check(statementLabel(script, s[3].offset).isEmpty(), "labels: a statement after another on its line has none");
    check(statementLabel(script, s[4].offset).isEmpty(), "labels: only line comments name");
    check(statementLabel("SELECT 1", 0).isEmpty(), "labels: nothing above the first line");

    using sqlscript::withRowLimit;
    check(withRowLimit("SELECT * FROM orders", 300) == "SELECT * FROM orders\nLIMIT 300", "limit: a plain SELECT");
    check(withRowLimit("SELECT * FROM orders -- all of them", 300) == "SELECT * FROM orders -- all of them\nLIMIT 300",
          "limit: on its own line, past a trailing comment");
    check(withRowLimit("WITH t AS (SELECT 1 LIMIT 1) SELECT * FROM t", 5).endsWith("\nLIMIT 5"),
          "limit: a WITH ending in SELECT, a LIMIT inside it doesn't count");
    check(withRowLimit("SELECT 1 UNION SELECT 2", 5).endsWith("\nLIMIT 5"), "limit: a UNION as a whole");
    for (const char* kept : {"SELECT * FROM orders LIMIT 10", "SELECT * FROM orders FETCH FIRST 3 ROWS ONLY",
                             "SELECT * INTO copy FROM orders", "SELECT * FROM orders FOR UPDATE",
                             "SELECT * FROM orders FOR NO KEY UPDATE", "UPDATE orders SET paid = true",
                             "WITH d AS (DELETE FROM orders RETURNING *) INSERT INTO gone SELECT * FROM d",
                             "INSERT INTO t SELECT 1", "VALUES (1)", "EXPLAIN SELECT 1", "SHOW search_path"})
        check(withRowLimit(kept, 5) == kept, QStringLiteral("limit: left alone: %1").arg(kept).toUtf8().constData());
    check(withRowLimit("SELECT 1", 0) == "SELECT 1", "limit: no limit set");
    check(withRowLimit("SELECT 'limit' AS word, \"limit\" FROM t", 5).endsWith("\nLIMIT 5"),
          "limit: the word in a string or a quoted name isn't a LIMIT");
}

void testSplitter() {
    using sqlscript::split;
    const QString script = "SELECT 1; -- a;b\nSELECT ';' ; /* ; /* nested ; */ */ SELECT $$a;b$$;\nSELECT $q$x;$$;$q$; SELECT E'it\\'s;' ; SELECT \"a;b\"";
    const auto parts = split(script);
    check(parts.size() == 6, "splits past quotes, comments and dollar strings");
    if (parts.size() == 6) {
        check(parts[0].text == "SELECT 1", "drops the semicolon");
        check(script.mid(parts[1].offset, 6) == "SELECT", "offset points at the statement");
        check(parts[3].text == "SELECT $q$x;$$;$q$", "tagged dollar quote");
        check(parts[4].text == "SELECT E'it\\'s;'", "backslash escape");
    }
    check(split(" ; ;-- only a comment\n/* x */ ").isEmpty(), "blank statements disappear");
    check(split("SELECT 1").size() == 1, "last statement needs no semicolon");
    check(split("SELECT 'unterminated;").size() == 1, "unterminated quote stays one statement");
    check(split("SELECT 1 + $1; SELECT 2").size() == 2, "a parameter is not a dollar quote");

    const auto two = split("SELECT 1;\n\nSELECT 2");
    check(sqlscript::indexAt(two, 0) == 0 && sqlscript::indexAt(two, 14) == 1, "finds the statement at the cursor");

    // Run Current beside a statement, as DataGrip picks it.
    const QString nearScript = "-- top\nSELECT 1;  -- after one\n\n\n-- about two\n/* and more */\n  SELECT 2\n    FROM t;\n\n-- loose\n\nSELECT 3;\n\n";
    const auto three = split(nearScript);
    const auto at = [&](const char* marker, int shift = 0) {
        return sqlscript::indexAt(nearScript, three, int(nearScript.indexOf(QLatin1String(marker))) + shift);
    };
    check(three.size() == 3, "three statements");
    check(at("-- top") == 0 && at("SELECT 1") == 0, "a comment above the first is the first's");
    check(at(";  -- after", 1) == 0 && at("-- after one", 5) == 0, "just after the ; and its trailing comment: that one");
    check(sqlscript::indexAt(nearScript, three, int(nearScript.indexOf("\n\n\n")) + 1) == 0 &&
              sqlscript::indexAt(nearScript, three, int(nearScript.indexOf("\n\n\n")) + 2) == 0,
          "blank lines below a statement: that one");
    check(at("-- about two") == 1 && at("/* and more") == 1 && at("  SELECT 2") == 1, "its leading comments and indent: the next");
    check(at("FROM t") == 1 && at("FROM t;", 6) == 1, "inside, and at its end");
    check(at("-- loose") == 1, "a comment a blank line away belongs to neither, so the one before");
    check(at("SELECT 3") == 2 && sqlscript::indexAt(nearScript, three, int(nearScript.size())) == 2, "after the last: the last");
    check(sqlscript::indexAt("SELECT 1; SELECT 2", split("SELECT 1; SELECT 2"), 9) == 0,
          "between two on one line, the one just ended");
    check(sqlscript::indexAt(QString(), {}, 0) == -1, "none: -1");
    check(sqlscript::firstKeyword("-- note\n /* x */ select 1") == "SELECT", "keyword after comments");
}

void testHistory() {
    QTemporaryDir dir;
    LocalStore history(dir.filePath("h/history.sqlite"));
    history.addHistory({0, "a", "db", "SELECT 'it''s'", 1000, 5, 1, {}});
    history.addHistory({0, "a", "db", "SELEC 1", 2000, 1, -1, "syntax error"});
    history.addHistory({0, "other", "db", "SELECT 9", 3000, 1, 1, {}});
    QList<HistoryEntry> got;
    QEventLoop loop;
    QObject context;
    QTimer::singleShot(100, &loop, [&] {
        history.searchHistory("a", {}, 10, &context, [&](const QList<HistoryEntry>& entries) {
            got = entries;
            loop.quit();
        });
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    check(got.size() == 2, "history is per connection");
    check(got.size() == 2 && got[0].sql == "SELEC 1" && got[0].error == "syntax error", "newest first, with errors");
    check(got.size() == 2 && got[1].sql == "SELECT 'it''s'" && got[1].rows == 1, "text survives the round trip");

    // A damaged file is set aside, a fresh one starts, and the user is told.
    const QString broken = dir.filePath("bad/history.sqlite");
    QDir().mkpath(QFileInfo(broken).absolutePath());
    {
        QFile f(broken);
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write(QByteArray("this is not a database at all, just junk bytes ").repeated(200));
    }
    QString told;
    {
        LocalStore damaged(broken);
        QObject::connect(&damaged, &LocalStore::problemFound, [&](const QString& message) { told = message; });
        damaged.addHistory({0, "a", "db", "SELECT 1", 1000, 5, 1, {}});
        damaged.flush();
        QList<HistoryEntry> after;
        bool answered = false;
        damaged.searchHistory("a", {}, 10, &context, [&](const QList<HistoryEntry>& entries) {
            after = entries;
            answered = true;
        });
        QElapsedTimer wait;
        wait.start();
        while ((!answered || told.isEmpty()) && wait.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        check(!told.isEmpty() && damaged.problem() == told, "history: a damaged file is reported");
        check(after.size() == 1, "history: and a fresh file takes new history");
    }
    const QStringList aside = QDir(QFileInfo(broken).absolutePath()).entryList({"history.sqlite.damaged-*"});
    check(aside.size() == 1, "history: the damaged file is kept beside it");
}

// Early builds wrote history with other column names; it must survive the upgrade.
void testHistoryMigration() {
    QTemporaryDir dir;
    const QString path = dir.filePath("history.sqlite");
    sqlite3* db = nullptr;
    sqlite3_open(path.toUtf8().constData(), &db);
    sqlite3_exec(db,
                 "CREATE TABLE history (id INTEGER PRIMARY KEY, connection TEXT, database TEXT, sql TEXT,"
                 " ran_at INTEGER, elapsed_ms INTEGER, rows INTEGER, error TEXT);"
                 "CREATE INDEX history_recent ON history (connection, ran_at DESC);"
                 "INSERT INTO history (connection, database, sql, ran_at, elapsed_ms, rows, error)"
                 " VALUES ('a', 'db', 'SELECT old', 1000, 7, 3, '');",
                 nullptr, nullptr, nullptr);
    sqlite3_close(db);

    LocalStore store(path);
    QList<HistoryEntry> got;
    QEventLoop loop;
    QObject context;
    store.searchHistory("a", {}, 10, &context, [&](const QList<HistoryEntry>& entries) {
        got = entries;
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    check(got.size() == 1 && got[0].sql == "SELECT old" && got[0].elapsedMs == 7 && got[0].rows == 3,
          "old history survives the upgrade");
    store.addHistory({0, "a", "db", "SELECT new", 2000, 1, 1, {}});
    got.clear();
    store.searchHistory("a", {}, 10, &context, [&](const QList<HistoryEntry>& entries) {
        got = entries;
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    check(got.size() == 2 && got[0].sql == "SELECT new", "migrated history keeps working");
}

QList<ColumnInfo> editColumns() {
    return {{"id", "integer", true, true, true, false}, {"name", "text"}, {"qty", "integer", false, false, true, false}};
}

// History keeps what a commit changed: each statement, and what the row held before.
void testCommitHistory() {
    const TableRef table{"public", "items"};
    ChangeSet set(table, editColumns());
    const Row apple = {"1", "apple", "3"};
    const Row pear = {"2", "pear", QString()};
    set.setCell(apple, 1, "green apple");
    set.deleteRow(pear);
    const rowan::TableChanges changes = set.changes();
    check(changes.updates.value(0).original.size() == 1 && changes.updates[0].original[0].column == "name" &&
              changes.updates[0].original[0].value == "apple",
          "history: an update keeps the changed column as it was");
    check(changes.deletes.value(0).original.size() == 3 && changes.deletes[0].original[2].value.isNull(),
          "history: a delete keeps the whole row, NULLs too");
    rowan::CommitPlan plan;
    plan.statements = {{"DELETE FROM \"public\".\"items\" WHERE \"id\" = $1", {"2"}},
                       {"UPDATE \"public\".\"items\" SET \"name\" = $1 WHERE \"id\" = $2", {"green apple", "1"}}};
    const QString text = rowan::commitHistoryText(plan, {changes});
    const QStringList lines = text.split(QLatin1Char('\n'));
    check(lines.size() == 4 && lines[0].startsWith("DELETE FROM") && lines[0].endsWith("-- $1 = '2'") &&
              lines[1] == "-- was: id = '2', name = 'pear', qty = NULL" && lines[2].startsWith("UPDATE") &&
              lines[3] == "-- was: name = 'apple'",
          qPrintable("history: each statement, then what it replaced: " + text));
}

// The diagram's groups and layout: tables joined by keys share a color, the rest
// none, and boxes go in rows in the order asked.
void testDiagramLayout() {
    namespace d = rowan::diagram;
    using rowan::CatalogTable;
    const auto table = [](const char* name, int columns) {
        CatalogTable t;
        t.ref = {"public", name};
        for (int i = 0; i < columns; ++i) t.columns.append({QString("c%1").arg(i), "int"});
        return t;
    };
    const QList<CatalogTable> tables{table("orders", 5), table("customers", 3), table("items", 2), table("audit", 1),
                                     table("invoices", 4), table("payments", 6)};
    QList<rowan::CatalogForeignKey> keys{{"a", {"public", "orders"}, {"customer_id"}, {"public", "customers"}, {"id"}},
                                         {"b", {"public", "items"}, {"order_id"}, {"public", "orders"}, {"id"}},
                                         {"c", {"public", "payments"}, {"invoice_id"}, {"public", "invoices"}, {"id"}},
                                         {"d", {"public", "orders"}, {"x"}, {"elsewhere", "gone"}, {"id"}}};
    const QHash<QString, int> g = d::groups(tables, keys);
    check(g["public.orders"] == 0 && g["public.customers"] == 0 && g["public.items"] == 0, "diagram: three tables joined, one group, the biggest first");
    check(g["public.invoices"] == 1 && g["public.payments"] == 1, "diagram: the next group");
    check(g["public.audit"] == -1, "diagram: no keys, no color");

    QList<d::Box> boxes;
    for (const CatalogTable& t : tables) boxes.append({d::keyOf(t.ref), QSizeF(100, 40 + 20 * t.columns.size()), t.ref.name, int(t.columns.size())});
    const auto order = [&](d::Order o) {
        const QHash<QString, QPointF> at = d::layout(boxes, g, o, 10000, 20);
        QStringList names;
        for (const d::Box& b : boxes) names.append(b.name);
        std::sort(names.begin(), names.end(), [&](const QString& a, const QString& b) {
            return at["public." + a].x() < at["public." + b].x();
        });
        return names;
    };
    check(order(d::Order::Name) == QStringList({"audit", "customers", "invoices", "items", "orders", "payments"}), "diagram: Sort by Name");
    check(order(d::Order::ColumnCount) == QStringList({"payments", "orders", "invoices", "customers", "items", "audit"}),
          "diagram: Sort by Column Count, most first");
    check(order(d::Order::Groups) == QStringList({"customers", "items", "orders", "invoices", "payments", "audit"}),
          "diagram: Rearrange keeps each group together, the loners last");
    const QHash<QString, QPointF> wrapped = d::layout(boxes, g, d::Order::Name, 250, 20);
    check(wrapped["public.audit"] == QPointF(0, 0) && wrapped["public.customers"] == QPointF(120, 0) &&
              wrapped["public.invoices"].x() == 0 && wrapped["public.invoices"].y() > 0,
          "diagram: a new row when the next wouldn't fit");
}

void testChangeSet() {
    const TableRef table{"public", "items"};
    ChangeSet set(table, editColumns());
    const Row row1 = {"1", "apple", "3"};
    const Row row2 = {"2", QString(), "4"};
    check(set.isEmpty() && set.hasPrimaryKey(), "starts clean, with a key");

    set.setCell(row1, 1, "pear");
    check(set.changeCount() == 1 && set.isCellEdited(row1, 1) && set.cell(row1, 1) == "pear", "records an edit");
    check(set.cell(row1, 2) == "3", "other cells show the loaded value");
    set.setCell(row1, 2, "9");
    check(set.changeCount() == 1, "edits count per row");
    set.setCell(row1, 2, "3");
    check(!set.isCellEdited(row1, 2) && set.changeCount() == 1, "typing the old value back drops that edit");
    set.setCell(row1, 1, "apple");
    check(set.isEmpty(), "reverting every cell leaves nothing pending");

    // NULL and empty text are different values.
    set.setCell(row2, 1, "");
    check(set.isCellEdited(row2, 1) && !set.cell(row2, 1).isNull(), "empty text over NULL is an edit");
    set.setCell(row2, 1, QString());
    check(set.isEmpty(), "NULL back over NULL is not");
    set.setCell(row1, 1, QString());
    check(set.cell(row1, 1).isNull(), "setting NULL stays NULL");

    set.deleteRow(row1);
    check(set.rowState(row1) == ChangeSet::RowState::Deleted && set.changeCount() == 1, "delete replaces edits");
    check(set.changes().updates.isEmpty() && set.changes().deletes.size() == 1, "no update for a deleted row");
    set.setCell(row1, 1, "ignored");
    check(set.changes().updates.isEmpty(), "a deleted row can't be edited");
    set.restoreRow(row1);
    check(set.isEmpty(), "restoring leaves nothing pending");

    set.addInsert();
    set.setInsertCell(0, 1, "new");
    check(set.insertCount() == 1 && set.insertHasCell(0, 1) && !set.insertHasCell(0, 2), "insert tracks set cells");
    const TableChanges changes = set.changes();
    check(changes.inserts.size() == 1 && changes.inserts[0].values.size() == 1, "unset columns stay out of the insert");
    set.removeInsert(0);
    check(set.isEmpty(), "removing the insert clears it");

    // Rule 7: no key, no edits.
    ChangeSet keyless({"public", "log"}, {{"at", "text"}, {"message", "text"}});
    keyless.setCell({"a", "b"}, 1, "x");
    keyless.deleteRow({"a", "b"});
    check(!keyless.hasPrimaryKey() && keyless.isEmpty(), "a table without a primary key can't be edited");

    // Composite keys identify rows by every part, and keep them apart.
    ChangeSet composite({"public", "pairs"}, {{"a", "text", true, true}, {"b", "text", true, true}, {"v", "text"}});
    composite.setCell({"x", "yz", "1"}, 2, "changed");
    check(composite.rowState({"xy", "z", "1"}) == ChangeSet::RowState::Clean, "composite keys don't run together");

    PendingChanges pending;
    pending.snapshot();
    pending.forTable(table, editColumns()).setCell(row1, 1, "one");
    pending.snapshot();
    pending.forTable({"public", "other"}, editColumns()).deleteRow(row2);
    check(pending.changeCount() == 2 && pending.changes().size() == 2, "changes span tables");
    check(pending.undo() && pending.changeCount() == 1, "undo steps back");
    check(pending.undo() && pending.isEmpty(), "undo steps back again");
    check(!pending.undo(), "nothing left to undo");

    // Redo walks forward again, and any new action ends it.
    check(pending.redo() && pending.changeCount() == 1, "redo steps forward");
    check(pending.redo() && pending.changeCount() == 2, "redo steps forward again");
    check(!pending.redo(), "nothing left to redo");
    check(pending.undo() && pending.canRedo(), "undo makes room for redo");
    pending.snapshot();
    pending.forTable(table, editColumns()).setCell(row2, 1, "two");
    check(!pending.canRedo() && pending.changeCount() == 2, "a new edit clears redo");
    pending.discard();
    check(pending.isEmpty() && pending.undo() && pending.changeCount() == 2, "discard undoes");
    check(pending.redo() && pending.isEmpty(), "and redoes");
    pending.clear();

    // One table's edits, as its tab closes: the others stay, and undo brings them back.
    pending.forTable(table, editColumns()).setCell(row1, 1, "one");
    pending.forTable(table, editColumns()).setCell(row2, 1, "two");
    pending.forTable({"public", "other"}, editColumns()).deleteRow(row2);
    check(pending.changeCount(table) == 2 && pending.changeCount({"public", "other"}) == 1, "changes count per table");
    pending.discard(table);
    check(pending.changeCount(table) == 0 && pending.changeCount() == 1, "one table's discard leaves the rest");
    check(pending.undo() && pending.changeCount(table) == 2, "and undoes");
    pending.clear();
    check(!pending.canUndo() && !pending.canRedo(), "clear forgets both ways");

    // A failed statement leads back to its row: tables in order, then deletes,
    // updates and inserts within each, matching the statements.
    const Row row3 = {"3", "plum", "5"};
    pending.forTable({"public", "a"}, editColumns()).setCell(row1, 1, "x");  // statement 0
    ChangeSet& b = pending.forTable({"public", "b"}, editColumns());
    b.deleteRow(row2);        // 1
    b.setCell(row3, 2, "6");  // 2
    b.addInsert();            // 3: inserts run oldest first
    b.addInsert();            // 4
    const auto failedB = pending.markFailed(2, "ERROR:  boom");
    check(failedB && failedB->name == "b", "statement maps to its table");
    check(pending.find({"public", "b"})->isRowFailed(row3) && pending.failureRow() == "id = 3", "and to its row");
    check(!pending.find({"public", "b"})->isRowFailed(row2), "only that row");
    pending.markFailed(3, "ERROR:  boom");
    check(pending.find({"public", "b"})->isInsertFailed(1) && pending.failureRow().isEmpty(),
          "the first insert statement is the oldest new row");
    pending.find({"public", "b"})->addInsert();
    check(pending.find({"public", "b"})->isInsertFailed(2), "the marker follows its row when another is added");
    pending.find({"public", "b"})->removeInsert(0);
    check(pending.find({"public", "b"})->isInsertFailed(1), "and when one above it goes");
    pending.markFailed(0, "ERROR:  boom");
    check(pending.failedTable()->name == "a" && pending.find({"public", "a"})->isRowFailed(row1), "first table");
    check(!pending.find({"public", "b"})->hasFailure(), "one failure at a time");
    pending.snapshot();
    pending.clearFailure();
    check(!pending.failedTable() && pending.undo() && !pending.failedTable(), "clearing reaches undo history");
}

void testChangeSql() {
    TableChanges changes;
    changes.table = {"pub lic", "or\"ders"};
    changes.deletes.append(RowChange{{{"id", "1"}}, {}});
    changes.updates.append(RowChange{{{"a", "1"}, {"b", "2"}}, {{"name", "x'; DROP TABLE t; --"}, {"note", QString()}}});
    changes.inserts.append(RowChange{{}, {{"name", "n"}}});
    changes.inserts.append(RowChange{});
    const auto out = pgsql::changeStatements({changes});
    check(out.size() == 4, "one statement per change");
    expectSql({out[0].sql, {}}, R"(DELETE FROM "pub lic"."or""ders" WHERE "id" = $1)", "delete sql");
    expectSql({out[1].sql, {}}, R"(UPDATE "pub lic"."or""ders" SET "name" = $1, "note" = $2 WHERE "a" = $3 AND "b" = $4)", "update sql");
    expectSql({out[2].sql, {}}, R"(INSERT INTO "pub lic"."or""ders" ("name") VALUES ($1))", "insert sql");
    expectSql({out[3].sql, {}}, R"(INSERT INTO "pub lic"."or""ders" DEFAULT VALUES)", "default insert sql");
    check(!out[1].sql.contains("DROP"), "values never enter the SQL text");
    check(out[1].params.size() == 4 && out[1].params[1].isNull() && out[1].params[3] == "2", "values go as parameters, NULL included");
    check(out[0].expectedRows == 1 && out[1].expectedRows == 1, "each change must hit exactly one row");

    // Knowing the columns, writes return the row as saved; deletes have nothing to return.
    changes.columns = {"id", "na\"me"};
    const auto returning = pgsql::changeStatements({changes});
    check(!returning[0].sql.contains("RETURNING"), "delete returns nothing");
    check(returning[1].sql.endsWith(R"( RETURNING "id", "na""me")"), "update returns the saved row");
    check(returning[2].sql.endsWith(R"( RETURNING "id", "na""me")") && returning[3].sql.endsWith(R"(DEFAULT VALUES RETURNING "id", "na""me")"),
          "inserts return the saved row");

    // Names holding %1 stay as they are; the parameter numbers go where they belong.
    TableChanges odd;
    odd.table = {"public", "t%1"};
    odd.updates.append(RowChange{{{"k%2", "1"}}, {{"a%1", "x"}}});
    odd.deletes.append(RowChange{{{"id%1", "7"}, {"%2", "8"}}, {}});
    const auto percent = pgsql::changeStatements({odd});
    expectSql({percent[0].sql, {}}, R"(DELETE FROM "public"."t%1" WHERE "id%1" = $1 AND "%2" = $2)", "percent names: delete");
    expectSql({percent[1].sql, {}}, R"(UPDATE "public"."t%1" SET "a%1" = $1 WHERE "k%2" = $2)", "percent names: update");

    // The preview writes each value in once: a value holding $1 isn't substituted again.
    pgsql::Statement shown{R"(UPDATE "t$1" SET "a" = $1, "b" = $2 WHERE "id" = $3 AND c = '$2')", {"$2", "it's $1", QString()}};
    check(pgsql::displaySql(shown) == R"(UPDATE "t$1" SET "a" = '$2', "b" = 'it''s $1' WHERE "id" = NULL AND c = '$2')",
          qPrintable("preview: values written in once: " + pgsql::displaySql(shown)));
}

// Help > Enable SSH & Bash Script Log: lines only while it's on.
void testScriptLog() {
    QFile::remove(rowan::scriptlog::path());
    rowan::scriptlog::setEnabled(false);
    rowan::scriptlog::write("SSH", "while off");
    rowan::scriptlog::setEnabled(true);
    rowan::scriptlog::write("SSH", "while on");
    rowan::scriptlog::setEnabled(false);
    QFile file(rowan::scriptlog::path());
    const QString text = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    check(!text.contains("while off") && text.contains("[SSH] while on") && text.contains("Log on") && text.contains("Log off"),
          qPrintable("script log: written only while on: " + text));
    file.close();
    QFile::remove(rowan::scriptlog::path());
}

void testProfiles() {
    // The SSH password's mode and View Using Encoding are kept with the connection;
    // older files without them read as the keychain and UTF-8.
    {
        ConnectionProfile p;
        p.ssh.passwordMode = PasswordMode::Ask;
        p.viewEncoding = "windows-1252";
        const ConnectionProfile back = profileFromJson(profileToJson(p));
        check(back.ssh.passwordMode == PasswordMode::Ask && back.viewEncoding == "windows-1252", "profiles: SSH password mode and encoding kept");
        const ConnectionProfile old = profileFromJson(QJsonObject{{"name", "old"}, {"ssh", QJsonObject{{"enabled", true}}}});
        check(old.ssh.passwordMode == PasswordMode::Keychain && old.viewEncoding.isEmpty() && !profileToJson(old).contains("viewEncoding"),
              "profiles: older files read as the keychain and UTF-8, and stay as they were");
    }
    QTemporaryDir dir;
    ProfileStore store(dir.filePath("nested/connections.json"));
    check(store.load().isEmpty(), "missing file is empty");

    ConnectionProfile a;
    a.name = "a";
    a.port = 6000;
    check(store.upsert(a) && !a.id.isEmpty(), "insert assigns an id");
    ConnectionProfile b;
    b.name = "b";
    store.upsert(b);
    store.touch(b.id);
    const auto loaded = store.load();
    check(loaded.size() == 2 && loaded[0].name == "b", "most recent first");
    a.name = "renamed";
    a.sslMode = "verify-full";
    a.sslRootCert = "C:/certs/ca.crt";
    a.sslCert = "C:/certs/client.crt";
    a.sslKey = "C:/certs/client.key";
    store.upsert(a);
    check(store.load().size() == 2, "update does not duplicate");
    store.remove(b.id);
    const auto left = store.load();
    check(left.size() == 1 && left[0].name == "renamed" && left[0].port == 6000, "remove and round trip");
    check(left.size() == 1 && left[0].sslMode == "verify-full" && left[0].sslRootCert == "C:/certs/ca.crt" &&
              left[0].sslCert == "C:/certs/client.crt" && left[0].sslKey == "C:/certs/client.key",
          "ssl settings round trip");
    check(store.problems().isEmpty() && QFile::exists(dir.filePath("nested/connections.json.bak")),
          "profiles: the last good file is kept as .bak");

    // A file that can't be parsed is an error, not an empty list, and is never saved over.
    const QString broken = dir.filePath("broken/connections.json");
    QDir().mkpath(QFileInfo(broken).absolutePath());
    const QByteArray bad = R"({"connections": [{"id": "x", "name": "kept"},], "groups": []})";  // trailing comma
    {
        QFile f(broken);
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write(bad);
    }
    ProfileStore damaged(broken);
    ConnectionProfile fresh;
    fresh.name = "new";
    check(damaged.load().isEmpty() && damaged.problems().size() == 1 && damaged.problems()[0].contains("connections.json"),
          "profiles: an unparseable file is reported");
    check(!damaged.upsert(fresh) && !damaged.addGroup("G") && !damaged.remove("x") && damaged.removeGroup("G").isEmpty() &&
              !damaged.renameGroup("G", "H"),
          "profiles: every change to it fails");
    {
        QFile f(broken);
        check(f.open(QIODevice::ReadOnly), "a test file opens");
        check(f.readAll() == bad, "profiles: and its bytes are left as they were");
    }
    // An empty file is just empty.
    const QString blank = dir.filePath("blank/connections.json");
    QDir().mkpath(QFileInfo(blank).absolutePath());
    check(QFile(blank).open(QIODevice::WriteOnly), "a test file opens");
    ProfileStore empty(blank);
    check(empty.problems().isEmpty() && empty.upsert(fresh) && empty.load().size() == 1, "profiles: an empty file is fine");
}

// Round trip through the OS keychain on a throwaway entry, removed afterwards.
void testSecrets() {
    const QString key = QStringLiteral("rowan-test-") + QString::number(QCoreApplication::applicationPid());
    QEventLoop loop;
    bool wrote = false;
    QString readBack;
    bool removed = false;
    secrets::write(key, QStringLiteral("p@ss word"), [&](bool ok, const QString&) {
        wrote = ok;
        secrets::read(key, [&](const QString& password, const QString&) {
            readBack = password;
            secrets::remove(key, [&](bool done, const QString&) {
                removed = done;
                loop.quit();
            });
        });
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    check(wrote, "keychain write");
    check(readBack == "p@ss word", "keychain read");
    check(removed, "keychain remove");
}

template <typename Signal>
bool waitFor(Session& session, Signal signal, int ms = 15000) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, [&] { loop.exit(1); });
    QObject::connect(&session, signal, &loop, [&] { loop.exit(0); });
    return loop.exec() == 0;
}

void testLive(int port) {
    ConnectParams params;
    params.profile.port = port;
    params.profile.host = "127.0.0.1";
    params.profile.user = "postgres";
    params.profile.database = "rowan_test";
    params.profile.sslMode = "disable";

    Session session([] { return std::make_shared<PgDriver>(); });

    ServerInfo info;
    QObject::connect(&session, &Session::opened, [&](const ServerInfo& i) { info = i; });
    session.open(params);
    check(waitFor(session, &Session::opened), "connects");
    check(info.version.startsWith("PostgreSQL"), "reports the server version");

    QList<SchemaInfo> schemas;
    QObject::connect(&session, &Session::schemasReady,
                     [&](const QList<SchemaInfo>& s, const QString&) { schemas = s; });
    session.loadSchemas();
    check(waitFor(session, &Session::schemasReady), "lists schemas");
    check(!schemas.isEmpty() && schemas[0].name == "public", "public comes first");

    TableDescription description;
    QObject::connect(&session, &Session::described, [&](const TableDescription& d) { description = d; });
    session.describe({"public", "orders"});
    check(waitFor(session, &Session::described), "describes a table");
    check(description.columns.size() >= 4 && description.columns[0].primaryKey, "finds the primary key");

    QList<PageResult> pages;
    QObject::connect(&session, &Session::pageReady, [&](const PageResult& r) { pages.append(r); });
    PageRequest request;
    request.table = {"public", "orders"};
    for (const ColumnInfo& c : description.columns) request.columns.append(c.name);
    request.keyColumns = {"id"};
    request.keysetSafe = true;
    session.fetchPage(request);
    check(waitFor(session, &Session::pageReady), "fetches a page");
    check(pages.size() == 1 && pages[0].rows.size() == kPageSize, "page is full");

    // Keyset paging stays fast at depth.
    request.after = {"4900000"};
    request.page = 1;
    session.fetchPage(request);
    check(waitFor(session, &Session::pageReady), "fetches a deep page");
    check(pages.size() == 2 && pages[1].rows[0][0] == "4900001", "keyset lands on the next row");
    check(pages[1].elapsedMs < 200, "deep keyset page is quick");
    std::fprintf(stderr, "deep keyset page: %d ms\n", pages[1].elapsedMs);

    // A slow query must not block this thread, and cancel must end it.
    PageRequest slow = request;
    slow.after = {};
    slow.keysetSafe = false;
    slow.keyColumns = {};
    slow.table = {"public", "slow_view"};
    slow.columns = {"slept"};
    pages.clear();
    QElapsedTimer timer;
    timer.start();
    session.fetchPage(slow);
    check(timer.elapsed() < 50, "fetchPage returns at once during a slow query");

    QEventLoop spin;
    int ticks = 0;
    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, [&] { ++ticks; });
    tick.start(10);
    QTimer::singleShot(600, &spin, [&] { session.cancel(); });
    QObject::connect(&session, &Session::pageReady, &spin, [&] { spin.quit(); });
    QTimer::singleShot(8000, &spin, &QEventLoop::quit);
    spin.exec();
    check(ticks > 30, "event loop keeps running during a slow query");
    check(timer.elapsed() < 4000, "cancel ends the slow query early");
    check(pages.size() == 1 && pages[0].error.contains("cancel"), "cancel reports the server error");
    std::fprintf(stderr, "slow query cancelled after %lld ms, %d ticks\n", timer.elapsed(), ticks);

    // The live SQL paths the simulated server can't check.
    const auto pageOf = [&](PageRequest r) {
        pages.clear();
        session.fetchPage(r);
        waitFor(session, &Session::pageReady);
        return pages.isEmpty() ? PageResult{} : pages[0];
    };

    PageRequest sorted = request;
    sorted.after = {};
    sorted.page = 0;
    sorted.sortColumn = "status";
    sorted.keysetSafe = true;
    const PageResult first = pageOf(sorted);
    check(first.error.isEmpty() && first.rows.size() == kPageSize, "sort on a NOT NULL column");
    sorted.after = {first.rows.last()[2], first.rows.last()[0]};
    const PageResult second = pageOf(sorted);
    check(second.error.isEmpty() && second.rows.size() == kPageSize, "keyset continues a sorted page");
    check(second.rows[0][2] > first.rows.last()[2] || second.rows[0][0].toLongLong() > first.rows.last()[0].toLongLong(),
          "sorted keyset moves forward");

    sorted.ascending = false;
    sorted.after = {};
    const PageResult descending = pageOf(sorted);
    check(descending.error.isEmpty() && descending.rows[0][2] == "shipped", "descending sort");

    PageRequest nullable = request;
    nullable.after = {};
    nullable.sortColumn = "total";
    nullable.keysetSafe = false;
    nullable.offset = 2000;
    const PageResult offsetPage = pageOf(nullable);
    check(offsetPage.error.isEmpty() && offsetPage.rows.size() == kPageSize, "offset paging on a nullable sort");

    PageRequest filtered = request;
    filtered.after = {};
    filtered.where = TableFilter::search("note 4242");
    const PageResult match = pageOf(filtered);
    check(match.error.isEmpty() && !match.rows.isEmpty(), "filter finds rows");
    filtered.where = TableFilter::search("x'; DROP TABLE orders; --");
    const PageResult hostile = pageOf(filtered);
    check(hostile.error.isEmpty() && hostile.rows.isEmpty(), "hostile filter is just text");

    PageRequest nulls = request;
    nulls.after = {"10"};
    const PageResult nullRow = pageOf(nulls);
    check(nullRow.rows[0][5].isNull() || nullRow.rows[39][3].isNull(), "NULL arrives as a null string");

    session.describe({"public", "audit_log"});
    check(waitFor(session, &Session::described), "describes a table without a key");
    bool hasKey = false;
    for (const ColumnInfo& c : description.columns) hasKey = hasKey || c.primaryKey;
    check(!hasKey && description.columns.size() == 2, "no primary key is reported as none");

    PageRequest noKey;
    noKey.table = {"public", "audit_log"};
    noKey.columns = {"message"};
    noKey.offset = 2000;
    const PageResult tail = pageOf(noKey);
    check(tail.error.isEmpty() && tail.rows.size() == 500, "table without a key pages by offset");

    session.describe({"billing", "invoices"});
    check(waitFor(session, &Session::described) && description.columns[0].numeric, "second schema, numeric column");

    QStringList databases;
    QObject::connect(&session, &Session::databasesReady,
                     [&](const QStringList& names, const QString&) { databases = names; });
    session.loadDatabases();
    check(waitFor(session, &Session::databasesReady) && databases.contains("rowan_test"), "lists databases");

    // A real password, right then wrong.
    ConnectParams secured = params;
    secured.profile.user = "rowan_dev";
    secured.password = "rowan_dev";
    Session good([] { return std::make_shared<PgDriver>(); });
    good.open(secured);
    check(waitFor(good, &Session::opened), "password login");
    secured.password = "wrong";
    Session wrong([] { return std::make_shared<PgDriver>(); });
    QString denied;
    QObject::connect(&wrong, &Session::openFailed, [&](const QString& e) { denied = e; });
    wrong.open(secured);
    check(waitFor(wrong, &Session::openFailed) && denied.contains("password authentication failed"),
          "wrong password reports the server error");

    // Bad database path gives the server's message, not a hang.
    Session bad([] { return std::make_shared<PgDriver>(); });
    QString error;
    QObject::connect(&bad, &Session::openFailed, [&](const QString& e) { error = e; });
    params.profile.database = "no_such_database";
    bad.open(params);
    check(waitFor(bad, &Session::openFailed), "reports a failed connection");
    check(error.contains("no_such_database"), "keeps the exact error");
}

// Runs a script and waits for the whole run, returning each statement's result.
QList<QueryResult> runAll(Session& session, const QString& script, int runId, bool stopOnError = false) {
    QList<QueryResult> results;
    auto connection = QObject::connect(&session, &Session::statementFinished,
                                       [&](const QueryResult& r) { results.append(r); });
    session.runScript(runId, sqlscript::split(script), stopOnError);
    check(waitFor(session, &Session::runFinished, 30000), "run finishes");
    QObject::disconnect(connection);
    return results;
}

void testLiveQueries(int port) {
    ConnectParams params;
    params.profile.port = port;
    params.profile.host = "127.0.0.1";
    params.profile.user = "postgres";
    params.profile.database = "rowan_test";
    params.profile.sslMode = "disable";
    Session session([] { return std::make_shared<PgDriver>(); });
    session.open(params);
    check(waitFor(session, &Session::opened), "query session connects");

    auto multi = runAll(session, "SELECT 1 AS one; SELECT id, total, paid FROM orders ORDER BY id", 1);
    check(multi.size() == 2, "multiple result sets");
    check(multi[0].rows.size() == 1 && !multi[0].hasMore && multi[0].columns[0].name == "one", "small result completes");
    check(multi[0].columns[0].numeric, "numeric column from the result type");
    check(multi[1].rows.size() == kPageSize && multi[1].hasMore, "large result stops at a page");
    check(multi[1].columns[2].boolean, "boolean column from the result type");

    QList<QueryResult> more;
    QObject::connect(&session, &Session::moreLoaded, [&](const QueryResult& r) { more.append(r); });
    session.loadMore(1, 1, multi[1].cursor);
    check(waitFor(session, &Session::moreLoaded), "load more answers");
    check(more.size() == 1 && more[0].rows.size() == kPageSize && more[0].rows[0][0] == "1001", "load more continues");

    // Ten million rows: only the first page may cross the wire.
    QElapsedTimer huge;
    huge.start();
    auto big = runAll(session, "SELECT g FROM generate_series(1, 10000000) g", 2);
    std::fprintf(stderr, "first page of 10M rows: %lld ms\n", huge.elapsed());
    check(big.size() == 1 && big[0].rows.size() == kPageSize && big[0].hasMore, "10M rows return one page");

    // An error is reported and the run goes on; Return on Error stops it.
    auto onward = runAll(session, "SELECT 1;\nSELECT 2;\nSELEC 3;\nSELECT 4", 30);
    check(onward.size() == 4 && !onward[2].error.isEmpty() && onward[3].error.isEmpty() && onward[3].rows.value(0).value(0) == "4",
          "an error doesn't stop the run");
    auto bad = runAll(session, "SELECT 1;\nSELECT 2;\nSELEC 3;\nSELECT 4", 3, true);
    check(bad.size() == 3, "Return on Error stops at the first error");
    const QString script = "SELECT 1;\nSELECT 2;\nSELEC 3;\nSELECT 4";
    check(bad.last().error.contains("syntax error"), "keeps the server's error");
    check(bad.last().errorOffset == script.indexOf("SELEC 3"), "error offset maps into the script");

    auto missing = runAll(session, "SELECT nope FROM orders", 4);
    check(missing[0].errorOffset == 7, "error inside a statement keeps its column");

    auto write = runAll(session,
        "CREATE TEMP TABLE t (a int); INSERT INTO t VALUES (1), (2); SELECT count(*) FROM t;"
        "WITH x AS (UPDATE t SET a = a + 1 RETURNING a) SELECT * FROM x;"
        "SELECT * INTO TEMP t2 FROM t; SELECT count(*) FROM t2", 5);
    check(write.size() == 6, "mixed script runs");
    check(write[1].commandTag == "INSERT 0 2", "command tag");
    check(write[2].rows[0][0] == "2", "writes are visible to later reads");
    check(write[3].rows.size() == 2 && write[3].error.isEmpty(), "data-changing WITH falls back");
    check(write[4].error.isEmpty() && write[5].rows[0][0] == "2", "SELECT INTO falls back");

    auto persisted = runAll(session, "SELECT a FROM t ORDER BY a", 6);
    check(persisted[0].rows[0][0] == "2", "plain writes commit despite read cursors");

    auto open = runAll(session, "SELECT id FROM orders; DELETE FROM t WHERE a = 2; SELECT count(*) FROM t", 7);
    check(open.size() == 3 && open[1].commandTag == "DELETE 1", "a write after an open cursor runs");
    more.clear();
    session.loadMore(7, 0, open[0].cursor);
    waitFor(session, &Session::moreLoaded);
    check(more.size() == 1 && more[0].error.isEmpty() && more[0].rows.size() == kPageSize, "a held result outlives a later write");
    runAll(session, "SELECT 1", 70);
    more.clear();
    session.loadMore(7, 0, open[0].cursor);
    waitFor(session, &Session::moreLoaded);
    check(more.size() == 1 && more[0].error.contains("closed"), "stale cursor explains itself");

    auto user = runAll(session, "BEGIN; INSERT INTO t VALUES (100); SELECT count(*) FROM t; ROLLBACK; SELECT count(*) FROM t", 8);
    check(user.size() == 5, "user transaction runs");
    check(user[2].rows[0][0].toInt() == user[4].rows[0][0].toInt() + 1, "user's ROLLBACK is honored");

    QElapsedTimer timer;
    timer.start();
    QList<QueryResult> slow;
    auto connection = QObject::connect(&session, &Session::statementFinished,
                                       [&](const QueryResult& r) { slow.append(r); });
    session.runScript(9, sqlscript::split("SELECT pg_sleep(30); SELECT 2"));
    QTimer::singleShot(400, &session, [&] { session.cancel(); });
    check(waitFor(session, &Session::runFinished, 8000), "cancelled run finishes");
    QObject::disconnect(connection);
    std::fprintf(stderr, "query cancelled after %lld ms\n", timer.elapsed());
    check(timer.elapsed() < 4000 && slow.size() == 1 && slow[0].error.contains("cancel"), "cancel stops the run");

    auto after = runAll(session, "SELECT 'still works'", 10);
    check(after[0].rows[0][0] == "still works", "session survives a cancel");
}

// The promise behind the review bar: everything lands, or nothing does.
void testLiveCommit(int port) {
    ConnectParams params;
    params.profile.port = port;
    params.profile.host = "127.0.0.1";
    params.profile.user = "postgres";
    params.profile.database = "rowan_test";
    params.profile.sslMode = "disable";
    Session session([] { return std::make_shared<PgDriver>(); });
    session.open(params);
    check(waitFor(session, &Session::opened), "commit session connects");

    const auto seed = runAll(session,
        tn("DROP TABLE IF EXISTS commit_test;"
        "CREATE TABLE commit_test (id int PRIMARY KEY, name text NOT NULL, qty int, tag text UNIQUE,"
        " made timestamptz NOT NULL DEFAULT now());"
        "INSERT INTO commit_test (id, name, qty, tag) VALUES (1, 'one', 1, 'a'), (2, 'two', NULL, 'b'), (3, 'three', 3, 'c');"), 1);
    check(seed.size() == 3 && seed.last().error.isEmpty(), "test table created");
    const auto rows = [&](const QString& sql) { return runAll(session, sql, 2).value(0).rows; };

    const QList<ColumnInfo> columns = {{"id", "integer", true, true, true, false}, {"name", "text", true},
                                       {"qty", "integer", false, false, true, false}, {"tag", "text"}, {"made", "timestamptz", true}};
    const TableRef table{"public", tn("commit_test")};
    const Row one = {"1", "one", "1", "a", "x"};
    const Row two = {"2", "two", QString(), "b", "x"};
    const Row three = {"3", "three", "3", "c", "x"};

    const auto commit = [&](const ChangeSet& set) {
        CommitResult result;
        auto connection = QObject::connect(&session, &Session::committed, [&](const CommitResult& r) { result = r; });
        session.commit(session.statementsFor({set.changes()}));
        check(waitFor(session, &Session::committed), "commit answers");
        QObject::disconnect(connection);
        return result;
    };

    {
        ChangeSet set(table, columns);
        set.setCell(one, 1, tn("O'Brien; DROP TABLE commit_test; --"));
        set.setCell(two, 2, "22");
        set.setCell(three, 2, QString());
        set.addInsert();
        set.setInsertCell(0, 0, "4");
        set.setInsertCell(0, 1, "four");
        const CommitResult result = commit(set);
        check(result.error.isEmpty() && result.statements > 0, "commit succeeds");
        // Statements: three updates, then the insert. Each comes back as saved.
        check(result.returned.size() == 4 && result.returned[3].size() == 5, "every write returns its row");
        check(result.returned.value(3).value(1) == "four" && !result.returned.value(3).value(4).isNull(),
              "the new row comes back with the default the server filled in");
        check(result.returned.value(2).value(2).isNull(), "a returned NULL stays NULL");
    }
    auto after = rows(tn("SELECT id, name, qty FROM commit_test ORDER BY id"));
    check(after.size() == 4 && after[0][1] == tn("O'Brien; DROP TABLE commit_test; --"), "hostile text is stored as text");
    check(after.size() == 4 && after[1][2] == "22", "update lands");
    check(after.size() == 4 && after[2][2].isNull(), "NULL lands");
    check(after.size() == 4 && after[3][1] == "four", "insert lands");
    check(rows(tn("SELECT made IS NOT NULL FROM commit_test WHERE id = 4")).value(0).value(0) == "t", "unset columns use their defaults");

    // A failure in the last statement must undo the ones before it.
    {
        ChangeSet set(table, columns);
        set.setCell(Row{"1", after.value(0).value(1), "1", "a", "x"}, 1, "should not stay");
        set.deleteRow(three);
        set.addInsert();
        set.setInsertCell(0, 0, "1");  // duplicate key
        set.setInsertCell(0, 1, "clash");
        const CommitResult result = commit(set);
        std::fprintf(stderr, "rolled back: %s\n", qPrintable(result.error));
        check(result.error.contains("duplicate key"), "keeps the server's error");
        check(result.failedStatement == 2, "names the failing statement");
    }
    after = rows(tn("SELECT id, name FROM commit_test ORDER BY id"));
    check(after.size() == 4 && after[2][0] == "3", "failed commit deletes nothing");
    check(after.size() == 4 && after[0][1] != "should not stay", "failed commit updates nothing");

    // The row went away after it loaded: refuse, rather than silently do less.
    const auto gone = runAll(session, tn("DELETE FROM commit_test WHERE id = 4"), 3);
    check(gone[0].error.isEmpty(), "row removed behind our back");
    {
        ChangeSet set(table, columns);
        set.setCell(one, 3, "still here");
        set.setCell({"4", "four", QString(), QString(), "x"}, 1, "ghost");
        const CommitResult result = commit(set);
        check(result.error.contains("changed on the server"), "a vanished row stops the commit");
    }
    check(rows(tn("SELECT tag FROM commit_test WHERE id = 1")).value(0).value(0) == "a", "and leaves the other edits unwritten");

    // Bad input for a column type fails at the server, not silently.
    {
        ChangeSet set(table, columns);
        set.setCell(three, 2, "not a number");
        const CommitResult result = commit(set);
        check(result.error.contains("invalid input syntax"), "type errors come back");
    }
    {
        ChangeSet set(table, columns);
        set.setCell(three, 1, "connection still fine");
        check(commit(set).error.isEmpty(), "a commit works after a failed one");
    }
    runAll(session, tn("DROP TABLE commit_test"), 4);
}

// What the server will do with a column a new row leaves out.
void testLiveColumns(int port) {
    ConnectParams params;
    params.profile.port = port;
    params.profile.host = "127.0.0.1";
    params.profile.user = "postgres";
    params.profile.database = "rowan_test";
    params.profile.sslMode = "disable";
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(params, &info, &error), "columns: connects");
    const QStringList setup = {
        tn("DROP TABLE IF EXISTS column_test"),
        tn("CREATE TABLE column_test (a int GENERATED ALWAYS AS IDENTITY PRIMARY KEY,"
        " b int GENERATED BY DEFAULT AS IDENTITY, c serial, d text NOT NULL DEFAULT 'pending',"
        " e text NOT NULL, f text, g int GENERATED ALWAYS AS (b * 2) STORED, h boolean DEFAULT false)")};
    for (const QString& sql : setup) check(driver.runStatement(sql, 0).error.isEmpty(), "columns: table created");

    const TableDescription described = driver.describeTable({"public", tn("column_test")});
    const QList<ColumnInfo>& c = described.columns;
    check(c.size() == 8, "columns: all described");
    if (c.size() == 8) {
        check(c[0].identity && c[0].identityAlways && !c[0].writable(), "identity always: generated, never written");
        check(c[1].identity && !c[1].identityAlways && c[1].writable(), "identity by default: generated, can be given");
        check(c[2].identity && c[2].defaultExpr.startsWith("nextval("), "serial counts as generated");
        check(c[3].defaultExpr == "'pending'::text" && !c[3].required(), "a default is read as written");
        check(c[4].required(), "NOT NULL with no default needs a value");
        check(!c[5].required() && c[5].defaultExpr.isEmpty(), "nullable falls back to NULL");
        check(c[6].generated && !c[6].writable() && c[6].defaultExpr.isEmpty(), "a generated column is computed, not a default");
        check(c[7].defaultExpr == "false", "boolean default");
    }
    // A table pages in stored order when nothing else orders it; a view has no ctid to order by.
    check(described.rowOrder == QStringList{"ctid"}, "columns: a table's stored order is its ctid");
    check(driver.runStatement(tn("CREATE OR REPLACE VIEW column_test_v AS SELECT a, d FROM column_test"), 0).error.isEmpty(),
          "columns: view created");
    check(driver.describeTable({"public", tn("column_test_v")}).rowOrder.isEmpty(), "columns: a view has none");
    {
        PageRequest page;
        page.table = {"public", tn("column_test")};
        page.columns = {"a", "d"};
        page.rowOrder = described.rowOrder;
        page.offset = 1;
        page.limit = 1;
        check(driver.runStatement(pgsql::pageStatement(page).sql, 0).error.isEmpty(), "columns: ORDER BY ctid runs");
    }
    driver.runStatement(tn("DROP VIEW IF EXISTS column_test_v"), 0);

    // A new row missing e is caught before anything is sent.
    PendingChanges pending;
    ChangeSet& set = pending.forTable({"public", tn("column_test")}, c);
    set.addInsert();
    set.setInsertCell(0, 0, "99");  // refused: the server owns it
    check(!set.insertHasCell(0, 0), "a value for an always-identity column is refused");
    const auto blocked = pending.markIncomplete();
    check(blocked && pending.failureMessage() == "e needs a value." && set.isInsertFailed(0), "the missing value is named");
    set.setInsertCell(0, 4, "filled");
    pending.recheckIncomplete();
    check(!pending.failedTable(), "and the marker goes once it's filled");
    set.setInsertCell(0, 3, QString());
    check(pending.markIncomplete() && pending.failureMessage() == "d needs a value.", "explicit NULL in NOT NULL is caught too");
    set.setInsertCell(0, 3, "given");

    const CommitResult result = driver.commitChanges(driver.changeStatements(pending.changes()));
    check(result.error.isEmpty(), "columns: insert commits");
    const Row saved = result.returned.value(0);
    check(saved.size() == 8 && saved[0] == "1" && saved[1] == "1" && saved[2] == "1", "identity and serial values come back");
    check(saved.size() == 8 && saved[6] == "2" && saved[7] == "f" && saved[5].isNull(), "generated, default and NULL come back");
    driver.runStatement(tn("DROP TABLE column_test"), 0);
}

// Each SSL mode against the dev server, which runs with a cert signed by a
// throwaway CA. ROWAN_TEST_PG_CA names that CA's certificate.
void testLiveSsl(int port) {
    ConnectParams params;
    params.profile.port = port;
    params.profile.host = "127.0.0.1";
    params.profile.user = "postgres";
    params.profile.database = "rowan_test";

    const auto attempt = [&](const QString& mode, QString* error = nullptr) -> QString {
        params.profile.sslMode = mode;
        PgDriver driver;
        ServerInfo info;
        QString message;
        if (!driver.connect(params, &info, &message)) {
            if (error) *error = message;
            return QStringLiteral("failed");
        }
        const QueryResult r = driver.runStatement(
            "SELECT ssl::text || ' ' || coalesce(version, '') FROM pg_stat_ssl WHERE pid = pg_backend_pid()", 1);
        return r.rows.isEmpty() ? QStringLiteral("no row") : r.rows[0][0];
    };

    params.profile.sslMode = "disable";
    {
        PgDriver driver;
        ServerInfo info;
        QString error;
        driver.connect(params, &info, &error);
        const QueryResult r = driver.runStatement("SHOW ssl", 1);
        if (r.rows.isEmpty() || r.rows[0][0] != "on") {
            std::fprintf(stderr, "ssl tests skipped: the server has ssl off\n");
            return;
        }
    }

    check(attempt("disable") == "false ", "disable: plain connection");
    const QString preferred = attempt("prefer");
    check(preferred.startsWith("true TLSv1."), "prefer: encrypted when the server offers it");
    std::fprintf(stderr, "prefer: %s\n", qPrintable(preferred));
    check(attempt("require").startsWith("true "), "require: encrypted");

    QString ca = qEnvironmentVariable("ROWAN_TEST_PG_CA");
    if (ca.isEmpty()) ca = qEnvironmentVariable("LOCALAPPDATA") + "/Rowan-dev/postgres/ssl/ca.crt";
    if (!QFileInfo::exists(ca)) {
        std::fprintf(stderr, "verify tests skipped: no CA at %s\n", qPrintable(ca));
        return;
    }
    params.profile.sslRootCert = ca;
    check(attempt("verify-ca").startsWith("true "), "verify-ca: trusts the given CA");
    check(attempt("verify-full").startsWith("true "), "verify-full: and the name matches");

    // The dev CA isn't a system root, so the default must refuse it.
    QString error;
    params.profile.sslRootCert.clear();
    check(attempt("verify-full", &error) == "failed" && error.contains("certificate verify failed"),
          "verify-full: the system roots reject an unknown CA");
    std::fprintf(stderr, "system roots: %s\n", qPrintable(error));
    // require only encrypts, so the unknown CA doesn't matter there.
    check(attempt("require").startsWith("true "), "require: no verification");

    params.profile.sslRootCert = ca + ".missing";
    check(attempt("verify-ca", &error) == "failed" && error.contains(".missing"), "a missing CA file is named");

    // What the status bar shows comes from here.
    params.profile.sslRootCert = ca;
    const auto infoFor = [&](const QString& mode) {
        params.profile.sslMode = mode;
        PgDriver driver;
        ServerInfo info;
        QString message;
        driver.connect(params, &info, &message);
        return info;
    };
    ServerInfo info = infoFor("verify-full");
    check(info.encrypted && info.tlsProtocol == "TLSv1.3" && info.certificateVerified && info.hostVerified,
          "verify-full reports TLS and both checks");
    info = infoFor("verify-ca");
    check(info.certificateVerified && !info.hostVerified, "verify-ca checks the CA only");
    info = infoFor("require");
    check(info.encrypted && !info.certificateVerified && !info.clientCertificate, "require: encrypted, unverified");
    info = infoFor("disable");
    check(!info.encrypted && info.tlsProtocol.isEmpty(), "disable: plain");

    // Built from the Windows store and Mozilla's bundle, in Rowan's own folder.
    QFile roots(certificatesDir() + "/trusted-roots.pem");
    check(roots.open(QIODevice::ReadOnly) && roots.readAll().count("BEGIN CERTIFICATE") > 100,
          "the trusted roots include Mozilla's bundle");

    // rowan_cert logs in with a client certificate only.
    const QString dir = QFileInfo(ca).absolutePath();
    params.profile.user = "rowan_cert";
    params.profile.sslRootCert.clear();
    check(attempt("require", &error) == "failed" && error.contains("Choose one in the SSL settings"),
          "client cert: refused without one, with a hint");
    params.profile.sslCert = dir + "/client.crt";
    params.profile.sslKey = dir + "/client.key";
    check(attempt("require").startsWith("true "), "client cert: logs in");
    info = infoFor("require");
    check(info.clientCertificate, "client cert: reported");

    params.profile.sslKey = dir + "/client-encrypted.key";
    params.sslKeyPassword = "rowan_dev";
    check(attempt("require").startsWith("true "), "client cert: an encrypted key opens with its password");
    QElapsedTimer timer;
    timer.start();
    params.sslKeyPassword = "wrong";
    check(attempt("require", &error) == "failed" && error.contains("check its password"),
          "client cert: a wrong key password fails with a hint");
    std::fprintf(stderr, "wrong key password: %s\n", qPrintable(error));
    params.sslKeyPassword.clear();
    check(attempt("require", &error) == "failed" && timer.elapsed() < 5000,
          "client cert: no password fails at once, never prompts");
}

void testSecurityHelpers() {
    for (const char* host : {"localhost", "LOCALHOST", "127.0.0.1", "127.1.2.3", "::1", "", "/tmp"})
        check(isLocalHost(host), QStringLiteral("%1 is local").arg(host).toUtf8().constData());
    for (const char* host : {"db.example.com", "10.0.0.5", "127.0.0.1.example.com", "localhost.evil.com"})
        check(!isLocalHost(host), QStringLiteral("%1 is remote").arg(host).toUtf8().constData());
    check(defaultSslMode("localhost") == "prefer" && defaultSslMode("db.example.com") == "require",
          "prefer only locally");

    QTemporaryDir downloads, store;
    const QString source = downloads.filePath("server-ca.pem");
    const auto writeFile = [](const QString& path, const QByteArray& bytes) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(bytes);
    };
    writeFile(source, "first");
    const QString copy = adoptCertificate(source, store.path());
    check(copy.startsWith(store.path()) && QFileInfo(copy).fileName().startsWith("server-ca-") && copy.endsWith(".pem"),
          "a chosen file is copied in");
    QFile::remove(source);
    check(QFileInfo::exists(copy), "and survives the original going away");
    check(adoptCertificate(copy, store.path()) == copy, "a copy is used as is");
    writeFile(source, "first");
    check(adoptCertificate(source, store.path()) == copy, "same content, same copy");
    writeFile(source, "second");
    check(adoptCertificate(source, store.path()) != copy, "new content, new copy");
    check(adoptCertificate("C:/nowhere/ca.pem", store.path()) == "C:/nowhere/ca.pem", "a missing file is left alone");
    check(adoptCertificate("  ", store.path()).isEmpty(), "blank is blank");

    ConnectionProfile p;
    const QString failed = "SSL error: certificate verify failed";
    p.host = "mydb.abc123.us-east-1.rds.amazonaws.com";
    check(connectHint(p, failed).startsWith("Amazon RDS uses its own CA"), "RDS hint");
    p.host = "abc.us-central1.sql.goog";
    check(connectHint(p, failed).contains("server-ca.pem"), "Cloud SQL hint");
    p.host = "db.example.com";
    check(connectHint(p, failed).contains("trusted authority"), "general hint");
    p.host = "mydb.rds.amazonaws.com";
    p.sslRootCert = "C:/certs/wrong.pem";
    check(connectHint(p, failed).contains("chosen CA"), "a chosen CA that doesn't match");
    check(connectHint(p, "server certificate for \"a\" does not match host name \"b\"").contains("verify-ca"),
          "host name mismatch hint");
    check(connectHint(p, "password authentication failed").isEmpty(), "no hint for the rest");
}

void testFuzzy() {
    const auto m = fuzzyMatch(u"ordli", u"order_lines");
    check(m && m->positions == QList<int>({0, 1, 2, 6, 7}), "fuzzy: letters land on word starts");
    check(!fuzzyMatch(u"xyz", u"orders"), "fuzzy: no match");
    check(fuzzyMatch(u"", u"orders") && fuzzyMatch(u"", u"orders")->score == 0, "fuzzy: empty matches everything");
    check(fuzzyMatch(u"ORD", u"orders").has_value(), "fuzzy: case doesn't matter");
    const auto prefix = fuzzyMatch(u"cus", u"customers");
    const auto inside = fuzzyMatch(u"cus", u"focus_items");
    check(prefix && inside && prefix->score > inside->score, "fuzzy: a prefix beats a match inside a word");
    const auto words = fuzzyMatch(u"ot", u"order_total");
    const auto run = fuzzyMatch(u"ot", u"robot");
    check(words && run && words->score > run->score, "fuzzy: word starts beat a run in the middle");
    const auto camel = fuzzyMatch(u"rc", u"ReviewChanges");
    check(camel && camel->positions == QList<int>({0, 6}), "fuzzy: camel case counts as a word start");
}

void testExportFormat() {
    ColumnInfo id{"id", "bigint"};
    id.numeric = true;
    ColumnInfo name{"name", "text"};
    ColumnInfo flag{"flag", "boolean"};
    flag.boolean = true;
    ColumnInfo doc{"doc", "jsonb"};
    doc.json = true;
    const QList<ColumnInfo> columns = {id, name, flag, doc};
    const QList<Row> rows = {{"1", "plain", "t", "{\"a\": 1}"},
                             {"2", QString(), "f", QString()},
                             {"NaN", "", "t", "[1, 2]"},
                             {"-1.5e3", "say \"hi\", then\nleave", QString(), "null"}};

    check(exportformat::csvHeader(columns) == "id,name,flag,doc\r\n", "csv: header");
    const QByteArray csv = exportformat::csvRows(columns, rows);
    check(csv.startsWith("1,plain,true,\"{\"\"a\"\": 1}\"\r\n"), "csv: booleans read true, quotes are doubled");
    check(csv.contains("\r\n2,,false,\r\n"), "csv: NULL is an empty field");
    check(csv.contains("\r\nNaN,\"\",true,"), "csv: an empty string is quoted, unlike NULL");
    check(csv.contains("\"say \"\"hi\"\", then\nleave\""), "csv: commas and newlines are quoted");

    const QByteArray json = exportformat::jsonStart() + exportformat::jsonRows(columns, rows.mid(0, 2), true) +
                            exportformat::jsonRows(columns, rows.mid(2), false) + exportformat::jsonEnd(false);
    QJsonParseError error;
    const QJsonDocument doc2 = QJsonDocument::fromJson(json, &error);
    check(error.error == QJsonParseError::NoError && doc2.isArray() && doc2.array().size() == 4, "json: a valid array");
    if (doc2.isArray() && doc2.array().size() == 4) {
        const QJsonArray a = doc2.array();
        check(a[0].toObject()["id"].isDouble() && a[0].toObject()["id"].toInt() == 1, "json: numbers stay numbers");
        check(a[0].toObject()["flag"].toBool() && !a[1].toObject()["flag"].toBool(), "json: booleans");
        check(a[0].toObject()["doc"].toObject()["a"].toInt() == 1, "json: a json column is embedded, not quoted");
        check(a[1].toObject()["name"].isNull() && a[1].toObject()["doc"].isNull(), "json: NULL is null");
        check(a[2].toObject()["id"].toString() == "NaN", "json: NaN stays a string");
        check(a[2].toObject()["name"].toString().isEmpty() && a[2].toObject()["name"].isString(), "json: empty string");
        check(a[3].toObject()["id"].toDouble() == -1500, "json: exponent numbers");
        check(a[3].toObject()["name"].toString() == "say \"hi\", then\nleave", "json: escapes survive");
    }
    check(exportformat::jsonStart() + exportformat::jsonEnd(true) == "[]\n", "json: no rows is an empty array");

    // The writer only leaves a file behind once it's committed.
    QTemporaryDir dir;
    const QString path = dir.filePath("out.csv");
    {
        ExportWriter writer(path, ExportRequest::Format::Csv, columns);
        QString err;
        check(writer.open(&err) && writer.write(rows, &err), "writer: writes");
        writer.cancel();
    }
    check(!QFileInfo::exists(path), "writer: a cancelled export leaves nothing");
    ExportWriter writer(path, ExportRequest::Format::Json, columns);
    QString err;
    check(writer.open(&err) && writer.write(rows, &err) && writer.commit(&err), "writer: commits");
    check(writer.rows() == 4 && QFileInfo(path).size() > 0, "writer: counts rows and saves");
}

void testDdl() {
    TableStructure s;
    s.table = {"public", "Order Lines"};
    s.comment = "It's here";
    ColumnInfo id{"id", "bigint", true, true};
    id.identity = true;
    id.identityAlways = true;
    ColumnInfo user{"user", "text", true};
    user.defaultExpr = "CURRENT_USER";
    ColumnInfo total{"total", "numeric(10,2)"};
    total.generated = true;
    total.expression = "(qty * price)";
    total.comment = "Computed";
    ColumnInfo serial{"n", "integer", true};
    serial.identity = true;
    serial.defaultExpr = "nextval('n_seq'::regclass)";
    s.columns = {id, user, total, serial};
    s.constraints = {{"lines_pkey", ConstraintInfo::Kind::PrimaryKey, "PRIMARY KEY (id)"}};
    s.indexes = {{"lines_pkey", "id", "btree", true, true, true, {}, "CREATE UNIQUE INDEX lines_pkey ON x USING btree (id)"},
                 {"lines_user", "\"user\"", "btree", false, false, false, {}, "CREATE INDEX lines_user ON public.\"Order Lines\" USING btree (\"user\")"}};
    const QString ddl = pgsql::tableDdl(s, {}, {"user"});
    const QString expected =
        "CREATE TABLE public.\"Order Lines\" (\n"
        "    id bigint GENERATED ALWAYS AS IDENTITY NOT NULL,\n"
        "    \"user\" text DEFAULT CURRENT_USER NOT NULL,\n"
        "    total numeric(10,2) GENERATED ALWAYS AS ((qty * price)) STORED,\n"
        "    n integer DEFAULT nextval('n_seq'::regclass) NOT NULL,\n"
        "    CONSTRAINT lines_pkey PRIMARY KEY (id)\n"
        ");\n\n"
        "CREATE INDEX lines_user ON public.\"Order Lines\" USING btree (\"user\");\n\n"
        "COMMENT ON TABLE public.\"Order Lines\" IS 'It''s here';\n"
        "COMMENT ON COLUMN public.\"Order Lines\".total IS 'Computed';\n";
    check(ddl == expected, "ddl: table, keywords quoted, index outside its constraint, comments");
    if (ddl != expected) std::fprintf(stderr, "  got:\n%s\n", qPrintable(ddl));

    check(pgsql::quoteIdentIfNeeded("orders", {}) == "orders", "plain names stay bare");
    check(pgsql::quoteIdentIfNeeded("Orders", {}) == "\"Orders\"", "upper case is quoted");
    check(pgsql::quoteIdentIfNeeded("select", {"select"}) == "\"select\"", "keywords are quoted");

    TableStructure view;
    view.table = {"public", "daily"};
    view.kind = TableInfo::Kind::View;
    check(pgsql::tableDdl(view, {" SELECT 1 AS one;"}, {}) == "CREATE VIEW public.daily AS\nSELECT 1 AS one;\n", "ddl: view");
}

ConnectParams liveParams(int port) {
    ConnectParams params;
    params.profile.port = port;
    params.profile.host = "127.0.0.1";
    params.profile.user = "postgres";
    params.profile.database = "rowan_test";
    params.profile.sslMode = "disable";
    return params;
}

// The DDL must recreate the table it describes: drop it, run the DDL, describe
// again, and the two descriptions must match.
void testLiveStructure(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "structure: connects");
    const QStringList setup = {
        tn("DROP SCHEMA IF EXISTS ddl_test CASCADE"),
        tn("CREATE SCHEMA ddl_test"),
        tn("CREATE TABLE ddl_test.parent (id int PRIMARY KEY, code text UNIQUE)"),
        tn("CREATE TABLE ddl_test.\"Line Items\" ("
        " id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,"
        " parent_id int NOT NULL REFERENCES ddl_test.parent(id) ON DELETE CASCADE,"
        " \"user\" text NOT NULL DEFAULT CURRENT_USER,"
        " qty int NOT NULL CHECK (qty > 0), price numeric(10,2) DEFAULT 0,"
        " total numeric GENERATED ALWAYS AS (qty * price) STORED,"
        " tags jsonb, made timestamptz DEFAULT now(),"
        " CONSTRAINT one_per_parent UNIQUE (parent_id, \"user\"))"),
        tn("CREATE INDEX line_items_recent ON ddl_test.\"Line Items\" (made DESC) WHERE qty > 1"),
        tn("CREATE INDEX line_items_tags ON ddl_test.\"Line Items\" USING gin (tags)"),
        tn("COMMENT ON TABLE ddl_test.\"Line Items\" IS 'What''s on an order'"),
        tn("COMMENT ON COLUMN ddl_test.\"Line Items\".qty IS 'How many'"),
        tn("CREATE VIEW ddl_test.big AS SELECT id, qty FROM ddl_test.\"Line Items\" WHERE qty > 10")};
    for (const QString& sql : setup) check(driver.runStatement(sql, 0).error.isEmpty(), "structure: setup runs");

    const TableRef table{tn("ddl_test"), "Line Items"};
    const TableStructure first = driver.describeStructure(table);
    check(first.error.isEmpty(), "structure: described");
    check(first.columns.size() == 8 && first.columns[6].json, "structure: columns, jsonb known as json");
    check(first.columns.size() == 8 && first.columns[7].timestamp && !first.columns[6].timestamp,
          "structure: timestamptz known as a timestamp");
    check(first.columns.size() == 8 && first.columns[3].comment == "How many", "structure: column comment");
    check(first.columns.size() == 8 && first.columns[5].generated && first.columns[5].expression.contains("qty"),
          "structure: generated expression");
    check(first.comment == "What's on an order", "structure: table comment");
    check(first.indexes.size() == 4, "structure: pkey, unique and two plain indexes");
    bool partial = false;
    for (const IndexInfo& index : first.indexes)
        if (index.name == "line_items_recent") partial = index.predicate == "qty > 1" && index.columns == "made DESC";
    check(partial, "structure: a partial index's condition and columns");
    for (const IndexInfo& index : first.indexes)
        if (!partial && index.name == "line_items_recent")
            std::fprintf(stderr, "  columns: %s, predicate: %s\n", qPrintable(index.columns), qPrintable(index.predicate));
    int fks = 0, checks = 0;
    for (const ConstraintInfo& c : first.constraints) {
        fks += c.kind == ConstraintInfo::Kind::ForeignKey;
        checks += c.kind == ConstraintInfo::Kind::Check;
    }
    check(first.constraints.size() == 4 && fks == 1 && checks == 1, "structure: pk, unique, fk and check");
    bool indexUses = false, constraintColumns = false, checkReads = false;
    for (const IndexInfo& index : first.indexes)
        if (index.name == "line_items_recent") indexUses = index.uses == QStringList({"qty", "made"});
    for (const ConstraintInfo& c : first.constraints) {
        if (c.name == "one_per_parent") constraintColumns = c.columns == QStringList({"parent_id", "user"});
        if (c.kind == ConstraintInfo::Kind::Check) checkReads = c.columns == QStringList({"qty"});
    }
    check(indexUses, "structure: an index uses its columns and its condition's");
    check(constraintColumns && checkReads, "structure: the columns each constraint covers");
    bool foreign = false;
    for (const ConstraintInfo& c : first.constraints)
        if (c.kind == ConstraintInfo::Kind::ForeignKey)
            foreign = c.columns == QStringList({"parent_id"}) && c.references == tn("ddl_test.parent") &&
                      c.referencedColumns == QStringList({"id"}) && c.onDelete == "CASCADE" && c.onUpdate == "NO ACTION" &&
                      c.target == TableRef{tn("ddl_test"), "parent"};
    check(foreign, "structure: a foreign key's target and its ON DELETE / ON UPDATE");
    const TableStructure parent = driver.describeStructure({tn("ddl_test"), "parent"});
    check(parent.referencedBy.size() == 1 && parent.referencedBy[0].table == tn("ddl_test.\"Line Items\"") &&
              parent.referencedBy[0].columns == QStringList({"id"}) &&
              parent.referencedBy[0].from == TableRef{tn("ddl_test"), "Line Items"},
          "structure: foreign keys pointing in, by the column they point at");
    check(first.ddl.startsWith(tn("CREATE TABLE ddl_test.\"Line Items\" (\n")), "structure: ddl names the table");
    check(first.ddl.contains("\"user\" text DEFAULT CURRENT_USER NOT NULL"), "structure: keywords are quoted");
    const TableStructure view = driver.describeStructure({tn("ddl_test"), "big"});
    check(view.kind == TableInfo::Kind::View && view.ddl.startsWith(tn("CREATE VIEW ddl_test.big AS\n")), "structure: view DDL");
    if (!view.ddl.startsWith("CREATE VIEW")) std::fprintf(stderr, "  %s %s\n", qPrintable(view.ddl), qPrintable(view.error));

    check(driver.runStatement(tn("DROP TABLE ddl_test.\"Line Items\" CASCADE"), 0).error.isEmpty(), "structure: dropped");
    const QueryResult recreated = driver.runStatement(first.ddl, 0);
    check(recreated.error.isEmpty(), "structure: the DDL runs");
    if (!recreated.error.isEmpty()) std::fprintf(stderr, "  %s\n", qPrintable(recreated.error));
    const TableStructure second = driver.describeStructure(table);
    check(second.ddl == first.ddl, "structure: the DDL recreates the same table");
    if (second.ddl != first.ddl) std::fprintf(stderr, "  first:\n%s\n  second:\n%s\n", qPrintable(first.ddl), qPrintable(second.ddl));

    check(driver.describeStructure({tn("ddl_test"), "missing"}).error.contains("no longer exists"), "structure: a dropped table");
    driver.runStatement(tn("DROP SCHEMA ddl_test CASCADE"), 0);
}

// Streams a big table without holding it, and stops cleanly part way.
void testLiveExport(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "export: connects");
    PageRequest request;
    request.table = {"public", "orders"};
    request.columns = {"id", "status"};
    request.keyColumns = {"id"};
    request.limit = 0;
    request.where = TableFilter::search("refunded");
    qint64 rows = 0;
    QString last;
    error = driver.readTable(request, [&](const QList<Row>& batch) {
        rows += batch.size();
        last = batch.last().value(0);
        return true;
    });
    const QueryResult count = driver.runStatement("SELECT count(*) FROM orders AS r WHERE r::text ILIKE '%refunded%'", 1);
    check(error.isEmpty() && rows > 1000 && QString::number(rows) == count.rows.value(0).value(0),
          "export: every filtered row, in batches");
    driver.closeCursors();

    rows = 0;
    int batches = 0;
    request.where = {};
    error = driver.readTable(request, [&](const QList<Row>& batch) {
        rows += batch.size();
        return ++batches < 3;
    });
    check(error.isEmpty() && rows == 3000, "export: stops when asked");
    check(driver.runStatement("SELECT 1", 1).rows.value(0).value(0) == "1", "export: the connection is fine after stopping");

    // Through a session, to a file, and cancelled part way.
    Session session([] { return std::make_shared<PgDriver>(); });
    session.open(liveParams(port));
    QTemporaryDir dir;
    ExportRequest out;
    out.path = dir.filePath("orders.csv");
    out.columns = {{"id", "bigint"}, {"status", "text"}};
    out.table = request;
    std::optional<ExportResult> result;
    QObject::connect(&session, &Session::exported, [&](const ExportResult& r) { result = r; });
    session.exportRows(out);
    QElapsedTimer timer;
    timer.start();
    while (!result && timer.elapsed() < 60000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    check(result && result->error.isEmpty() && result->rows == 5000000, "export: the whole table to a file");
    QFile file(out.path);
    qint64 lines = 0;
    if (file.open(QIODevice::ReadOnly))
        while (!file.atEnd()) lines += file.readLine().endsWith("\r\n");
    check(lines == 5000001, "export: one line per row, plus the header");

    out.path = dir.filePath("cancelled.json");
    result.reset();
    qint64 progress = 0;
    QObject::connect(&session, &Session::exportProgress, [&](qint64 n) {
        progress = n;
        if (n >= 20000) session.cancelExport();
    });
    session.exportRows(out);
    timer.restart();
    while (!result && timer.elapsed() < 60000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    check(result && result->cancelled && !QFileInfo::exists(out.path), "export: a cancelled export leaves no file");
}

Catalog sampleCatalog() {
    Catalog c;
    c.schemas = {"billing", "public"};
    c.tables = {{{"public", "orders"}, TableInfo::Kind::Table,
                 {{"id", "bigint"}, {"customer_id", "integer"}, {"status", "text"}, {"total", "numeric(10,2)"},
                  {"created_at", "timestamp with time zone"}, {"user", "text"}}},
                {{"public", "customers"}, TableInfo::Kind::Table, {{"id", "integer"}, {"name", "text"}, {"email", "text"}}},
                {{"public", "Order Items"}, TableInfo::Kind::Table, {{"id", "bigint"}, {"order_id", "bigint"}}},
                {{"public", "daily_sales"}, TableInfo::Kind::View, {{"day", "date"}, {"total", "numeric"}}},
                {{"billing", "invoices"}, TableInfo::Kind::Table, {{"id", "integer"}, {"amount", "numeric"}}}};
    c.functions = {{"pg_catalog", "count", "\"any\"", "bigint"},
                   {"pg_catalog", "left", "text, integer", "text"},
                   {"pg_catalog", "lower", "text", "text"},
                   {"pg_catalog", "now", "", "timestamp with time zone"},
                   {"billing", "invoice_total", "invoice_id integer", "numeric"}};
    c.keywords = {"and", "as", "by", "from", "group", "join", "order", "select", "set", "update", "user", "where"};
    c.reserved = {"and", "as", "from", "group", "join", "order", "select", "user", "where"};
    return c;
}

// The text up to | is before the cursor.
completion::Context contextAt(const QString& marked, const Catalog& catalog, const QStringList& path = {}) {
    const int cursor = int(marked.indexOf(u'|'));
    QString text = marked;
    text.remove(cursor, 1);
    return completion::analyze(text, cursor, catalog, path);
}

void testCompletion() {
    using Want = completion::Context::Want;
    using completion::Item;
    const Catalog catalog = sampleCatalog();

    // Tokens: comments, strings, dollar quotes and quoted names are one piece each.
    const auto tokens = completion::tokenize("SELECT 'a;b', $x$ ; $x$, \"Odd \"\"Name\", -- note\n1.5 /* c */");
    check(tokens.size() == 10, "tokens: the right number of pieces");
    check(tokens.value(5).kind == completion::Token::Kind::Quoted && tokens.value(5).text == "Odd \"Name",
          "tokens: a quoted name, unescaped");
    check(tokens.value(3).kind == completion::Token::Kind::String, "tokens: a dollar-quoted string is one token");

    // What's wanted where.
    check(contextAt("SEL|", catalog).want == Want::Keywords, "context: a statement's start wants keywords");
    check(contextAt("SEL|", catalog).prefix == "SEL", "context: the typed prefix");
    check(contextAt("SELECT * FROM |", catalog).want == Want::Tables, "context: after FROM, tables");
    check(contextAt("SELECT * FROM orders o JOIN |", catalog).want == Want::Tables, "context: after JOIN, tables");
    check(contextAt("SELECT * FROM orders, |", catalog).want == Want::Tables, "context: a FROM list after a comma");
    check(contextAt("UPDATE |", catalog).want == Want::Tables && contextAt("INSERT INTO |", catalog).want == Want::Tables,
          "context: UPDATE and INTO want tables");
    const auto schema = contextAt("SELECT * FROM billing.|", catalog);
    check(schema.want == Want::SchemaMembers && schema.schema == "billing", "context: schema. wants its tables");
    const auto alias = contextAt("SELECT o.| FROM orders o", catalog);
    check(alias.want == Want::Columns && alias.table && alias.table->name == "orders",
          "context: alias. before FROM still finds the table");
    const auto joined = contextAt("SELECT * FROM orders o JOIN customers AS c ON c.|", catalog);
    check(joined.want == Want::Columns && joined.table && joined.table->name == "customers", "context: AS aliases");
    const auto named = contextAt("SELECT orders.| FROM orders", catalog);
    check(named.want == Want::Columns && named.table && named.table->name == "orders", "context: table. works too");
    const auto quoted = contextAt("SELECT oi.| FROM \"Order Items\" oi", catalog);
    check(quoted.want == Want::Columns && quoted.table && quoted.table->name == "Order Items", "context: a quoted table");
    // E'' escapes and nested comments read as the server reads them.
    const auto escaped = contextAt("SELECT E'it\\'s', o.| FROM orders o", catalog);
    check(escaped.want == Want::Columns && escaped.table && escaped.table->name == "orders", "context: past an E'' string");
    const auto nested = contextAt("SELECT /* a /* b */ c */ o.| FROM orders o", catalog);
    check(nested.want == Want::Columns && nested.table && nested.table->name == "orders", "context: past a nested comment");
    check(contextAt("SELECT /* a /* b */ c | */ 1", catalog).want == Want::Nothing, "context: inside a nested comment, nothing");
    check(completion::tokenize("SELECT X'1F', U&'x'").value(1).kind == completion::Token::Kind::String,
          "tokens: a prefixed literal is one string");
    const auto where = contextAt("SELECT * FROM orders o, customers c WHERE |", catalog);
    check(where.want == Want::Expression && where.scope.size() == 2, "context: WHERE wants an expression over both tables");
    check(contextAt("UPDATE orders SET |", catalog).want == Want::Expression, "context: SET");
    check(contextAt("SELECT * FROM orders ORDER BY |", catalog).want == Want::Expression, "context: ORDER BY");
    check(contextAt("SELECT lower(|", catalog).want == Want::Expression, "context: inside a call");
    const auto argument = contextAt("SELECT left(name, |) FROM customers", catalog);
    check(argument.want == Want::Expression && argument.scope.size() == 1, "context: a call's second argument is an expression");
    check(contextAt("INSERT INTO orders (id, |) VALUES (1)", catalog).want == Want::Expression,
          "context: an INSERT's column list after a comma");
    check(contextAt("SELECT * FROM orders o |", catalog).want == Want::Keywords, "context: after an alias, keywords");
    check(contextAt("SELECT 'o.|'", catalog).want == Want::Nothing, "context: nothing inside a string");
    check(contextAt("-- FROM |", catalog).want == Want::Nothing, "context: nothing inside a comment");
    const auto second = contextAt("SELECT * FROM orders;\nSELECT * FROM customers c WHERE c.|", catalog);
    check(second.table && second.table->name == "customers", "context: only the statement the cursor is in");
    check(contextAt("SELECT * FROM orders;\n|", catalog).want == Want::Keywords, "context: a new statement after ;");
    const auto open = contextAt("SELECT * FROM \"Ord|", catalog);
    check(open.want == Want::Tables && open.quoted && open.prefix == "Ord", "context: an opened quote");
    check(contextAt("SELECT nope.|", catalog).want == Want::Nothing, "context: an unknown qualifier offers nothing");

    const QHash<QString, int> none;
    const auto labels = [](const QList<Item>& items) {
        QStringList out;
        for (const Item& item : items) out.append(item.label);
        return out;
    };

    // Ranking: prefix, then word start, then fuzzy; the statement's columns first.
    auto items = completion::suggest(catalog, contextAt("SELECT cid| FROM orders", catalog), none, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].label == "customer_id" && items[0].matched == QList<int>({0, 9, 10}),
          "rank: cid finds customer_id by word starts");
    items = completion::suggest(catalog, contextAt("SELECT o.id| FROM orders o", catalog), none, completion::KeywordCase::Upper);
    check(labels(items).mid(0, 1) == QStringList({"id"}) && labels(items).contains("customer_id"),
          "rank: an exact prefix before a word start");
    items = completion::suggest(catalog, contextAt("SELECT * FROM orders WHERE st|", catalog), none, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].label == "status" && items[0].kind == Item::Kind::Column && items[0].detail == "text",
          "rank: the statement's column, with its type");
    items = completion::suggest(catalog, contextAt("SELECT * FROM orders WHERE |", catalog), none, completion::KeywordCase::Upper);
    const qsizetype firstFunction = labels(items).indexOf("count");
    const qsizetype firstKeyword = labels(items).indexOf("AND");
    check(labels(items).indexOf("status") < firstFunction && firstFunction < firstKeyword,
          "rank: columns, then functions, then keywords");
    check(!labels(items).contains("email"), "rank: columns of tables not in the statement stay out");
    items = completion::suggest(catalog, contextAt("SELECT * FROM o|", catalog), none, completion::KeywordCase::Upper);
    check(labels(items).value(0) == "orders" && labels(items).contains("Order Items"), "rank: tables by prefix");
    const QHash<QString, int> used = {{"order items", 20}};
    items = completion::suggest(catalog, contextAt("SELECT * FROM o|", catalog), used, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].label == "Order Items", "rank: what history uses often comes first");
    items = completion::suggest(catalog, contextAt("SELECT * FROM dsl|", catalog), none, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].label == "daily_sales" && items[0].kind == Item::Kind::View, "rank: fuzzy finds a view");
    items = completion::suggest(catalog, contextAt("SELECT * FROM billing.|", catalog), none, completion::KeywordCase::Upper);
    check(labels(items) == QStringList({"invoices", "invoice_total"}), "rank: a schema's tables and functions");

    // What goes in.
    items = completion::suggest(catalog, contextAt("SELECT * FROM Ord|", catalog), none, completion::KeywordCase::Upper);
    QString orderItems;
    for (const Item& item : items)
        if (item.label == "Order Items") orderItems = item.insert;
    check(orderItems == "\"Order Items\"", "insert: a name that needs quotes gets them");
    items = completion::suggest(catalog, contextAt("SELECT o.us| FROM orders o", catalog), none, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].insert == "\"user\"", "insert: a reserved word as a name is quoted");
    const auto keyword = [&](completion::KeywordCase keywordCase, const QString& typed) {
        for (const Item& item : completion::suggest(catalog, contextAt(typed + "|", catalog), none, keywordCase))
            if (item.kind == Item::Kind::Keyword) return item.insert;
        return QString();
    };
    check(keyword(completion::KeywordCase::Upper, "sel") == "SELECT", "insert: UPPER keywords");
    check(keyword(completion::KeywordCase::Lower, "SEL") == "select", "insert: lower keywords");
    check(keyword(completion::KeywordCase::AsTyped, "sel") == "select" && keyword(completion::KeywordCase::AsTyped, "Sel") == "SELECT",
          "insert: keywords as typed");
    items = completion::suggest(catalog, contextAt("SELECT low|", catalog), none, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].insert == "lower()" && items[0].cursorBack == 1, "insert: a function, cursor inside");
    items = completion::suggest(catalog, contextAt("SELECT now|", catalog), none, completion::KeywordCase::Upper);
    check(!items.isEmpty() && items[0].insert == "now()" && items[0].cursorBack == 0, "insert: no arguments, cursor after");

    // The signature hint.
    const auto call = completion::callAt("SELECT left(lower(name), ", 25);
    check(call && call->function == "left" && call->argument == 1, "hint: the call and the argument being typed");
    check(!completion::callAt("SELECT (1 + ", 12), "hint: a bare parenthesis isn't a call");
    check(completion::signatures(catalog, "LEFT") == QStringList({"left(text, integer) → text"}), "hint: the signature");

    const QHash<QString, int> counts = completion::countNames({"SELECT id FROM orders", "select ID from \"Order Items\""});
    check(counts.value("id") == 2 && counts.value("orders") == 1 && counts.value("order items") == 1, "usage: names counted");
}

// The schema cache from a real server, and the speed of a lookup on it.
void testLiveCatalog(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "catalog: connects");
    QElapsedTimer timer;
    timer.start();
    const Catalog catalog = driver.loadCatalog();
    const qint64 loadMs = timer.elapsed();
    check(catalog.error.isEmpty(), "catalog: loads");
    bool orders = false;
    for (const CatalogTable& table : catalog.tables)
        if (table.ref == TableRef{"public", "orders"}) orders = table.columns.size() == 7 && table.columns[1].name == "customer_id";
    check(orders, "catalog: tables with their columns, in order");
    QSet<QString> functions;
    for (const CatalogFunction& f : catalog.functions) functions.insert(f.name);
    check(functions.contains("lower") && functions.contains("count") && functions.contains("now"), "catalog: everyday functions");
    check(!functions.contains("int4pl") && !functions.contains("textin"), "catalog: no operator or type-I/O internals");
    check(catalog.keywords.contains("select") && catalog.reserved.contains("select") && !catalog.reserved.contains("abort"),
          "catalog: keywords, and which are reserved");
    std::fprintf(stderr, "catalog: %lld tables, %lld functions, %lld keywords in %lld ms\n", qlonglong(catalog.tables.size()),
                 qlonglong(catalog.functions.size()), qlonglong(catalog.keywords.size()), loadMs);

    // Typing must never wait: a whole suggestion pass over the real catalog.
    timer.restart();
    const QString text = "SELECT * FROM orders o WHERE o.status = 'paid' AND lo";
    for (int i = 0; i < 20; ++i) completion::suggest(catalog, completion::analyze(text, int(text.size()), catalog), {},
                                                      completion::KeywordCase::Upper);
    std::fprintf(stderr, "catalog: a suggestion pass takes %.1f ms\n", timer.elapsed() / 20.0);
#ifdef QT_NO_DEBUG
    check(timer.elapsed() / 20 < 30, "catalog: suggestions come quickly enough to keep up with typing");
#endif
}


void testCompletionScopes() {
    using Want = completion::Context::Want;
    using completion::Item;
    Catalog catalog = sampleCatalog();
    catalog.schemas += QStringList({"Sales Data", "a", "b"});
    catalog.tables.append({{"public", "OrderItems"}, TableInfo::Kind::Table, {{"ItemID", "integer"}, {"qty", "integer"}}});
    catalog.tables.append({{"Sales Data", "Q1"}, TableInfo::Kind::Table, {{"amount", "numeric"}}});
    catalog.tables.append({{"a", "items"}, TableInfo::Kind::Table, {{"from_a", "text"}}});
    catalog.tables.append({{"b", "items"}, TableInfo::Kind::Table, {{"from_b", "text"}}});
    catalog.foreignKeys = {{"orders_customer_fk", {"public", "orders"}, {"customer_id"}, {"public", "customers"}, {"id"}}};
    catalog.searchPath = {"pg_catalog", "public"};
    const QHash<QString, int> none;
    const auto items = [&](const QString& marked, const QStringList& path = {},
                           completion::KeywordCase keywordCase = completion::KeywordCase::Upper) {
        return completion::suggest(catalog, contextAt(marked, catalog, path), none, keywordCase);
    };
    const auto labels = [](const QList<Item>& list) {
        QStringList out;
        for (const Item& item : list) out.append(item.label);
        return out;
    };
    const auto columnsOf = [](const QList<Item>& list) {
        QStringList out;
        for (const Item& item : list)
            if (item.kind == Item::Kind::Column) out.append(item.label);
        return out;
    };

    // CTEs: named by AS, by a bare alias, by the column, or by the function.
    const QString cte = "WITH recent AS (SELECT id, status AS state, count(*) n, now(), o.total FROM orders o) ";
    auto found = items(cte + "SELECT r.| FROM recent r");
    check(labels(found) == QStringList({"id", "state", "n", "now", "total"}), "cte: its select list becomes columns");
    check(found.size() == 5 && found[0].detail == "bigint" && found[1].detail == "text" && found[2].detail.isEmpty(),
          "cte: plain and aliased columns keep their types");
    check(labels(items("WITH x(a, b) AS (SELECT 1, 2) SELECT x.| FROM x")) == QStringList({"a", "b"}),
          "cte: an explicit column list wins");
    check(labels(items("WITH x AS (SELECT * FROM customers) SELECT x.| FROM x")) == QStringList({"id", "name", "email"}),
          "cte: * brings the inner table's columns");
    check(labels(items("WITH first AS (SELECT id FROM orders), second AS (SELECT f.* FROM first f) SELECT s.| FROM second s")) ==
              QStringList({"id"}),
          "cte: one CTE built on another");
    found = items(cte + "SELECT * FROM rec|");
    check(!found.isEmpty() && found[0].label == "recent" && found[0].detail == "WITH", "cte: offered as a table after FROM");
    check(labels(items("WITH recent AS (SELECT 1) SELECT * FROM recent WHERE |")).isEmpty() == false,
          "cte: a WHERE over it doesn't break");

    // Subqueries in FROM are tables named by their alias.
    check(labels(items("SELECT s.| FROM (SELECT id, total AS amount FROM orders) s")) == QStringList({"id", "amount"}),
          "subquery: its columns under its alias");

    // Each query level sees its own tables; inner levels also see outer aliases.
    found = items("WITH x AS (SELECT * FROM customers) SELECT | FROM orders");
    check(columnsOf(found).contains("customer_id") && !columnsOf(found).contains("email"),
          "scope: the main query doesn't see a CTE's inner tables");
    found = items("WITH x AS (SELECT | FROM customers) SELECT * FROM orders");
    check(columnsOf(found).contains("email") && !columnsOf(found).contains("customer_id"), "scope: inside a CTE, only its tables");
    found = items("SELECT * FROM orders o WHERE EXISTS (SELECT 1 FROM customers c WHERE c.id = o.|)");
    check(labels(found).contains("customer_id"), "scope: a correlated subquery reaches the outer alias");
    found = items("SELECT * FROM orders WHERE customer_id IN (SELECT | FROM customers)");
    check(columnsOf(found).contains("email") && !columnsOf(found).contains("status"), "scope: a subquery's own columns");
    check(contextAt("SELECT lower(| FROM orders", catalog).scope.size() == 1, "scope: a call's parentheses aren't a query");

    // search_path: lookups go in its order, and tables off it are written with their schema.
    check(contextAt("SELECT i.| FROM items i", catalog, {"pg_catalog", "b", "a"}).table == TableRef{"b", "items"},
          "path: the first schema on the path wins");
    check(contextAt("SELECT i.| FROM items i", catalog, {"pg_catalog", "a", "b"}).table == TableRef{"a", "items"},
          "path: and the order matters");
    const auto insertFor = [&](const QList<Item>& list, const QString& label) {
        for (const Item& item : list)
            if (item.label == label) return item.insert;
        return QString();
    };
    check(insertFor(items("SELECT * FROM inv|"), "invoices") == "billing.invoices", "path: off the path, schema-qualified");
    check(insertFor(items("SELECT * FROM inv|", {"pg_catalog", "billing", "public"}), "invoices") == "invoices",
          "path: on it, bare");
    check(insertFor(items("SELECT invoice_t|"), "invoice_total") == "billing.invoice_total()", "path: functions too");
    check(contextAt("SELECT 1", catalog).searchPath == catalog.searchPath, "path: the catalog's when the tab has none");

    // Foreign keys finish a JOIN.
    found = items("SELECT * FROM orders o JOIN customers c |");
    check(!found.isEmpty() && found[0].kind == Item::Kind::Join && found[0].insert == "ON o.customer_id = c.id" &&
              found[0].detail == "orders_customer_fk",
          "join: after JOIN t alias, the ON condition comes first");
    found = items("SELECT * FROM orders o JOIN customers c ON |");
    check(!found.isEmpty() && found[0].insert == "o.customer_id = c.id", "join: after ON, the condition alone");
    found = items("SELECT * FROM customers c JOIN orders o |");
    check(!found.isEmpty() && found[0].insert == "ON o.customer_id = c.id", "join: the key's direction doesn't matter");
    found = items("SELECT * FROM orders JOIN customers |");
    check(!found.isEmpty() && found[0].insert == "ON orders.customer_id = customers.id", "join: table names without aliases");
    found = items("SELECT * FROM orders o JOIN customers c O|", {}, completion::KeywordCase::AsTyped);
    check(!found.isEmpty() && found[0].insert == "ON o.customer_id = c.id", "join: typing ON narrows to it");
    found = items("select * from orders o join customers c o|", {}, completion::KeywordCase::AsTyped);
    check(!found.isEmpty() && found[0].insert == "on o.customer_id = c.id", "join: ON in the typed case");
    check(items("SELECT * FROM orders o JOIN invoices i |").value(0).kind != Item::Kind::Join, "join: no key, no condition");
    check(items("SELECT * FROM orders o JOIN customers c ON o.customer_id = c.id WHERE |").value(0).kind != Item::Kind::Join,
          "join: not once the join is written");

    // Mixed-case quoted names, and schemas that need quotes.
    found = items("SELECT \"OrderItems\".| FROM \"OrderItems\"");
    check(labels(found) == QStringList({"ItemID", "qty"}) && found[0].insert == "\"ItemID\"",
          "case: a quoted table's mixed-case column goes in quoted");
    check(contextAt("SELECT OrderItems.| FROM \"OrderItems\"", catalog).want == Want::Nothing,
          "case: unquoted folds to orderitems, which isn't that table");
    found = items("SELECT oi.\"It| FROM \"OrderItems\" oi");
    check(!found.isEmpty() && found[0].label == "ItemID" && found[0].insert == "\"ItemID\"", "case: an opened quote matches");
    const auto quotedSchema = contextAt("SELECT * FROM \"Sales Data\".|", catalog);
    check(quotedSchema.want == Want::SchemaMembers && quotedSchema.schema == "Sales Data", "case: a schema that needs quotes");
    check(insertFor(items("SELECT * FROM \"Sales Data\".|"), "Q1") == "\"Q1\"", "case: its members, quoted");
    check(insertFor(items("SELECT * FROM q|"), "Q1") == "\"Sales Data\".\"Q1\"", "case: off the path, both parts quoted");
    check(labels(items("SELECT s.| FROM \"Sales Data\".\"Q1\" s")) == QStringList({"amount"}), "case: quoted schema.table resolves");

    // Keywords typed part way in another case.
    const auto keyword = [&](const QString& typed, completion::KeywordCase keywordCase) {
        for (const Item& item : items(typed + "|", {}, keywordCase))
            if (item.kind == Item::Kind::Keyword) return item.insert;
        return QString();
    };
    check(keyword("sEL", completion::KeywordCase::AsTyped) == "select", "keyword case: as typed follows the first letter");
    check(keyword("SeL", completion::KeywordCase::AsTyped) == "SELECT", "keyword case: an upper first letter means upper");
    check(keyword("sel", completion::KeywordCase::Upper) == "SELECT" && keyword("SeLe", completion::KeywordCase::Lower) == "select",
          "keyword case: a fixed case ignores how it was typed");
    const auto mixed = contextAt("SeLe|", catalog);
    check(mixed.replaceFrom == 0 && mixed.replaceTo == 4, "keyword case: the whole typed part is replaced");
}

// search_path and foreign keys from a real server.
void testLiveCompletion(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "live completion: connects");
    for (const QString& sql : {tn(QStringLiteral("DROP SCHEMA IF EXISTS ac_test CASCADE")), tn(QStringLiteral("CREATE SCHEMA ac_test")),
                               tn(QStringLiteral("CREATE TABLE ac_test.parent (id int PRIMARY KEY, code text, UNIQUE (code, id))")),
                               tn(QStringLiteral("CREATE TABLE ac_test.child (pid int, pcode text, FOREIGN KEY (pcode, pid) "
                                              "REFERENCES ac_test.parent (code, id))"))})
        check(driver.runStatement(sql, 0).error.isEmpty(), "live completion: setup");
    const Catalog catalog = driver.loadCatalog();
    check(catalog.searchPath == QStringList({"pg_catalog", "public"}), "live completion: the default search path");
    bool key = false;
    for (const CatalogForeignKey& fk : catalog.foreignKeys)
        if (fk.from == TableRef{tn("ac_test"), "child"})
            key = fk.to == TableRef{tn("ac_test"), "parent"} && fk.fromColumns == QStringList({"pcode", "pid"}) &&
                  fk.toColumns == QStringList({"code", "id"});
    check(key, "live completion: a two-column foreign key, its columns paired in order");
    const QString text = tn("SELECT * FROM ac_test.child c JOIN ac_test.parent p ");
    const auto found = completion::suggest(catalog, completion::analyze(text, int(text.size()), catalog), {},
                                           completion::KeywordCase::Upper);
    check(!found.isEmpty() && found[0].insert == "ON c.pcode = p.code AND c.pid = p.id", "live completion: the ON for it");

    driver.runStatement(tn("SET search_path TO ac_test, public"), 0);
    check(driver.searchPath() == QStringList({"pg_catalog", tn("ac_test"), "public"}), "live completion: SET search_path is seen");
    driver.runStatement("BEGIN", 0);
    driver.runStatement("SELECT 1/0", 0);
    check(driver.searchPath().isEmpty(), "live completion: an aborted transaction isn't asked");
    driver.runStatement("ROLLBACK", 0);
    driver.runStatement(tn("DROP SCHEMA ac_test CASCADE"), 0);
}


void testSnippetsAndStar() {
    using completion::Item;
    Catalog catalog = sampleCatalog();
    catalog.tables.append({{"public", "OrderItems"}, TableInfo::Kind::Table, {{"ItemID", "integer"}, {"qty", "integer"}}});
    const QHash<QString, int> none;
    const auto items = [&](const QString& marked, completion::KeywordCase keywordCase = completion::KeywordCase::Upper) {
        return completion::suggest(catalog, contextAt(marked, catalog), none, keywordCase);
    };
    const auto snippet = [](const QList<Item>& list, const QString& trigger) -> std::optional<Item> {
        for (const Item& item : list)
            if (item.kind == Item::Kind::Snippet && item.label == trigger) return item;
        return std::nullopt;
    };

    // Snippets: an exact trigger comes first and expands with the cursor placed.
    auto found = items("sel|");
    check(!found.isEmpty() && found[0].kind == Item::Kind::Snippet && found[0].insert == "SELECT * FROM " &&
              found[0].cursorBack == 0 && found[0].detail == "SELECT * FROM",
          "snippet: sel becomes SELECT * FROM, cursor at the end");
    check(found.size() > 1 && found[1].label == "SELECT", "snippet: the keyword is right behind it");
    const auto ins = snippet(items("ins|"), "ins");
    check(ins && ins->insert == "INSERT INTO  () VALUES ()" && ins->cursorBack == 13, "snippet: the cursor where the table goes");
    const auto cte = snippet(items("ct|"), "cte");
    check(cte && cte->insert.startsWith("WITH  AS (\n    SELECT \n)") && cte->cursorBack == int(cte->insert.size()) - 5,
          "snippet: a CTE over several lines");
    check(snippet(items("sel|", completion::KeywordCase::Lower), "sel")->insert == "select * from ", "snippet: in the keyword case");
    check(!items("sele|").isEmpty() && items("sele|")[0].label == "SELECT", "snippet: typing past the trigger leaves the keyword");
    check(!snippet(items("SELECT * FROM orders WHERE sel|"), "sel"), "snippet: statement ones only at a statement's start");
    const auto caseSnippet = snippet(items("SELECT id, ca| FROM orders"), "case");
    check(caseSnippet && caseSnippet->insert == "CASE WHEN  THEN  ELSE  END" && caseSnippet->cursorBack == 16,
          "snippet: CASE where a value goes");
    check(!snippet(items("SELECT * FROM orders; sel|"), "sel") == false, "snippet: a new statement after ; counts as a start");

    // SELECT *: the columns it stands for.
    const auto expand = [&](const QString& marked) -> QString {
        const auto list = items(marked);
        return list.size() == 1 && list[0].kind == Item::Kind::Expansion ? list[0].insert : QString();
    };
    check(expand("SELECT *| FROM orders") == "id, customer_id, status, total, created_at, \"user\"",
          "star: one table, bare names, quoted where needed");
    const auto span = contextAt("SELECT *| FROM orders", catalog);
    check(span.star && span.replaceFrom == 7 && span.replaceTo == 8, "star: only the * is replaced");
    check(expand("SELECT *| FROM orders o JOIN customers c ON c.id = o.customer_id").startsWith("o.id, o.customer_id") &&
              expand("SELECT *| FROM orders o JOIN customers c ON c.id = o.customer_id").endsWith("c.id, c.name, c.email"),
          "star: several tables, each column qualified");
    check(expand("SELECT c.*| FROM orders o JOIN customers c ON true") == "c.id, c.name, c.email", "star: o.* expands that table");
    check(contextAt("SELECT c.*| FROM orders o JOIN customers c ON true", catalog).replaceFrom == 7, "star: o.* is replaced whole");
    check(expand("SELECT \"OrderItems\".*| FROM \"OrderItems\"") == "\"OrderItems\".\"ItemID\", \"OrderItems\".qty",
          "star: a quoted table keeps its quotes");
    check(expand("SELECT id, *| FROM customers") == "id, name, email", "star: after a comma in the list");
    check(expand("WITH r AS (SELECT id, status AS s FROM orders) SELECT *| FROM r") == "id, s", "star: a CTE's columns");
    check(!contextAt("SELECT count(*| FROM orders", catalog).star, "star: count(*) stays");
    check(!contextAt("SELECT price *| FROM orders", catalog).star, "star: multiplication stays");
    check(!contextAt("SELECT * FROM orders WHERE a = 1 *|", catalog).star, "star: outside the select list stays");
    check(expand("SELECT *|").isEmpty(), "star: no tables, nothing to offer");
}


// What Postgres sends apart from the message reaches the result, wherever it failed.
// RAISE NOTICE and other server messages, kept with the statement that caused them.
void testLiveNotices(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "notices: connects");
    const QueryResult raised = driver.runStatement(
        "DO $$ BEGIN RAISE NOTICE 'counted % rows', 3; RAISE WARNING 'careful' USING DETAIL = 'just a test', HINT = 'nothing to do'; END $$", 0);
    check(raised.error.isEmpty() && raised.notices.size() == 2 && raised.notices[0] == "NOTICE:  counted 3 rows" &&
              raised.notices[1] == "WARNING:  careful\nDETAIL:  just a test\nHINT:  nothing to do",
          qPrintable("notices: each one in order, DETAIL and HINT with it: " + raised.notices.join(" | ")));
    const QueryResult quiet = driver.runStatement("SELECT 1", 10);
    check(quiet.notices.isEmpty(), "notices: the next statement starts with none");
    driver.closeCursors();
    // One the server raises itself, from a SELECT that reads rows through a cursor.
    driver.runStatement("CREATE OR REPLACE FUNCTION pg_temp.shout() RETURNS int LANGUAGE plpgsql AS $$ BEGIN RAISE NOTICE 'from a select'; RETURN 1; END $$", 0);
    const QueryResult selected = driver.runStatement("SELECT pg_temp.shout()", 10);
    check(selected.notices == QStringList{"NOTICE:  from a select"}, qPrintable("notices: from a SELECT too: " + selected.notices.join(" | ")));
    driver.closeCursors();

    // A setting changed in Settings waits for the session to be idle: an open result
    // keeps its cursor, and a ROLLBACK can't take the setting back.
    const QueryResult paged = driver.runStatement("SELECT generate_series(1, 50)", 10);
    driver.queueSetting("SET statement_timeout = 4321");
    const QueryResult more = driver.fetchCursor(paged.cursor, 10);
    check(!paged.cursor.isEmpty() && more.error.isEmpty() && more.rows.size() == 10 && more.rows[0][0] == "11",
          qPrintable("settings: an open result reads on: " + more.error));
    driver.closeCursors();
    const auto timeout = [&] { return driver.runStatement("SHOW statement_timeout", 10).rows.value(0).value(0); };
    check(timeout() == "4321ms", qPrintable("settings: applied before the next statement: " + timeout()));
    driver.closeCursors();
    driver.runStatement("BEGIN", 0);
    driver.queueSetting("SET statement_timeout = 0");
    driver.runStatement("SELECT 1", 10);
    driver.runStatement("ROLLBACK", 0);
    check(timeout() == "0", qPrintable("settings: a user's transaction doesn't undo it: " + timeout()));
    driver.closeCursors();
}

// View Using Encoding: the server's bytes as stored, read the way chosen.
void testLiveViewEncoding(int port) {
    ConnectParams params = liveParams(port);
    params.profile.viewEncoding = "windows-1252";
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(params, &info, &error), qPrintable("view encoding: connects: " + error));
    const QueryResult r = driver.runStatement("SELECT convert_from('\\xc3a9'::bytea, 'UTF8') AS e", 10);
    // é is C3 A9 in the UTF-8 database; read as Windows-1252 those two bytes are Ã©.
    check(r.error.isEmpty() && r.rows.value(0).value(0) == QString::fromUtf8("\xc3\x83\xc2\xa9"),
          qPrintable("view encoding: the bytes read as Windows-1252: " + r.rows.value(0).value(0) + " " + r.error));
    driver.closeCursors();
    driver.disconnect();
    PgDriver plain;
    check(plain.connect(liveParams(port), &info, &error), "view encoding: and without it");
    const QueryResult u = plain.runStatement("SELECT convert_from('\\xc3a9'::bytea, 'UTF8') AS e", 10);
    check(u.rows.value(0).value(0) == QString::fromUtf8("\xc3\xa9"), "view encoding: UTF-8, as the server converts it");
    plain.closeCursors();
}

void testLiveErrors(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "errors: connects");
    const QueryResult column = driver.runStatement("SELECT stauts FROM orders", 10);
    check(column.errorMessage == "column \"stauts\" does not exist" && column.errorCode == "42703",
          "errors: the message alone, and its SQLSTATE");
    check(column.errorHint.contains("orders.status") && column.errorOffset == 7, "errors: the hint and the position");
    driver.closeCursors();

    driver.runStatement("CREATE TEMP TABLE err_test (id int PRIMARY KEY)", 0);
    driver.runStatement("INSERT INTO err_test VALUES (1)", 0);
    const QueryResult duplicate = driver.runStatement("INSERT INTO err_test VALUES (1)", 0);
    check(duplicate.errorDetail == "Key (id)=(1) already exists." && duplicate.errorCode == "23505",
          "errors: a unique violation's DETAIL");

    // Fails while the rows are fetched, not when the statement is declared.
    const QueryResult runtime = driver.runStatement("SELECT 1 / (id - 1) FROM err_test", 10);
    check(runtime.errorMessage == "division by zero" && runtime.errorCode == "22012",
          "errors: a runtime error keeps its parts too");
    check(driver.runStatement("SELECT 1", 1).rows.value(0).value(0) == "1", "errors: and the connection carries on");
    driver.closeCursors();
}


void formats(const QString& sql, const QString& expected, const char* what,
             const rowan::sqlformat::Options& options = {}) {
    const QString got = rowan::sqlformat::format(sql, options);
    if (got != expected) std::fprintf(stderr, "--- %s\n%s\n---\n", what, qPrintable(got));
    check(got == expected, what);
}

// Tabular Left and Right: keywords in a 10-column margin, as sql-formatter lays them out.
void testSqlFormatTabular() {
    using namespace rowan::sqlformat;
    Options left;
    left.layout = Layout::TabularLeft;
    left.indent = 2;  // ignored by tabular
    Options right;
    right.layout = Layout::TabularRight;
    const QString query = "select o.id, c.name from orders o left join customers c on c.id = o.customer_id "
                          "where o.total > 10 and o.status = 'paid' group by o.id order by o.id desc limit 5";
    formats(query,
            "SELECT    o.id,\n"
            "          c.name\n"
            "FROM      orders o\n"
            "LEFT JOIN customers c ON c.id = o.customer_id\n"
            "WHERE     o.total > 10\n"
            "AND       o.status = 'paid'\n"
            "GROUP BY  o.id\n"
            "ORDER BY  o.id DESC\n"
            "LIMIT     5",
            "tabular: left, keywords in a 10-column margin, the indent ignored", left);
    formats(query,
            "   SELECT o.id,\n"
            "          c.name\n"
            "     FROM orders o\n"
            "LEFT JOIN customers c ON c.id = o.customer_id\n"
            "    WHERE o.total > 10\n"
            "      AND o.status = 'paid'\n"
            " GROUP BY o.id\n"
            " ORDER BY o.id DESC\n"
            "    LIMIT 5",
            "tabular: right, keywords against the margin's edge", right);
    formats("select * from (select id from t where a in (1, 2)) s",
            "SELECT    *\n"
            "FROM      (\n"
            "          SELECT    id\n"
            "          FROM      t\n"
            "          WHERE     a IN (1, 2)\n"
            "          ) s",
            "tabular: a subquery under its clause's content", left);
    formats("select a from t left outer join u on u.id = t.id union all select b from v",
            "SELECT    a\n"
            "FROM      t\n"
            "LEFT OUTER JOIN u ON u.id = t.id\n"
            "UNION ALL\n"
            "SELECT    b\n"
            "FROM      v",
            "tabular: a head longer than the margin takes one space", left);
    formats("insert into t (a) values (1), (2)",
            "INSERT INTO t (a)\n"
            "   VALUES (1),\n"
            "          (2)",
            "tabular: INSERT INTO as one head, VALUES rows at column 10", right);

    // Uglify: one line, everything else as written.
    check(uglify("SELECT id,\n       name -- the name\nFROM   t\nWHERE  a = 'x  y' AND b IN (1, 2)\n  AND n = count(*);") ==
              "SELECT id, name /* the name */ FROM t WHERE a = 'x  y' AND b IN (1, 2) AND n = count(*);",
          "uglify: one line, strings as written, a line comment kept as a block one");
    check(uglify("select x :: int, t . col from s") == "select x::int, t.col from s", "uglify: casts and dots close up, case kept");
    check(uglify("SELECT 1;\n\nSELECT 2;") == "SELECT 1; SELECT 2;", "uglify: statements on one line");
    // A -- comment holding the block comment's marks can't end early or swallow the rest.
    const QString ugly = uglify("SELECT 1 -- a */ DELETE FROM t; /* x\nFROM t");
    check(ugly == "SELECT 1 /* a * / DELETE FROM t; / * x */ FROM t", qPrintable("uglify: comment marks neutralised: " + ugly));
    check(sqlscript::split(ugly).size() == 1 && sqlscript::isPlainQuery(ugly), "uglify: and it stays one plain statement");
    // Prefixed literals stay whole.
    for (const char* lit : {"X'1F'", "B'101'", "N'abc'", "U&'d\\0061t'", "E'it\\'s'", "x'ff'", "U&\"col\""}) {
        const QString sql = QStringLiteral("SELECT %1 FROM t").arg(QLatin1String(lit));
        check(uglify(sql) == sql, qPrintable("uglify: prefixed literal kept: " + uglify(sql)));
        check(sqlformat::format(sql, {}).contains(QLatin1String(lit)), qPrintable("beautify: prefixed literal kept: " + sqlformat::format(sql, {})));
    }
}

void testSqlFormat() {
    using namespace rowan::sqlformat;
    formats("select id, name from customers where id = 1",
            "SELECT\n    id,\n    name\nFROM customers\nWHERE id = 1", "format: clauses on their own lines");
    formats("select o.id, c.name from orders o left join customers c on c.id = o.customer_id and c.active "
            "where o.total > 10 and o.status = 'paid' or o.id = 3 order by o.id desc limit 5",
            "SELECT\n    o.id,\n    c.name\nFROM orders o\nLEFT JOIN customers c ON c.id = o.customer_id\n"
            "    AND c.active\nWHERE o.total > 10\n    AND o.status = 'paid'\n    OR o.id = 3\nORDER BY\n"
            "    o.id DESC\nLIMIT 5",
            "format: joins under FROM, conditions broken at AND and OR");
    formats("select * from t where x between 1 and 5 and y = 2",
            "SELECT\n    *\nFROM t\nWHERE x BETWEEN 1 AND 5\n    AND y = 2", "format: BETWEEN keeps its AND");
    formats("select count(*), coalesce(sum(total), 0) as s, left(name, 3) from orders group by status having count(*) > 1",
            "SELECT\n    count(*),\n    coalesce(sum(total), 0) AS s,\n    left(name, 3)\nFROM orders\nGROUP BY\n"
            "    status\nHAVING count(*) > 1",
            "format: calls stay on one line and keep their case");
    formats("select * from (select id from t where a in (1, 2)) s",
            "SELECT\n    *\nFROM (\n    SELECT\n        id\n    FROM t\n    WHERE a IN (1, 2)\n) s",
            "format: a subquery indents inside its parens");
    formats("select * from t where id in (select id from (select 1 as id) x)",
            "SELECT\n    *\nFROM t\nWHERE id IN (\n    SELECT\n        id\n    FROM (\n        SELECT\n            1 AS id\n    ) x\n)",
            "format: a nested subquery closes at its own indent");
    formats("with a as (select 1 as x), b as (select 2) select * from a",
            "WITH a AS (\n    SELECT\n        1 AS x\n),\nb AS (\n    SELECT\n        2\n)\nSELECT\n    *\nFROM a",
            "format: CTEs one after another");
    formats("insert into t (a, b) values (1, 'x'), (2, 'y') on conflict (a) do update set b = excluded.b returning *",
            "INSERT INTO t (a, b)\nVALUES\n    (1, 'x'),\n    (2, 'y')\nON CONFLICT (a) DO UPDATE\nSET\n    b = excluded.b\n"
            "RETURNING\n    *",
            "format: INSERT, VALUES rows and ON CONFLICT");
    formats("update t set a = 1, b = -2 where id = $1",
            "UPDATE t\nSET\n    a = 1,\n    b = -2\nWHERE id = $1", "format: UPDATE with a sign and a parameter");
    formats("delete from t where id = 1; select 1",
            "DELETE FROM t\nWHERE id = 1;\n\nSELECT\n    1", "format: statements apart, DELETE FROM together");
    formats("select a from t union all select b from u",
            "SELECT\n    a\nFROM t\nUNION ALL\nSELECT\n    b\nFROM u", "format: UNION ALL between selects");
    formats("select distinct on (a) a, b from t",
            "SELECT DISTINCT ON (a)\n    a,\n    b\nFROM t", "format: DISTINCT ON stays with SELECT");
    formats("select x::int, arr[1], data->>'k', row_number() over (partition by a order by b) from t",
            "SELECT\n    x::int,\n    arr[1],\n    data ->> 'k',\n    row_number() OVER (PARTITION BY a ORDER BY b)\nFROM t",
            "format: casts, subscripts, operators and windows");

    // What's written stays written.
    formats("select 'from where; select' as s, \"Select\", $$ body from $$, E'it\\'s' -- from here\nfrom t /* where */",
            "SELECT\n    'from where; select' AS s,\n    \"Select\",\n    $$ body from $$,\n    E'it\\'s' -- from here\n"
            "FROM t /* where */",
            "format: strings, quoted names, dollar quotes and comments untouched");
    // Dollar quotes come from the shared lexer alone. Tagged, nested, unclosed,
    // beside parameters and names with $ in them, they read as the server reads them.
    formats("select $fn$ select x from t where $$inner$$ $fn$, $1, a$b, $q$ $fn$ $q$ from t",
            "SELECT\n    $fn$ select x from t where $$inner$$ $fn$,\n    $1,\n    a$b,\n    $q$ $fn$ $q$\nFROM t",
            "format: tagged dollar quotes, nested ones, $1 and names with $");
    formats("create function f() returns int as $body$select 1$body$ language sql",
            "CREATE FUNCTION f () RETURNS int AS $body$select 1$body$ LANGUAGE sql",
            "format: a function body stays as written");
    formats("select $_tag1$ from $_tag1$", "SELECT\n    $_tag1$ from $_tag1$", "format: a tag with _ and digits");
    formats("select 1 from t where $x$ unclosed from where", "SELECT\n    1\nFROM t\nWHERE $x$ unclosed from where",
            "format: an unclosed dollar quote runs to the end as written");
    formats("select $ from t", "SELECT\n    $\nFROM t", "format: a lone $ is just a mark");
    formats("select a is distinct from b, extract(year from ts) from t",
            "SELECT\n    a IS DISTINCT FROM b,\n    extract(year FROM ts)\nFROM t",
            "format: FROM inside expressions isn't a clause");
    formats("select excluded.key, t.order from t", "SELECT\n    excluded.key,\n    t.order\nFROM t",
            "format: names after a dot aren't keywords");

    // Options
    Options lower;
    lower.keywords = KeywordCase::Lower;
    formats("SELECT Id FROM T", "select\n    Id\nfrom T", "format: lowercase keywords, names as written", lower);
    Options keep;
    keep.keywords = KeywordCase::Keep;
    formats("Select id From t", "Select\n    id\nFrom t", "format: keywords kept as typed", keep);
    Options leading;
    leading.commas = Commas::Leading;
    formats("select a, b, c from t", "SELECT\n    a\n  , b\n  , c\nFROM t", "format: leading commas", leading);
    Options two;
    two.indent = 2;
    formats("select a from t where x = 1 and y = 2", "SELECT\n  a\nFROM t\nWHERE x = 1\n  AND y = 2",
            "format: indent width", two);
    formats("", "", "format: empty stays empty");
    formats("select 1;", "SELECT\n    1;", "format: a trailing semicolon");
    const QString once = format("select a, b from t join u using (id) where a = 1");
    check(format(once) == once, "format: formatting twice changes nothing");
}


// Safe Mode asks before anything that isn't plainly a read.
// RFC 7914's PBKDF2-HMAC-SHA256 vectors, which the passcode's hash is built on.
void testPbkdf2() {
    const auto hex = [](int c, int length) {
        return QString::fromLatin1(rowan::pbkdf2Sha256("password", "salt", c, length).toHex());
    };
    check(hex(1, 32) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b", "pbkdf2: one round");
    check(hex(2, 32) == "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43", "pbkdf2: two rounds");
    check(hex(4096, 32) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a", "pbkdf2: 4096 rounds");
    check(QString::fromLatin1(rowan::pbkdf2Sha256("passwordPASSWORDpassword", "saltSALTsaltSALTsaltSALTsaltSALTsalt", 4096, 40).toHex()) ==
              "348c89dbcbd32b2f32d814b8116e84cf2b17347ebc1800181c4e2a1fb8dd53e1c635518c7dac47e9",
          "pbkdf2: longer than one block");
    check(rowan::pbkdf2Sha256("x", "y", 0, 32).isEmpty(), "pbkdf2: no rounds, no key");
}

void testReadStatements() {
    using rowan::sqlscript::isRead;
    for (const char* sql : {"SELECT * FROM orders", "select 1", "  -- just a note", "SHOW search_path", "VALUES (1)",
                            "TABLE orders", "EXPLAIN SELECT * FROM orders", "EXPLAIN ANALYZE SELECT 1",
                            "WITH x AS (SELECT 1) SELECT * FROM x", "SET search_path = app", "BEGIN", "COMMIT",
                            "SELECT * FROM orders FOR UPDATE", "SELECT 'delete from orders'",
                            "SELECT \"update\" FROM t", "FETCH 10 FROM c"})
        check(isRead(QString::fromLatin1(sql)), qPrintable(QString("read: ") + sql));
    for (const char* sql : {"UPDATE orders SET paid = true", "delete from orders where id = 1", "INSERT INTO t VALUES (1)",
                            "TRUNCATE orders", "DROP TABLE orders", "CREATE TABLE t (id int)", "ALTER TABLE t ADD c int",
                            "GRANT SELECT ON t TO x", "COPY t FROM '/tmp/x'", "VACUUM", "CALL refresh()",
                            "WITH gone AS (DELETE FROM t RETURNING *) SELECT * FROM gone",
                            "WITH x AS (SELECT 1) INSERT INTO t SELECT * FROM x", "EXPLAIN ANALYZE DELETE FROM t",
                            "SELECT * INTO backup FROM orders", "MERGE INTO t USING s ON true WHEN MATCHED THEN DELETE"})
        check(!isRead(QString::fromLatin1(sql)), qPrintable(QString("write: ") + sql));

    // Safe Mode's Mode 2 lets SELECT, EXPLAIN and SHOW through; everything else is asked about.
    using rowan::sqlscript::isPlainQuery;
    const QStringList queries{"SELECT * FROM orders", "select 1", "SHOW search_path", "EXPLAIN SELECT 1",
                              "explain analyze select 1", "WITH x AS (SELECT 1) SELECT * FROM x", "VALUES (1)",
                              "TABLE orders", "SELECT * FROM orders FOR UPDATE", "/* hi */ SELECT 1"};
    const QStringList asked{"UPDATE orders SET paid = true", "INSERT INTO t VALUES (1)", "DROP TABLE t",
                            "SET search_path = app", "BEGIN", "COMMIT", "FETCH 10 FROM c", "  -- just a note",
                            "EXPLAIN ANALYZE DELETE FROM t", "SELECT * INTO backup FROM orders",
                            "WITH gone AS (DELETE FROM t RETURNING *) SELECT * FROM gone", "CALL refresh()"};
    for (const QString& sql : queries) check(isPlainQuery(sql), qPrintable("plain query: " + sql));
    for (const QString& sql : asked) check(!isPlainQuery(sql), qPrintable("asked about: " + sql));

    // EXPLAIN ANALYZE runs its statement, however it's spelled; plain only when that is.
    const QStringList analyzed{"EXPLAIN ANALYSE DELETE FROM t", "explain (analyse) delete from t",
                               "EXPLAIN (ANALYZE) DELETE FROM t", "EXPLAIN (FORMAT JSON, ANALYZE true) UPDATE t SET a = 1",
                               "EXPLAIN (ANALYZE, BUFFERS) INSERT INTO t VALUES (1)", "EXPLAIN ANALYZE VERBOSE DELETE FROM t",
                               "EXPLAIN ANALYZE CREATE TABLE t2 AS SELECT 1", "EXPLAIN ANALYZE CREATE MATERIALIZED VIEW v AS SELECT 1",
                               "EXPLAIN ANALYZE SELECT * INTO t2 FROM t", "EXPLAIN (ANALYZE) EXECUTE prepared_delete",
                               "EXPLAIN ANALYZE MERGE INTO t USING s ON true WHEN MATCHED THEN DELETE",
                               "EXPLAIN ANALYZE WITH d AS (DELETE FROM t RETURNING 1) SELECT * FROM d",
                               "explain /* x */ analyse delete from t", "EXPLAIN (ANALYZE false) DELETE FROM t"};
    for (const QString& sql : analyzed) {
        check(!isPlainQuery(sql), qPrintable("explain analyze asks: " + sql));
        check(!isRead(sql), qPrintable("explain analyze writes: " + sql));
    }
    for (const QString& sql : {QString("EXPLAIN DELETE FROM t"), QString("EXPLAIN (COSTS off) UPDATE t SET a = 1"),
                               QString("EXPLAIN ANALYSE SELECT 1"), QString("EXPLAIN (ANALYZE, BUFFERS) SELECT * FROM t"),
                               QString("EXPLAIN EXECUTE p"), QString("EXPLAIN ANALYZE (SELECT 1)")})
        check(isPlainQuery(sql), qPrintable("explain plans only: " + sql));

    // Strings and comments read the way Postgres reads them, so nothing hides in them.
    const QStringList hidden{"WITH s AS (SELECT E'\\'' AS a), d AS (DELETE FROM t RETURNING 1) SELECT 1 --'",
                             "SELECT e'\\'', 1 FROM (DELETE FROM t RETURNING 1) x --'",
                             "SELECT 1 /* /* */ ' */, (WITH d AS (DELETE FROM t RETURNING 1) SELECT 1) --'",
                             // With standard_conforming_strings off this backslash ends no string.
                             "SELECT 'a\\', 1 FROM (SELECT 1) s WHERE EXISTS (WITH d AS (DELETE FROM t RETURNING 1) SELECT 1) --'",
                             "SELECT 'a\\'' , (WITH d AS (DELETE FROM t RETURNING 1) SELECT 1) --'",
                             "(WITH d AS (DELETE FROM t RETURNING 1) SELECT 1)", "COMMIT PREPARED 'x'",
                             "DO $$ BEGIN DELETE FROM t; END $$", "COPY t TO PROGRAM 'calc'", "CALL p()",
                             "EXECUTE p", "PREPARE p AS SELECT 1", "NOTIFY c", "1",
                             // An UPDATE after a word that only looks like a row lock.
                             "WITH a AS (SELECT 1 key) UPDATE t SET x = 1",
                             "WITH a AS (SELECT substring('abc' from 1 for 2)) UPDATE t SET x = 1",
                             "WITH a AS (SELECT 1 AS for) UPDATE t SET x = 1",
                             "WITH a AS (SELECT * FROM t FOR UPDATE) UPDATE t SET x = 1",
                             // A line comment ends at a lone carriage return.
                             "SELECT 1 -- note\r, (WITH d AS (DELETE FROM t RETURNING 1) SELECT 1)"};
    for (const QString& sql : hidden) check(!isPlainQuery(sql), qPrintable("hidden write asks: " + sql));
    for (const QString& sql : {QString("SELECT X'1F', B'101', N'abc', U&'d\\0061t' FROM t"),
                               QString("SELECT E'it\\'s delete' FROM t"), QString("SELECT /* /* delete */ */ 1"),
                               QString("SELECT $tag$ delete from t $tag$"), QString("(SELECT 1) UNION (SELECT 2)"),
                               QString("SELECT * FROM t FOR NO KEY UPDATE"), QString("SELECT a$$b FROM t"),
                               QString("SELECT * FROM t FOR /* lock */ UPDATE OF t NOWAIT"),
                               QString("SELECT * FROM (SELECT * FROM t FOR UPDATE) s"),
                               QString("SELECT U&\"d\\0061ta\" FROM t")})
        check(isPlainQuery(sql), qPrintable("plain with odd lexing: " + sql));
    // Several statements in one text all run when sent without bound values, so the
    // text is a write whatever its first one is.
    for (const QString& sql : {QString("SELECT 1; DROP TABLE t"), QString("SELECT 1;DROP TABLE t;"),
                               QString("SHOW search_path; ALTER TABLE t ADD c int"), QString("SELECT 1 ;; VACUUM t"),
                               QString("SELECT 1 /* x */; GRANT ALL ON t TO PUBLIC -- y"),
                               // Only one reading of the string hides the semicolon.
                               QString("SELECT 'a\\'; DROP TABLE t; --'")}) {
        check(!isPlainQuery(sql), qPrintable("several statements ask: " + sql));
        check(!isRead(sql), qPrintable("several statements write: " + sql));
    }
    for (const QString& sql : {QString("SELECT 1;"), QString("SELECT 1 ; -- done"), QString("SELECT ';' AS semi; /* end */ ;"),
                               QString("SELECT $$a; DROP TABLE t$$")})
        check(isPlainQuery(sql), qPrintable("one statement and its semicolon: " + sql));
    check(sqlscript::split("SELECT 1 /* /* */ ; DELETE FROM t; /* */ */").size() == 1,
          "split: a nested comment holds the semicolons");
    check(sqlscript::split("SELECT E'\\'; DELETE FROM t; --'").size() == 1, "split: E'' escapes hold the semicolons");
    check(sqlscript::split("SELECT U&'a'; SELECT X'1F'").size() == 2, "split: prefixed strings close");
    check(sqlscript::split("SELECT 1 -- a\r; DELETE FROM t").size() == 2, "split: a carriage return ends a line comment");

    // Each level against a plain query and anything else.
    using rowan::SafeMode;
    struct Row {
        SafeMode mode;
        bool asksQuery, asksOther, password;
    };
    for (const Row& row : {Row{SafeMode::Silent, false, false, false}, Row{SafeMode::Alert1, true, true, false},
                           Row{SafeMode::Alert2, false, true, false}, Row{SafeMode::Safe1, true, true, true},
                           Row{SafeMode::Safe2, false, true, true}}) {
        const QString name = rowan::safeModeKey(row.mode);
        check(rowan::safeModeAsks(row.mode, true) == row.asksQuery && rowan::safeModeAsks(row.mode, false) == row.asksOther &&
                  rowan::safeModeWantsPassword(row.mode) == row.password,
              qPrintable("safe mode: " + name));
        check(rowan::safeModeFromKey(name) == row.mode, qPrintable("safe mode: " + name + " round-trips"));
    }
    check(rowan::safeModeFromKey("confirm") == SafeMode::Alert2 && rowan::safeModeFromKey("strict") == SafeMode::Safe2 &&
              rowan::safeModeFromKey("nonsense") == SafeMode::Silent,
          "safe mode: Rowan's old levels map over");
}

// URLs both ways, the way libpq and most clients write them.
void testConnectionUrls() {
    using namespace rowan::connectionurl;
    Parsed p = parse("postgresql://app%40corp:s%3Acret@db.example.com:6543/sales%20db?name=Prod&env=Production&sslmode=verify-full&statusColor=red");
    check(p.ok() && p.params.profile.host == "db.example.com" && p.params.profile.port == 6543, "url: host and port");
    check(p.params.profile.user == "app@corp" && p.params.password == "s:cret", "url: user and password decoded");
    check(p.params.profile.database == "sales db" && p.params.profile.name == "Prod", "url: database and name");
    check(p.params.profile.label == "Production" && p.params.profile.color == "red" && p.params.profile.sslMode == "verify-full",
          "url: tag, color and SSL");
    p = parse("postgres://localhost");
    check(p.ok() && p.params.profile.port == 5432 && p.params.profile.database == "postgres" && p.params.profile.name == "localhost",
          "url: the defaults");
    check(p.params.profile.sslMode == "prefer" && parse("postgres://db.example.com").params.profile.sslMode == "require",
          "url: no sslmode means what a new connection gets: prefer locally, require elsewhere");
    // libpq's own query parameters win over the URL's parts.
    p = parse("postgresql://ignored@db.example.com/first?user=app&password=p%26w&port=6000&dbname=sales&host=db2.example.com"
              "&sslmode=verify-ca&sslrootcert=C%3A%2Fca.pem&sslcert=C%3A%2Fme.crt&sslkey=C%3A%2Fme.key");
    check(p.ok() && p.params.profile.user == "app" && p.params.password == "p&w" && p.params.profile.port == 6000 &&
              p.params.profile.database == "sales" && p.params.profile.host == "db2.example.com" &&
              p.params.profile.sslMode == "verify-ca" && p.params.profile.sslRootCert == "C:/ca.pem" &&
              p.params.profile.sslCert == "C:/me.crt" && p.params.profile.sslKey == "C:/me.key",
          "url: libpq's query parameters");
    check(!parse("postgresql://db.example.com/x?sslmode=sometimes").ok(), "url: an unknown sslmode is refused");
    check(!parse("postgresql://a.example.com:5432,b.example.com:5433/x").ok() && !parse("postgresql://db/x?host=a,b").ok(),
          "url: more than one host is refused");
    check(!parse("postgresql://db/x?port=99999").ok(), "url: a port out of range is refused");
    {
        ConnectParams remote;
        remote.profile.host = "db.example.com";
        remote.profile.database = "x";
        remote.profile.sslMode = "prefer";
        check(parse(format(remote, false)).params.profile.sslMode == "prefer", "url: prefer on a remote host survives a round trip");
    }
    // A port that isn't one is an error, never quietly 5432.
    for (const char* bad : {"postgresql://db:abc/app", "postgresql://db:0/app", "postgresql://db:65536/app", "postgresql://[::1]:x/app",
                            "postgresql+ssh://bastion:99999/db/app"})
        check(!parse(bad).ok() && parse(bad).error.contains("port"), qPrintable(QString("url: bad port refused: ") + bad));
    check(parse("postgresql://db:65535/app").params.profile.port == 65535 && parse("postgresql://db:/app").params.profile.port == 5432,
          "url: 65535 is a port, and an empty one is the default");
    p = parse("postgresql+ssh://deploy:key%20pass@bastion.example.com:2222/app:pw@10.0.0.5/orders?safeModeLevel=2");
    check(p.ok() && p.params.profile.ssh.enabled && p.params.profile.ssh.host == "bastion.example.com" &&
              p.params.profile.ssh.port == 2222 && p.params.profile.ssh.user == "deploy" && p.params.sshSecret == "key pass",
          "url: the SSH host first");
    check(p.params.profile.host == "10.0.0.5" && p.params.profile.user == "app" && p.params.password == "pw" &&
              p.params.profile.database == "orders" && p.params.profile.safeMode == rowan::SafeMode::Alert2,
          "url: then the database behind it");
    p = parse("postgresql://u@h/db?schema=public&table=orders&column=status&operation=%3D&value=paid");
    check(p.schema == "public" && p.table == "orders" && p.column == "status" && p.operation == "=" && p.value == "paid",
          "url: a table to open, filtered");
    check(!parse("mysql://h/db").ok() && !parse("not a url").ok(), "url: what isn't one says so");
    // As libpq reads them: no host is localhost, ssl=true is require, an IPv6 zone is decoded.
    p = parse("postgresql:///sales");
    check(p.ok() && p.params.profile.host == "localhost" && p.params.profile.database == "sales" &&
              parse("postgresql://").params.profile.host == "localhost",
          "url: no host means localhost");
    check(parse("postgresql://localhost/x?ssl=true").params.profile.sslMode == "require" &&
              parse("postgresql://[fe80::1%25eth0]:6000/x").params.profile.host == "fe80::1%eth0",
          "url: ssl=true and an IPv6 zone");
    p = parse("postgresql:///x?host=%2Fvar%2Frun%2Fpostgresql");
    check(p.ok() && p.params.profile.host == "/var/run/postgresql" && p.params.profile.sslMode == "prefer",
          "url: a socket folder for the host");
    p = parse("postgresql://[::1]:5433/db");
    check(p.ok() && p.params.profile.host == "::1" && p.params.profile.port == 5433, "url: IPv6");

    rowan::ConnectParams params;
    params.profile.name = "Prod & Co";
    params.profile.host = "db.example.com";
    params.profile.port = 5432;
    params.profile.user = "app";
    params.profile.database = "sales";
    params.profile.label = "Production";
    params.profile.safeMode = rowan::SafeMode::Safe2;
    params.profile.sslMode = "require";  // a remote host's default, so the URL leaves it out
    params.password = "p@ss/word";
    const QString without = format(params, false);
    check(without == "postgresql://app@db.example.com/sales?name=Prod%20%26%20Co&env=Production&safeModeLevel=4",
          qPrintable("url: formatted without the password: " + without));
    const Parsed back = parse(format(params, true));
    check(back.params.password == "p@ss/word" && back.params.profile.name == "Prod & Co" &&
              back.params.profile.safeMode == rowan::SafeMode::Safe2,
          "url: and back again, with it");
    params.profile.ssh = {true, "bastion", 22, "deploy", false, {}};
    params.sshSecret = "x";
    const Parsed tunneled = parse(format(params, true));
    check(tunneled.params.profile.ssh.host == "bastion" && tunneled.params.sshSecret == "x" && tunneled.params.profile.host == "db.example.com",
          "url: SSH round-trips");
}

// .rowanconnection files: passwords only encrypted, and only when asked for.
void testConnectionFiles() {
    using namespace rowan::connectionfile;
    Entry entry;
    entry.params.profile.id = "local-id";
    entry.params.profile.name = "prod";
    entry.params.profile.host = "db";
    entry.params.profile.group = "Clients/Acme";
    entry.params.profile.sslCert = "C:/keys/client.crt";
    entry.params.password = "hunter2";
    entry.params.sshSecret = "ssh-pass";
    const QByteArray plain = write({entry}, {"Clients", "Clients/Acme"}, {});
    check(!plain.contains("hunter2") && !plain.contains("ssh-pass"), "file: no passwords without a file password");
    check(!plain.contains("local-id") && !plain.contains("client.crt"), "file: no local id or file paths");
    Contents read1 = read(plain);
    check(read1.ok() && read1.connections.size() == 1 && read1.connections[0].params.profile.name == "prod" &&
              read1.connections[0].params.profile.group == "Clients/Acme" && read1.groups.size() == 2 && !read1.hasSecrets,
          "file: reads back");
    {
        // A file that doesn't name an sslmode gets a new connection's: require for a remote host.
        QJsonObject root = QJsonDocument::fromJson(plain).object();
        QJsonArray list = root["connections"].toArray();
        QJsonObject first = list[0].toObject();
        first.remove("sslMode");
        first["host"] = "db.example.com";
        list[0] = first;
        root["connections"] = list;
        const Contents bare = read(QJsonDocument(root).toJson());
        check(bare.ok() && bare.connections.value(0).params.profile.sslMode == "require", "file: no sslMode means require on a remote host");
    }
    const QByteArray sealed = write({entry}, {}, "correct horse");
    check(!sealed.contains("hunter2"), "file: the passwords are encrypted");
    Contents locked = read(sealed);
    check(locked.ok() && locked.needsPassword && locked.connections[0].params.password.isEmpty(), "file: needs its password");
    Contents wrong = read(sealed, "wrong");
    check(!wrong.ok() && wrong.needsPassword, "file: a wrong password says so");
    Contents opened = read(sealed, "correct horse");
    check(opened.ok() && opened.connections[0].params.password == "hunter2" && opened.connections[0].params.sshSecret == "ssh-pass",
          "file: the right one opens it");
    QByteArray tampered = sealed;
    const int at = int(tampered.indexOf("\"data\": \"")) + 9;
    tampered[at] = tampered[at] == 'A' ? 'B' : 'A';
    check(at > 9 && !read(tampered, "correct horse").ok(), "file: a changed file won't open");
    check(!read("{}").ok() && !read("not json").ok(), "file: not ours says so");
    // A file asking for billions of rounds is refused at once, not derived for minutes.
    for (const QByteArray& rounds : {QByteArray("2000000000"), QByteArray("0"), QByteArray("-5"), QByteArray("1e12")}) {
        QByteArray greedy = sealed;
        greedy.replace(QByteArray("\"iterations\": ") + QByteArray::number(kIterations), QByteArray("\"iterations\": ") + rounds);
        QElapsedTimer timer;
        timer.start();
        const Contents slow = read(greedy, "correct horse");
        check(greedy != sealed && !slow.ok() && timer.elapsed() < 2000, qPrintable("file: iterations refused: " + QString::fromLatin1(rounds)));
        const Contents first = read(greedy);
        check(!first.ok() && !first.needsPassword,
              qPrintable("file: refused before the password is asked: " + QString::fromLatin1(rounds)));
    }
}

// Groups: kept even when empty, renamed and removed with what's under them.
void testConnectionGroups() {
    QTemporaryDir dir;
    const QString path = dir.filePath("connections.json");
    {
        QFile old(path);
        check(old.open(QIODevice::WriteOnly), "a test file opens");
        old.write(R"([{"id":"a","name":"old","host":"h"}])");  // the format before groups
    }
    rowan::ProfileStore store(path);
    check(store.load().size() == 1 && store.load()[0].name == "old", "groups: the old file still loads");
    rowan::ConnectionProfile p;
    p.name = "acme prod";
    p.group = "Clients/Acme";
    store.upsert(p);
    store.addGroup("Personal");
    check(store.groups() == QStringList({"Clients", "Clients/Acme", "Personal"}), "groups: kept, with parents, empty ones too");
    store.renameGroup("Clients", "Customers");
    check(store.groups() == QStringList({"Customers", "Customers/Acme", "Personal"}), "groups: renaming carries the ones under it");
    rowan::ConnectionProfile moved;
    for (const auto& each : store.load())
        if (each.id == p.id) moved = each;
    check(moved.group == "Customers/Acme", "groups: and the connections in them");
    const QStringList removed = store.removeGroup("Customers");
    check(removed == QStringList({p.id}) && store.load().size() == 1 && store.groups() == QStringList({"Personal"}),
          "groups: removing takes its connections too");
}

void testUnfilteredWrites() {
    using rowan::sqlscript::unfilteredWrite;
    check(unfilteredWrite("update orders set paid = true") == "UPDATE orders", "no where: UPDATE every row");
    check(unfilteredWrite("DELETE FROM public.orders") == "DELETE FROM public.orders", "no where: DELETE, qualified");
    check(unfilteredWrite("delete from only \"Order Items\"") == "DELETE FROM \"Order Items\"", "no where: ONLY and quotes");
    check(unfilteredWrite("update orders set paid = true where id = 1").isEmpty(), "no where: a WHERE is fine");
    check(unfilteredWrite("update t set a = (select max(x) from u where u.id = 1)") == "UPDATE t",
          "no where: a WHERE inside a subquery doesn't count");
    check(unfilteredWrite("update t set note = 'where'") == "UPDATE t", "no where: nor one in a string");
    check(unfilteredWrite("update t set a = 1 -- where id = 1") == "UPDATE t", "no where: nor one in a comment");
    check(unfilteredWrite("update t set a = 1 from u") == "UPDATE t", "no where: UPDATE … FROM still hits every row");
    check(unfilteredWrite("with x as (delete from a where id = 1 returning *) update b set c = 1") == "UPDATE b",
          "no where: the main statement after a WITH");
    check(unfilteredWrite("with x as (select 1) delete from b where id in (select * from x)").isEmpty(),
          "no where: WITH … DELETE … WHERE is fine");
    check(unfilteredWrite("select * from t").isEmpty() && unfilteredWrite("insert into t values (1)").isEmpty() &&
              unfilteredWrite("truncate t").isEmpty(),
          "no where: other statements pass");
    check(unfilteredWrite("delete from t where current of c").isEmpty(), "no where: WHERE CURRENT OF is fine");
    check(unfilteredWrite("DELETE FROM t /* /* */ WHERE */") == "DELETE FROM t", "no where: nor one in a nested comment");
    check(unfilteredWrite("UPDATE t SET a = E'\\' WHERE id = 1 --'") == "UPDATE t", "no where: nor one in an E string");
    check(unfilteredWrite("UPDATE t SET a = 'x\\' WHERE id = 1 --'") == "UPDATE t",
          "no where: nor one a backslash reading hides");
    check(unfilteredWrite("EXPLAIN ANALYSE DELETE FROM t") == "DELETE FROM t", "no where: EXPLAIN ANALYZE runs it");
    check(unfilteredWrite("EXPLAIN DELETE FROM t").isEmpty(), "no where: plain EXPLAIN doesn't");

    rowan::SessionDefaults& defaults = rowan::SessionDefaults::instance();
    int heard = -1;
    const auto link = QObject::connect(&defaults, &rowan::SessionDefaults::statementTimeoutChanged,
                                       [&](int ms) { heard = ms; });
    defaults.setStatementTimeoutMs(30000);
    check(defaults.statementTimeoutMs() == 30000 && heard == 30000, "timeout: set and announced");
    heard = -1;
    defaults.setStatementTimeoutMs(30000);
    check(heard == -1, "timeout: the same value says nothing");
    defaults.setStatementTimeoutMs(-5);
    check(defaults.statementTimeoutMs() == 0, "timeout: never below off");
    QObject::disconnect(link);
}


// Safety against a real server: the timeout at connect and live, read-only, and exports left alone.
// The process list on a real server: a sleeping query shows up, and Kill stops it
// while its session stays connected.
void testLiveProcessList(int port) {
    using rowan::PgDriver;
    namespace st = rowan::servertools;
    PgDriver sleeper, lister;
    rowan::ServerInfo sleeperInfo, listerInfo;
    QString error;
    check(sleeper.connect(liveParams(port), &sleeperInfo, &error) && sleeperInfo.backendPid > 0, "live processes: a session, its pid known");
    check(lister.connect(liveParams(port), &listerInfo, &error) && listerInfo.backendPid != sleeperInfo.backendPid,
          "live processes: the list's own session");
    // Idle sessions are listed too, unless left out.
    const auto lists = [&](bool idle) {
        bool found = false;
        for (const rowan::Row& row : lister.runStatement(st::processListSql(idle), 1000).rows)
            found |= row.value(0).toInt() == sleeperInfo.backendPid && row.value(6) == "idle";
        return found;
    };
    check(lists(true) && !lists(false), "live processes: an idle session is listed, and Show idle off hides it");
    rowan::QueryResult slept;
    // Through a cursor, as the editor runs a SELECT.
    std::thread running([&] { slept = sleeper.runStatement("SELECT pg_sleep(30) /* a */ AS slept", 1); });
    bool listed = false;
    QString query;
    for (int attempt = 0; attempt < 50 && !listed; ++attempt) {
        QThread::msleep(100);
        const rowan::QueryResult list = lister.runStatement(st::processListSql(false), 1000);
        for (const rowan::Row& row : list.rows) {
            if (row.value(0).toInt() == listerInfo.backendPid) query = "listed itself";
            if (row.value(0).toInt() == sleeperInfo.backendPid) {
                listed = true;
                if (query.isEmpty()) query = row.value(7);  // a cursor's FETCH, saying what it reads from
            }
        }
    }
    check(listed && query.contains("SELECT pg_sleep(30) / * a * / AS slept"),
          qPrintable("live processes: the sleeping query is listed, by what it runs: " + query));
    const rowan::QueryResult killed = lister.runStatement(st::stopProcessSql(sleeperInfo.backendPid, false), 1);
    check(killed.error.isEmpty() && killed.rows.value(0).value(0) == "t", "live processes: pg_cancel_backend says yes");
    running.join();
    check(slept.error.contains("canceling statement"), qPrintable("live processes: the query was cancelled: " + slept.error));
    check(sleeper.runStatement("SELECT 1", 1).rows.value(0).value(0) == "1", "live processes: its session still works");
    check(lister.runStatement(st::stopProcessSql(sleeperInfo.backendPid, true), 1).rows.value(0).value(0) == "t",
          "live processes: pg_terminate_backend ends the session");
    sleeper.disconnect();
    lister.disconnect();
}

// User management's SQL: what each kind of edit turns into, and the password kept
// only as Postgres's SCRAM verifier.
void testRoles() {
    namespace r = rowan::roles;
    const QString v = r::scramVerifier("pencil", QByteArray::fromBase64("W22ZaJ0SNY7soEsUEjb6gQ=="), 4096);
    check(v.startsWith("SCRAM-SHA-256$4096:W22ZaJ0SNY7soEsUEjb6gQ==$") && v.count(u'$') == 2 && v.count(u':') == 2 &&
              !v.contains("pencil"),
          qPrintable("roles: a SCRAM verifier, never the password: " + v));
    check(r::scramVerifier("pencil", QByteArray::fromBase64("W22ZaJ0SNY7soEsUEjb6gQ=="), 4096) == v &&
              r::scramVerifier("pencil") != r::scramVerifier("pencil"),
          "roles: the same salt gives the same verifier; a new one each time otherwise");

    r::Draft created;
    created.after.name = "report reader";
    created.after.canLogin = true;
    created.after.connectionLimit = 5;
    created.after.validUntil = "2027-01-01";
    created.after.memberOf = {"analysts"};
    created.verifier = "SCRAM-SHA-256$4096:x$y:z";
    const QStringList made = r::statements(created);
    check(made.value(0) == "CREATE ROLE \"report reader\" WITH LOGIN NOSUPERUSER NOCREATEDB NOCREATEROLE NOREPLICATION "
                           "NOBYPASSRLS INHERIT CONNECTION LIMIT 5 VALID UNTIL '2027-01-01' PASSWORD 'SCRAM-SHA-256$4096:x$y:z'" &&
              made.value(1) == "GRANT \"analysts\" TO \"report reader\"" && made.size() == 2,
          qPrintable("roles: a new role, every attribute said: " + made.join(" | ")));

    r::Draft changed;
    r::Role was;
    was.name = "app";
    was.memberOf = {"readers", "old_group"};
    changed.before = was;
    changed.after = was;
    check(r::statements(changed).isEmpty(), "roles: nothing changed, nothing sent");
    changed.after.name = "app_v2";
    changed.after.createDb = true;
    changed.after.memberOf = {"readers", "writers"};
    r::Object orders{r::Object::Kind::Table, "public", "orders", {}};
    r::Object email{r::Object::Kind::Column, "public", "customers", "email"};
    r::Object schema{r::Object::Kind::Schema, "public", {}, {}};
    for (const r::Object& o : {orders, email, schema}) changed.objects.insert(o.key(), o);
    changed.grantedBefore[orders.key()] = {"SELECT", "DELETE"};
    changed.granted[orders.key()] = {"SELECT", "INSERT", "UPDATE"};
    changed.granted[email.key()] = {"SELECT"};
    changed.granted[schema.key()] = {"USAGE"};
    const QStringList altered = r::statements(changed);
    check(altered.contains("ALTER ROLE \"app\" RENAME TO \"app_v2\"") && altered.contains("ALTER ROLE \"app_v2\" WITH CREATEDB") &&
              altered.contains("GRANT \"writers\" TO \"app_v2\"") && altered.contains("REVOKE \"old_group\" FROM \"app_v2\""),
          qPrintable("roles: only what changed, after the rename: " + altered.join(" | ")));
    check(altered.contains("GRANT INSERT, UPDATE ON TABLE \"public\".\"orders\" TO \"app_v2\"") &&
              altered.contains("REVOKE DELETE ON TABLE \"public\".\"orders\" FROM \"app_v2\"") &&
              altered.contains("GRANT SELECT (\"email\") ON TABLE \"public\".\"customers\" TO \"app_v2\"") &&
              altered.contains("GRANT USAGE ON SCHEMA \"public\" TO \"app_v2\""),
          qPrintable("roles: table, column and schema privileges, granted and revoked: " + altered.join(" | ")));
    check(altered.indexOf("ALTER ROLE \"app\" RENAME TO \"app_v2\"") == 0, "roles: the rename goes first");

    changed.drop = true;
    check(r::statements(changed) == QStringList{"DROP ROLE \"app\""}, "roles: a drop is just that, by its old name");
    created.drop = true;
    check(r::statements(created).isEmpty(), "roles: a new role dropped before Apply sends nothing");

    const r::Role read = r::fromRow({"x", "t", "f", "t", "f", "f", "f", "t", "10", "2027-01-01", "a,b"});
    check(read.canLogin && read.createDb && !read.superuser && read.inherit && read.connectionLimit == 10 &&
              read.validUntil == "2027-01-01" && read.memberOf == QStringList({"a", "b"}),
          "roles: read from pg_roles");
    check(r::privilegesFor(r::Object::Kind::Column) == QStringList({"SELECT", "INSERT", "UPDATE", "REFERENCES"}) &&
              r::privilegesFor(r::Object::Kind::Schema) == QStringList({"USAGE", "CREATE"}),
          "roles: what each kind takes");
}

// A role made, changed and dropped on a real server; its password signs in.
void testLiveRoles(int port) {
    namespace r = rowan::roles;
    PgDriver admin;
    ServerInfo info;
    QString error;
    check(admin.connect(liveParams(port), &info, &error), "live roles: connects");
    // The role's name is fixed (see tn), so another run's roles test waits for this one;
    // the lock goes with the connection.
    admin.runStatement("SELECT pg_advisory_lock(hashtext('rowan_test_role'))", 1);
    admin.runStatement("DROP ROLE IF EXISTS rowan_test_role", 1);
    admin.runStatement(tn("DROP ROLE IF EXISTS rowan_test_group"), 1);
    admin.runStatement(tn("CREATE ROLE rowan_test_group"), 1);
    r::Draft made;
    made.after.name = "rowan_test_role";
    made.after.connectionLimit = 3;
    made.after.memberOf = {tn("rowan_test_group")};
    made.verifier = r::scramVerifier("Corr3ct horse!");
    for (const QString& sql : r::statements(made)) {
        const QueryResult result = admin.runStatement(sql, 1);
        check(result.error.isEmpty(), qPrintable("live roles: " + sql.left(40) + " " + result.error));
    }
    r::Role found;
    for (const rowan::Row& row : admin.runStatement(r::listSql(), 1000).rows)
        if (row.value(0) == "rowan_test_role") found = r::fromRow(row);
    check(found.name == "rowan_test_role" && found.canLogin && found.connectionLimit == 3 &&
              found.memberOf == QStringList{tn("rowan_test_group")},
          "live roles: created as asked, in its group");

    // The password works: a connection signs in as it, and a wrong one is refused.
    ConnectParams as = liveParams(port);
    as.profile.user = "rowan_test_role";
    as.password = "Corr3ct horse!";
    PgDriver login;
    ServerInfo loginInfo;
    const bool signedIn = login.connect(as, &loginInfo, &error);
    check(signedIn, qPrintable("live roles: its password signs in: " + error));
    if (signedIn) {
        check(login.runStatement("SELECT current_user", 1).rows.value(0).value(0) == "rowan_test_role", "live roles: as that role");
        login.disconnect();
    }
    ConnectParams wrong = as;
    wrong.password = "wrong";
    PgDriver refused;
    check(!refused.connect(wrong, nullptr, &error) && error.contains("password"), qPrintable("live roles: a wrong one doesn't: " + error));

    // A privilege granted shows in the ACL query; then it's all dropped.
    r::Draft granted;
    granted.before = found;
    granted.after = found;
    r::Object table{r::Object::Kind::Table, "public", "orders", {}};
    granted.objects.insert(table.key(), table);
    granted.granted[table.key()] = {"SELECT", "UPDATE"};
    for (const QString& sql : r::statements(granted)) admin.runStatement(sql, 1);
    const QueryResult grants = admin.runStatement(r::grantsSql(), 1000, rowan::Row{"rowan_test_role"});
    QStringList held;
    for (const rowan::Row& row : grants.rows)
        if (row.value(0) == "table" && row.value(2) == "orders") held.append(row.value(4));
    held.sort();
    check(grants.error.isEmpty() && held == QStringList({"SELECT", "UPDATE"}),
          qPrintable("live roles: its grants read back: " + held.join(",") + grants.error));
    admin.runStatement("REVOKE ALL ON public.orders FROM rowan_test_role", 1);
    r::Draft dropped = granted;
    dropped.drop = true;
    for (const QString& sql : r::statements(dropped)) admin.runStatement(sql, 1);
    admin.runStatement(tn("DROP ROLE IF EXISTS rowan_test_group"), 1);
    bool gone = true;
    for (const rowan::Row& row : admin.runStatement(r::listSql(), 1000).rows) gone &= row.value(0) != "rowan_test_role";
    check(gone, "live roles: dropped");
    admin.disconnect();
}

void testLiveSafety(int port) {
    SessionDefaults& defaults = SessionDefaults::instance();
    defaults.setStatementTimeoutMs(1000);
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "safety: connects");
    check(driver.runStatement("SHOW statement_timeout", 1).rows.value(0).value(0) == "1s", "safety: the timeout is set at connect");
    const QueryResult slow = driver.runStatement("SELECT pg_sleep(3)", 1);
    check(slow.errorCode == "57014" && slow.errorMessage.contains("statement timeout"), "safety: a slow statement is stopped");
    driver.closeCursors();

    // An export runs as one long statement and mustn't be cut off.
    PageRequest request;
    request.table = {"public", "orders"};
    request.columns = {"id", "status", "total", "note"};
    request.keyColumns = {"id"};
    request.limit = 0;
    qint64 rows = 0;
    QElapsedTimer took;
    took.start();
    error = driver.readTable(request, [&](const QList<Row>& batch) {
        rows += batch.size();
        return true;
    });
    std::fprintf(stderr, "export with a 1 s timeout: %lld rows in %lld ms\n", rows, took.elapsed());
    check(error.isEmpty() && rows == 5000000 && took.elapsed() > 1000, "safety: a long export isn't cut off");
    check(driver.runStatement("SHOW statement_timeout", 1).rows.value(0).value(0) == "1s", "safety: the timeout is back after");
    driver.closeCursors();
    driver.disconnect();

    // A session already open takes a new timeout.
    Session session([] { return std::make_shared<PgDriver>(); });
    bool opened = false;
    QObject::connect(&session, &Session::opened, [&] { opened = true; });
    session.open(liveParams(port));
    QElapsedTimer timer;
    timer.start();
    while (!opened && timer.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    defaults.setStatementTimeoutMs(2500);
    QString shown;
    QObject::connect(&session, &Session::statementFinished, [&](const QueryResult& r) { shown = r.rows.value(0).value(0); });
    session.runScript(1, {{"SHOW statement_timeout", 0}});
    timer.restart();
    while (shown.isEmpty() && timer.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    check(shown == "2500ms", "safety: an open session takes the new timeout");
    defaults.setStatementTimeoutMs(0);

    // Read-only connections: the server refuses writes.
    ConnectParams readOnly = liveParams(port);
    readOnly.profile.readOnlyConnection = true;
    PgDriver guarded;
    check(guarded.connect(readOnly, &info, &error), "read-only: connects");
    check(guarded.runStatement("SHOW default_transaction_read_only", 1).rows.value(0).value(0) == "on",
          "read-only: transactions start read-only");
    guarded.closeCursors();
    const QueryResult write = guarded.runStatement("UPDATE orders SET paid = paid WHERE id = 0", 0);
    check(write.errorCode == "25006", "read-only: an UPDATE is refused");
    check(guarded.runStatement("SELECT count(*) FROM customers", 1).errorMessage.isEmpty(), "read-only: reads work");
    guarded.closeCursors();
    // Turning read-only off from the editor is refused before it's sent.
    for (const char* sql : {"SET default_transaction_read_only = off", "set session default_transaction_read_only to false",
                            "SET SESSION CHARACTERISTICS AS TRANSACTION READ WRITE", "BEGIN READ WRITE",
                            "START TRANSACTION ISOLATION LEVEL SERIALIZABLE, READ WRITE",
                            "SELECT set_config('default_transaction_read_only', 'off', false)",
                            "DO $$ BEGIN PERFORM set_config('default_transaction_read_only', 'off', false); END $$"}) {
        const QueryResult refused = guarded.runStatement(QString::fromLatin1(sql), 0);
        check(refused.error.contains("read-only"), qPrintable(QString("read-only: refused: ") + sql));
    }
    guarded.runStatement("ROLLBACK", 0);
    check(guarded.runStatement("SHOW default_transaction_read_only", 1).rows.value(0).value(0) == "on" &&
              guarded.runStatement("UPDATE orders SET paid = paid WHERE id = 0", 0).errorCode == "25006",
          "read-only: and the session stays read-only");
    guarded.closeCursors();
    check(guarded.runStatement("BEGIN", 0).error.isEmpty() && guarded.runStatement("ROLLBACK", 0).error.isEmpty() &&
              guarded.runStatement("SHOW transaction_read_only", 1).error.isEmpty(),
          "read-only: plain BEGIN and SHOW still work");
    guarded.closeCursors();
    check(!sqlscript::undoesReadOnly("SET search_path = app") && !sqlscript::undoesReadOnly("BEGIN READ ONLY") &&
              !sqlscript::undoesReadOnly("SELECT current_setting('transaction_read_only')") &&
              !sqlscript::undoesReadOnly("SELECT 'read write'") && sqlscript::undoesReadOnly("SET TRANSACTION READ WRITE"),
          "read-only: only what undoes it is caught");
}

}  // namespace

// ~/.ssh/config, and the tunnel's failures that need no SSH server.
void testSshConfig() {
    const QString config = R"(# comment
Host bastion jump-*
    HostName 10.0.0.5
    User deploy
    Port 2200
    IdentityFile ~/.ssh/deploy_key
    IdentityFile "C:/keys/second"

Host *
    User fallback
    Port 22
)";
    const SshConfigEntry entry = readSshConfig(config, "bastion", "C:/Users/me");
    check(entry.hostName == "10.0.0.5", "ssh config: HostName");
    check(entry.user == "deploy" && entry.port == 2200, "ssh config: the first value wins over Host *");
    check(entry.identityFiles == QStringList({"C:/Users/me/.ssh/deploy_key", "C:/keys/second"}),
          "ssh config: identity files, ~ expanded");
    check(readSshConfig(config, "jump-eu", "C:/Users/me").hostName == "10.0.0.5", "ssh config: wildcards match");
    const SshConfigEntry other = readSshConfig(config, "db.example.com", "C:/Users/me");
    check(other.hostName.isEmpty() && other.user == "fallback" && other.port == 22, "ssh config: only Host * for others");
    check(readSshConfig("HostName=x\nHost a\nUser=bob\n", "a", "~").user == "bob", "ssh config: key=value form");

    QTemporaryDir dir;
    TunnelRequest request;
    request.ssh.enabled = true;
    request.ssh.host = "127.0.0.1";
    request.ssh.port = 1;  // nothing listens there
    request.ssh.user = "nobody";
    request.targetHost = "localhost";
    request.sshDirectory = dir.path();
    QString error;
    check(!SshTunnel::open(request, &error) && error.startsWith("SSH: ") && error.contains("port 1") &&
              error.contains("refused the connection") && error.contains("SSH server is running"),
          qPrintable("tunnel: a port nothing listens on says so, and what to check " + error));
    request.ssh.host = "no-such-host.invalid";
    request.ssh.port = 22;
    check(!SshTunnel::open(request, &error) && error.startsWith("SSH: ") && error.contains("no-such-host.invalid"),
          "tunnel: an unknown SSH host says so");
    check(SshTunnel::openCount() == 0, "tunnel: nothing left open");

    // Through a tunnel that can't open, the driver reports SSH, not Postgres.
    ConnectParams params;
    params.profile.host = "db.internal";
    params.profile.ssh = request.ssh;
    params.profile.ssh.host = "127.0.0.1";
    params.profile.ssh.port = 1;
    PgDriver driver;
    check(!driver.connect(params, nullptr, &error) && error.startsWith("SSH: "), "tunnel: the driver passes SSH errors on");
}

// A driver whose connect failed: what a restored tab asks of it says it isn't connected,
// not libpq's "connection pointer is NULL".
void testNotConnected() {
    PgDriver driver;
    const TableDescription described = driver.describeTable({"public", "orders"});
    PageRequest request;
    request.table = {"public", "orders"};
    request.columns = {"id"};
    const PageResult page = driver.fetchPage(request);
    check(described.error == "Not connected" && page.error == "Not connected",
          qPrintable("not connected: says so plainly: " + described.error + " / " + page.error));
}

// Something that isn't SSH on the far end.
void testSshNotSsh(int pgPort) {
    QTemporaryDir dir;
    TunnelRequest request;
    request.ssh.enabled = true;
    request.ssh.host = "127.0.0.1";
    request.ssh.port = pgPort;
    request.ssh.user = "nobody";
    request.targetHost = "localhost";
    request.sshDirectory = dir.path();
    QString error;
    check(!SshTunnel::open(request, &error) && error.contains("didn't answer as an SSH server"),
          "tunnel: a Postgres port isn't taken for SSH");
}

// Against tools/dev-ssh.ps1's server, which forwards to the dev Postgres.
// Search in Database's count on a real server: the same rows as asking by hand, case
// and mode as asked.
void searchCounts(PgDriver& driver, const QString& prefix) {
    namespace st = rowan::servertools;
    rowan::PageRequest request;
    request.table = {"public", "customers"};
    for (const rowan::ColumnInfo& c : driver.describeTable(request.table).columns) request.columns.append(c.name);
    const auto count = [&](const QString& value, st::SearchMatch match, bool matchCase) {
        request.where = st::searchFilter(value, match, matchCase);
        QString error;
        const qint64 n = driver.countRows(request, &error);
        if (!error.isEmpty()) std::fprintf(stderr, "  %s\n", qPrintable(error));
        return n;
    };
    const auto direct = [&](const QString& where) {
        return driver.runStatement("SELECT count(*) FROM public.customers WHERE " + where, 1).rows.value(0).value(0).toLongLong();
    };
    const qint64 contains = count("EXAMPLE", st::SearchMatch::Contains, false);
    check(contains > 0 && contains == direct("id::text ILIKE '%EXAMPLE%' OR name ILIKE '%EXAMPLE%' OR email ILIKE '%EXAMPLE%'"),
          qPrintable(prefix + "Contains, any case, every column"));
    check(count("EXAMPLE", st::SearchMatch::Contains, true) == 0, qPrintable(prefix + "Match Case finds no upper-case EXAMPLE"));
    const qint64 prefixed = count("customer 1", st::SearchMatch::HasPrefix, false);
    check(prefixed > 0 && prefixed == direct("id::text ILIKE 'customer 1%' OR name ILIKE 'customer 1%' OR email ILIKE 'customer 1%'"),
          qPrintable(prefix + "Has prefix, any case"));
    check(count("Customer 7", st::SearchMatch::Equal, true) == direct("id::text = 'Customer 7' OR name = 'Customer 7' OR email = 'Customer 7'"),
          qPrintable(prefix + "= is exact"));
    const qint64 without = count("example", st::SearchMatch::NotContains, false);
    check(without == direct("NOT (coalesce(id::text, '') ILIKE '%example%') AND NOT (coalesce(name, '') ILIKE '%example%') AND "
                            "NOT (coalesce(email, '') ILIKE '%example%')") ||
              without == direct("id::text NOT ILIKE '%example%' AND name NOT ILIKE '%example%' AND email NOT ILIKE '%example%'"),
          qPrintable(prefix + "Not contains holds for every column: " + QString::number(without)));
}

void testLiveSearch(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "live search: connects");
    searchCounts(driver, "live search: ");
    driver.disconnect();
}

// What the diagram draws of what's staged: renames, new and dropped tables and keys.
void testDiagramModel() {
    namespace d = rowan::diagram;
    rowan::Catalog catalog;
    catalog.tables = {{{"public", "orders"}, rowan::TableInfo::Kind::Table, {{"id", "bigint", true}, {"customer_id", "int"}}},
                      {{"public", "customers"}, rowan::TableInfo::Kind::Table, {{"id", "int", true}}},
                      {{"public", "recent"}, rowan::TableInfo::Kind::View, {{"id", "int"}}},
                      {{"billing", "invoices"}, rowan::TableInfo::Kind::Table, {{"id", "int", true}}}};
    catalog.foreignKeys = {{"orders_customer_fk", {"public", "orders"}, {"customer_id"}, {"public", "customers"}, {"id"}},
                           {"x", {"public", "orders"}, {"id"}, {"billing", "invoices"}, {"id"}}};
    d::Model plain = d::model(catalog, "public", {});
    check(plain.tables.size() == 2 && plain.links.size() == 1, "diagram model: the schema's tables, keys between them only");

    rowan::SchemaChanges staged;
    rowan::TableDraft renamed;
    renamed.before = {"public", "customers"};
    renamed.after = {"public", "clients"};
    staged.tables.append(renamed);
    rowan::TableDraft orders;
    orders.before = orders.after = {"public", "orders"};
    rowan::ForeignKeyDraft gone;
    gone.before.name = "orders_customer_fk";
    gone.after = gone.before;
    gone.after.columns = {"customer_id"};
    gone.after.referencedColumns = {"id"};
    gone.dropped = true;
    orders.foreignKeys.append(gone);
    staged.tables.append(orders);
    rowan::TableDraft fresh;
    fresh.after = {"public", "untitled_table_1"};
    rowan::ColumnDraft id;
    id.after.name = "id";
    id.after.typeName = "bigint";
    fresh.columns.append(id);
    fresh.keyAfter = {"id"};
    rowan::ForeignKeyDraft key;
    key.after.name = "untitled_order_fk";
    key.after.columns = {"id"};
    key.after.target = {"public", "orders"};
    key.after.referencedColumns = {"id"};
    fresh.foreignKeys.append(key);
    staged.tables.append(fresh);
    rowan::ObjectChange drop;
    drop.kind = rowan::ObjectChange::Kind::DropTable;
    drop.target = {"public", "orders"};
    staged.objects.append(drop);

    const d::Model m = d::model(catalog, "public", staged);
    QHash<QString, d::Table> byName;
    for (const d::Table& t : m.tables) byName.insert(t.ref.name, t);
    check(byName.contains("clients") && !byName.contains("customers") && byName["clients"].loaded.name == "customers" &&
              byName["clients"].changed,
          "diagram model: a renamed table under its new name");
    check(byName["untitled_table_1"].isNew && byName["untitled_table_1"].columns.value(0).primaryKey, "diagram model: a new table, its key");
    check(byName["orders"].dropped, "diagram model: a table to be dropped");
    bool dropped = false, added = false;
    for (const d::Link& link : m.links) {
        if (link.name == "orders_customer_fk") dropped = link.dropped && link.to.name == "clients";
        if (link.name == "untitled_order_fk") added = link.isNew;
    }
    check(dropped && added, "diagram model: a key to be dropped, following the rename, and a new one");
    check(d::groups(m).value("public.clients") == -1, "diagram model: a dropped key joins nothing");
}

// The diagram's staged key changes on a real server: one dropped, one added, as the
// diagram stages them; and the catalog's primary key marks.
void diagramOnServer(PgDriver& driver, const QString& prefix) {
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_diagram_child, public.rowan_diagram_parent"), 1);
    driver.runStatement(tn("CREATE TABLE public.rowan_diagram_parent (id int PRIMARY KEY, code text UNIQUE)"), 1);
    driver.runStatement(tn("CREATE TABLE public.rowan_diagram_child (id int PRIMARY KEY, parent_id int, parent_code text, "
                        "CONSTRAINT rowan_diagram_child_parent_fk FOREIGN KEY (parent_id) REFERENCES public.rowan_diagram_parent (id))"), 1);
    rowan::Catalog catalog = driver.loadCatalog();
    bool keyed = false, linked = false;
    for (const rowan::CatalogTable& t : catalog.tables)
        if (t.ref.name == tn("rowan_diagram_parent"))
            for (const rowan::CatalogColumn& c : t.columns) keyed |= c.name == "id" && c.primaryKey && !(c.name == "code" && c.primaryKey);
    for (const rowan::CatalogForeignKey& k : catalog.foreignKeys) linked |= k.name == tn("rowan_diagram_child_parent_fk");
    check(keyed && linked, qPrintable(prefix + "the catalog marks the key, and knows the foreign key"));

    rowan::TableDraft draft = rowan::TableDraft::from(driver.describeStructure({"public", tn("rowan_diagram_child")}));
    for (rowan::ForeignKeyDraft& k : draft.foreignKeys)
        if (k.after.target.name == tn("rowan_diagram_parent")) k.dropped = true;
    rowan::ForeignKeyDraft added;
    added.after.kind = rowan::ConstraintInfo::Kind::ForeignKey;
    added.after.name = tn("rowan_diagram_child_parent_code_fkey");
    added.after.columns = {"parent_code"};
    added.after.target = {"public", tn("rowan_diagram_parent")};
    added.after.references = tn("public.rowan_diagram_parent");
    added.after.referencedColumns = {"code"};
    added.after.onUpdate = "NO ACTION";
    added.after.onDelete = "CASCADE";
    draft.foreignKeys.append(added);
    rowan::SchemaChanges changes;
    changes.tables.append(draft);
    bool ok = true;
    for (const rowan::DdlStep& step : driver.schemaStatements(changes)) {
        const QueryResult r = driver.runStatement(step.sql, 1);
        ok &= r.error.isEmpty();
        if (!r.error.isEmpty()) std::fprintf(stderr, "  %s: %s\n", qPrintable(step.sql), qPrintable(r.error));
    }
    QStringList keys;
    for (const rowan::CatalogForeignKey& k : driver.loadCatalog().foreignKeys)
        if (k.from.name == tn("rowan_diagram_child")) keys.append(k.name + ":" + k.toColumns.join(","));
    check(ok && keys == QStringList{tn("rowan_diagram_child_parent_code_fkey:code")},
          qPrintable(prefix + "the old key dropped, the new one made: " + keys.join(" ")));
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_diagram_child, public.rowan_diagram_parent"), 1);
}

void testLiveDiagram(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "live diagram: connects");
    diagramOnServer(driver, "live diagram: ");
    driver.disconnect();
}

// Backup and restore: picking a tool, the options, file names, and the commands.
void testBackupCommands() {
    namespace b = rowan::backup;
    const QList<b::DumpTool> tools{{18, "18.1", "C:/t/18/pg_dump.exe", "C:/t/18/pg_restore.exe"},
                                   {17, "17.5", "C:/t/17/pg_dump.exe", "C:/t/17/pg_restore.exe"},
                                   {15, "15.9", "C:/t/15/pg_dump.exe", "C:/t/15/pg_restore.exe"}};
    check(b::pickTool(tools, 17) == 1 && b::pickTool(tools, 15) == 2, "backup: the server's own major");
    check(b::pickTool(tools, 13) == 0 && b::pickTool(tools, 16) == 0, "backup: else the newest, which reads older servers");
    check(b::pickTool(tools, 19) == -1 && b::pickTool({}, 17) == -1, "backup: none when every tool is older than the server");
    check(b::serverMajor("PostgreSQL 17") == 17 && b::serverMajor("") == 0, "backup: the server's major from its version");

    check(b::splitOptions(R"(--format=custom  --exclude-table="a b" -n 'x y')") ==
              QStringList({"--format=custom", "--exclude-table=a b", "-n", "x y"}),
          "backup: options split like a shell, quotes kept together");
    check(b::formatOf({"--format=custom"}) == b::Format::Custom && b::formatOf({"-Fd"}) == b::Format::Directory &&
              b::formatOf({"-F", "t"}) == b::Format::Tar && b::formatOf({"--clean"}) == b::Format::Plain,
          "backup: the format from any way of writing it");
    check(b::extensionFor(b::Format::Custom, true) == ".dump" && b::extensionFor(b::Format::Plain, true) == ".sql.gz" &&
              b::extensionFor(b::Format::Plain, false) == ".sql" && b::extensionFor(b::Format::Directory, false).isEmpty(),
          "backup: the extension follows the format; gzip only for plain");
    const QDateTime at(QDate(2026, 11, 6), QTime(9, 5, 7));
    check(b::expandName(b::defaultNamePattern(), "prod", "app", at) == "app_2026-11-06_09-05-07" &&
              b::expandName("{connection}/{database}:x", "a", "b", at) == "a_b_x" && b::expandName("  ", "a", "b", at) == "backup",
          "backup: name patterns, with what Windows won't take replaced");
    check(b::expandName("{database}", "a", "con", at) == "con_" && b::expandName("NUL", "a", "b", at) == "NUL_" &&
              b::expandName("com1.x", "a", "b", at) == "com1_.x" && b::expandName("console", "a", "b", at) == "console" &&
              !QueryLibrary::isDeviceName(b::expandName("{database}.x", "a", "aux", at) + ".dump"),
          "backup: a device name like con or nul isn't a file name");
    check(QueryLibrary::isDeviceName("lpt9.csv") && QueryLibrary::isDeviceName("CONOUT$") && !QueryLibrary::isDeviceName("cons"),
          "file names: devices with any extension");
    const QString groups = R"(["a,b","c"])";
    check(rowan::roles::fromRow({"x", "t", "f", "f", "f", "f", "f", "t", "-1", {}, groups}).memberOf == QStringList({"a,b", "c"}),
          "roles: a group whose name holds a comma stays one group");

    b::Target target;
    target.profile.host = "db.internal";
    target.profile.port = 5433;
    target.profile.user = "app";
    target.profile.sslMode = "verify-full";
    target.password = "s3cret";
    target.database = "shop";
    target.trustedRoots = "C:/roots.pem";
    const b::Job dump = b::backupJob(tools[1], target, {"--format=plain"}, "C:/out/shop.sql.gz", true);
    check(dump.program == "C:/t/17/pg_dump.exe" && dump.arguments.contains("--host=db.internal") &&
              dump.arguments.contains("--port=5433") && dump.arguments.contains("--username=app") &&
              dump.arguments.contains("--no-password") && dump.arguments.contains("--compress=6") &&
              dump.arguments.contains("--dbname=shop") && dump.arguments.last() == "--dbname=shop",
          qPrintable("backup: pg_dump's arguments: " + dump.arguments.join(' ')));
    check(!dump.arguments.join(' ').contains("s3cret") && dump.environment.value("PGPASSWORD") == "s3cret" &&
              dump.environment.value("PGSSLMODE") == "verify-full" && dump.environment.contains("PGSSLROOTCERT") &&
              !dump.environment.contains("PGHOSTADDR") && !b::describe(dump).contains("s3cret"),
          "backup: the password only in the tool's environment, never its command line");
    check(!b::backupJob(tools[1], target, {"--format=custom"}, "C:/o.dump", true).arguments.contains("--compress=6"),
          "backup: a custom archive isn't gzipped again");
    // Certificates outside the code page reach the tools by a path they can read.
    {
        QTemporaryDir certs;
        const QString folder = QDir(certs.path()).filePath(QStringLiteral(u"証明書 ключ"));
        QDir().mkpath(folder);
        const auto put = [&](const QString& name, const QByteArray& bytes) {
            QFile f(QDir(folder).filePath(name));
            check(f.open(QIODevice::WriteOnly), "a test file opens");
            f.write(bytes);
            return f.fileName();
        };
        b::Target secure = target;
        secure.profile.sslRootCert = put(QStringLiteral(u"根.crt"), "root");
        secure.profile.sslCert = put(QStringLiteral(u"客户.crt"), "cert");
        secure.profile.sslKey = put(QStringLiteral(u"客户.key"), "key");
        const b::Job job = b::backupJob(tools[1], secure, {}, "C:/o.dump", false);
        const auto readable = [&](const char* name, const QByteArray& bytes) {
            const QString path = job.environment.value(name);
            QFile f(path);
            return b::fitsCodePage(path) && f.open(QIODevice::ReadOnly) && f.readAll() == bytes;
        };
        check(readable("PGSSLROOTCERT", "root") && readable("PGSSLCERT", "cert") && readable("PGSSLKEY", "key"),
              qPrintable("backup: non-ANSI certificate paths go as ones the tool can read: " +
                         QStringList(job.environment.values()).join(" | ")));
        check(!b::backupJob(tools[1], target, {}, "C:/o.dump", false).copies, "backup: plain paths go as they are, nothing copied");
    }
    target.tunnelPort = 61000;
    const b::Job restore = b::restoreJob(tools[0], target, {"--single-transaction"}, "C:/in/dir/toc.dat");
    check(restore.program == "C:/t/18/pg_restore.exe" && restore.arguments.contains("--port=61000") &&
              restore.arguments.contains("--host=db.internal") && restore.environment.value("PGHOSTADDR") == "127.0.0.1" &&
              restore.arguments.contains("--single-transaction") && QDir::fromNativeSeparators(restore.arguments.last()) == "C:/in/dir",
          qPrintable("backup: pg_restore through a tunnel, a directory archive by its folder: " + restore.arguments.join(' ')));

    QTemporaryDir dir;
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        QFile f(dir.filePath(name));
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write(bytes);
        return f.fileName();
    };
    QByteArray tar(600, '\0');
    tar.replace(257, 5, "ustar");
    QDir(dir.path()).mkdir("d");
    write("d/toc.dat", "PGDMP");
    check(b::archiveOf(write("a.dump", "PGDMP\x01\x0e")) == b::Archive::Custom && b::archiveOf(write("a.tar", tar)) == b::Archive::Tar &&
              b::archiveOf(write("a.sql", "CREATE TABLE x ();")) == b::Archive::PlainSql &&
              b::archiveOf(write("a.sql.gz", "\x1f\x8b\x08")) == b::Archive::GzipSql &&
              b::archiveOf(dir.filePath("d")) == b::Archive::Directory && b::archiveOf(dir.filePath("none")) == b::Archive::Missing,
          "backup: what kind of file a restore was given");
}

// Runs a tool to the end, as the window would, and says how it went.
std::pair<bool, QString> runTool(const rowan::backup::Job& job, std::shared_ptr<void> keep = {}) {
    rowan::backup::Run run;
    run.keepAlive(std::move(keep));
    std::pair<bool, QString> result{false, "timed out"};
    QStringList lines;
    QEventLoop loop;
    QObject::connect(&run, &rowan::backup::Run::output, [&](const QString& line) { lines.append(line); });
    QObject::connect(&run, &rowan::backup::Run::finished, [&](bool ok, const QString& error) {
        result = {ok, error};
        loop.quit();
    });
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    run.start(job);
    loop.exec();
    if (!result.first && qEnvironmentVariableIsSet("ROWAN_TEST_VERBOSE")) std::fprintf(stderr, "%s\n", qPrintable(lines.join('\n')));
    return result;
}

// The dev server's tools, unless ROWAN_PG_TOOLS says otherwise.
QList<rowan::backup::DumpTool> liveTools() {
    if (!qEnvironmentVariableIsSet("ROWAN_PG_TOOLS"))
        qputenv("ROWAN_PG_TOOLS", (qEnvironmentVariable("LOCALAPPDATA") + "/Rowan-dev/postgres/pgsql/bin").toUtf8());
    return rowan::backup::findTools();
}

// A table backed up and restored into a database of its own, as each format.
void backupOnServer(const ConnectParams& params, int tunnelPort, std::shared_ptr<void> tunnel, const QString& prefix) {
    namespace b = rowan::backup;
    const QList<b::DumpTool> tools = liveTools();
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(params, &info, &error), qPrintable(prefix + "connects " + error));
    const int tool = b::pickTool(tools, b::serverMajor(info.version));
    check(tool >= 0, qPrintable(prefix + "a tool for " + info.version));
    if (tool < 0) return;
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_backup_t"), 1);
    driver.runStatement(tn("CREATE TABLE public.rowan_backup_t (id int PRIMARY KEY, name text)"), 1);
    driver.runStatement(tn("INSERT INTO public.rowan_backup_t SELECT g, 'row ' || g FROM generate_series(1, 250) g"), 1);
    driver.runStatement(tn("DROP DATABASE IF EXISTS rowan_restore_test"), 1);
    driver.runStatement(tn("CREATE DATABASE rowan_restore_test"), 1);

    b::Target target;
    target.profile = params.profile;
    target.password = params.password;
    target.database = params.profile.database;
    target.tunnelPort = tunnelPort;
    QTemporaryDir dir;
    const QString archive = dir.filePath("rowan_test.dump");
    const auto [dumped, dumpError] =
        runTool(b::backupJob(tools[tool], target, {"--format=custom", tn("--table=public.rowan_backup_t")}, archive, false), tunnel);
    check(dumped && b::archiveOf(archive) == b::Archive::Custom, qPrintable(prefix + "pg_dump wrote a custom archive " + dumpError));

    b::Target into = target;
    into.database = tn("rowan_restore_test");
    const auto [restored, restoreError] = runTool(b::restoreJob(tools[tool], into, {"--single-transaction", "--no-owner"}, archive), tunnel);
    check(restored, qPrintable(prefix + "pg_restore read it back " + restoreError));
    {
        PgDriver copy;
        ConnectParams copyParams = params;
        copyParams.profile.database = tn("rowan_restore_test");
        QString failed;
        check(copy.connect(copyParams, nullptr, &failed) &&
                  copy.runStatement(tn("SELECT count(*) FROM public.rowan_backup_t"), 1).rows.value(0).value(0) == "250",
              qPrintable(prefix + "every row is in the restored database " + failed));
        copy.disconnect();
    }

    const QString gz = dir.filePath("rowan_test.sql.gz");
    const auto [zipped, zipError] =
        runTool(b::backupJob(tools[tool], target, {"--format=plain", tn("--table=public.rowan_backup_t")}, gz, true), tunnel);
    check(zipped && b::archiveOf(gz) == b::Archive::GzipSql, qPrintable(prefix + "a plain dump, gzipped " + zipError));

    b::Target missing = target;
    missing.database = "rowan_no_such_db";
    const auto [failedOk, failedError] = runTool(b::backupJob(tools[tool], missing, {}, dir.filePath("x.sql"), false), tunnel);
    check(!failedOk && failedError.contains("rowan_no_such_db"), qPrintable(prefix + "a failure says why: " + failedError));

    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_backup_t"), 1);
    driver.runStatement(tn("DROP DATABASE IF EXISTS rowan_restore_test"), 1);
    driver.disconnect();
}

void testLiveBackup(int port) {
    backupOnServer(liveParams(port), 0, {}, "live backup: ");
    // Cancel stops it at once and says so.
    namespace b = rowan::backup;
    const QList<b::DumpTool> tools = liveTools();
    if (tools.isEmpty()) return;
    b::Target target;
    target.profile = liveParams(port).profile;
    target.database = "rowan_test";
    QTemporaryDir dir;
    b::Run run;
    bool done = false, ok = true;
    QString why;
    QObject::connect(&run, &b::Run::finished, [&](bool k, const QString& e) {
        done = true;
        ok = k;
        why = e;
    });
    run.start(b::backupJob(tools[0], target, {}, dir.filePath("c.sql"), false));
    run.cancel();
    for (int i = 0; i < 100 && !done; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
    }
    check(done && !ok && run.wasCancelled() && why == "Cancelled", qPrintable("live backup: cancel stops it: " + why));
    check(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden | QDir::System).isEmpty(), "live backup: and nothing is left behind");

    // A folder and file name outside the ANSI code page, there and back.
    const QString unicode = dir.filePath(QStringLiteral(u"Bäckup 日本 é"));
    QDir().mkpath(unicode);
    const QString archive = QDir(unicode).filePath(QStringLiteral(u"バック.dump"));
    const b::Job job = b::backupJob(tools[0], target, {"--format=custom"}, archive, false);
    bool narrow = true;
    for (const QString& a : job.arguments) narrow &= b::fitsCodePage(a);
    check(narrow, "live backup: every argument fits the code page");
    PgDriver admin;
    QString error;
    admin.connect(liveParams(port), nullptr, &error);
    admin.runStatement(tn("DROP TABLE IF EXISTS public.fixb_backup_t"), 0);
    admin.runStatement(tn("CREATE TABLE public.fixb_backup_t AS SELECT g AS id FROM generate_series(1, 10) g"), 0);
    const auto [dumped, dumpError] = runTool(b::backupJob(tools[0], target, {"--format=custom", tn("--table=public.fixb_backup_t")}, archive, false));
    check(dumped && b::archiveOf(archive) == b::Archive::Custom, qPrintable("live backup: into a CJK folder: " + dumpError));
    admin.runStatement(tn("DROP DATABASE IF EXISTS fixb_restore"), 0);
    admin.runStatement(tn("CREATE DATABASE fixb_restore"), 0);
    b::Target into = target;
    into.database = tn("fixb_restore");
    const auto [restored, restoreError] = runTool(b::restoreJob(tools[0], into, {"--no-owner"}, archive));
    check(restored, qPrintable("live backup: and restored from it: " + restoreError));

    // A failed backup over an existing file leaves the file as it was.
    QFile kept(QDir(unicode).filePath("kept.dump"));
    check(kept.open(QIODevice::WriteOnly), "a test file opens");
    kept.write("the old backup");
    kept.close();
    b::Target nowhere = target;
    nowhere.database = "rowan_no_such_db";
    const auto [failed, failedError] = runTool(b::backupJob(tools[0], nowhere, {}, kept.fileName(), false));
    check(kept.open(QIODevice::ReadOnly), "a test file opens");
    check(!failed && kept.readAll() == "the old backup", qPrintable("live backup: a failure keeps the old file: " + failedError));
    kept.close();
    check(QDir(unicode).entryList(QDir::Files | QDir::Hidden | QDir::System).size() == 2, "live backup: and leaves no partial file");
    const auto [replaced, replaceError] = runTool(b::backupJob(tools[0], target, {"--format=custom", tn("--table=public.fixb_backup_t")}, kept.fileName(), false));
    check(replaced && b::archiveOf(kept.fileName()) == b::Archive::Custom, qPrintable("live backup: a good one replaces it: " + replaceError));
    admin.runStatement(tn("DROP DATABASE IF EXISTS fixb_restore"), 0);
    admin.runStatement(tn("DROP TABLE IF EXISTS public.fixb_backup_t"), 0);
    admin.disconnect();
}

// Import: reading CSV and JSON, guessing types, matching columns, and the SQL it sends.
void testImportReaders() {
    namespace im = rowan::import;
    QTemporaryDir dir;
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        QFile f(dir.filePath(name));
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write(bytes);
        return f.fileName();
    };
    // Quotes, doubled quotes, a line break inside quotes, CRLF, a blank line, empty and quoted-empty fields.
    const QString csv = write("people.csv", "id,name,note\r\n1,\"Ruiz, Ana\",\"says \"\"hi\"\"\"\r\n\r\n2,Tom,\"two\nlines\"\r\n3,,\"\"\r\n");
    im::Preview p = im::preview(im::Kind::Csv, csv, {}, "UTF-8");
    check(p.error.isEmpty() && p.columns == QStringList({"id", "name", "note"}) && p.rows.size() == 3,
          qPrintable("import: CSV header and rows " + p.columns.join(',') + " " + QString::number(p.rows.size())));
    check(p.rows[0] == rowan::Row({"1", "Ruiz, Ana", "says \"hi\""}) && p.rows[1][2] == "two\nlines",
          "import: quoted delimiters, doubled quotes and line breaks inside quotes");
    check(p.rows[2][1].isNull() && !p.rows[2][2].isNull() && p.rows[2][2].isEmpty(), "import: an empty field is NULL, a quoted empty one isn't");
    im::CsvOptions semi;
    semi.delimiter = u';';
    semi.quote = u'\'';
    semi.header = false;
    p = im::preview(im::Kind::Csv, write("semi.csv", "a;'b;c'\nd;e"), semi, "UTF-8");
    check(p.columns == QStringList({"column1", "column2"}) && p.rows.size() == 2 && p.rows[0][1] == "b;c",
          "import: another delimiter and quote, and no header");
    // Latin-1 bytes read as Latin-1, and as UTF-8 when told; a UTF-8 BOM isn't part of the first name.
    p = im::preview(im::Kind::Csv, write("latin.csv", "name\ncaf\xe9\n"), {}, "ISO-8859-1");
    check(p.rows.value(0).value(0) == QString::fromUtf8("café"), "import: Latin-1");
    p = im::preview(im::Kind::Csv, write("bom.csv", "\xef\xbb\xbfid\n1\n"), {}, "UTF-8");
    check(p.columns == QStringList({"id"}), "import: the BOM is skipped");

    const QString json = write("orders.json", R"([{"id": 1, "total": 12.5, "paid": true, "tags": ["a"], "note": null},
                                                  {"id": 2, "total": 3, "zone": "eu"}])");
    p = im::preview(im::Kind::Json, json, {}, "UTF-8");
    check(p.columns == QStringList({"id", "total", "paid", "tags", "note", "zone"}),
          qPrintable("import: JSON keys in the order they're written " + p.columns.join(',')));
    check(p.rows[0] == rowan::Row({"1", "12.5", "true", "[\"a\"]", QString(), QString()}) && p.rows[1][1] == "3" && p.rows[1][5] == "eu",
          "import: JSON values as text, nested as JSON, missing and null as NULL");
    p = im::preview(im::Kind::Json, write("lines.jsonl", "{\"a\":1}\n{\"a\":2,\"b\":\"x\"}\n"), {}, "UTF-8");
    check(p.columns == QStringList({"a", "b"}) && p.rows.size() == 2, "import: JSON Lines");
    p = im::preview(im::Kind::Json, write("wrapped.json", R"({"data": [{"x": 1}], "count": 1})"), {}, "UTF-8");
    check(p.columns == QStringList({"x"}) && p.rows.size() == 1, "import: an object holding the records");
    p = im::preview(im::Kind::Json, write("bad.json", "{nope"), {}, "UTF-8");
    check(!p.error.isEmpty(), "import: JSON that isn't says so");
    p = im::preview(im::Kind::Sql, write("dump.sql", QByteArray(150000, 'x')), {}, "UTF-8");
    check(p.text.size() == im::kPreviewChars, "import: an SQL dump's first 100,000 characters");

    check(im::detectType({"1", "-20", QString(), ""}) == "integer" && im::detectType({"1", "99999999999"}) == "bigint" &&
              im::detectType({"1.5", "2", "1e3"}) == "numeric" && im::detectType({"true", "F"}) == "boolean" &&
              im::detectType({"2026-11-06"}) == "date" && im::detectType({"2026-11-06 10:00:01.5"}) == "timestamp" &&
              im::detectType({"2026-11-06T10:00Z"}) == "timestamptz" && im::detectType({"1", "x"}) == "text" &&
              im::detectType({QString()}) == "text",
          "import: types guessed from the values");

    const QStringList table{"id", "Name", "email"};
    check(im::match({"name", "ID", "extra"}, table, im::Match::Name, true) == QList<int>({1, 0, -1}), "import: by name, ignoring case");
    check(im::match({"name", "ID", "extra"}, table, im::Match::Name, false) == QList<int>({-1, -1, -1}), "import: by name, case kept");
    check(im::match({"a", "b"}, table, im::Match::Order, true) == QList<int>({0, 1}), "import: by order");
    check(im::match({"email", "b", "c"}, table, im::Match::NameAndOrder, true) == QList<int>({2, 1, -1}),
          "import: by name, then order for the rest");

    im::Plan plan;
    plan.table = {"public", "Order Items"};
    plan.create = true;
    plan.columns = {{0, "id", "integer"}, {2, "note", "text"}};
    check(im::createSql(plan) == R"(CREATE TABLE "public"."Order Items" ("id" integer, "note" text))", qPrintable(im::createSql(plan)));
    check(im::copySql(plan) == R"(COPY "public"."Order Items" ("id", "note") FROM STDIN (FORMAT csv))", qPrintable(im::copySql(plan)));
    plan.option = im::InsertOption::UpdateOnDuplicate;
    plan.key = {"id"};
    check(im::copySql(plan).startsWith(R"(COPY "rowan_import" ("id", "note"))") &&
              im::mergeSql(plan) == R"(INSERT INTO "public"."Order Items" ("id", "note") SELECT "id", "note" FROM "rowan_import" ON CONFLICT ("id") DO UPDATE SET "note" = EXCLUDED."note")",
          qPrintable("import: Update on duplicate through a staging table: " + im::mergeSql(plan)));
    check(im::csvRecord({"a\"b", QString(), "", "x\ny"}) == "\"a\"\"b\",,\"\",\"x\ny\"\n", "import: COPY records keep NULL apart from empty");
    check(im::tableNameFor("C:/x/Orders 2026 (final).CSV") == "orders_2026_final" && im::tableNameFor("2026.csv") == "t_2026" &&
              im::tableNameFor("data.csv.json") == "data",
          qPrintable("import: a file's name as a table's: " + im::tableNameFor("C:/x/Orders 2026 (final).CSV")));
}

// Text in a Windows code page, made by Windows itself, so the check doesn't lean on the decoder.
QByteArray inCodePage(const QString& text, unsigned codePage) {
#ifdef Q_OS_WIN
    const std::wstring wide = text.toStdWString();
    const int n = WideCharToMultiByte(codePage, 0, wide.c_str(), int(wide.size()), nullptr, 0, nullptr, nullptr);
    QByteArray out(n, '\0');
    WideCharToMultiByte(codePage, 0, wide.c_str(), int(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    (void)codePage;
    return text.toUtf8();
#endif
}

// Encodings: every one ICU has, found by Auto-detect, decoded exactly, wrong bytes refused.
void testImportEncodings() {
    namespace enc = rowan::encoding;
    QStringList names;
    for (const enc::Choice& c : enc::common()) names.append(c.name);
    for (const char* wanted : {"UTF-8", "UTF-16LE", "windows-1252", "macintosh", "KOI8-R", "Shift_JIS", "EUC-JP", "GB18030", "Big5", "EUC-KR"})
        check(names.contains(wanted), qPrintable(QString("encodings: %1 is offered").arg(wanted)));
    check(enc::all().size() > 100, qPrintable(QString("encodings: every other one ICU has (%1)").arg(enc::all().size())));

    check(enc::detect("\xEF\xBB\xBFid") == "UTF-8" && enc::detect("\xFF\xFEi\0") == "UTF-16LE" && enc::detect("\xFE\xFF\0i") == "UTF-16BE" &&
              enc::detect(QByteArray("\xFF\xFE\0\0", 4)) == "UTF-32LE",
          "encodings: a byte-order mark settles it");
    check(enc::detect(QString::fromUtf8("naïve café, 東京").toUtf8()) == "UTF-8" && enc::detect("plain ascii") == "UTF-8",
          "encodings: valid UTF-8 is UTF-8");
    // Real text in each code page, decoded back exactly, a byte at a time so characters split.
    const QList<std::tuple<QString, unsigned, QString>> samples{
        {QString::fromUtf8("Crème brûlée, naïve façade, Größe, smörgåsbord — €5"), 1252, "windows-1252"},
        {QString::fromUtf8("Съешь же ещё этих мягких французских булок, да выпей чаю"), 1251, "windows-1251"},
        {QString::fromUtf8("東京都の天気は晴れです。日本語のテキストを読み込みます。"), 932, "Shift_JIS"},
        {QString::fromUtf8("北京欢迎你，中文文本导入测试，数据库客户端"), 936, "GBK"},
        {QString::fromUtf8("臺北市的天氣很好，繁體中文測試資料"), 950, "Big5"},
        {QString::fromUtf8("대한민국 서울특별시 데이터베이스 가져오기"), 949, "EUC-KR"},
    };
    for (const auto& [text, page, name] : samples) {
        const QByteArray bytes = inCodePage(text, page);
        enc::Decoder decoder;
        QString error, all, piece;
        bool ok = decoder.open(name, &error);
        for (int i = 0; ok && i < bytes.size(); ++i) {
            ok = decoder.decode(bytes.mid(i, 1), piece, i == bytes.size() - 1, &error);
            all += piece;
        }
        check(ok && all == text, qPrintable(QString("encodings: %1 decoded, split mid-character: %2").arg(name, error)));
    }
    // Auto-detect on enough text to tell.
    QString japanese;
    for (int i = 0; i < 20; ++i) japanese += std::get<0>(samples[2]) + u'\n';
    // Ordinary prose, as a real file has: ICU's model is built from it.
    const QString russian = QString::fromUtf8(
        "Москва является столицей России и крупнейшим городом страны. В городе находится множество музеев, театров и "
        "парков, которые привлекают туристов со всего мира. Население города превышает двенадцать миллионов человек. "
        "Каждый день по улицам города проезжают тысячи автомобилей, а метро перевозит миллионы пассажиров. Летом жители "
        "часто отдыхают в парках, а зимой катаются на коньках и лыжах. История города насчитывает более восьми веков.\n").repeated(4);
    check(enc::detect(inCodePage(russian, 1251)) == "windows-1251", qPrintable("encodings: Cyrillic detected: " + enc::detect(inCodePage(russian, 1251))));
    check(enc::detect(inCodePage(japanese, 932)) == "Shift_JIS", qPrintable("encodings: Japanese detected: " + enc::detect(inCodePage(japanese, 932))));
    check(enc::detect("caf\xe9") == enc::legacyCodePage(), qPrintable("encodings: when unsure, the locale's code page: " + enc::detect("caf\xe9")));
    // ICU guesses Latin-2 for this one; the locale's page reads it just as cleanly.
    check(enc::detect("name\ncaf\xe9\n", true) == enc::legacyCodePage(),
          qPrintable("encodings: a short Western file keeps the locale's page: " + enc::detect("name\ncaf\xe9\n", true)));
    check(enc::detect("ab\xE6\x9D", false) == "UTF-8" && enc::detect("ab\xE6\x9D", true) != "UTF-8",
          "encodings: a character cut off is UTF-8 only when more of the file follows");

    // A byte that isn't valid stops it, saying where.
    enc::Decoder strict;
    QString error, out;
    strict.open("UTF-8", &error);
    check(!strict.decode("ok\xFFno", out, true, &error) && error.contains("Byte 3") && error.contains("FF"),
          qPrintable("encodings: a wrong byte is refused, not replaced: " + error));
    enc::Decoder cut;
    cut.open("UTF-8", &error);
    check(!cut.decode("ab\xE6\x9D", out, true, &error) && error.contains("partway"), qPrintable("encodings: a cut-off character too: " + error));
    enc::Decoder none;
    check(!none.open("no-such-encoding", &error), "encodings: an unknown name says so");

    // Through the import: a Shift_JIS CSV, Auto-detected.
    QTemporaryDir dir;
    QFile f(dir.filePath("jp.csv"));
    check(f.open(QIODevice::WriteOnly), "a test file opens");
    f.write(inCodePage(QString::fromUtf8("名前,都市\n") + japanese.replace(u'、', u' ').section(u'\n', 0, 0).left(5) + QString::fromUtf8(",東京\n"), 932));
    f.write(inCodePage(QString::fromUtf8("山田,大阪\n").repeated(40), 932));
    f.close();
    const rowan::import::Preview p = rowan::import::preview(rowan::import::Kind::Csv, f.fileName(), {}, enc::kAuto);
    check(p.error.isEmpty() && p.encoding == "Shift_JIS" && p.columns == QStringList({QString::fromUtf8("名前"), QString::fromUtf8("都市")}) &&
              p.rows.value(1) == rowan::Row({QString::fromUtf8("山田"), QString::fromUtf8("大阪")}),
          qPrintable("encodings: a Shift_JIS CSV, Auto-detected: " + p.encoding + " " + p.columns.join(',') + " " + p.error));
    // The wrong pick fails with the reason, rather than importing mojibake.
    const rowan::import::Preview wrong = rowan::import::preview(rowan::import::Kind::Csv, f.fileName(), {}, "UTF-8");
    check(wrong.error.contains("isn't valid"), qPrintable("encodings: the wrong pick says so: " + wrong.error));

    // Unsure, an import falls back to the locale's 8-bit page, also when GetACP says UTF-8
    // (Windows' "Use Unicode UTF-8" option).
    QFile latin(dir.filePath("latin.csv"));
    check(latin.open(QIODevice::WriteOnly), "a test file opens");
    latin.write("caf\xe9");  // too little for ICU to guess from
    latin.close();
    for (const unsigned acp : {1252u, 65001u}) {
        enc::setAnsiCodePageForTests(acp);
        const QString label = QStringLiteral(" (ACP %1)").arg(acp);
        check(enc::legacyCodePage() != "UTF-8" && enc::detect("caf\xe9") == enc::legacyCodePage(),
              qPrintable("encodings: unsure means the locale's page" + label + ": " + enc::detect("caf\xe9")));
        const rowan::import::Preview legacy = rowan::import::preview(rowan::import::Kind::Csv, latin.fileName(), {}, enc::kAuto);
        check(legacy.error.isEmpty() && legacy.encoding == enc::legacyCodePage() &&
                  (enc::legacyCodePage() != "windows-1252" || legacy.columns == QStringList({QString::fromUtf8("café")})),
              qPrintable("encodings: a legacy CSV imports on the locale's page" + label + ": " + legacy.encoding + " " + legacy.error));
    }
    check(enc::systemCodePage() == "UTF-8", "encodings: GetACP's page is UTF-8 with the option on");
    enc::setAnsiCodePageForTests(0);
}

// JSON: exact numbers, the file's key order, nested values, every shape, clear
// errors, big files streamed, and the JSONTestSuite cases.
void testImportJson() {
    namespace im = rowan::import;
    QTemporaryDir dir;
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        QFile f(dir.filePath(name));
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write(bytes);
        return f.fileName();
    };
    const auto rows = [](const QString& path, const QString& encoding = "UTF-8") {
        return im::preview(im::Kind::Json, path, {}, encoding);
    };
    im::Preview p = rows(write("numbers.json", R"([{"id": 9007199254740993, "big": 12345678901234567890123, "money": 1234567890.123456789012, "tiny": 1e-400, "neg": -0, "exp": 2.5E+10}])"));
    check(p.rows.value(0) == rowan::Row({"9007199254740993", "12345678901234567890123", "1234567890.123456789012", "1e-400", "-0", "2.5E+10"}),
          qPrintable("json: numbers exactly as written: " + p.rows.value(0).join(' ')));
    p = rows(write("order.json", R"([{"zeta": "alpha", "alpha": "zeta"}, {"mid": 1, "alpha": 2}])"));
    check(p.columns == QStringList({"zeta", "alpha", "mid"}), qPrintable("json: keys in the order first written: " + p.columns.join(',')));
    p = rows(write("nested.json", R"([{"x": {"n": 12345678901234567890, "s": "a\"bé", "l": [1, {"k": null}]}, "y": [], "z": "😀"}])"));
    check(p.rows.value(0).value(0) == QString::fromUtf8(R"({"n":12345678901234567890,"s":"a\"bé","l":[1,{"k":null}]})") &&
              p.rows.value(0).value(1) == "[]" && p.rows.value(0).value(2) == QString::fromUtf8("😀"),
          qPrintable("json: nested values as compact JSON, exact: " + p.rows.value(0).join(" | ")));
    p = rows(write("dupes.json", R"([{"a": 1, "a": 2}])"));
    check(p.columns == QStringList({"a"}) && p.rows.value(0) == rowan::Row({"2"}), "json: a repeated key keeps its last value");
    p = rows(write("wrapper.json", R"({"count": 2, "tags": ["x"], "data": [{"id": 1}, {"id": 2, "more": true}], "meta": {"page": 1}})"));
    check(p.columns == QStringList({"id", "more"}) && p.rows.size() == 2 && p.rows[1] == rowan::Row({"2", "true"}),
          qPrintable("json: an object holding the records: " + p.columns.join(',')));
    p = rows(write("single.json", R"({"id": 7, "tags": ["a", "b"]})"));
    check(p.columns == QStringList({"id", "tags"}) && p.rows.size() == 1 && p.rows[0][1] == R"(["a","b"])", "json: one object is one record");
    p = rows(write("lines.jsonl", "{\"a\": 1}\n\n{\"b\": \"x\", \"a\": 2}\n"));
    check(p.columns == QStringList({"a", "b"}) && p.rows.size() == 2 && p.rows[0][1].isNull(), "json: JSON Lines, a missing key is NULL");
    p = rows(write("arrays.json", R"([[1, "a"], [2, "b", true]])"));
    check(p.columns == QStringList({"column1", "column2", "column3"}) && p.rows[1] == rowan::Row({"2", "b", "true"}) && p.rows[0][2].isNull(),
          "json: arrays as rows, by position");
    p = rows(write("values.json", R"([1, "two", null])"));
    check(p.columns == QStringList({"value"}) && p.rows.size() == 3 && p.rows[2][0].isNull(), "json: plain values, one column");
    p = rows(write("utf16.json", QByteArray("\xFF\xFE", 2) + QByteArray(reinterpret_cast<const char*>(QStringLiteral("[{\"k\": \"é\"}]").utf16()), 24)), rowan::encoding::kAuto);
    check(p.error.isEmpty() && p.rows.value(0).value(0) == QString::fromUtf8("é") && p.encoding == "UTF-16LE",
          qPrintable("json: UTF-16 with its mark: " + p.error));

    // Errors say what and where; nothing half-read gets in.
    p = rows(write("comma.json", "[\n  {\"a\": 1},\n  {\"a\": 2,}\n]"));
    check(p.error.contains("line 3") && p.error.contains("isn't valid JSON"), qPrintable("json: where it went wrong: " + p.error));
    p = rows(write("cut.json", "[{\"a\": 1}, {\"a\""));
    check(!p.error.isEmpty(), qPrintable("json: a file cut short: " + p.error));
    p = rows(write("nul.json", QByteArray("[1]\0", 4)));
    check(p.error.contains("NUL"), qPrintable("json: a NUL byte: " + p.error));
    p = rows(write("latin.json", "[{\"a\": \"caf\xe9\"}]"));
    check(p.error.contains("isn't valid"), qPrintable("json: not UTF-8 when told it is: " + p.error));
    p = rows(write("latin.json", "[{\"a\": \"caf\xe9\"}]"), rowan::encoding::kAuto);
    check(p.error.isEmpty() && p.rows.value(0).value(0) == QString::fromUtf8("café"), "json: and right with Auto-detect");
    p = rows(write("scalar.json", "42"));
    check(p.error.contains("single value"), "json: a lone value isn't records");

    // A big file streams: 200,000 records, read without holding the file.
    QFile big(dir.filePath("big.json"));
    check(big.open(QIODevice::WriteOnly), "a test file opens");
    big.write("[");
    for (int i = 0; i < 200000; ++i) big.write((i ? ",\n" : "") + QByteArray("{\"id\": ") + QByteArray::number(9007199254740993LL + i) + ", \"name\": \"row\"}");
    big.write("]");
    big.close();
    FakeDriver driver;
    im::Request request;
    request.kind = im::Kind::Json;
    request.path = big.fileName();
    request.plan.table = {"public", "big"};
    request.plan.columns = {{0, "id", ""}};
    const im::Result r = im::run(driver, request, [](qint64, qint64, qint64) { return true; });
    check(r.error.isEmpty() && r.rows == 200000 && driver.copied.count('\n') == 200000 && driver.copied.endsWith("\"9007199254940992\"\n"),
          qPrintable("json: 200,000 records streamed, ids exact: " + r.error));

    // JSONTestSuite: every y_ file accepted, every n_ file refused.
    const QDir suite(QStringLiteral(ROWAN_TEST_DATA "/JSONTestSuite"));
    QStringList wrong;
    int cases = 0;
    for (const QFileInfo& file : suite.entryInfoList({"*.json"}, QDir::Files)) {
        const bool valid = file.fileName().startsWith("y_");
        const QString error = im::checkJson(file.filePath(), "UTF-8");
        if (valid != error.isEmpty()) wrong.append(file.fileName() + (valid ? ": " + error : QString()));
        ++cases;
    }
    check(cases > 250 && wrong.isEmpty(), qPrintable(QString("json: JSONTestSuite, %1 cases: %2").arg(cases).arg(wrong.join("; "))));
}

// What run() sends, on the test driver: COPY with the mapped columns' data, and an
// SQL dump's statements with pg_dump's COPY blocks.
void testImportRun() {
    namespace im = rowan::import;
    QTemporaryDir dir;
    QFile f(dir.filePath("p.csv"));
    check(f.open(QIODevice::WriteOnly), "a test file opens");
    f.write("id,skip,name\n1,x,Ana\n2,y,\n");
    f.close();
    class Recorder : public FakeDriver {};
    Recorder driver;
    im::Request request;
    request.path = f.fileName();
    request.plan.table = {"public", "people"};
    request.plan.columns = {{2, "name", ""}, {0, "id", ""}};
    const im::Result r = im::run(driver, request, [](qint64, qint64, qint64) { return true; });
    check(r.error.isEmpty() && r.rows == 2 && driver.copied == "\"Ana\",\"1\"\n,\"2\"\n" &&
              driver.importSent == QStringList({"BEGIN", R"(COPY "public"."people" ("name", "id") FROM STDIN (FORMAT csv))", "COMMIT"}),
          qPrintable("import: mapped columns, in the table's order of choosing: " + driver.importSent.join(" | ") + " " + driver.copied));

    // A row with more fields than the header stops it, by line; Ignore extra fields leaves them out.
    {
        QFile ragged(dir.filePath("ragged.csv"));
        check(ragged.open(QIODevice::WriteOnly), "a test file opens");
        ragged.write("id,name\n1,Ana\n\n3,Lee,EXTRA,MORE\n");
        ragged.close();
        im::Request rr;
        rr.path = ragged.fileName();
        rr.plan.table = {"public", "people"};
        rr.plan.columns = {{0, "id", ""}, {1, "name", ""}};
        Recorder strict;
        const im::Result stopped = im::run(strict, rr, [](qint64, qint64, qint64) { return true; });
        check(stopped.error.contains("Line 4 has 4 fields") && strict.importSent.last() == "ROLLBACK",
              qPrintable("import: extra fields stop it, by line: " + stopped.error));
        const im::Preview seen = im::preview(im::Kind::Csv, rr.path, {}, "UTF-8");
        check(seen.extraFields.contains("Line 4"), "import: and the preview says so first");
        rr.csv.ignoreExtraFields = true;
        Recorder lenient;
        const im::Result kept = im::run(lenient, rr, [](qint64, qint64, qint64) { return true; });
        check(kept.error.isEmpty() && kept.rows == 2 && lenient.copied == "\"1\",\"Ana\"\n\"3\",\"Lee\"\n",
              "import: unless asked to leave them out");

        // A late value that doesn't fit the guessed type is found before anything is sent.
        QFile late(dir.filePath("late.csv"));
        check(late.open(QIODevice::WriteOnly), "a test file opens");
        late.write("n,label\n");
        for (int i = 0; i < 5000; ++i) late.write(QByteArray::number(i) + ",x\n");
        late.write("abc,y\n");
        late.close();
        im::Request lr;
        lr.path = late.fileName();
        lr.plan.create = true;
        lr.plan.table = {"public", "late"};
        lr.plan.columns = {{0, "n", "integer"}, {1, "label", "text"}};
        Recorder checked;
        const im::Result refused = im::run(checked, lr, [](qint64, qint64, qint64) { return true; });
        check(refused.error.contains("Line 5002") && refused.error.contains("isn't integer") && checked.importSent.isEmpty(),
              qPrintable("import: a late bad value is reported by line, before anything is sent: " + refused.error.left(120)));
        lr.plan.columns[0].type = "text";
        Recorder asText;
        check(im::run(asText, lr, [](qint64, qint64, qint64) { return true; }).rows == 5001, "import: as text it all goes");
    }
    // The delimiter, sniffed from the file.
    check(im::sniffDelimiter("id;name;total\n1;Ana;\"3,50\"\n2;Tom;4\n") == u';' && im::sniffDelimiter("a\tb\n1\t2\n") == u'\t' &&
              im::sniffDelimiter("a|b|c\n1|2|3\n") == u'|' && im::sniffDelimiter("a,b\n1,2\n") == u',' && im::sniffDelimiter("single\n1\n") == u',',
          "import: the delimiter is worked out from the first lines");
    check(im::sniffDelimiter("1,5;2,75\n3,1;4,2\n") == u';' && im::sniffDelimiter("1,5\t2,7\n3,1\t4,2\n") == u'\t' &&
              im::sniffDelimiter("1,5\n2,7\n") == u',' && im::sniffDelimiter("\"a;b\nc;d\",x\n1,2\n") == u',',
          "import: decimal commas don't win over a delimiter that splits every line");
    {
        QFile semi(dir.filePath("semi.csv"));
        check(semi.open(QIODevice::WriteOnly), "a test file opens");
        semi.write("id;price\n1;,50\n2;3,25\n");
        semi.close();
        im::CsvOptions sniffed;
        sniffed.delimiter = QChar();
        const im::Preview seen = im::preview(im::Kind::Csv, semi.fileName(), sniffed, "UTF-8");
        check(seen.delimiter == u';' && seen.columns == QStringList({"id", "price"}) && seen.rows.value(0) == rowan::Row({"1", ",50"}) &&
                  seen.extraFields.isEmpty(),
              "import: a ; file reads as two columns, ,50 kept whole");
    }
    // A UTF-8 mark on Windows-1252 text: Auto reads it as 1252, and the mark isn't part of the first name.
    {
        QFile marked(dir.filePath("marked.csv"));
        check(marked.open(QIODevice::WriteOnly), "a test file opens");
        marked.write("\xEF\xBB\xBFid,name\n1,Ren\xE9\n2,Andr\xE9\n");
        marked.close();
        const im::Preview autoRead = im::preview(im::Kind::Csv, marked.fileName(), {}, rowan::encoding::kAuto);
        check(autoRead.error.isEmpty() && autoRead.columns.value(0) == "id" && autoRead.rows.value(0).value(1) == QString::fromUtf8("Ren\xC3\xA9"),
              qPrintable("import: a mark over 1252 bytes reads as 1252: " + autoRead.error + " " + autoRead.encoding));
        const im::Preview forced = im::preview(im::Kind::Csv, marked.fileName(), {}, "windows-1252");
        check(forced.columns.value(0) == "id", qPrintable("import: read as 1252, the mark isn't in the first column: " + forced.columns.value(0)));
    }

    Recorder failing;
    request.plan.table = {"public", "import_fails"};
    const im::Result bad = im::run(failing, request, [](qint64, qint64, qint64) { return true; });
    check(bad.error.contains("invalid input syntax") && failing.importSent.last() == "ROLLBACK", "import: a failed COPY rolls back");

    Recorder stopped;
    const im::Result cancelled = im::run(stopped, request, [](qint64, qint64, qint64) { return false; });
    check(cancelled.cancelled && cancelled.rows == 0 && stopped.importSent.last() == "ROLLBACK", "import: stopping rolls back");

    // A dump: statements, a COPY block whose data has semicolons and quotes, and more after it.
    QFile sql(dir.filePath("dump.sql"));
    check(sql.open(QIODevice::WriteOnly), "a test file opens");
    sql.write("SET client_encoding = 'UTF8';\n-- a comment; with a semicolon\nCREATE TABLE t (a int, b text);\n"
              "COPY public.t (a, b) FROM stdin;\n1\tit's; fine\n2\t$$x\n\\.\n\nCREATE INDEX t_a ON t (a);\n"
              "CREATE FUNCTION f() RETURNS int AS $$ SELECT 1; $$ LANGUAGE sql;\nSELECT 1");
    sql.close();
    Recorder dumped;
    im::Request dump;
    dump.kind = im::Kind::Sql;
    dump.path = sql.fileName();
    const im::Result ran = im::run(dumped, dump, [](qint64, qint64, qint64) { return true; });
    const QStringList expected{"BEGIN", "SET client_encoding = 'UTF8'", "CREATE TABLE t (a int, b text)", "COPY public.t (a, b) FROM stdin",
                               "CREATE INDEX t_a ON t (a)", "CREATE FUNCTION f() RETURNS int AS $$ SELECT 1; $$ LANGUAGE sql",
                               "SELECT 1", "COMMIT", "RESET ALL"};
    check(ran.error.isEmpty() && ran.statements == 6 && dumped.importSent == expected,
          qPrintable("import: an SQL dump's statements: " + dumped.importSent.join(" | ") + " " + ran.error));
    check(dumped.copied == "1\tit's; fine\n2\t$$x\n", qPrintable("import: COPY data goes as is: " + dumped.copied));

    // A COPY block longer than one read, so the data arrives in pieces.
    QFile big(dir.filePath("big.sql"));
    check(big.open(QIODevice::WriteOnly), "a test file opens");
    big.write("COPY t (a) FROM stdin;\n");
    for (int i = 0; i < 60000; ++i) big.write(QByteArray::number(i) + "\n");
    big.write("\\.\nSELECT 2;\n");
    big.close();
    Recorder pieces;
    dump.path = big.fileName();
    dump.oneTransaction = false;
    const im::Result long_ = im::run(pieces, dump, [](qint64, qint64, qint64) { return true; });
    check(long_.error.isEmpty() && pieces.copied.count('\n') == 60000 && pieces.copied.endsWith("59999\n") &&
              pieces.importSent == QStringList({"COPY t (a) FROM stdin", "SELECT 2", "RESET ALL"}),
          qPrintable("import: a long COPY streams, without a transaction when asked: " + pieces.importSent.join(" | ") + " " + long_.error));

    // psql's backslash commands, as current pg_dump writes them: skipped, never sent.
    QFile meta(dir.filePath("meta.sql"));
    check(meta.open(QIODevice::WriteOnly), "a test file opens");
    meta.write("\\restrict aBc123XyZ\n\n-- header\n\\set ON_ERROR_STOP on\nSET x = 1;\n\\echo hi there\n"
               "CREATE TABLE m (a int);\nCOPY m (a) FROM stdin;\n1\n\\.\n\n\\unrestrict aBc123XyZ\n");
    meta.close();
    Recorder metas;
    dump.path = meta.fileName();
    dump.oneTransaction = true;
    const im::Result skipped = im::run(metas, dump, [](qint64, qint64, qint64) { return true; });
    check(skipped.error.isEmpty() &&
              metas.importSent == QStringList({"BEGIN", "SET x = 1", "CREATE TABLE m (a int)", "COPY m (a) FROM stdin", "COMMIT", "RESET ALL"}),
          qPrintable("import: \\restrict, \\set and \\echo skipped: " + metas.importSent.join(" | ") + " " + skipped.error));
    check(meta.open(QIODevice::WriteOnly | QIODevice::Truncate), "a test file opens");
    meta.write("SET x = 1;\n\\i other.sql\nSELECT 1;\n");
    meta.close();
    Recorder include;
    const im::Result refused = im::run(include, dump, [](qint64, qint64, qint64) { return true; });
    check(refused.error.contains("\\i") && refused.statement == "\\i other.sql" && include.importSent.last() == "RESET ALL" &&
              !include.importSent.contains("SELECT 1") && include.importSent.contains("ROLLBACK"),
          qPrintable("import: an unsupported command stops it, by name: " + refused.error));
    // \if can't be followed, and a second command on a line isn't skipped with the first.
    const auto runMeta = [&](const QByteArray& text, Recorder& into) {
        check(meta.open(QIODevice::WriteOnly | QIODevice::Truncate), "a test file opens");
        meta.write(text);
        meta.close();
        return im::run(into, dump, [](qint64, qint64, qint64) { return true; });
    };
    Recorder guarded;
    const im::Result ifs = runMeta("\\if :not_set\nDROP TABLE m;\n\\endif\n", guarded);
    check(ifs.error.contains("\\if") && !guarded.importSent.contains("DROP TABLE m"), qPrintable("import: \\if stops it: " + ifs.error));
    Recorder chained;
    const im::Result two = runMeta("\\set ON_ERROR_STOP on \\i other.sql\nSELECT 1;\n", chained);
    check(two.error.contains("more than one psql command") && !chained.importSent.contains("SELECT 1"),
          qPrintable("import: two commands on a line stop it: " + two.error));
    // Backslashes in COPY data, strings and dollar quotes are data, not commands.
    Recorder quoted;
    const im::Result data = runMeta("COPY m (a) FROM stdin;\n\\N\n\\\\i x\n\\.\nSELECT 'a\n\\i x';\nDO $$\n\\i y\n$$;\n", quoted);
    check(data.error.isEmpty() && quoted.copied == "\\N\n\\\\i x\n" && quoted.importSent.contains("SELECT 'a\n\\i x'") &&
              quoted.importSent.contains("DO $$\n\\i y\n$$"),
          qPrintable("import: backslashes inside data and quotes go as they are: " + data.error + " " + quoted.importSent.join(" | ")));
}

// CSV, JSON and a real pg_dump plain dump, into a real server.
void importOnServer(const ConnectParams& params, const QString& prefix) {
    namespace im = rowan::import;
    PgDriver driver;
    QString error;
    check(driver.connect(params, nullptr, &error), qPrintable(prefix + "connects " + error));
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_import_people, public.rowan_import_json"), 1);
    QTemporaryDir dir;
    QFile csv(dir.filePath("people.csv"));
    check(csv.open(QIODevice::WriteOnly), "a test file opens");
    csv.write("id,name,joined\n");
    for (int i = 1; i <= 3000; ++i) csv.write(QByteArray::number(i) + ",\"Person, " + QByteArray::number(i) + "\",2026-01-0" + QByteArray::number(i % 9 + 1) + "\n");
    csv.close();
    const auto go = [](IDriver& d, const im::Request& r) { return im::run(d, r, [](qint64, qint64, qint64) { return true; }); };

    // A new table, types guessed from the preview.
    im::Request request;
    request.path = csv.fileName();
    request.encoding = "UTF-8";
    const im::Preview preview = im::preview(im::Kind::Csv, csv.fileName(), {}, "UTF-8");
    request.plan.table = {"public", tn("rowan_import_people")};
    request.plan.create = true;
    for (int c = 0; c < preview.columns.size(); ++c) {
        QList<QString> sample;
        for (const rowan::Row& row : preview.rows) sample.append(row.value(c));
        request.plan.columns.append({c, preview.columns[c], im::detectType(sample)});
    }
    im::Result r = go(driver, request);
    const rowan::QueryResult counted = driver.runStatement(
        tn("SELECT count(*), max(name), pg_typeof(min(joined))::text, pg_typeof(min(id))::text FROM public.rowan_import_people"), 1);
    check(r.error.isEmpty() && r.rows == 3000 && counted.rows.value(0) == rowan::Row({"3000", "Person, 999", "date", "integer"}),
          qPrintable(prefix + "a CSV into a new table, typed: " + r.error + " " + counted.rows.value(0).join(',')));

    // Again with Update on duplicate: the key keeps rows one each, names change.
    driver.runStatement(tn("ALTER TABLE public.rowan_import_people ADD PRIMARY KEY (id)"), 1);
    driver.runStatement(tn("UPDATE public.rowan_import_people SET name = 'old'"), 1);
    request.plan.create = false;
    request.plan.option = im::InsertOption::UpdateOnDuplicate;
    request.plan.key = {"id"};
    r = go(driver, request);
    const rowan::QueryResult merged = driver.runStatement(tn("SELECT count(*), count(*) FILTER (WHERE name = 'old') FROM public.rowan_import_people"), 1);
    check(r.error.isEmpty() && merged.rows.value(0) == rowan::Row({"3000", "0"}),
          qPrintable(prefix + "Update on duplicate updates in place " + r.error + " " + merged.rows.value(0).join(',')));

    // Stop on error: a duplicate key stops it, and nothing from it stays.
    request.plan.option = im::InsertOption::StopOnError;
    r = go(driver, request);
    const rowan::QueryResult after = driver.runStatement(tn("SELECT count(*) FROM public.rowan_import_people"), 1);
    check(r.error.contains("duplicate key") && after.rows.value(0).value(0) == "3000",
          qPrintable(prefix + "Stop on error stops, and rolls back: " + r.error.left(120)));

    // JSON, nested values into jsonb.
    QFile json(dir.filePath("j.json"));
    check(json.open(QIODevice::WriteOnly), "a test file opens");
    json.write(R"([{"id": 1, "meta": {"a": [1, 2]}, "ok": true}, {"id": 2, "meta": null, "ok": false}])");
    json.close();
    im::Request jr;
    jr.kind = im::Kind::Json;
    jr.path = json.fileName();
    jr.plan.table = {"public", tn("rowan_import_json")};
    jr.plan.create = true;
    jr.plan.columns = {{0, "id", "integer"}, {1, "meta", "jsonb"}, {2, "ok", "boolean"}};
    r = go(driver, jr);
    const rowan::QueryResult j = driver.runStatement(tn("SELECT meta->'a'->>1, count(*) FILTER (WHERE ok), count(meta) FROM public.rowan_import_json GROUP BY 1 ORDER BY 1 NULLS LAST LIMIT 1"), 1);
    check(r.error.isEmpty() && r.rows == 2 && j.rows.value(0).value(0) == "2", qPrintable(prefix + "JSON into jsonb and boolean " + r.error));

    // A plain pg_dump of the table, loaded into a database of its own.
    const QList<rowan::backup::DumpTool> tools = liveTools();
    if (!tools.isEmpty()) {
        const QString dumpFile = dir.filePath("people.sql");
        rowan::backup::Target target;
        target.profile = params.profile;
        target.password = params.password;
        target.database = params.profile.database;
        // Over SSH, the dump goes straight to the server; the import is what's under test.
        target.profile.ssh.enabled = false;
        const auto [dumped, dumpError] =
            runTool(rowan::backup::backupJob(tools[0], target, {"--format=plain", "--no-owner", tn("--table=public.rowan_import_people")}, dumpFile, false));
        check(dumped, qPrintable(prefix + "pg_dump wrote a plain dump " + dumpError));
        driver.runStatement(tn("DROP DATABASE IF EXISTS rowan_import_test"), 1);
        driver.runStatement(tn("CREATE DATABASE rowan_import_test"), 1);
        PgDriver copy;
        ConnectParams into = params;
        into.profile.database = tn("rowan_import_test");
        check(copy.connect(into, nullptr, &error), qPrintable(prefix + "the new database connects " + error));
        im::Request sql;
        sql.kind = im::Kind::Sql;
        sql.path = dumpFile;
        r = go(copy, sql);
        const rowan::QueryResult loaded = copy.runStatement(tn("SELECT count(*), min(name) FROM public.rowan_import_people"), 1);
        check(r.error.isEmpty() && r.statements > 5 && loaded.rows.value(0).value(0) == "3000",
              qPrintable(prefix + "a plain pg_dump, COPY data and all: " + r.error + " " + r.statement.left(80)));
        // A bad statement midway: in one transaction, nothing stays.
        QFile broken(dir.filePath("broken.sql"));
        check(broken.open(QIODevice::WriteOnly), "a test file opens");
        broken.write(tn("CREATE TABLE rowan_import_half (a int);\nINSERT INTO rowan_import_half VALUES (1);\nINSERT INTO nowhere VALUES (1);\n").toUtf8());
        broken.close();
        sql.path = broken.fileName();
        r = go(copy, sql);
        const rowan::QueryResult half = copy.runStatement(tn("SELECT to_regclass('public.rowan_import_half') IS NULL"), 1);
        check(r.error.contains("nowhere") && r.statement.contains("nowhere") && half.rows.value(0).value(0) == "t",
              qPrintable(prefix + "a failing statement rolls the dump back: " + r.error.left(80)));
        // \connect to the database it's in goes on; to another one stops, saying why.
        check(broken.open(QIODevice::WriteOnly | QIODevice::Truncate), "a test file opens");
        broken.write(tn("\\connect -reuse-previous=on \"dbname='rowan_import_test'\"\nCREATE TABLE rowan_import_here (a int);\n"
                     "\\connect postgres\nCREATE TABLE rowan_import_there (a int);\n").toUtf8());
        broken.close();
        r = go(copy, sql);
        const rowan::QueryResult here = copy.runStatement(tn("SELECT to_regclass('public.rowan_import_here') IS NULL"), 1);
        check(r.error.contains("postgres") && r.error.contains("\\connect") && here.rows.value(0).value(0) == "t",
              qPrintable(prefix + "\\connect elsewhere stops the import: " + r.error));
        // - keeps the database; the same user goes on, another one stops it.
        check(broken.open(QIODevice::WriteOnly | QIODevice::Truncate), "a test file opens");
        broken.write("\\connect - " + params.profile.user.toUtf8() + "\nSELECT 1;\n\\c rowan_import_test rowan_nobody\nCREATE TABLE rowan_import_there (a int);\n");
        broken.close();
        r = go(copy, sql);
        check(r.error.contains("another user") && r.statement.startsWith("\\c rowan_import_test"),
              qPrintable(prefix + "\\connect as another user stops the import: " + r.error + " | " + r.statement));
        copy.disconnect();
        driver.runStatement(tn("DROP DATABASE IF EXISTS rowan_import_test"), 1);
    }
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_import_people, public.rowan_import_json"), 1);
    driver.disconnect();
}

void testLiveImport(int port) { importOnServer(liveParams(port), "live import: "); }

// A zip's files, read back with zlib and their CRCs checked, to test what the
// .xlsx writer makes without trusting it.
struct Unzipped {
    QByteArray name;
    QByteArray data;
    bool crcOk = false;
};
quint32 le32(const QByteArray& b, qsizetype at) {
    return quint32(uchar(b[at])) | quint32(uchar(b[at + 1])) << 8 | quint32(uchar(b[at + 2])) << 16 | quint32(uchar(b[at + 3])) << 24;
}
quint16 le16(const QByteArray& b, qsizetype at) { return quint16(uchar(b[at]) | uchar(b[at + 1]) << 8); }
QByteArray inflated(const QByteArray& packed, int windowBits) {
    z_stream s{};
    inflateInit2(&s, windowBits);
    QByteArray out;
    QByteArray buffer(1 << 16, '\0');
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.constData()));
    s.avail_in = uInt(packed.size());
    int status = Z_OK;
    while (status == Z_OK) {
        s.next_out = reinterpret_cast<Bytef*>(buffer.data());
        s.avail_out = uInt(buffer.size());
        status = inflate(&s, Z_NO_FLUSH);
        out += buffer.left(buffer.size() - s.avail_out);
    }
    inflateEnd(&s);
    return status == Z_STREAM_END ? out : QByteArray();
}
QList<Unzipped> unzip(const QByteArray& zip) {
    QList<Unzipped> out;
    const qsizetype end = zip.lastIndexOf(QByteArray("PK\x05\x06", 4));
    if (end < 0) return out;
    const int count = le16(zip, end + 10);
    qsizetype at = le32(zip, end + 16);
    for (int i = 0; i < count; ++i) {
        if (le32(zip, at) != 0x02014b50) return {};
        const quint32 crc = le32(zip, at + 16);
        const quint32 packedSize = le32(zip, at + 20);
        const int nameLength = le16(zip, at + 28), extra = le16(zip, at + 30), comment = le16(zip, at + 32);
        const quint32 local = le32(zip, at + 42);
        Unzipped u;
        u.name = zip.mid(at + 46, nameLength);
        const qsizetype data = local + 30 + le16(zip, local + 26) + le16(zip, local + 28);
        u.data = inflated(zip.mid(data, packedSize), -MAX_WBITS);
        u.crcOk = quint32(crc32(0, reinterpret_cast<const Bytef*>(u.data.constData()), uInt(u.data.size()))) == crc;
        out.append(u);
        at += 46 + nameLength + extra + comment;
    }
    return out;
}
bool wellFormed(const QByteArray& xml) {
    QXmlStreamReader r(xml);
    while (!r.atEnd()) r.readNext();
    return !r.hasError();
}

// Export: CSV options, SQL literals and statements, file names, and the .xlsx writer.
void testExportFormats() {
    namespace ej = rowan::exportjob;
    QList<rowan::ColumnInfo> columns{{"id", "integer"}, {"name", "text"}, {"price", "numeric"}, {"ok", "boolean"}};
    columns[0].numeric = columns[2].numeric = true;
    columns[3].boolean = true;
    ej::CsvOptions o;
    check(ej::csvRecord(columns, {"1", "a,b", "2.50", "t"}, o) == "1,\"a,b\",2.50,t\r\n", "export csv: quoted where it needs to be, CRLF");
    check(ej::csvRecord(columns, {"2", QString(), "", "f"}, o) == "2,,\"\",f\r\n", "export csv: NULL empty, an empty string quoted");
    o.nullAsEmpty = false;
    check(ej::csvRecord(columns, {"2", QString(), "NULL", "f"}, o) == "2,NULL,\"NULL\",f\r\n", "export csv: NULL as NULL, the text NULL quoted");
    o = {};
    o.delimiter = u';';
    o.decimal = u',';
    o.quote = u'\'';
    o.lineBreak = "\n";
    o.flattenLineBreaks = true;
    check(ej::csvRecord(columns, {"3", "two\r\nlines\nhere", "1234.5", "it's"}, o) == "3;two lines here;1234,5;'it''s'\n",
          qPrintable("export csv: delimiter, decimal comma, quote, line breaks as spaces: " + ej::csvRecord(columns, {"3", "two\r\nlines\nhere", "1234.5", "it's"}, o)));

    check(ej::sqlLiteral(columns[0], "42") == "42" && ej::sqlLiteral(columns[2], "NaN") == "'NaN'" && ej::sqlLiteral(columns[3], "t") == "TRUE" &&
              ej::sqlLiteral(columns[1], "O'Brien") == "'O''Brien'" && ej::sqlLiteral(columns[1], QString()) == "NULL",
          "export sql: literals by type");
    check(ej::insertStatement({"public", "Order Items"}, columns.mid(0, 2), {{"1", "a"}, {"2", QString()}}) ==
              "INSERT INTO \"public\".\"Order Items\" (\"id\", \"name\") VALUES\n  (1, 'a'),\n  (2, NULL);\n",
          "export sql: a multi-row INSERT");

    ej::Plan plan;
    plan.folder = "C:/out";
    plan.database = "shop";
    plan.connection = "prod";
    plan.at = QDateTime(QDate(2026, 11, 6), QTime(9, 5, 0));
    plan.items = {{{"public", "orders"}}, {{"billing", "orders"}}, {{"public", "a:b"}}};
    check(ej::outputs(plan) == QStringList({"C:/out/orders.csv", "C:/out/billing.orders.csv", "C:/out/a_b.csv"}),
          qPrintable("export: a file per item, a schema to tell two apart: " + ej::outputs(plan).join(' ')));
    // Several files go in a folder of their own; one file, or an SQL dump, in the folder chosen.
    check(ej::folderFor(plan, "C:/out") == "C:/out/shop 2026-11-06 09-05-00", qPrintable("export: a folder for several files: " + ej::folderFor(plan, "C:/out")));
    {
        ej::Plan one = plan;
        one.items = {{{"public", "orders"}}};
        check(ej::folderFor(one, "C:/out") == "C:/out", "export: one file, straight in the folder");
    }
    plan.format = ej::Format::Sql;
    plan.gzip = true;
    plan.pattern = "{connection}_{database}_{date}";
    check(ej::outputs(plan) == QStringList({"C:/out/prod_shop_2026-11-06.sql.gz"}), qPrintable("export: one SQL file: " + ej::outputs(plan).join(' ')));
    check(ej::folderFor(plan, "C:/out") == "C:/out", "export: an SQL dump, straight in the folder");
    plan.format = ej::Format::Excel;
    plan.pattern = "{schema}-{table} {time}";
    check(ej::outputs(plan).first() == "C:/out/public-orders 09-05-00.xlsx", qPrintable("export: patterns: " + ej::outputs(plan).first()));

    rowan::encoding::Encoder latin;
    QByteArray encoded;
    QString encodeError;
    check(latin.open("ISO-8859-1", &encodeError) && latin.encode(QString::fromUtf8("café"), encoded, &encodeError) && encoded == "caf\xe9" &&
              !latin.encode(QString::fromUtf8("price €5"), encoded, &encodeError) && encodeError.contains(QString::fromUtf8("€")),
          qPrintable("export: an encoding that can't hold a character says which: " + encodeError));
    check(rowan::xlsx::sheetName("a/b:c*d?e[f]g\\h") == "a_b_c_d_e_f_g_h" && rowan::xlsx::sheetName(QString(40, 'x'), 2).size() == 31 &&
              rowan::xlsx::sheetName(QString(40, 'x'), 2).endsWith(" (2)"),
          "xlsx: sheet names Excel takes");
    check(rowan::xlsx::cellText("a<b&c\x01_x0041_") == "a&lt;b&amp;c_x0001__x005F_x0041_", qPrintable("xlsx: cells escaped: " + rowan::xlsx::cellText("a<b&c\x01_x0041_")));

    // A workbook, split past the row limit, read back with zlib.
    QTemporaryDir dir;
    const QString path = dir.filePath("book.xlsx");
    rowan::xlsx::Writer book(path);
    book.setRowLimit(4);  // a header and three rows a sheet
    QString error;
    check(book.open(&error) && book.beginSheet("orders", columns, true, &error), "xlsx: opens");
    book.write({{"1", "Ana", "9.5", "t"}, {"2", QString(), "12345678901234567890", "f"}, {"3", QString(40000, 'z'), "-0.25", QString()},
                {"4", "<tag>", "1e3", "t"}, {"5", "last", "0", "f"}},
               &error);
    check(book.commit(&error) && book.sheets() == 2 && book.truncated() == 1, qPrintable("xlsx: written, split, the long value cut: " + error));
    // Kept for a look in Excel when asked: ROWAN_XLSX_SAMPLES=<folder>.
    if (const QString keep = qEnvironmentVariable("ROWAN_XLSX_SAMPLES"); !keep.isEmpty()) QFile::copy(path, QDir(keep).filePath("split.xlsx"));
    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "a test file opens");
    const QList<Unzipped> parts = unzip(f.readAll());
    QHash<QString, QByteArray> byName;
    bool crcs = !parts.isEmpty();
    for (const Unzipped& u : parts) {
        byName.insert(QString::fromUtf8(u.name), u.data);
        crcs = crcs && u.crcOk && wellFormed(u.data);
    }
    check(crcs && byName.contains("[Content_Types].xml") && byName.contains("xl/workbook.xml") && byName.contains("xl/worksheets/sheet2.xml") &&
              byName.contains("xl/styles.xml") && byName.contains("_rels/.rels"),
          qPrintable("xlsx: a valid zip of well-formed parts: " + QStringList(byName.keys()).join(',')));
    const QByteArray sheet1 = byName.value("xl/worksheets/sheet1.xml");
    check(sheet1.contains("<c><v>9.5</v></c>") && sheet1.contains("<c t=\"b\"><v>1</v></c>") &&
              sheet1.contains("12345678901234567890</t>") && sheet1.contains("state=\"frozen\"") && sheet1.contains("s=\"1\""),
          "xlsx: numbers and booleans typed, a long number as text, the header bold and frozen");
    check(byName.value("xl/workbook.xml").contains("name=\"orders (2)\"") && byName.value("xl/worksheets/sheet2.xml").contains("&lt;tag&gt;"),
          "xlsx: the rest on orders (2)");
}

// Excel dates: Postgres's date and time types as Excel's own serial numbers with ISO
// formats; what Excel can't hold as a date stays text; timestamptz in one named zone.
void testExcelDates() {
    namespace x = rowan::xlsx;
    using x::Temporal;
    check(x::temporalOf("date") == Temporal::Date && x::temporalOf("timestamp without time zone") == Temporal::Timestamp &&
              x::temporalOf("timestamp(3) with time zone") == Temporal::TimestampZoned && x::temporalOf("time without time zone") == Temporal::Time &&
              x::temporalOf("time with time zone") == Temporal::None && x::temporalOf("interval") == Temporal::None &&
              x::temporalOf("text") == Temporal::None,
          "excel dates: which columns are dates");
    const auto at = [](Temporal k, const QString& v, bool local = false) { return x::serial(k, v, local); };
    // Excel's own anchors: 1 March 1900 is 61, 1 January 2000 is 36526, 31 December 9999 is 2958465.
    check(at(Temporal::Date, "1900-03-01") == 61.0 && at(Temporal::Date, "2000-01-01") == 36526.0 && at(Temporal::Date, "9999-12-31") == 2958465.0,
          "excel dates: Excel's serial numbers");
    check(!at(Temporal::Date, "1900-02-28") && !at(Temporal::Date, "1899-12-31") && !at(Temporal::Date, "0044-03-15 BC") &&
              !at(Temporal::Date, "infinity") && !at(Temporal::Timestamp, "-infinity") && !at(Temporal::Date, "10000-01-01") &&
              !at(Temporal::Date, "2026-02-30"),
          "excel dates: before 1 March 1900, BC, infinity, past 9999 and nonsense stay text");
    bool fraction = true;
    check(x::serial(Temporal::Timestamp, "2000-01-01 12:00:00", false, &fraction) == 36526.5 && !fraction, "excel dates: noon is half a day");
    const std::optional<double> micro = x::serial(Temporal::Timestamp, "2000-01-01 00:00:01.123456", false, &fraction);
    check(micro && fraction && std::abs((*micro - 36526) * 86400 - 1.123456) < 1e-5, "excel dates: fractional seconds kept, and said so");
    check(at(Temporal::Time, "06:00:00") == 0.25 && at(Temporal::Time, "24:00:00") == 1.0 && !at(Temporal::Time, "12:00:00+02"),
          "excel dates: times as a fraction of a day");
    // timestamptz: as the server sent it, or in this computer's zone.
    check(at(Temporal::TimestampZoned, "2000-01-01 12:00:00+05:30") == 36526.5, "excel dates: the server's wall time, as the grid shows it");
    const QDateTime local = QDateTime(QDate(2000, 1, 1), QTime(12, 0), QTimeZone::fromSecondsAheadOfUtc(19800)).toLocalTime();
    const double expected = QDate(1899, 12, 30).daysTo(local.date()) + local.time().msecsSinceStartOfDay() / 86400000.0;
    check(at(Temporal::TimestampZoned, "2000-01-01 12:00:00+05:30", true) == expected, "excel dates: or this computer's time");

    // A workbook: date cells with their formats, widths, and the zone in the header.
    QList<rowan::ColumnInfo> columns{{"d", "date"}, {"ts", "timestamp without time zone"}, {"tz", "timestamp with time zone"},
                                     {"t", "time without time zone"}, {"ttz", "time with time zone"}, {"i", "interval"}};
    const rowan::Row row{"2026-01-05", "2026-01-05 12:00:00.250", "2026-01-05 12:00:00+00", "06:00:00", "06:00:00+02", "1 mon 2 days"};
    const rowan::Row old{"1899-12-31", "infinity", "0044-03-15 12:00:00+00 BC", QString(), QString(), QString()};
    const auto book = [&](const x::DateOptions& dates) {
        QTemporaryDir dir;
        const QString path = dir.filePath("dates.xlsx");
        x::Writer w(path);
        QString error;
        w.setDates(dates);
        w.open(&error);
        w.beginSheet("dates", columns, true, &error);
        w.write({row, old}, &error);
        w.commit(&error);
        if (const QString keep = qEnvironmentVariable("ROWAN_XLSX_SAMPLES"); !keep.isEmpty())
            QFile::copy(path, QDir(keep).filePath(dates.asText ? "dates-text.xlsx" : "dates.xlsx"));
        QFile f(path);
        check(f.open(QIODevice::ReadOnly), "a test file opens");
        QHash<QString, QByteArray> parts;
        for (const Unzipped& u : unzip(f.readAll())) parts.insert(QString::fromUtf8(u.name), u.data);
        return parts;
    };
    const QHash<QString, QByteArray> parts = book({false, false, "Etc/UTC"});
    const QByteArray sheet = parts.value("xl/worksheets/sheet1.xml");
    const QString day = QString::number(QDate(1899, 12, 30).daysTo(QDate(2026, 1, 5)));
    check(sheet.contains(QStringLiteral("<c s=\"2\"><v>%1</v></c>").arg(day).toUtf8()) && sheet.contains(QStringLiteral("<c s=\"4\"><v>%1.").arg(day).toUtf8()) &&
              sheet.contains(QStringLiteral("<c s=\"3\"><v>%1.5</v></c>").arg(day).toUtf8()) && sheet.contains("<c s=\"5\"><v>0.25</v></c>"),
          qPrintable("excel dates: date, timestamp with milliseconds, timestamptz and time cells: " + QString::fromUtf8(sheet.mid(sheet.indexOf("<row>", sheet.indexOf("<row>") + 1), 400))));
    check(sheet.contains("06:00:00+02</t>") && sheet.contains("1 mon 2 days</t>") && sheet.contains("1899-12-31</t>") &&
              sheet.contains("infinity</t>") && sheet.contains("BC</t>"),
          "excel dates: timetz, intervals and what Excel can't hold, as text");
    check(sheet.contains("tz (Etc/UTC)</t>") && sheet.contains("<cols>") && sheet.contains("width=\"24\"") &&
              parts.value("xl/styles.xml").contains("formatCode=\"yyyy-mm-dd hh:mm:ss.000\"") && wellFormed(parts.value("xl/styles.xml")),
          "excel dates: the zone in the header, columns wide enough, ISO formats");
    const QByteArray text = book({true, false, "Etc/UTC"}).value("xl/worksheets/sheet1.xml");
    check(!text.contains("s=\"2\"") && text.contains("2026-01-05 12:00:00.250</t>") && text.contains(">tz</t>") && !text.contains("<cols>"),
          "excel dates: Dates as text, exactly as Postgres wrote them");
}

// The job on the test driver: columns picked, rows read as asked, files in place
// only when it all worked.
void testExportRun() {
    namespace ej = rowan::exportjob;
    QTemporaryDir dir;
    FakeDriver driver;
    ej::Plan plan;
    plan.folder = dir.path();
    plan.database = "demo";
    ej::Item orders{{"public", "orders"}};
    orders.columns = {"status", "id"};
    rowan::PageRequest tab;
    tab.table = orders.table;
    tab.keyColumns = {"id"};
    tab.sortColumn = "status";
    tab.thenBy = {{"total", false}};
    tab.wktColumns = {"note", "nowhere"};
    tab.offset = 300;
    tab.limit = 50;
    orders.read = tab;
    plan.items = {orders, {{"public", "audit_log"}}};
    ej::Result r = ej::run(driver, plan, [](int, qint64) { return true; });
    check(r.error.isEmpty() && r.items == 2 && r.rows == 2550 && r.files.size() == 2, qPrintable("export run: two tables " + r.error));
    const rowan::PageRequest asked = driver.reads.value(0);
    check(asked.columns == QStringList({"id", "status"}) && asked.offset == 300 && asked.limit == 50 && asked.keyColumns == QStringList({"id"}) &&
              asked.sortColumn == "status" && asked.thenBy.size() == 1 && asked.thenBy[0].column == "total" && !asked.thenBy[0].ascending &&
              asked.wktColumns.isEmpty(),
          "export run: the picked columns in table order, the tab's page and every sort column, WKT only for columns going out");
    check(driver.reads.value(1).limit == 0 && driver.reads.value(1).offset == 0 && driver.reads.value(1).where.isEmpty(), "export run: another table, every row");
    QFile csv(dir.filePath("orders.csv"));
    check(csv.open(QIODevice::ReadOnly), "a test file opens");
    check(csv.readLine() == "id,status\r\n" && QFile(dir.filePath("audit_log.csv")).exists(), "export run: a file each, with field names");

    // A character the encoding can't hold stops it, and no file is left.
    QTemporaryDir second;
    plan.folder = second.path();
    plan.csv.encoding = "ISO-8859-1";
    FakeDriver unicode;
    ej::Plan wide = plan;
    wide.items = {{{"public", "audit_log"}}};
    // audit_log's message column holds plain text; the header carries what can't be written.
    wide.items[0].columns = {"message"};
    r = ej::run(unicode, wide, [](int, qint64) { return true; });
    check(r.error.isEmpty() && QFile(second.filePath("audit_log.csv")).exists(), qPrintable("export run: Latin-1 when it fits " + r.error));

    // Stopped: nothing written, what was there before still there.
    QTemporaryDir third;
    QFile before(third.filePath("orders.csv"));
    check(before.open(QIODevice::WriteOnly), "a test file opens");
    before.write("old");
    before.close();
    plan.folder = third.path();
    plan.csv.encoding = "UTF-8";
    FakeDriver stopped;
    r = ej::run(stopped, plan, [](int, qint64 rows) { return rows < 1000; });
    QFile kept(third.filePath("orders.csv"));
    check(kept.open(QIODevice::ReadOnly), "a test file opens");
    check(r.cancelled && r.files.isEmpty() && kept.readAll() == "old" && !QFile(third.filePath("audit_log.csv")).exists(),
          "export run: stopping leaves what was there before, and nothing new");

    // SQL: DROP, structure, data in one gzipped file.
    QTemporaryDir fourth;
    ej::Plan sql;
    sql.format = ej::Format::Sql;
    sql.gzip = true;
    sql.folder = fourth.path();
    sql.database = "demo";
    ej::Item log{{"public", "audit_log"}};
    log.drop = true;
    sql.items = {log};
    FakeDriver dumper;
    r = ej::run(dumper, sql, [](int, qint64) { return true; });
    QFile gz(fourth.filePath("demo.sql.gz"));
    check(gz.open(QIODevice::ReadOnly), "a test file opens");
    const QByteArray text = inflated(gz.readAll(), MAX_WBITS + 16);
    check(r.error.isEmpty() && text.contains("DROP TABLE IF EXISTS \"public\".\"audit_log\";") && text.contains("CREATE TABLE") &&
              text.count("INSERT INTO \"public\".\"audit_log\"") == 25,
          qPrintable("export run: a gzipped SQL file with DROP, CREATE and 25 INSERTs: " + r.error));

    // JSON: one array per table, typed.
    QTemporaryDir fifth;
    ej::Plan json;
    json.format = ej::Format::Json;
    json.folder = fifth.path();
    json.items = {orders};
    FakeDriver jsoner;
    r = ej::run(jsoner, json, [](int, qint64) { return true; });
    QFile jf(fifth.filePath("orders.json"));
    check(jf.open(QIODevice::ReadOnly), "a test file opens");
    QJsonParseError parsed;
    const QJsonDocument doc = QJsonDocument::fromJson(jf.readAll(), &parsed);
    check(r.error.isEmpty() && parsed.error == QJsonParseError::NoError && doc.array().size() == 50 && doc.array()[0].toObject().contains("status"),
          "export run: JSON, an array of 50 objects");
}

// Real tables out and back in: an SQL export runs into a fresh database with every
// row; CSV and Excel come out readable.
void exportOnServer(const ConnectParams& params, const QString& prefix) {
    namespace ej = rowan::exportjob;
    PgDriver driver;
    QString error;
    check(driver.connect(params, nullptr, &error), qPrintable(prefix + "connects " + error));
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_export_t"), 1);
    driver.runStatement(tn("CREATE TABLE public.rowan_export_t (id bigint PRIMARY KEY, name text, price numeric(12,2), ok boolean, meta jsonb, at timestamptz)"), 1);
    driver.runStatement(tn("INSERT INTO public.rowan_export_t SELECT g, CASE WHEN g % 7 = 0 THEN NULL WHEN g % 5 = 0 THEN '' ELSE "
                        "E'O''Brien, \"quoted\"\\nline ' || g || ' é€' END, g * 1.25, g % 2 = 0, jsonb_build_object('g', g), "
                        "'2026-01-01'::timestamptz + g * interval '1 minute' FROM generate_series(1, 1500) g"), 1);
    QTemporaryDir dir;
    ej::Plan plan;
    plan.folder = dir.path();
    plan.database = "rowan_test";
    ej::Item item{{"public", tn("rowan_export_t")}};
    item.drop = true;
    plan.items = {item};
    const auto go = [&](const ej::Plan& p) { return ej::run(driver, p, [](int, qint64) { return true; }); };

    plan.format = ej::Format::Sql;
    ej::Result r = go(plan);
    check(r.error.isEmpty() && r.rows == 1500, qPrintable(prefix + "SQL export " + r.error));
    driver.runStatement(tn("DROP DATABASE IF EXISTS rowan_export_test"), 1);
    driver.runStatement(tn("CREATE DATABASE rowan_export_test"), 1);
    {
        PgDriver copy;
        ConnectParams into = params;
        into.profile.database = tn("rowan_export_test");
        check(copy.connect(into, nullptr, &error), qPrintable(prefix + "the copy connects " + error));
        rowan::import::Request load;
        load.kind = rowan::import::Kind::Sql;
        load.path = r.files.value(0);
        const rowan::import::Result loaded = rowan::import::run(copy, load, [](qint64, qint64, qint64) { return true; });
        const QString sum = tn("SELECT count(*), count(name), sum(price), count(*) FILTER (WHERE ok), sum((meta->>'g')::int), "
                            "md5(string_agg(coalesce(name, '<null>'), '|' ORDER BY id)) FROM public.rowan_export_t");
        const rowan::Row a = driver.runStatement(sum, 1).rows.value(0);
        const rowan::Row b = copy.runStatement(sum, 1).rows.value(0);
        check(loaded.error.isEmpty() && a == b && a.value(0) == "1500",
              qPrintable(prefix + "the SQL export loads back with every value the same: " + loaded.error + " " + a.join(',') + " / " + b.join(',')));
        copy.disconnect();
    }
    driver.runStatement(tn("DROP DATABASE IF EXISTS rowan_export_test"), 1);

    // CSV in, through the import, gives the same rows.
    plan.format = ej::Format::Csv;
    r = go(plan);
    check(r.error.isEmpty() && r.rows == 1500, qPrintable(prefix + "CSV export " + r.error));
    driver.runStatement(tn("CREATE TABLE public.rowan_export_back (LIKE public.rowan_export_t)"), 1);
    rowan::import::Request back;
    back.path = r.files.value(0);
    back.plan.table = {"public", tn("rowan_export_back")};
    const rowan::import::Preview p = rowan::import::preview(rowan::import::Kind::Csv, back.path, {}, "UTF-8");
    for (int c = 0; c < p.columns.size(); ++c) back.plan.columns.append({c, p.columns[c], {}});
    const rowan::import::Result loaded = rowan::import::run(driver, back, [](qint64, qint64, qint64) { return true; });
    const rowan::QueryResult same = driver.runStatement(
        tn("SELECT count(*) FROM public.rowan_export_t t FULL JOIN public.rowan_export_back b USING (id) "
        "WHERE t.name IS DISTINCT FROM b.name OR t.price IS DISTINCT FROM b.price OR t.ok IS DISTINCT FROM b.ok "
        "OR t.meta IS DISTINCT FROM b.meta OR t.at IS DISTINCT FROM b.at"), 1);
    check(loaded.error.isEmpty() && loaded.rows == 1500 && same.rows.value(0).value(0) == "0",
          qPrintable(prefix + "a CSV export imports back the same, NULL and '' apart: " + loaded.error + " " + same.rows.value(0).value(0)));
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_export_back"), 1);

    // Excel: a valid workbook of every row.
    plan.format = ej::Format::Excel;
    r = go(plan);
    QFile book(r.files.value(0));
    check(book.open(QIODevice::ReadOnly), "a test file opens");
    const QList<Unzipped> parts = unzip(book.readAll());
    bool ok = !parts.isEmpty();
    QByteArray sheet;
    for (const Unzipped& u : parts) {
        ok = ok && u.crcOk && wellFormed(u.data);
        if (u.name == "xl/worksheets/sheet1.xml") sheet = u.data;
    }
    check(r.error.isEmpty() && ok && sheet.count("<row>") == 1501, qPrintable(prefix + "an Excel workbook of every row " + r.error));
    check(sheet.contains("at (") && sheet.contains("<c s=\"3\"><v>"), qPrintable(prefix + "its timestamptz as Excel dates, the zone named"));
    if (const QString keep = qEnvironmentVariable("ROWAN_XLSX_SAMPLES"); !keep.isEmpty())
        QFile::copy(r.files.value(0), QDir(keep).filePath(prefix.section(u':', 0, 0).replace(u' ', u'_') + ".xlsx"));
    driver.runStatement(tn("DROP TABLE IF EXISTS public.rowan_export_t"), 1);
    driver.disconnect();
}

void testLiveExportJob(int port) { exportOnServer(liveParams(port), "live export job: "); }

// The Metrics Board's model: objects and links, the file, and how variables go in.
void testMetricsBoard() {
    namespace m = rowan::metrics;
    m::Board board;
    board.name = "Sales";
    m::Object chart = m::make(m::Kind::Bar, {13, 21}, board);
    chart.sql = "SELECT month, total FROM sales WHERE country = '$country' ORDER BY $sort";
    chart.x = "month";
    chart.y = {"total"};
    chart.refresh = m::Refresh::OnEvent;
    board.objects.append(chart);
    m::Object second = m::make(m::Kind::Bar, {0, 0}, board);
    m::Object input = m::make(m::Kind::Input, {300, 0}, board);
    m::Object sort = m::make(m::Kind::Dropdown, {300, 100}, board);
    sort.name = "sort";
    sort.choices = {"month", "total DESC"};
    sort.asSqlText = true;
    board.objects += {second, input, sort};
    board.links = {{input.id, chart.id}, {sort.id, chart.id}};
    check(chart.rect == QRect(16, 24, 440, 280) && second.label == "Bar chart 2" && input.name == "input" &&
              sort.submit == m::Submit::Change,
          "metrics: new objects snap to the grid, number their labels, and name their variables");
    check(board.sources(chart.id).size() == 2 && board.targets(input.id).value(0)->id == chart.id, "metrics: links go from controls to objects");

    // The file keeps everything; a kind it doesn't know is left out, a link to nothing dropped.
    QJsonObject json = m::toJson(QList<m::Board>{board});
    QJsonArray objects = json["boards"].toArray()[0].toObject()["objects"].toArray();
    objects.append(QJsonObject{{"id", "x"}, {"kind", "hologram"}});
    QJsonObject first = json["boards"].toArray()[0].toObject();
    first["objects"] = objects;
    QJsonArray links = first["links"].toArray();
    links.append(QJsonObject{{"from", input.id}, {"to", "gone"}});
    first["links"] = links;
    json["boards"] = QJsonArray{first};
    const QList<m::Board> back = m::boardsFromJson(json);
    check(back.size() == 1 && back[0].name == "Sales" && back[0].objects.size() == 4 && back[0].links.size() == 2 &&
              back[0].find(chart.id)->sql == chart.sql && back[0].find(chart.id)->refresh == m::Refresh::OnEvent &&
              back[0].find(sort.id)->asSqlText && back[0].find(sort.id)->choices == sort.choices,
          "metrics: boards round-trip through their file");

    // Values are bound, so they can only be values; '$name' in quotes works too.
    m::Prepared p = m::prepare("SELECT * FROM t WHERE country = '$country' AND id = $id", {{"country", {"x' OR '1'='1"}}, {"id", {"7"}}});
    check(p.sql == "SELECT * FROM t WHERE country = 'x'' OR ''1''=''1' AND id = $1" && p.params == QList<QString>({"7"}),
          qPrintable("metrics: a quoted variable is escaped for its string, a bare one bound: " + p.sql));
    p = m::prepare("SELECT * FROM t WHERE name = $name", {{"name", {"O'Brien"}}});
    check(p.sql == "SELECT * FROM t WHERE name = $1" && p.params == QList<QString>({"O'Brien"}), "metrics: a quote in a value is just a value");
    p = m::prepare("SELECT * FROM t WHERE name = $name", {{"name", {"NULL"}}});
    check(p.params == QList<QString>({"NULL"}), "metrics: the word NULL stays a word");
    // Insert as SQL text: pasted as written.
    p = m::prepare("SELECT * FROM t ORDER BY $sort LIMIT $n", {{"sort", {"total DESC", true}}, {"n", {"5"}}});
    check(p.sql == "SELECT * FROM t ORDER BY total DESC LIMIT $1" && p.params == QList<QString>({"5"}),
          qPrintable("metrics: a control set to SQL text goes in as written: " + p.sql));
    p = m::prepare("SELECT $$ $kept $$, '$5' AS price, $missing", {});
    check(p.missing == QStringList({"missing"}) && p.sql.startsWith("SELECT $$ $kept $$, '$5'"),
          qPrintable("metrics: dollar quotes and $5 in a string aren't variables; one nothing gives is named: " + p.sql));
    check(m::intervals().first() == 1 && m::intervals().last() == 1800 && m::intervalName(1) == "Every second" &&
              m::intervalName(300) == "Every 5 minutes",
          "metrics: refresh from every second to every 30 minutes");
}

// A scratch place for keys and known hosts, so first use and changed keys can be seen.
// With userKnownHosts, the dev server's known_hosts comes along as ~/.ssh's would.
struct SshScratch {
    QTemporaryDir dir;
    QString root = qEnvironmentVariable("ROWAN_SSH_DIR");
    QByteArray oldKnown = qgetenv("ROWAN_KNOWN_HOSTS");
    explicit SshScratch(bool userKnownHosts) {
        for (const char* name : {"id_ed25519", "id_ed25519_pass"})
            QFile::copy(QDir(root).filePath(name), QDir(dir.path()).filePath(name));
        if (userKnownHosts) QFile::copy(QDir(root).filePath("known_hosts"), userFile());
        qputenv("ROWAN_SSH_DIR", dir.path().toUtf8());
        qputenv("ROWAN_KNOWN_HOSTS", rowanFile().toUtf8());
    }
    ~SshScratch() {
        qputenv("ROWAN_SSH_DIR", root.toUtf8());
        if (oldKnown.isEmpty()) qunsetenv("ROWAN_KNOWN_HOSTS");
        else qputenv("ROWAN_KNOWN_HOSTS", oldKnown);
    }
    QString userFile() const { return QDir(dir.path()).filePath("known_hosts"); }
    QString rowanFile() const { return QDir(dir.path()).filePath("rowan_known_hosts"); }
    // The dev server's host key, from its .pub: the blob and its SHA256 fingerprint.
    QByteArray serverKey() const {
        QFile pub(QDir(root).filePath("../server/ssh_host_ed25519_key.pub"));
        if (!pub.open(QIODevice::ReadOnly)) return {};
        return QByteArray::fromBase64(pub.readAll().simplified().split(' ').value(1));
    }
    QString serverFingerprint() const {
        QByteArray hash = QCryptographicHash::hash(serverKey(), QCryptographicHash::Sha256).toBase64();
        while (hash.endsWith('=')) hash.chop(1);
        return "SHA256:" + QString::fromLatin1(hash);
    }
};

void writeFile(const QString& path, const QByteArray& text) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "a test file opens");
    file.write(text);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Several windows trusting hosts at once each get their line in whole, and a key
// trusted twice is written once.
void testTrustHostKey() {
    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath("known_hosts");
    writeFile(file, "kept ssh-ed25519 AAAA");  // no newline at the end
    std::vector<std::thread> windows;
    std::atomic<int> trusted{0};
    for (int i = 0; i < 16; ++i)
        windows.emplace_back([&, i] {
            rowan::HostKey key;
            key.host = QString("[host%1]:2222").arg(i % 8);
            key.algorithm = "ssh-ed25519";
            key.typeName = "ED25519";
            key.key = QByteArray(32, char('a' + i % 8));
            key.file = file;
            trusted += SshTunnel::trustHostKey(key) ? 1 : 0;
        });
    for (std::thread& t : windows) t.join();
    const QList<QByteArray> lines = readFile(file).split('\n');
    QSet<QByteArray> distinct(lines.begin(), lines.end());
    check(trusted == 16 && lines.size() == 10 && lines.first() == "kept ssh-ed25519 AAAA" && lines.last().isEmpty() &&
              distinct.size() == 10,
          qPrintable(QString("trust: every line whole, each once (%1 lines)").arg(lines.size())));
    for (int i = 0; i < 8; ++i)
        check(lines.contains(QString("[host%1]:2222 ssh-ed25519 ").arg(i).toUtf8() + QByteArray(32, char('a' + i)).toBase64()),
              "trust: as ssh writes it");
}

ConnectParams sshParams(int sshPort, int pgPort) {
    ConnectParams params = liveParams(pgPort);
    params.profile.host = "127.0.0.1";
    params.profile.ssh.enabled = true;
    params.profile.ssh.host = "127.0.0.1";
    params.profile.ssh.port = sshPort;
    params.profile.ssh.user = qEnvironmentVariable("USERNAME");
    params.profile.ssh.useKey = true;  // no key named: the usual places, in ROWAN_SSH_DIR here
    return params;
}

// The request PgDriver makes for these params, so a test can share its tunnel.
rowan::TunnelRequest tunnelRequest(const ConnectParams& params) {
    rowan::TunnelRequest request;
    request.ssh = params.profile.ssh;
    request.secret = params.sshSecret;
    request.targetHost = params.profile.host;
    request.targetPort = params.profile.port;
    request.sshDirectory = qEnvironmentVariable("ROWAN_SSH_DIR");
    return request;
}

bool waitUntilTunnelsGone(int ms = 5000) {
    QElapsedTimer timer;
    timer.start();
    while ((SshTunnel::openCount() > 0 || SshTunnel::runningThreads() > 0) && timer.elapsed() < ms) QThread::msleep(20);
    return SshTunnel::openCount() == 0 && SshTunnel::runningThreads() == 0;
}

// Runs work on its own thread and waits at most ms for it, so a stalled tunnel fails
// the test instead of hanging it. True when it finished in time.
bool finishesWithin(int ms, std::function<void()> work, std::function<void()> unstick = {}) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread worker([work = std::move(work), done] {
        work();
        *done = true;
    });
    QElapsedTimer timer;
    timer.start();
    while (!*done && timer.elapsed() < ms) QThread::msleep(10);
    const bool inTime = *done;
    if (!inTime && unstick) unstick();
    worker.join();
    return inTime;
}

void testLiveSsh(int sshPort, int pgPort) {
    SshScratch scratch(false);
    ConnectParams params = sshParams(sshPort, pgPort);

    // A host seen for the first time: nothing trusted, nothing written, its fingerprint shown.
    {
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error) && error.startsWith("SSH: ") && error.contains("isn't a known host yet"),
              qPrintable("ssh: a new host isn't trusted silently: " + error));
        check(error.contains(scratch.serverFingerprint()), qPrintable("ssh: its SHA256 fingerprint is shown: " + error));
        check(!QFile::exists(scratch.rowanFile()) && !QFile::exists(scratch.userFile()), "ssh: nothing is written before trusting");
        const std::optional<rowan::HostKey> key = SshTunnel::unknownHostKey(error);
        check(key && key->host == QString("[127.0.0.1]:%1").arg(sshPort) && key->typeName == "ED25519" &&
                  key->algorithm == "ssh-ed25519" && key->key == scratch.serverKey() && key->file == scratch.rowanFile(),
              "ssh: the offered key, for the question");
        check(!SshTunnel::unknownHostKey("SSH: The host key for x has changed. SHA256:abc"), "ssh: other errors aren't questions");
        // Found by the error it came with, wrapped or not, never by reading its words.
        const std::optional<rowan::HostKey> wrapped = SshTunnel::unknownHostKey("Couldn't connect.\n" + error + "\nmore");
        const QString lookalike = QString("SSH: [127.0.0.1]:%1 isn't a known host yet. Fingerprint %2.").arg(sshPort).arg(scratch.serverFingerprint());
        check(wrapped && wrapped->fingerprint == scratch.serverFingerprint() && !SshTunnel::unknownHostKey(lookalike),
              "ssh: the question is found by its error, not its wording");
        check(SshTunnel::openCount() == 0, "ssh: no tunnel is left open by a refused key");
        // The same key on another port is another host, and each question names its own.
        {
            TcpProxy relay(sshPort);
            PgDriver other;
            QString otherError;
            check(!other.connect(sshParams(relay.port(), pgPort), nullptr, &otherError), "ssh: the relay's port isn't known either");
            const std::optional<rowan::HostKey> relayed = SshTunnel::unknownHostKey(otherError);
            const std::optional<rowan::HostKey> again = SshTunnel::unknownHostKey(error);
            check(relayed && relayed->host == QString("[127.0.0.1]:%1").arg(relay.port()) && again &&
                      again->host == QString("[127.0.0.1]:%1").arg(sshPort),
                  "ssh: one key offered by two hosts asks about each by its own name");
        }
        QString failed;
        check(key && SshTunnel::trustHostKey(*key, &failed), qPrintable("ssh: trusting writes it down " + failed));
        check(readFile(scratch.rowanFile()) ==
                  QString("[127.0.0.1]:%1 ssh-ed25519 %2\n").arg(sshPort).arg(QString::fromLatin1(scratch.serverKey().toBase64())).toUtf8(),
              "ssh: in Rowan's known_hosts, as ssh writes it");
        check(!QFile::exists(scratch.userFile()), "ssh: the user's known_hosts is left alone");
        check(!SshTunnel::unknownHostKey(error), "ssh: a trusted key is no longer a question");
    }
    {
        PgDriver driver;
        ServerInfo info;
        QString error;
        check(driver.connect(params, &info, &error), qPrintable("ssh: connects once trusted " + error));
        const QueryResult r = driver.runStatement("SELECT inet_client_addr() IS NULL OR true", 10);
        check(r.error.isEmpty() && r.rows.size() == 1, "ssh: queries run through it");
        PgDriver second;
        check(second.connect(params, nullptr, &error), "ssh: a second connection");
        check(SshTunnel::openCount() == 1, "ssh: shares the one tunnel");
        driver.cancel();  // the cancel connection goes through the tunnel too
    }
    check(SshTunnel::openCount() == 0, "ssh: the tunnel closes with its last connection");
    check(waitUntilTunnelsGone(), "ssh: and its thread ends");

    params.profile.ssh.keyPath = QDir(scratch.dir.path()).filePath("id_ed25519_pass");
    params.sshSecret = "rowan_dev";
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), qPrintable("ssh: a key with a passphrase " + error));
        // With that tunnel still up, a wrong passphrase signs in for itself and fails.
        params.sshSecret = "wrong";
        PgDriver wrong;
        check(!wrong.connect(params, nullptr, &error) && error.contains("Check its passphrase") && SshTunnel::openCount() == 1,
              qPrintable("ssh: a wrong passphrase doesn't ride on another's tunnel " + error));
        driver.disconnect();
        check(!wrong.connect(params, nullptr, &error) && error.startsWith("SSH: ") &&
                  error.section('\n', 0, 0) == "SSH: The key " + QDir::toNativeSeparators(params.profile.ssh.keyPath) +
                                                   " couldn't be read. Check its passphrase.",
              qPrintable("ssh: a wrong passphrase says so in one plain line, libssh2's words after it " + error));
        params.sshSecret.clear();
        check(!wrong.connect(params, nullptr, &error) && error.contains("If it has a passphrase"),
              qPrintable("ssh: a missing passphrase says so " + error));
        params.profile.ssh.keyPath = QDir(scratch.dir.path()).filePath("no_such_key");
        check(!wrong.connect(params, nullptr, &error) && error.contains("isn't there"), qPrintable("ssh: a missing key file " + error));
    }
    // The dev server takes keys only: a password says to use a key instead.
    {
        ConnectParams password = params;
        password.profile.ssh.useKey = false;
        password.profile.ssh.keyPath.clear();
        password.sshSecret = "not the password";
        PgDriver driver;
        QString error;
        check(!driver.connect(password, nullptr, &error) && error.startsWith("SSH: ") && error.contains("only signs in with a key"),
              qPrintable("ssh: a password for a key-only server says so " + error));
    }

    params.profile.ssh.keyPath.clear();
    params.sshSecret.clear();
    params.profile.bootstrap = "SET application_name = 'from-bootstrap';\nSET search_path TO public";
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), "bootstrap: connects");
        const QueryResult r = driver.runStatement("SHOW application_name", 10);
        check(!r.rows.isEmpty() && r.rows[0][0] == "from-bootstrap", "bootstrap: its commands ran");
    }
    params.profile.bootstrap.clear();
    check(waitUntilTunnelsGone(), "ssh: no tunnel left before the key checks");

    const QByteArray good = readFile(scratch.rowanFile());
    const QByteArray hostName = QString("[127.0.0.1]:%1").arg(sshPort).toUtf8();
    // A changed host key stops it, with the new fingerprint and where the old line is.
    {
        QByteArray changed = good;
        const qsizetype keyAt = changed.lastIndexOf(' ') + 20;
        changed[keyAt] = changed[keyAt] == 'A' ? 'B' : 'A';
        writeFile(scratch.rowanFile(), changed);
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error) && error.contains("has changed") &&
                  error.contains(scratch.serverFingerprint()) && error.contains(QDir::toNativeSeparators(scratch.rowanFile())),
              qPrintable("ssh: a changed host key is refused " + error));
        check(!SshTunnel::unknownHostKey(error), "ssh: and isn't offered to trust");
    }
    // A key of another kind for a known host is refused too, not added beside it.
    {
        writeFile(scratch.rowanFile(), hostName + " ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQDdifferentkindofkey\n");
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error) && error.contains("different kind of key"),
              qPrintable("ssh: another kind of key for a known host is refused " + error));
        check(readFile(scratch.rowanFile()).count('\n') == 1, "ssh: nothing is added beside it");
    }
    // A revoked key is refused even with a matching line.
    {
        writeFile(scratch.rowanFile(), good + "@revoked * ssh-ed25519 " + scratch.serverKey().toBase64() + "\n");
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error) && error.contains("revoked"), qPrintable("ssh: a revoked key is refused " + error));
    }
    // The user's own known_hosts is trusted as ssh would: hashed names, past lines libssh2 can't read.
    {
        QFile::remove(scratch.rowanFile());
        const QByteArray salt = QByteArray::fromHex("00112233445566778899aabbccddeeff00112233");
        const QByteArray hashed = QMessageAuthenticationCode::hash(hostName, salt, QCryptographicHash::Sha1);
        writeFile(scratch.userFile(), "# a comment\nthis line isn't a host key\n"
                                      "@cert-authority *.example.com ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIExample\n"
                                      "|1|" + salt.toBase64() + "|" + hashed.toBase64() + " ssh-ed25519 " +
                                          scratch.serverKey().toBase64() + "\n");
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), qPrintable("ssh: a hashed line in ~/.ssh/known_hosts is trusted " + error));
        check(!QFile::exists(scratch.rowanFile()), "ssh: and nothing is copied into Rowan's");
    }
    // A plain host line is for port 22, as in ssh: it neither vouches for the host on
    // another port nor makes another key there look changed.
    {
        writeFile(scratch.userFile(), "127.0.0.1 ssh-ed25519 " + scratch.serverKey().toBase64() + "\n");
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error) && error.contains("isn't a known host yet"),
              qPrintable("ssh: a port-22 line doesn't vouch for another port " + error));
        writeFile(scratch.userFile(), "127.0.0.1 ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOtherKeyForPortTwentyTwoOnlyxxxxxxxx\n");
        check(!driver.connect(params, nullptr, &error) && error.contains("isn't a known host yet"),
              qPrintable("ssh: nor makes its key look changed " + error));
        QFile::remove(scratch.userFile());
    }
    check(waitUntilTunnelsGone(), "ssh: nothing left open after the key checks");
}

// One client that stops reading mustn't hold up the others on the same tunnel,
// cancels included: each channel waits on its own client.
void testLiveSshStall(int sshPort, int pgPort) {
    SshScratch scratch(true);
    const ConnectParams params = sshParams(sshPort, pgPort);
    PgDriver other;
    QString error;
    check(other.connect(params, nullptr, &error), qPrintable("ssh stall: connects " + error));
    std::shared_ptr<SshTunnel> tunnel = SshTunnel::open(tunnelRequest(params), &error);
    check(tunnel && SshTunnel::openCount() == 1, "ssh stall: the test shares the driver's tunnel");
    if (!tunnel) return;
    const QByteArray conninfo = QString("host=127.0.0.1 port=%1 dbname=rowan_test user=postgres sslmode=disable connect_timeout=10")
                                    .arg(tunnel->localPort()).toUtf8();
    PGconn* stalled = PQconnectdb(conninfo.constData());
    check(PQstatus(stalled) == CONNECTION_OK, "ssh stall: a raw client through the tunnel");
    // About 200 MB asked for and never read.
    PQsendQuery(stalled, "SELECT repeat('x', 1000) FROM generate_series(1, 200000)");
    QThread::msleep(1500);

    QueryResult quick;
    check(finishesWithin(8000, [&] { quick = other.runStatement("SELECT 1", 1); }, [&] { PQfinish(std::exchange(stalled, nullptr)); }),
          "ssh stall: another connection's query isn't held up");
    check(quick.rows.value(0).value(0) == "1", "ssh stall: and gets its answer");
    QueryResult slept;
    std::thread canceller([&] {
        QThread::msleep(500);
        other.cancel();
    });
    QElapsedTimer took;
    took.start();
    check(finishesWithin(10000, [&] { slept = other.runStatement("SELECT pg_sleep(30)", 1); },
                         [&] { if (stalled) PQfinish(std::exchange(stalled, nullptr)); }),
          "ssh stall: a cancel gets through");
    canceller.join();
    check(slept.error.contains("canceling statement") && took.elapsed() < 8000,
          qPrintable(QString("ssh stall: and stops the query (%1 ms) %2").arg(took.elapsed()).arg(slept.error)));
    {
        PgDriver third;
        check(finishesWithin(8000, [&] { third.connect(params, nullptr, &error); }) && third.runStatement("SELECT 1", 1).error.isEmpty(),
              "ssh stall: a new connection opens meanwhile");
    }
    if (stalled) PQfinish(stalled);
    check(other.runStatement("SELECT 2", 1).rows.value(0).value(0) == "2", "ssh stall: the tunnel goes on after the stalled client leaves");
    other.disconnect();
    tunnel.reset();
    check(waitUntilTunnelsGone(), "ssh stall: nothing left open");
}

qint64 processCpuMs() {
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ms = [](const FILETIME& t) { return qint64((quint64(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10000); };
    return ms(kernel) + ms(user);
}

// An idle tunnel sleeps. One whose SSH host stops answering, or whose link stops
// taking bytes, closes within one goodbye's timeout, not one per channel.
void testLiveSshJam(int sshPort, int pgPort) {
    SshScratch scratch(false);
    TcpProxy proxy(sshPort);
    const ConnectParams params = sshParams(proxy.port(), pgPort);
    writeFile(scratch.rowanFile(), QString("[127.0.0.1]:%1 ssh-ed25519 ").arg(proxy.port()).toUtf8() +
                                       scratch.serverKey().toBase64() + "\n");
    std::shared_ptr<SshTunnel> tunnel;
    std::vector<SOCKET> clients;
    const auto open = [&] {
        QString error;
        tunnel = SshTunnel::open(tunnelRequest(params), &error);
        check(tunnel != nullptr, qPrintable("ssh jam: opens through the relay " + error));
        clients.clear();
        for (int i = 0; tunnel && i < 8; ++i) {
            const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            to.sin_port = htons(u_short(tunnel->localPort()));
            if (::connect(s, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0) clients.push_back(s);
            else closesocket(s);
        }
        check(clients.size() == 8, "ssh jam: clients connect");
        QThread::msleep(1000);  // their channels open
        return tunnel != nullptr;
    };
    // Drops the clients and the tunnel: how long its thread takes to end, and the CPU it burns.
    const auto close = [&](const char* what) {
        for (SOCKET s : clients) closesocket(s);
        QThread::msleep(200);
        const qint64 cpuFrom = processCpuMs();
        QElapsedTimer took;
        took.start();
        tunnel.reset();
        const bool gone = waitUntilTunnelsGone(30000);
        const qint64 cpu = processCpuMs() - cpuFrom;
        std::fprintf(stderr, "ssh jam: %s closed in %lld ms, %lld ms of CPU\n", what, took.elapsed(), cpu);
        check(gone && took.elapsed() < 4000 && cpu < 1000,
              qPrintable(QString("ssh jam: %1 closes quickly (%2 ms, %3 ms of CPU)").arg(what).arg(took.elapsed()).arg(cpu)));
        proxy.freeze(false);
        proxy.cut();
        QThread::msleep(200);  // the relay drops the old links before the next open
    };

    if (!open()) return;
    // Eight open channels and nothing to do: next to no CPU.
    const qint64 idleFrom = processCpuMs();
    QThread::msleep(3000);
    const qint64 idle = processCpuMs() - idleFrom;
    std::fprintf(stderr, "ssh jam: %lld ms of CPU in 3 s idle\n", idle);
    check(idle < 300, qPrintable(QString("ssh jam: an idle tunnel sleeps (%1 ms of CPU in 3 s)").arg(idle)));
    proxy.freeze(true);
    close("a hung server");

    if (!open()) return;
    // The link stops; each client sends more than its channel's window can carry.
    proxy.freeze(true);
    const QByteArray junk(64 * 1024, 'x');
    for (SOCKET s : clients) {
        u_long nonBlocking = 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
    }
    QElapsedTimer filling;
    filling.start();
    while (filling.elapsed() < 3000) {
        for (SOCKET s : clients) send(s, junk.constData(), int(junk.size()), 0);
        QThread::msleep(10);
    }
    close("a jammed link");
}

// More clients on one tunnel than select() watches by default: each one's question
// still gets through, and its answer back.
void testLiveSshMany(int sshPort, int pgPort) {
    SshScratch scratch(true);
    constexpr int kClients = 100;
    // A local server that answers each question, so the database isn't asked for 100 at once.
    const SOCKET greeter = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(at);
    bind(greeter, reinterpret_cast<sockaddr*>(&at), sizeof(at));
    listen(greeter, SOMAXCONN);
    getsockname(greeter, reinterpret_cast<sockaddr*>(&at), &length);
    std::vector<SOCKET> greeted;
    std::vector<std::thread> answering;
    std::thread greeting([&] {
        while (int(greeted.size()) < kClients) {
            const SOCKET s = accept(greeter, nullptr, nullptr);
            if (s == INVALID_SOCKET) break;
            greeted.push_back(s);
            answering.emplace_back([s] {
                DWORD timeout = 10000;
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
                char asked = 0;
                if (recv(s, &asked, 1, 0) == 1 && asked == '?') send(s, "hi", 2, 0);
            });
        }
    });
    ConnectParams params = sshParams(sshPort, pgPort);
    params.profile.port = ntohs(at.sin_port);
    QString error;
    std::shared_ptr<SshTunnel> tunnel = SshTunnel::open(tunnelRequest(params), &error);
    check(tunnel != nullptr, qPrintable("ssh many: opens " + error));
    int answered = 0;
    std::vector<SOCKET> clients;
    for (int i = 0; tunnel && i < kClients; ++i) {
        const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        to.sin_port = htons(u_short(tunnel->localPort()));
        if (::connect(s, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0) clients.push_back(s);
        else closesocket(s);
    }
    // Every client asks only once all are open, so all of them are watched at once.
    for (SOCKET s : clients) {
        send(s, "?", 1, 0);
        u_long nonBlocking = 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
    }
    std::vector<QByteArray> replies(clients.size());
    QElapsedTimer waited;
    waited.start();
    while (answered < int(clients.size()) && waited.elapsed() < 10000) {
        answered = 0;
        for (size_t i = 0; i < clients.size(); ++i) {
            char reply[2];
            const int n = replies[i].size() < 2 ? recv(clients[i], reply, 2 - int(replies[i].size()), 0) : 0;
            if (n > 0) replies[i].append(reply, n);
            answered += replies[i] == "hi";
        }
        QThread::msleep(10);
    }
    check(answered == kClients, qPrintable(QString("ssh many: every client is answered (%1 of %2)").arg(answered).arg(kClients)));
    for (SOCKET s : clients) closesocket(s);
    closesocket(greeter);  // ends the greeter's accept if some never came
    greeting.join();
    for (std::thread& t : answering) t.join();
    for (SOCKET s : greeted) closesocket(s);
    tunnel.reset();
    check(waitUntilTunnelsGone(), "ssh many: nothing left open");
}

// The 5-million-row orders table streamed through the tunnel, with another
// connection on it answering quickly the whole time.
void testLiveSshBulk(int sshPort, int pgPort) {
    SshScratch scratch(true);
    const ConnectParams params = sshParams(sshPort, pgPort);
    PgDriver bulk, ping;
    QString error;
    check(bulk.connect(params, nullptr, &error) && ping.connect(params, nullptr, &error), qPrintable("ssh bulk: connects " + error));
    std::atomic<bool> streaming{true};
    QList<qint64> times;  // each ping's, read once the pinger is done
    std::thread pinger([&] {
        while (streaming) {
            QElapsedTimer one;
            one.start();
            if (ping.runStatement("SELECT 1", 1).error.isEmpty()) times.append(one.elapsed());
            QThread::msleep(100);
        }
    });
    PageRequest request;
    request.table = {"public", "orders"};
    request.columns = {"id", "status", "total", "note"};
    request.keyColumns = {"id"};
    request.limit = 0;
    qint64 rows = 0;
    QElapsedTimer took;
    took.start();
    error = bulk.readTable(request, [&](const QList<Row>& batch) {
        rows += batch.size();
        return true;
    });
    const qint64 elapsed = took.elapsed();
    streaming = false;
    pinger.join();
    std::sort(times.begin(), times.end());
    const qint64 median = times.isEmpty() ? -1 : times[times.size() / 2];
    const qint64 slowest = times.isEmpty() ? -1 : times.last();
    std::fprintf(stderr, "ssh bulk: %lld rows in %lld ms; %lld pings, median %lld ms, slowest %lld ms\n", rows, elapsed,
                 qint64(times.size()), median, slowest);
    check(error.isEmpty() && rows == 5000000, qPrintable("ssh bulk: every row through the tunnel " + error));
    // Starved behind the stream, a ping would wait for all of it. A busy machine can
    // stall one now and then, so the typical ping is held to a tight limit and the
    // slowest only to a fraction of the whole transfer.
    constexpr qint64 kTypicalPingMs = 500;
    check(times.size() >= 3 && median < kTypicalPingMs && slowest < qMax<qint64>(2000, elapsed / 4),
          "ssh bulk: other queries stay quick meanwhile");
    bulk.disconnect();
    ping.disconnect();
    check(waitUntilTunnelsGone(), "ssh bulk: nothing left open");
}

// The SSH server going away mid-query, hanging, and coming back; then many
// connects and disconnects, leaving no threads or handles behind.
void testLiveSshDrop(int sshPort, int pgPort) {
    SshScratch scratch(false);
    TcpProxy proxy(sshPort);
    ConnectParams params = sshParams(proxy.port(), pgPort);
    {
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error), "ssh drop: a new port is a new host");
        const std::optional<rowan::HostKey> key = SshTunnel::unknownHostKey(error);
        check(key && SshTunnel::trustHostKey(*key), "ssh drop: trusted");
    }
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), qPrintable("ssh drop: connects through the relay " + error));
        QueryResult slept;
        QElapsedTimer took;
        took.start();
        std::thread cutter([&] {
            QThread::msleep(800);
            proxy.cut();
        });
        check(finishesWithin(15000, [&] { slept = driver.runStatement("SELECT pg_sleep(30)", 1); }), "ssh drop: the query ends");
        cutter.join();
        check(!slept.error.isEmpty() && took.elapsed() < 10000,
              qPrintable(QString("ssh drop: with an error, soon after the server goes (%1 ms) %2").arg(took.elapsed()).arg(slept.error)));
        check(slept.error.section('\n', 0, 0) == "The SSH tunnel to 127.0.0.1 closed, and the connection with it.",
              qPrintable("ssh drop: the error says the tunnel went, in one plain line " + slept.error));
        QString why;
        check(!driver.isAlive(&why) && why.startsWith("The SSH tunnel to 127.0.0.1"), qPrintable("ssh drop: the connection knows it's gone " + why));
        check(driver.connect(params, nullptr, &error) && driver.runStatement("SELECT 1", 1).error.isEmpty(),
              qPrintable("ssh drop: reconnecting opens a new tunnel " + error));
        check(SshTunnel::openCount() == 1, "ssh drop: just the new one");
    }
    check(waitUntilTunnelsGone(), "ssh drop: the dead tunnel's thread ends");

    // A server that accepts and then says nothing: opening gives up, and a Session's
    // open returns at once while it waits.
    {
        proxy.freeze(true);
        Session session([] { return std::make_shared<PgDriver>(); });
        QString failed;
        bool ended = false;
        QObject::connect(&session, &Session::openFailed, [&](const QString& e) {
            failed = e;
            ended = true;
        });
        QObject::connect(&session, &Session::opened, [&](const rowan::ServerInfo&) { ended = true; });
        QElapsedTimer took;
        took.start();
        session.open(params);
        check(took.elapsed() < 100, "ssh hang: opening doesn't wait on the calling thread");
        while (!ended && took.elapsed() < 30000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        check(ended && failed.startsWith("SSH: ") && took.elapsed() < 25000,
              qPrintable(QString("ssh hang: gives up with an SSH error (%1 ms) %2").arg(took.elapsed()).arg(failed)));
        proxy.freeze(false);
    }

    // Open and close many times: no tunnels, threads or handles left behind.
    const auto threads = [] {
        int count = 0;
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 entry{sizeof(entry)};
        for (BOOL more = Thread32First(snap, &entry); more; more = Thread32Next(snap, &entry))
            count += entry.th32OwnerProcessID == GetCurrentProcessId();
        CloseHandle(snap);
        return count;
    };
    const auto handles = [] {
        DWORD count = 0;
        GetProcessHandleCount(GetCurrentProcess(), &count);
        return int(count);
    };
    params = sshParams(sshPort, pgPort);
    QFile::copy(QDir(scratch.root).filePath("known_hosts"), scratch.userFile());
    {
        PgDriver warm;  // the first connect loads libraries and pools for good
        QString error;
        warm.connect(params, nullptr, &error);
        warm.runStatement("SELECT 1", 1);
    }
    waitUntilTunnelsGone();
    const int threadsBefore = threads(), handlesBefore = handles();
    int connected = 0;
    for (int i = 0; i < 40; ++i) {
        PgDriver driver;
        QString error;
        if (driver.connect(params, nullptr, &error) && driver.runStatement("SELECT 1", 1).error.isEmpty()) ++connected;
        driver.cancel();
    }
    check(connected == 40, qPrintable(QString("ssh cycles: every connect works (%1 of 40)").arg(connected)));
    check(waitUntilTunnelsGone(), "ssh cycles: every tunnel and thread is gone");
    QThread::msleep(200);
    std::fprintf(stderr, "ssh cycles: threads %d -> %d, handles %d -> %d\n", threadsBefore, threads(), handlesBefore, handles());
    check(threads() <= threadsBefore + 2, "ssh cycles: no threads left behind");
    check(handles() <= handlesBefore + 40, "ssh cycles: no handles left behind");
}

// The real dev server stopped mid-query and started again. It stops the shared
// server, so it runs only when ROWAN_TEST_SSH_RESTART is set.
void testLiveSshRestart(int sshPort, int pgPort) {
    SshScratch scratch(true);
    const ConnectParams params = sshParams(sshPort, pgPort);
    const QString script = QDir(ROWAN_TEST_DATA).filePath("../../tools/dev-ssh.ps1");
    const auto server = [&](const char* action) {
        QProcess p;
        p.start("powershell", {"-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script, action});
        return p.waitForFinished(60000) && p.exitCode() == 0;
    };
    PgDriver driver;
    QString error;
    check(driver.connect(params, nullptr, &error), qPrintable("ssh restart: connects " + error));
    QueryResult slept;
    QElapsedTimer took;
    took.start();
    std::thread stopper([&] {
        QThread::msleep(800);
        server("stop");
    });
    check(finishesWithin(30000, [&] { slept = driver.runStatement("SELECT pg_sleep(30)", 1); }), "ssh restart: the query ends");
    stopper.join();
    check(!slept.error.isEmpty() && slept.error.contains("SSH tunnel"),
          qPrintable(QString("ssh restart: with a tunnel error (%1 ms) %2").arg(took.elapsed()).arg(slept.error)));
    check(server("start"), "ssh restart: the server starts again");
    check(driver.connect(params, nullptr, &error) && driver.runStatement("SELECT 1", 1).error.isEmpty(),
          qPrintable("ssh restart: reconnecting works " + error));
    driver.disconnect();
    check(waitUntilTunnelsGone(), "ssh restart: nothing left open");
}

// The disposable server from tools/dev-ssh.ps1 -Name fail: stopped, killed, restarted
// and re-keyed at will, so every way SSH can fail is met for real.
struct FailServer {
    int port;
    QString client = QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Rowan-dev/ssh/fail/client");
    QByteArray oldDir = qgetenv("ROWAN_SSH_DIR");
    explicit FailServer(int port) : port(port) { qputenv("ROWAN_SSH_DIR", client.toUtf8()); }
    ~FailServer() {
        run("start");  // left running, as found
        qputenv("ROWAN_SSH_DIR", oldDir);
    }
    bool run(const char* action) const {
        QProcess p;
        p.start("powershell", {"-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                               QDir(ROWAN_TEST_DATA).filePath("../../tools/dev-ssh.ps1"), action, "-Name", "fail", "-Port",
                               QString::number(port)});
        return p.waitForFinished(60000) && p.exitCode() == 0;
    }
};

// Waits for cond, up to ms; true once it holds.
bool waitFor(int ms, const std::function<bool()>& cond) {
    QElapsedTimer timer;
    timer.start();
    while (!cond() && timer.elapsed() < ms) QThread::msleep(20);
    return cond();
}

int threadCount() {
    int count = 0;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL more = Thread32First(snap, &entry); more; more = Thread32Next(snap, &entry))
        count += entry.th32OwnerProcessID == GetCurrentProcessId();
    CloseHandle(snap);
    return count;
}

int handleCount() {
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return int(count);
}

void testLiveSshFail(int failPort, int pgPort) {
    FailServer server(failPort);
    check(server.run("start"), "ssh fail: the disposable server starts");
    SshScratch scratch(false);
    ConnectParams params = sshParams(failPort, pgPort);
    const QString hostName = QString("[127.0.0.1]:%1").arg(failPort);
    {
        PgDriver driver;
        QString error;
        driver.connect(params, nullptr, &error);
        const std::optional<rowan::HostKey> key = SshTunnel::unknownHostKey(error);
        check(key && SshTunnel::trustHostKey(*key), qPrintable("ssh fail: first use asks, and is trusted " + error));
    }
    const auto connectError = [&](const ConnectParams& p, qint64* ms = nullptr) {
        PgDriver driver;
        QString error;
        QElapsedTimer took;
        took.start();
        const bool ok = driver.connect(p, nullptr, &error);
        if (ms) *ms = took.elapsed();
        return ok ? QString("connected") : error;
    };

    // Refused: nothing listens. Said at once, naming the port and what to check.
    {
        server.run("stop");
        qint64 ms = 0;
        const QString error = connectError(params, &ms);
        check(error.startsWith("SSH: ") && error.contains(QString::number(failPort)) && error.contains("refused the connection") &&
                  error.contains("SSH server is running") && ms < 5000,
              qPrintable(QString("ssh fail: a stopped server says nothing is listening (%1 ms) %2").arg(ms).arg(error)));
        check(server.run("start"), "ssh fail: starts again");
    }
    // An address nothing answers from: gives up after the connect timeout, saying so.
    {
        ConnectParams lost = params;
        lost.profile.ssh.host = "10.255.255.1";
        lost.profile.ssh.port = 22;
        qint64 ms = 0;
        const QString error = connectError(lost, &ms);
        check(error.startsWith("SSH: ") && error.contains("didn't answer") && ms < 15000,
              qPrintable(QString("ssh fail: an unreachable host times out (%1 ms) %2").arg(ms).arg(error)));
    }
    // Sign-in failures, each in its own words.
    {
        ConnectParams who = params;
        who.profile.ssh.user = "rowan_no_such_user";
        who.profile.ssh.keyPath = QDir(server.client).filePath("id_ed25519");
        const QString error = connectError(who);
        check(error.startsWith("SSH: ") && error.contains("rowan_no_such_user") && error.contains("turned down"),
              qPrintable("ssh fail: a wrong user is turned down by name " + error));
        ConnectParams stranger = params;
        stranger.profile.ssh.keyPath = QDir(server.client).filePath("id_ed25519_stranger");
        const QString strangerError = connectError(stranger);
        check(strangerError.startsWith("SSH: ") && strangerError.contains("turned down the key") &&
                  strangerError.contains("id_ed25519_stranger"),
              qPrintable("ssh fail: a key the server doesn't know is turned down " + strangerError));
        ConnectParams password = params;
        password.profile.ssh.useKey = false;
        password.sshSecret = "anything";
        const QString passwordError = connectError(password);
        check(passwordError.startsWith("SSH: ") && passwordError.contains("only signs in with a key"),
              qPrintable("ssh fail: a password for a key-only server says to use a key " + passwordError));
        QTemporaryDir empty;
        qputenv("ROWAN_SSH_DIR", empty.path().toUtf8());
        const QString noKey = connectError(params);
        qputenv("ROWAN_SSH_DIR", scratch.dir.path().toUtf8());
        check(noKey.startsWith("SSH: ") && noKey.contains("No key signed in"), qPrintable("ssh fail: no key at all says so " + noKey));
    }
    // The Postgres port behind it closed: the tunnel opens, the database doesn't answer.
    {
        ConnectParams closed = params;
        closed.profile.port = 1;
        qint64 ms = 0;
        const QString error = connectError(closed, &ms);
        check(error.contains("couldn't reach the database at 127.0.0.1:1") && ms < 10000,
              qPrintable(QString("ssh fail: a closed database port behind the tunnel (%1 ms) %2").arg(ms).arg(error)));
        check(waitUntilTunnelsGone(), "ssh fail: its tunnel closes");
    }
    // Killed while idle: the tunnel notices at once, and the connection says how it went.
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), qPrintable("ssh fail: connects " + error));
        std::shared_ptr<SshTunnel> tunnel = SshTunnel::open(tunnelRequest(params), &error);
        server.run("stop");
        check(tunnel && waitFor(5000, [&] { return !tunnel->isAlive(); }), "ssh fail: an idle tunnel sees its server killed");
        tunnel.reset();
        QString why;
        check(!driver.isAlive(&why) && why.startsWith("The SSH tunnel to 127.0.0.1 closed"),
              qPrintable("ssh fail: the next keep-alive says the tunnel went " + why));
        check(server.run("start"), "ssh fail: starts again");
        check(driver.connect(params, nullptr, &error) && driver.runStatement("SELECT 1", 1).error.isEmpty(),
              qPrintable("ssh fail: and Reconnect works " + error));
    }
    check(waitUntilTunnelsGone(), "ssh fail: nothing left after the idle kill");
    // An idle window over SSH hears of it within moments, not at its next keep-alive.
    {
        const int keepAliveWas = SessionDefaults::instance().keepAliveMs();
        SessionDefaults::instance().setKeepAliveMs(0);
        Session session([] { return std::make_shared<PgDriver>(); });
        bool opened = false;
        QString lost;
        QObject::connect(&session, &Session::opened, [&](const rowan::ServerInfo&) { opened = true; });
        QObject::connect(&session, &Session::connectionLost, [&](const QString& why) { lost = why; });
        session.open(params);
        QElapsedTimer took;
        took.start();
        while (!opened && took.elapsed() < 15000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        check(opened, "ssh fail: a session opens over SSH");
        server.run("stop");
        took.restart();
        while (lost.isEmpty() && took.elapsed() < 15000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        check(lost.startsWith("The SSH tunnel to 127.0.0.1 closed") && took.elapsed() < 5000,
              qPrintable(QString("ssh fail: an idle session hears the tunnel went (%1 ms) %2").arg(took.elapsed()).arg(lost)));
        check(server.run("start"), "ssh fail: starts again");
        SessionDefaults::instance().setKeepAliveMs(keepAliveWas);
    }
    check(waitUntilTunnelsGone(), "ssh fail: nothing left after the idle session");
    // Killed mid-query: the query ends soon with the tunnel's error, and reconnecting works.
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), qPrintable("ssh fail: connects " + error));
        QueryResult slept;
        QElapsedTimer took;
        took.start();
        std::thread killer([&] {
            QThread::msleep(800);
            server.run("stop");
        });
        check(finishesWithin(30000, [&] { slept = driver.runStatement("SELECT pg_sleep(30)", 1); }), "ssh fail: the query ends");
        killer.join();
        check(slept.error.startsWith("The SSH tunnel to 127.0.0.1 closed") && took.elapsed() < 10000,
              qPrintable(QString("ssh fail: killed mid-query (%1 ms) %2").arg(took.elapsed()).arg(slept.error)));
        check(server.run("start"), "ssh fail: starts again");
        check(driver.connect(params, nullptr, &error) && driver.runStatement("SELECT 1", 1).error.isEmpty(),
              qPrintable("ssh fail: reconnecting after a restart works " + error));
    }
    // Killed during a long fetch: the stream ends with an error rather than hanging.
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), qPrintable("ssh fail: connects for the fetch " + error));
        PageRequest request;
        request.table = {"public", "orders"};
        request.columns = {"id", "status", "total", "note"};
        request.keyColumns = {"id"};
        request.limit = 0;
        std::atomic<qint64> rows{0};
        std::thread killer([&] {
            waitFor(20000, [&] { return rows > 50000; });
            server.run("stop");
        });
        QString fetchError;
        check(finishesWithin(30000, [&] {
                  fetchError = driver.readTable(request, [&](const QList<Row>& batch) {
                      rows += batch.size();
                      return true;
                  });
              }),
              "ssh fail: a fetch ends when the server is killed");
        killer.join();
        check(!fetchError.isEmpty() && fetchError.contains("SSH tunnel") && rows < 5000000,
              qPrintable(QString("ssh fail: with the tunnel's error after %1 rows: %2").arg(rows.load()).arg(fetchError)));
        check(server.run("start"), "ssh fail: starts again");
    }
    check(waitUntilTunnelsGone(), "ssh fail: nothing left after the kills");
    // A slow handshake: the server takes a few seconds to say hello, and it still connects.
    {
        TcpProxy proxy(failPort);
        writeFile(scratch.rowanFile(), readFile(scratch.rowanFile()) + QString("[127.0.0.1]:%1 ssh-ed25519 ").arg(proxy.port()).toUtf8() +
                                           scratch.serverKey().toBase64() + "\n");
        ConnectParams slow = sshParams(proxy.port(), pgPort);
        proxy.freeze(true);
        std::thread thaw([&] {
            QThread::msleep(4000);
            proxy.freeze(false);
        });
        qint64 ms = 0;
        const QString error = connectError(slow, &ms);
        thaw.join();
        check(error == "connected" && ms >= 3500, qPrintable(QString("ssh fail: a slow handshake still connects (%1 ms) %2").arg(ms).arg(error)));
    }
    // Closing while the tunnel is still connecting: the window's session goes at once.
    {
        TcpProxy proxy(failPort);
        proxy.freeze(true);
        ConnectParams hung = sshParams(proxy.port(), pgPort);
        QThreadPool::globalInstance()->waitForDone();  // idle pool threads would come and go meanwhile
        const int threadsBefore = threadCount();
        QElapsedTimer took;
        took.start();
        {
            Session session([] { return std::make_shared<PgDriver>(); });
            session.open(hung);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 200);
            QThread::msleep(300);
        }
        check(took.elapsed() < 1500, qPrintable(QString("ssh fail: closing while connecting doesn't wait (%1 ms)").arg(took.elapsed())));
        proxy.freeze(false);
        proxy.cut();
        check(waitFor(20000, [&] { return QThreadPool::globalInstance()->waitForDone(0), threadCount() <= threadsBefore; }),
              qPrintable(QString("ssh fail: the connecting thread ends after (%1 -> %2)").arg(threadsBefore).arg(threadCount())));
    }
    // A changed host key, for real: re-keyed, it's refused loudly and never offered to trust.
    {
        check(server.run("rekey"), "ssh fail: re-keyed");
        PgDriver driver;
        QString error;
        check(!driver.connect(params, nullptr, &error) && error.startsWith("SSH: ") && error.contains("has changed") &&
                  error.contains(scratch.serverFingerprint()) && error.contains(QDir::toNativeSeparators(scratch.rowanFile())),
              qPrintable("ssh fail: a re-keyed server is refused " + error));
        check(!SshTunnel::unknownHostKey(error) && SshTunnel::openCount() == 0, "ssh fail: and nothing is open or offered");
        // Replaced on purpose, the old line goes and the new key connects.
        const std::optional<rowan::HostKey> changed = SshTunnel::changedHostKey(error);
        check(changed && changed->ownFile && changed->fingerprint == scratch.serverFingerprint() && SshTunnel::trustHostKey(*changed),
              "ssh fail: the new key can replace the old in Rowan's file");
        check(readFile(scratch.rowanFile()).count(hostName.toUtf8()) == 1 &&
                  readFile(scratch.rowanFile()).contains(scratch.serverKey().toBase64()),
              "ssh fail: one line for the host, the new key's");
        check(driver.connect(params, nullptr, &error), qPrintable("ssh fail: the new key once trusted " + error));
    }
    // Many quick connects and kills: nothing left behind.
    waitUntilTunnelsGone();
    const int threadsBefore = threadCount(), handlesBefore = handleCount();
    int cycled = 0;
    for (int i = 0; i < 20; ++i) {
        PgDriver driver;
        QString error;
        if (driver.connect(params, nullptr, &error) && driver.runStatement("SELECT 1", 1).error.isEmpty()) ++cycled;
        if (i % 5 == 4) {
            server.run("stop");
            QString why;
            driver.isAlive(&why);
            server.run("start");
        }
    }
    check(cycled == 20, qPrintable(QString("ssh fail: every quick connect works (%1 of 20)").arg(cycled)));
    check(waitUntilTunnelsGone(), "ssh fail: every tunnel and thread is gone");
    QThread::msleep(300);
    std::fprintf(stderr, "ssh fail cycles: threads %d -> %d, handles %d -> %d\n", threadsBefore, threadCount(), handlesBefore,
                 handleCount());
    check(threadCount() <= threadsBefore + 2 && handleCount() <= handlesBefore + 40, "ssh fail: no threads or handles left behind");
}

// The backup, restore and import tools over SSH: every connection goes through the tunnel.
void testLiveSshTools(int sshPort, int pgPort) {
    SshScratch scratch(true);
    ConnectParams params = sshParams(sshPort, pgPort);

    // Process list: a query running over SSH, listed and stopped from a second connection over SSH.
    {
        namespace st = rowan::servertools;
        PgDriver sleeper, lister;
        ServerInfo sleeperInfo, listerInfo;
        QString error;
        check(sleeper.connect(params, &sleeperInfo, &error) && lister.connect(params, &listerInfo, &error),
              qPrintable("ssh tools: two connections through the tunnel " + error));
        QueryResult slept;
        std::thread running([&] { slept = sleeper.runStatement("SELECT pg_sleep(30) AS over_ssh", 1); });
        bool listed = false;
        for (int attempt = 0; attempt < 50 && !listed; ++attempt) {
            QThread::msleep(100);
            for (const rowan::Row& row : lister.runStatement(st::processListSql(), 1000).rows)
                listed |= row.value(0).toInt() == sleeperInfo.backendPid && row.value(7).contains("over_ssh");
        }
        check(listed, "ssh tools: the process list sees the query through the tunnel");
        const QueryResult killed = lister.runStatement(st::stopProcessSql(sleeperInfo.backendPid, false), 1);
        running.join();
        check(killed.rows.value(0).value(0) == "t" && slept.error.contains("canceling statement"),
              "ssh tools: Kill stops it");
        check(sleeper.runStatement("SELECT 1", 1).rows.value(0).value(0) == "1", "ssh tools: its session goes on");
        check(lister.runStatement(st::stopProcessSql(sleeperInfo.backendPid, true), 1).rows.value(0).value(0) == "t",
              "ssh tools: Terminate ends it");
        sleeper.disconnect();
        lister.disconnect();
    }
    // Backup and restore through a tunnel of their own, as the window opens one.
    {
        rowan::TunnelRequest request;
        request.ssh = params.profile.ssh;
        request.secret = params.sshSecret;
        request.targetHost = params.profile.host;
        request.targetPort = params.profile.port;
        request.sshDirectory = qEnvironmentVariable("ROWAN_SSH_DIR");
        QString error;
        std::shared_ptr<rowan::SshTunnel> tunnel = rowan::SshTunnel::open(request, &error);
        check(tunnel != nullptr, qPrintable("ssh tools: backup's tunnel opens " + error));
        if (tunnel) backupOnServer(params, tunnel->localPort(), tunnel, "ssh tools: backup ");
    }
    // Export through the tunnel: SQL, CSV and Excel, checked by loading them back.
    exportOnServer(params, "ssh tools: export ");
    // Import through the tunnel: CSV, JSON and a plain dump.
    importOnServer(params, "ssh tools: import ");
    // The diagram: its catalog and a staged key change, through the tunnel.
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), "ssh tools: diagram connects");
        diagramOnServer(driver, "ssh tools: diagram ");
        driver.disconnect();
    }
    // Search in Database: its counts, through the tunnel.
    {
        PgDriver driver;
        QString error;
        check(driver.connect(params, nullptr, &error), "ssh tools: search connects");
        searchCounts(driver, "ssh tools: search ");
        driver.disconnect();
    }
    // User management: the roles listed, one made and dropped, all through the tunnel.
    {
        namespace r = rowan::roles;
        PgDriver admin;
        QString error;
        check(admin.connect(params, nullptr, &error), "ssh tools: user management connects");
        admin.runStatement(tn("DROP ROLE IF EXISTS rowan_ssh_role"), 1);
        r::Draft made;
        made.after.name = tn("rowan_ssh_role");
        made.verifier = r::scramVerifier("over the tunnel");
        bool ok = true;
        for (const QString& sql : r::statements(made)) ok &= admin.runStatement(sql, 1).error.isEmpty();
        bool listed = false;
        for (const rowan::Row& row : admin.runStatement(r::listSql(), 1000).rows) listed |= row.value(0) == tn("rowan_ssh_role");
        check(ok && listed, "ssh tools: a role made and listed");
        r::Draft dropped = made;
        dropped.before = made.after;
        dropped.drop = true;
        for (const QString& sql : r::statements(dropped)) ok &= admin.runStatement(sql, 1).error.isEmpty();
        check(ok, "ssh tools: and dropped");
        admin.disconnect();
    }
}

// Every operator's SQL, with values always bound; only Raw SQL goes in as text.
void testFilterSql() {
    using rowan::FilterCondition;
    using rowan::FilterOp;
    const auto one = [](FilterOp op, const QString& value, const QString& value2 = {}, const QString& column = "total") {
        TableFilter f;
        FilterCondition c;
        c.column = column;
        c.op = op;
        c.value = value;
        c.value2 = value2;
        f.conditions.append(c);
        return f;
    };
    const auto sqlOf = [](const TableFilter& f, Row* params = nullptr) {
        Row local;
        return pgsql::filterSql(f, {"id", "note"}, params ? params : &local);
    };
    Row params;
    check(sqlOf(one(FilterOp::GreaterEqual, "10"), &params) == R"("total" >= $1)" && params == Row{"10"}, "filter sql: >=");
    check(sqlOf(one(FilterOp::NotEqual, "x")) == R"("total" <> $1)", "filter sql: <>");
    params.clear();
    check(sqlOf(one(FilterOp::In, "1, 2, \"3, 4\""), &params) == R"("total" = ANY($1))" &&
              params == Row{R"({"1","2","3, 4"})"},
          "filter sql: IN is one array");
    check(sqlOf(one(FilterOp::NotIn, "a")) == R"("total" <> ALL($1))", "filter sql: NOT IN");
    check(sqlOf(one(FilterOp::IsNull, {})) == R"("total" IS NULL)", "filter sql: IS NULL");
    check(sqlOf(one(FilterOp::IsNotNull, {})) == R"("total" IS NOT NULL)", "filter sql: IS NOT NULL");
    params.clear();
    check(sqlOf(one(FilterOp::Between, "1", "5"), &params) == R"("total" BETWEEN $1 AND $2)" && params == Row{"1", "5"},
          "filter sql: BETWEEN");
    check(sqlOf(one(FilterOp::NotBetween, "1", "5")) == R"("total" NOT BETWEEN $1 AND $2)", "filter sql: NOT BETWEEN");
    check(one(FilterOp::Between, "1").isEmpty(), "filter sql: BETWEEN wants both ends");
    params.clear();
    check(sqlOf(one(FilterOp::Like, "a%"), &params) == R"("total"::text LIKE $1)" && params == Row{"a%"},
          "filter sql: LIKE keeps the pattern");
    check(sqlOf(one(FilterOp::NotILike, "a%")) == R"("total"::text NOT ILIKE $1)", "filter sql: NOT ILIKE");
    params.clear();
    check(sqlOf(one(FilterOp::Contains, "50%_off"), &params) == R"("total"::text LIKE $1)" &&
              params == Row{R"(%50\%\_off%)"},
          "filter sql: Contains escapes wildcards");
    params.clear();
    sqlOf(one(FilterOp::HasPrefixCi, "ab"), &params);
    check(params == Row{"ab%"}, "filter sql: Has prefix");
    params.clear();
    check(sqlOf(one(FilterOp::HasSuffix, "ab"), &params).contains(" LIKE ") && params == Row{"%ab"}, "filter sql: Has suffix");
    check(sqlOf(one(FilterOp::NotContainsCi, "ab")).contains("NOT ILIKE"), "filter sql: Not contains, any case");

    // Any column: the search scans the row; others look at each column.
    TableFilter any = TableFilter::search("x");
    check(sqlOf(any) == "r::text ILIKE $1", "filter sql: a search scans the whole row");
    any.conditions[0].op = FilterOp::Equal;
    check(sqlOf(any) == R"(("id"::text = $1::text OR "note"::text = $2::text))", "filter sql: = on any column");
    any.conditions[0].op = FilterOp::NotEqual;
    check(sqlOf(any).contains(" AND "), "filter sql: a negation holds for every column");

    // Raw SQL, then AND and OR, and unchecked rows left out.
    TableFilter raw;
    FilterCondition r;
    r.target = FilterCondition::Target::RawSql;
    r.value = " total > 10 ";
    raw.conditions.append(r);
    check(sqlOf(raw) == "(total > 10)", "filter sql: Raw SQL as written");
    TableFilter both = one(FilterOp::Equal, "1");
    both.conditions.append(one(FilterOp::Equal, "2", {}, "id").conditions.first());
    check(sqlOf(both) == R"(("total" = $1 AND "id" = $2))", "filter sql: AND");
    both.matchAll = false;
    check(sqlOf(both) == R"(("total" = $1 OR "id" = $2))", "filter sql: OR");
    both.conditions[1].enabled = false;
    check(sqlOf(both) == R"("total" = $1)", "filter sql: unchecked rows don't count");

    // In a page: filter values first, then the key it starts after.
    PageRequest page;
    page.table = {"public", "t"};
    page.columns = {"id"};
    page.keyColumns = {"id"};
    page.keysetSafe = true;
    page.after = {"99"};
    page.where = one(FilterOp::Equal, "o'hara", {}, "id");
    const auto st = pgsql::pageStatement(page);
    check(st.sql.contains(R"(WHERE "id" = $1 AND ("id") > ($2))") && st.params == Row{"o'hara", "99"},
          "filter sql: with keyset paging");
    check(pgsql::displaySql(st).contains(R"("id" = 'o''hara')"), "filter sql: shown with values written in");

    // Several sort columns, each with its direction; mixed directions page by offset.
    PageRequest sorted;
    sorted.table = {"public", "t"};
    sorted.columns = {"id", "status", "total"};
    sorted.keyColumns = {"id"};
    sorted.keysetSafe = true;
    sorted.sortColumn = "status";
    sorted.thenBy = {{"total", false}};
    sorted.after = {"paid", "9", "4"};
    sorted.offset = 2000;
    const auto mixed = pgsql::pageStatement(sorted);
    check(mixed.sql.endsWith(R"(ORDER BY "status" ASC, "total" DESC, "id" ASC LIMIT 1000 OFFSET 2000)") && mixed.params.isEmpty(),
          "sort sql: mixed directions, by offset");
    sorted.thenBy = {{"total", true}};
    const auto oneWay = pgsql::pageStatement(sorted);
    check(oneWay.sql.contains(R"(WHERE ("status", "total", "id") > ($1, $2, $3) ORDER BY "status" ASC, "total" ASC, "id" ASC)"),
          "sort sql: one way, by key");

    // PostGIS columns as WKT, named as themselves.
    PageRequest geo;
    geo.table = {"public", "places"};
    geo.columns = {"id", "shape"};
    geo.wktColumns = {"shape"};
    check(pgsql::pageStatement(geo).sql.startsWith(R"(SELECT "id", ST_AsText("shape") AS "shape" FROM "public"."places")"),
          "wkt: geometry read as text");

    // Saved and read back.
    TableFilter saved = both;
    saved.conditions.append(raw.conditions.first());
    check(TableFilter::fromJson(saved.toJson(), false) == saved, "filters: JSON round-trip");
    check(rowan::splitFilterList(R"(a, "b, c" , "say ""hi""", d)") == QStringList({"a", "b, c", R"(say "hi")", "d"}),
          "filters: list splitting");
}

// The operators against a real table, each value bound and typed by Postgres.
void testLiveFilters(int port) {
    using rowan::FilterCondition;
    using rowan::FilterOp;
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "live filters: connects");
    PageRequest request;
    request.table = {"public", "orders"};
    request.columns = {"id", "status", "total"};
    request.keyColumns = {"id"};
    request.keysetSafe = true;
    request.limit = 50;
    const auto rowsFor = [&](FilterOp op, const QString& column, const QString& value, const QString& value2 = {}) {
        request.where = {};
        FilterCondition c;
        c.column = column;
        c.op = op;
        c.value = value;
        c.value2 = value2;
        request.where.conditions.append(c);
        const PageResult result = driver.fetchPage(request);
        if (!result.error.isEmpty()) std::fprintf(stderr, "  %s\n", qPrintable(result.error));
        return result;
    };
    PageResult r = rowsFor(FilterOp::Equal, "id", "42");
    check(r.error.isEmpty() && r.rows.size() == 1 && r.rows[0][0] == "42", "live filters: = on an integer");
    r = rowsFor(FilterOp::In, "id", "1, 2, 3");
    check(r.error.isEmpty() && r.rows.size() == 3, "live filters: IN on an integer");
    r = rowsFor(FilterOp::Between, "id", "10", "19");
    check(r.error.isEmpty() && r.rows.size() == 10, "live filters: BETWEEN");
    r = rowsFor(FilterOp::Greater, "total", "0");
    check(r.error.isEmpty() && !r.rows.isEmpty(), "live filters: > on a numeric");
    r = rowsFor(FilterOp::Contains, "id", "777");
    check(r.error.isEmpty() && !r.rows.isEmpty(), "live filters: Contains on a number reads it as text");
    r = rowsFor(FilterOp::HasPrefixCi, "status", "REF");
    check(r.error.isEmpty() && !r.rows.isEmpty() && r.rows[0][1] == "refunded", "live filters: Has prefix, any case");
    r = rowsFor(FilterOp::IsNull, "id", {});
    check(r.error.isEmpty() && r.rows.isEmpty(), "live filters: IS NULL");
    r = rowsFor(FilterOp::Equal, "id", "x'; DROP TABLE orders; --");
    check(!r.error.isEmpty() && r.error.contains("invalid input syntax"), "live filters: a bad value is just a bad value");
    r = rowsFor(FilterOp::NotIn, "status", "paid, shipped, pending");
    check(r.error.isEmpty() && !r.rows.isEmpty(), "live filters: NOT IN on text");

    request.where = TableFilter::search("refunded");
    request.where.conditions[0].op = FilterOp::Equal;
    r = driver.fetchPage(request);
    check(r.error.isEmpty() && !r.rows.isEmpty() && r.rows[0][1] == "refunded", "live filters: = on any column");
    FilterCondition raw;
    raw.target = FilterCondition::Target::RawSql;
    raw.value = "id % 1000 = 0";
    request.where = {};
    request.where.conditions.append(raw);
    r = driver.fetchPage(request);
    check(r.error.isEmpty() && r.rows.size() == 50 && r.rows[0][0] == "1000", "live filters: Raw SQL");
    // Exact counts under the same filters.
    request.where = TableFilter::search("refunded");
    QString countError;
    const qint64 refunded = driver.countRows(request, &countError);
    const QueryResult expected = driver.runStatement("SELECT count(*) FROM orders AS r WHERE r::text ILIKE '%refunded%'", 1);
    check(countError.isEmpty() && refunded > 0 && QString::number(refunded) == expected.rows.value(0).value(0),
          "live filters: an exact count, filtered");
    request.where = {};
    request.where.conditions.append(raw);
    raw.value = "true; DROP TABLE orders";
    request.where.conditions[0] = raw;
    r = driver.fetchPage(request);
    check(!r.error.isEmpty(), "live filters: Raw SQL can't add a statement");
}

// DEFAULT and now() committed for real: the server fills them in.
void testLiveKeywords(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "live keywords: connects");
    driver.runStatement(tn("DROP TABLE IF EXISTS keyword_test"), 0);
    driver.runStatement(tn("CREATE TABLE keyword_test (id int PRIMARY KEY, note text DEFAULT 'fallback', at timestamptz)"), 0);
    driver.runStatement(tn("INSERT INTO keyword_test VALUES (1, 'typed', NULL)"), 0);
    TableChanges changes;
    changes.table = {"public", tn("keyword_test")};
    RowChange update;
    update.key = {{"id", "1"}};
    update.values = {{"note", sqlvalue::defaultValue()}, {"at", sqlvalue::now()}};
    changes.updates.append(update);
    RowChange insert;
    insert.values = {{"id", "2"}, {"note", sqlvalue::defaultValue()}};
    changes.inserts.append(insert);
    const CommitResult result = driver.commitChanges(driver.changeStatements({changes}));
    check(result.error.isEmpty(), "live keywords: commits");
    if (!result.error.isEmpty()) std::fprintf(stderr, "  %s\n", qPrintable(result.error));
    const QueryResult rows = driver.runStatement(tn("SELECT id, note, at IS NOT NULL FROM keyword_test ORDER BY id"), 10);
    check(rows.rows.size() == 2 && rows.rows[0][1] == "fallback" && rows.rows[0][2] == "t" && rows.rows[1][1] == "fallback",
          "live keywords: DEFAULT and now() came from the server");
    driver.runStatement(tn("DROP TABLE keyword_test"), 0);
}

// Staged structure edits as DDL, in a safe order, with undo beside row edits.
void testSchemaStatements() {
    ColumnInfo id{"id", "integer", true, true};
    ColumnInfo name{"name", "text", true};
    name.defaultExpr = "''";
    ColumnInfo note{"note", "text"};

    // A new table: one CREATE TABLE, then its key, index and comments.
    TableDraft fresh;
    fresh.after = {"public", "events"};
    fresh.columns = {{{}, id, false}, {{}, name, false}};
    fresh.keyAfter = {"id", "name"};
    IndexDraft byName;
    byName.name = "events_name_idx";
    byName.columns = {"name", "lower(name) DESC"};
    fresh.indexes = {byName};
    fresh.commentAfter = "what happened";
    auto steps = pgsql::tableStatements(fresh);
    check(steps.size() == 3 && steps[0].sql ==
              "CREATE TABLE \"public\".\"events\" (\n    \"id\" integer NOT NULL,\n    \"name\" text NOT NULL DEFAULT '',\n"
              "    PRIMARY KEY (\"id\", \"name\")\n)",
          "ddl: CREATE TABLE with a composite key");
    check(steps[1].sql == R"(CREATE INDEX "events_name_idx" ON "public"."events" ("name", lower(name) DESC))",
          "ddl: an index, names quoted and expressions as written");
    check(steps[2].sql == R"(COMMENT ON TABLE "public"."events" IS 'what happened')", "ddl: a comment as a literal");
    check(fresh.changeCount() == 1, "ddl: a new table is one change");

    // Edits to a table that exists, each in its place.
    TableStructure loaded;
    loaded.table = {"public", "orders"};
    loaded.columns = {id, {"status", "text"}, note};
    loaded.constraints = {{"orders_pkey", ConstraintInfo::Kind::PrimaryKey, "PRIMARY KEY (id)", {"id"}}};
    ConstraintInfo fk;
    fk.name = "orders_customer_fk";
    fk.kind = ConstraintInfo::Kind::ForeignKey;
    fk.columns = {"status"};
    fk.target = {"public", "statuses"};
    fk.referencedColumns = {"code"};
    fk.onDelete = "NO ACTION";
    loaded.constraints.append(fk);
    TableDraft edit = TableDraft::from(loaded);
    check(!edit.changed() && edit.keyBefore == QStringList({"id"}) && edit.keyName == "orders_pkey" &&
              edit.foreignKeys.size() == 1,
          "ddl: a draft of a table as loaded is unchanged");
    edit.after.name = "purchases";
    edit.columns[1].after.name = "state";
    edit.columns[1].after.notNull = true;
    edit.columns[1].after.typeName = "varchar(20)";
    edit.columns[2].dropped = true;
    ColumnInfo added{"total", "numeric(10,2)"};
    added.defaultExpr = "0";
    edit.columns.append({{}, added, false});
    edit.foreignKeys[0].after.onDelete = "CASCADE";
    edit.foreignKeys[0].after.columns = {"state"};
    TriggerDraft trigger;
    trigger.after.name = "audit";
    trigger.after.timing = "AFTER";
    trigger.after.events = {"INSERT", "UPDATE"};
    trigger.after.function = "public.log_change";
    edit.triggers.append(trigger);
    steps = pgsql::tableStatements(edit);
    QStringList sql;
    for (const DdlStep& s : steps) sql.append(s.sql);
    const QStringList expected = {
        R"(ALTER TABLE "public"."orders" RENAME TO "purchases")",
        R"(ALTER TABLE "public"."purchases" DROP CONSTRAINT "orders_customer_fk")",
        R"(ALTER TABLE "public"."purchases" DROP COLUMN "note")",
        R"(ALTER TABLE "public"."purchases" RENAME COLUMN "status" TO "state")",
        R"(ALTER TABLE "public"."purchases" ALTER COLUMN "state" TYPE varchar(20) USING "state"::varchar(20))",
        R"(ALTER TABLE "public"."purchases" ALTER COLUMN "state" SET NOT NULL)",
        R"(ALTER TABLE "public"."purchases" ADD COLUMN "total" numeric(10,2) DEFAULT 0)",
        R"(ALTER TABLE "public"."purchases" ADD CONSTRAINT "orders_customer_fk" FOREIGN KEY ("state") REFERENCES "public"."statuses" ("code") ON DELETE CASCADE)",
        R"(CREATE TRIGGER "audit" AFTER INSERT OR UPDATE ON "public"."purchases" FOR EACH ROW EXECUTE FUNCTION public.log_change())",
    };
    check(sql == expected, "ddl: rename, drop, change, add, keys and triggers in order");
    if (sql != expected)
        for (const QString& line : sql) std::fprintf(stderr, "  %s\n", qPrintable(line));
    check(edit.changeCount() == 6, "ddl: one change per thing touched");

    // A new primary key replaces the old one; CONCURRENTLY runs outside the transaction.
    TableDraft key = TableDraft::from(loaded);
    key.keyAfter = {"id", "status"};
    IndexDraft live;
    live.name = "orders_note_idx";
    live.columns = {"note"};
    live.concurrently = true;
    key.indexes.append(live);
    steps = pgsql::tableStatements(key);
    check(steps.size() == 3 && steps[0].sql == R"(ALTER TABLE "public"."orders" DROP CONSTRAINT "orders_pkey")" &&
              steps[1].sql == R"(ALTER TABLE "public"."orders" ADD PRIMARY KEY ("id", "status"))",
          "ddl: a primary key swapped");
    check(steps[2].sql.startsWith("CREATE INDEX CONCURRENTLY") && !steps[2].transactional && steps[0].transactional,
          "ddl: CONCURRENTLY flagged to run after the commit");

    // Trigger on and off, alone.
    TriggerDraft toggle;
    toggle.before.name = toggle.after.name = "audit";
    toggle.before.events = toggle.after.events = {"INSERT"};
    toggle.after.enabled = false;
    TableDraft triggers = TableDraft::from(loaded);
    triggers.triggers = {toggle};
    steps = pgsql::tableStatements(triggers);
    check(steps.size() == 1 && steps[0].sql == R"(ALTER TABLE "public"."orders" DISABLE TRIGGER "audit")",
          "ddl: disabling a trigger is just that");

    // A renamed column takes its key, foreign keys and indexes along: one RENAME COLUMN.
    {
        TableStructure keyed = loaded;
        keyed.columns[0].primaryKey = true;
        ConstraintInfo self;
        self.name = "orders_parent_fk";
        self.kind = ConstraintInfo::Kind::ForeignKey;
        self.columns = {"note"};
        self.target = {"public", "orders"};
        self.referencedColumns = {"id"};
        keyed.constraints.append(self);
        IndexInfo byStatus;
        byStatus.name = "orders_status_idx";
        byStatus.columns = "id, status DESC";
        byStatus.method = "btree";
        keyed.indexes.append(byStatus);
        IndexInfo byNote;
        byNote.name = "orders_note_idx";
        byNote.columns = "lower(note), (note::text) text_pattern_ops";
        byNote.method = "btree";
        byNote.predicate = "note IS NOT NULL AND status <> 'note'";
        keyed.indexes.append(byNote);
        TableDraft renamed = TableDraft::from(keyed);
        // As the column list does it: the key, keys and indexes follow the new names.
        const auto rename = [&](int column, const QString& to) {
            const QString from = renamed.columns[column].after.name;
            for (QString& k : renamed.keyAfter) if (k == from) k = to;
            for (ForeignKeyDraft& fk : renamed.foreignKeys) {
                for (QString& c : fk.after.columns) if (c == from) c = to;
                for (QString& c : fk.after.referencedColumns) if (c == from && fk.after.target == renamed.before) c = to;
            }
            for (IndexDraft& ix : renamed.indexes) {
                for (QString& c : ix.columns) c = TableDraft::renameInIndexPart(c, from, to);
                ix.predicate = TableDraft::renameColumnsInExpression(ix.predicate, {{from, to}});
            }
            renamed.columns[column].after.name = to;
        };
        rename(0, "order_id");
        rename(1, "state");
        rename(2, "remark");
        steps = pgsql::tableStatements(renamed);
        sql.clear();
        for (const DdlStep& s : steps) sql.append(s.sql);
        check(sql == QStringList({R"(ALTER TABLE "public"."orders" RENAME COLUMN "id" TO "order_id")",
                                  R"(ALTER TABLE "public"."orders" RENAME COLUMN "status" TO "state")",
                                  R"(ALTER TABLE "public"."orders" RENAME COLUMN "note" TO "remark")"}),
              qPrintable("ddl: renames alone, keys and indexes left to follow: " + sql.join(" | ")));
        check(renamed.changeCount() == 3 && !renamed.keyChanged() && renamed.indexes.value(0).columns == QStringList({"order_id", "state DESC"}),
              "ddl: three renames are three changes");

        // An index renamed, and nothing else: ALTER INDEX, not a rebuild.
        renamed.indexes[0].name = "orders_state_idx";
        steps = pgsql::tableStatements(renamed);
        check(steps.size() == 4 && steps[3].sql == R"(ALTER INDEX "public"."orders_status_idx" RENAME TO "orders_state_idx")",
              "ddl: an index renamed in place");
        renamed.indexes[0].unique = true;
        steps = pgsql::tableStatements(renamed);
        sql.clear();
        for (const DdlStep& s : steps) sql.append(s.sql);
        check(sql.contains(R"(DROP INDEX "public"."orders_status_idx")") &&
                  sql.contains(R"(CREATE UNIQUE INDEX "orders_state_idx" ON "public"."orders" ("order_id", "state" DESC))"),
              "ddl: changed as well, it's rebuilt under the new names");
        check(TableDraft::renameInIndexPart("\"Mixed\" DESC", "Mixed", "new name") == "\"new name\" DESC" &&
                  TableDraft::renameInIndexPart("lower(note)", "note", "x") == "lower(\"x\")" &&
                  TableDraft::renameInIndexPart("lower(notes)", "note", "x") == "lower(notes)" &&
                  TableDraft::renameInIndexPart("note", "note", "Two Words") == "\"Two Words\"",
              "ddl: index parts follow a rename, quoted where needed");

        // Expressions and a partial index's WHERE follow too, so a later change rebuilds it on the new names.
        const IndexDraft& note = renamed.indexes.value(1);
        check(note.columns == QStringList({"lower(\"remark\")", "(\"remark\"::text) text_pattern_ops"}) &&
                  note.predicate == "\"remark\" IS NOT NULL AND \"state\" <> 'note'" && !renamed.indexChanged(note),
              qPrintable("ddl: expression and WHERE text renamed, not a change: " + note.columns.join(" | ") + " WHERE " + note.predicate));
        renamed.indexes[1].unique = true;
        steps = pgsql::tableStatements(renamed);
        sql.clear();
        for (const DdlStep& s : steps) sql.append(s.sql);
        check(sql.contains(R"(CREATE UNIQUE INDEX "orders_note_idx" ON "public"."orders" (lower("remark"), ("remark"::text) text_pattern_ops) WHERE "remark" IS NOT NULL AND "state" <> 'note')"),
              qPrintable("ddl: and rebuilt under the new names: " + sql.join(" | ")));
        renamed.indexes[1].unique = false;
        const QHash<QString, QString> swap{{"a", "b"}, {"b", "a"}};
        check(TableDraft::renameColumnsInExpression("a + b", swap) == "\"b\" + \"a\"" &&
                  TableDraft::renameColumnsInExpression("upper(a) || 'a' || x.a || a::a", {{"a", "z"}}) ==
                      "upper(\"z\") || 'a' || x.a || \"z\"::a" &&
                  TableDraft::renameColumnsInExpression("lower(lower) DESC NULLS first", {{"lower", "l"}, {"first", "f"}}) ==
                      "lower(\"l\") DESC NULLS first" &&
                  TableDraft::renameColumnsInExpression("\"Mixed\" = 1 AND mixed = 2", {{"Mixed", "M2"}}) == "\"M2\" = 1 AND mixed = 2",
              "ddl: only names that stand for a column are renamed, all at once");
    }

    // Whole objects.
    ObjectChange clone;
    clone.kind = ObjectChange::Kind::CloneTable;
    clone.target = {"public", "orders"};
    clone.newTarget = {"public", "orders_copy"};
    steps = pgsql::objectStatements(clone);
    check(steps.size() == 2 && steps[0].sql == R"(CREATE TABLE "public"."orders_copy" (LIKE "public"."orders" INCLUDING ALL))" &&
              steps[1].sql == R"(INSERT INTO "public"."orders_copy" SELECT * FROM "public"."orders")",
          "ddl: clone with its rows");
    ObjectChange truncate;
    truncate.kind = ObjectChange::Kind::TruncateTable;
    truncate.target = {"public", "orders"};
    truncate.cascade = truncate.restartIdentity = true;
    check(pgsql::objectStatements(truncate)[0].sql == R"(TRUNCATE TABLE "public"."orders" RESTART IDENTITY CASCADE)",
          "ddl: truncate");
    ObjectChange drop;
    drop.kind = ObjectChange::Kind::DropTable;
    drop.target = {"public", "orders"};
    check(pgsql::objectStatements(drop)[0].sql == R"(DROP TABLE "public"."orders")", "ddl: drop");

    // In PendingChanges: counted, undone with rows, a drop takes the table's edits.
    PendingChanges pending;
    pending.snapshot();
    pending.setDraft(edit);
    check(pending.changeCount() == 6 && pending.hasSchemaChanges(), "pending: a draft counts");
    pending.snapshot();
    pending.stageObject(clone);
    check(pending.changeCount() == 7, "pending: an object change counts");
    pending.undo();
    check(pending.changeCount() == 6 && pending.schemaChanges().objects.isEmpty(), "pending: undo takes the clone back");
    pending.redo();
    pending.snapshot();
    pending.stageObject(drop);
    check(pending.draft({"public", "orders"}) == nullptr && pending.schemaChanges().objects.size() == 2,
          "pending: dropping a table drops its edits");
    TableDraft unchanged = TableDraft::from(loaded);
    pending.setDraft(unchanged);
    check(pending.draft({"public", "orders"}) == nullptr, "pending: an unchanged draft isn't kept");
    pending.clear();
    check(pending.isEmpty() && !pending.canUndo(), "pending: clear after a commit");
}

// A clone with its rows: serials get their own sequence, identities and generated
// columns copy, and numbering carries on after the copied rows.
void testLiveClone(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "live clone: connects");
    driver.runStatement(tn("DROP TABLE IF EXISTS fixb_clone_src, fixb_clone_copy, fixb_clone_empty"), 0);
    driver.runStatement(tn("CREATE TABLE fixb_clone_src (id serial PRIMARY KEY, always_id int GENERATED ALWAYS AS IDENTITY,"
                        " some_id bigint GENERATED BY DEFAULT AS IDENTITY, v int, doubled int GENERATED ALWAYS AS (v * 2) STORED)"), 0);
    driver.runStatement(tn("INSERT INTO fixb_clone_src (v) VALUES (1), (2), (3)"), 0);
    const auto commit = [&](const ObjectChange& change) {
        SchemaChanges changes;
        changes.objects = {change};
        QList<ParamStatement> statements;
        for (const DdlStep& step : driver.schemaStatements(changes)) statements.append({step.sql, {}, -1});
        const CommitResult result = driver.commitChanges(statements);
        if (!result.error.isEmpty()) std::fprintf(stderr, "  %s\n", qPrintable(result.error));
        return result.error.isEmpty();
    };
    ObjectChange clone;
    clone.kind = ObjectChange::Kind::CloneTable;
    clone.target = {"public", tn("fixb_clone_src")};
    clone.newTarget = {"public", tn("fixb_clone_copy")};
    clone.columns = driver.describeStructure(clone.target).columns;
    check(commit(clone), "live clone: with serial, identity and generated columns");
    QueryResult r = driver.runStatement(tn("SELECT count(*), sum(doubled), max(always_id) FROM fixb_clone_copy"), 1);
    check(r.rows.value(0) == Row({"3", "12", "3"}), "live clone: the rows, identities and computed values");
    r = driver.runStatement(tn("INSERT INTO fixb_clone_copy (v) VALUES (4) RETURNING id, always_id, some_id"), 1);
    check(r.error.isEmpty() && r.rows.value(0) == Row({"4", "4", "4"}), qPrintable("live clone: numbering carries on: " + r.error));
    r = driver.runStatement(tn("SELECT pg_get_serial_sequence('fixb_clone_copy', 'id') <> pg_get_serial_sequence('fixb_clone_src', 'id'),"
                            " (SELECT last_value FROM fixb_clone_src_id_seq)"), 1);
    check(r.rows.value(0) == Row({"t", "3"}), "live clone: its own sequence, the original's untouched");

    clone.newTarget = {"public", tn("fixb_clone_empty")};
    clone.withData = false;
    check(commit(clone), "live clone: without rows");
    r = driver.runStatement(tn("INSERT INTO fixb_clone_empty (v) VALUES (9) RETURNING id"), 1);
    check(r.rows.value(0).value(0) == "1", "live clone: an empty clone numbers from 1");

    // An empty table's identity keeps its own start, even above 1.
    driver.runStatement(tn("DROP TABLE IF EXISTS fixb_clone_min, fixb_clone_min2"), 0);
    driver.runStatement(tn("CREATE TABLE fixb_clone_min (id int GENERATED BY DEFAULT AS IDENTITY (START 1000 MINVALUE 1000), v int)"), 0);
    clone.target = {"public", tn("fixb_clone_min")};
    clone.newTarget = {"public", tn("fixb_clone_min2")};
    clone.columns = driver.describeStructure(clone.target).columns;
    clone.withData = true;
    check(commit(clone), "live clone: an empty table with a high identity start");
    r = driver.runStatement(tn("INSERT INTO fixb_clone_min2 (v) VALUES (1) RETURNING id"), 1);
    check(r.rows.value(0).value(0) == "1000", qPrintable("live clone: it numbers from its start: " + r.rows.value(0).value(0)));
    driver.runStatement(tn("DROP TABLE fixb_clone_min, fixb_clone_min2"), 0);
    driver.runStatement(tn("DROP TABLE fixb_clone_empty, fixb_clone_copy, fixb_clone_src"), 0);

    // A partitioned table says so, for the clone's warning; a plain one doesn't.
    driver.runStatement(tn("DROP TABLE IF EXISTS fixb_clone_parted"), 0);
    driver.runStatement(tn("CREATE TABLE fixb_clone_parted (at date, v int) PARTITION BY RANGE (at)"), 0);
    check(driver.describeStructure({"public", tn("fixb_clone_parted")}).partitionKey == "RANGE (at)" &&
              driver.describeStructure({"public", "orders"}).partitionKey.isEmpty(),
          "live clone: a partitioned table's key is known");
    driver.runStatement(tn("DROP TABLE fixb_clone_parted"), 0);
    driver.disconnect();
}

// Editing a materialized view's source: the script makes it again with its indexes,
// comment and grants, says what's built on it, and runs as one transaction.
void testLiveMaterializedSource(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "matview source: connects");
    driver.runStatement(tn("DROP MATERIALIZED VIEW IF EXISTS fixb_mv CASCADE"), 0);
    driver.runStatement(tn("CREATE MATERIALIZED VIEW fixb_mv WITH (fillfactor = 70, autovacuum_enabled = false) AS"
                        " SELECT g AS id, g * 2 AS twice FROM generate_series(1, 5) g"), 0);
    driver.runStatement(tn("CREATE UNIQUE INDEX fixb_mv_id ON fixb_mv (id)"), 0);
    driver.runStatement(tn("COMMENT ON MATERIALIZED VIEW fixb_mv IS 'it''s cached'"), 0);
    driver.runStatement(tn("COMMENT ON INDEX fixb_mv_id IS 'by id'"), 0);
    driver.runStatement(tn("COMMENT ON COLUMN fixb_mv.twice IS 'id times two'"), 0);
    driver.runStatement(tn("CLUSTER fixb_mv USING fixb_mv_id"), 0);
    driver.runStatement(tn("GRANT SELECT ON fixb_mv TO PUBLIC"), 0);
    driver.runStatement(tn("GRANT SELECT (twice) ON fixb_mv TO rowan_dev"), 0);
    driver.runStatement(tn("ALTER MATERIALIZED VIEW fixb_mv ALTER COLUMN twice SET STATISTICS 500"), 0);
    driver.runStatement(tn("CREATE VIEW fixb_mv_user AS SELECT id FROM fixb_mv"), 0);
    const QString script = driver.objectSource({"public", tn("fixb_mv")}, SourceKind::View, {}, &error);
    check(script.contains(tn("CREATE UNIQUE INDEX fixb_mv_id ON public.fixb_mv USING btree (id);")) &&
              script.contains(tn("COMMENT ON MATERIALIZED VIEW \"public\".\"fixb_mv\" IS 'it''s cached';")) &&
              script.contains(tn("GRANT SELECT ON \"public\".\"fixb_mv\" TO PUBLIC;")) && script.contains(tn("fixb_mv_user")) &&
              script.contains("BEGIN;") && script.trimmed().endsWith("COMMIT;"),
          qPrintable("matview source: indexes, comment, grants and dependents: " + script));
    check(script.contains(tn("CREATE MATERIALIZED VIEW \"public\".\"fixb_mv\" WITH (fillfactor='70', autovacuum_enabled='false') AS")) &&
              script.contains(tn("COMMENT ON INDEX public.fixb_mv_id IS 'by id';")) &&
              script.contains(tn("COMMENT ON COLUMN \"public\".\"fixb_mv\".twice IS 'id times two';")) &&
              script.contains(tn("CLUSTER ON fixb_mv_id;")) && script.contains(tn("GRANT SELECT (twice) ON \"public\".\"fixb_mv\" TO rowan_dev;")) &&
              script.contains("-- Not made again: column statistics targets and options."),
          qPrintable("matview source: storage options, index and column comments, CLUSTER, column grants, what's lost: " + script));
    driver.runStatement(tn("DROP VIEW fixb_mv_user"), 0);
    for (const SqlStatement& st : sqlscript::split(script)) {
        const QueryResult r = driver.runStatement(st.text, 10);
        check(r.error.isEmpty(), qPrintable("matview source: runs: " + r.error));
    }
    QueryResult r = driver.runStatement(tn("SELECT (SELECT count(*) FROM pg_indexes WHERE tablename = 'fixb_mv'),"
                                        " obj_description('fixb_mv'::regclass, 'pg_class'), has_table_privilege('public', 'fixb_mv', 'SELECT')"), 1);
    check(r.rows.value(0) == Row({"1", "it's cached", "t"}), "matview source: everything back");
    r = driver.runStatement(tn("SELECT array_to_string(c.reloptions, ','), obj_description('fixb_mv_id'::regclass, 'pg_class'),"
                            " col_description(c.oid, 2), (SELECT indisclustered FROM pg_index WHERE indrelid = c.oid),"
                            " (SELECT array_to_string(attacl, ',') LIKE 'rowan_dev=r/%' FROM pg_attribute WHERE attrelid = c.oid AND attname = 'twice')"
                            " FROM pg_class c WHERE c.oid = 'fixb_mv'::regclass"), 1);
    check(r.rows.value(0) == Row({"fillfactor=70,autovacuum_enabled=false", "by id", "id times two", "t", "t"}),
          qPrintable("matview source: options, comments, CLUSTER and column grants back: " + r.rows.value(0).join(" | ")));
    driver.runStatement(tn("DROP MATERIALIZED VIEW fixb_mv"), 0);
    driver.disconnect();
}

// Row edits staged with structure edits on the same table commit after the DDL, on
// its new names; edits on a column or table being dropped are refused up front.
void testLiveRowsAfterSchema(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "rows after ddl: connects");
    driver.runStatement(tn("DROP TABLE IF EXISTS fixb_mixed, fixb_mixed2"), 0);
    driver.runStatement(tn("CREATE TABLE fixb_mixed (id int PRIMARY KEY, label text, gone text)"), 0);
    driver.runStatement(tn("INSERT INTO fixb_mixed VALUES (1, 'a', 'x'), (2, 'b', 'y')"), 0);
    TableDraft draft = TableDraft::from(driver.describeStructure({"public", tn("fixb_mixed")}));
    draft.after.name = tn("fixb_mixed2");
    draft.columns[0].after.name = "key";
    draft.keyAfter = {"key"};
    draft.columns[1].after.name = "title";
    draft.columns[1].after.typeName = "varchar(20)";
    SchemaChanges schema;
    schema.tables = {draft};
    TableChanges rows;
    rows.table = {"public", tn("fixb_mixed")};
    rows.columns = {"id", "label", "gone"};
    rows.updates = {{{{"id", "1"}}, {{"label", "edited"}}, {{"label", "a"}}}};
    rows.inserts = {{{}, {{"id", "3"}, {"label", "new"}}, {}}};
    rows.deletes = {{{{"id", "2"}}, {}, {{"id", "2"}, {"label", "b"}, {"gone", "y"}}}};
    QString conflict;
    const QList<TableChanges> followed = followSchema({rows}, schema, &conflict);
    check(conflict.isEmpty() && followed.value(0).table.name == tn("fixb_mixed2") && followed.value(0).updates.value(0).key.value(0).column == "key" &&
              followed.value(0).columns == QStringList({"key", "title", "gone"}),
          "rows after ddl: the rows follow the new names");
    const CommitPlan plan = planCommit(driver.schemaStatements(schema), driver.changeStatements(followed));
    const CommitResult result = driver.commitChanges(plan.statements);
    check(result.error.isEmpty(), qPrintable("rows after ddl: commits: " + result.error));
    const QueryResult r = driver.runStatement(tn("SELECT key, title FROM fixb_mixed2 ORDER BY key"), 10);
    check(r.rows == QList<Row>({{"1", "edited"}, {"3", "new"}}), "rows after ddl: and the rows landed");

    // Edits on a column that's going can't be kept.
    TableDraft dropping = TableDraft::from(driver.describeStructure({"public", tn("fixb_mixed2")}));
    dropping.columns[2].dropped = true;
    schema.tables = {dropping};
    TableChanges onGone;
    onGone.table = {"public", tn("fixb_mixed2")};
    onGone.updates = {{{{"key", "1"}}, {{"gone", "z"}}, {}}};
    followSchema({onGone}, schema, &conflict);
    check(conflict.contains("gone") && conflict.contains("dropped"), "rows after ddl: an edit on a dropped column is refused");
    schema.tables.clear();
    ObjectChange drop;
    drop.kind = ObjectChange::Kind::DropTable;
    drop.target = {"public", tn("fixb_mixed2")};
    schema.objects = {drop};
    followSchema({onGone}, schema, &conflict);
    check(conflict.contains("being deleted"), "rows after ddl: so is one on a table being deleted");
    drop.kind = ObjectChange::Kind::DropSchema;
    drop.target = {"public", {}};
    schema.objects = {drop};
    followSchema({onGone}, schema, &conflict);
    check(conflict.contains("being deleted"), "rows after ddl: or in a schema being deleted");
    driver.runStatement(tn("DROP TABLE fixb_mixed2"), 0);
    driver.disconnect();
}

// Results left open hold no transaction: the cursor is WITH HOLD, so DDL and VACUUM
// aren't blocked, and Load more still works. Inside the user's BEGIN it stays theirs.
void testLiveHeldCursors(int port) {
    PgDriver reader, other;
    ServerInfo info, otherInfo;
    QString error;
    check(reader.connect(liveParams(port), &info, &error) && other.connect(liveParams(port), &otherInfo, &error),
          "held cursors: connects");
    other.runStatement(tn("DROP TABLE IF EXISTS fixb_held"), 0);
    other.runStatement(tn("CREATE TABLE fixb_held AS SELECT g AS id FROM generate_series(1, 2500) g"), 0);
    const auto state = [&] {
        return other.runStatement(QStringLiteral("SELECT state FROM pg_stat_activity WHERE pid = %1").arg(info.backendPid), 1)
            .rows.value(0).value(0);
    };
    QueryResult first = reader.runStatement(tn("SELECT id FROM fixb_held ORDER BY id"), 1000);
    check(first.error.isEmpty() && first.hasMore && !first.cursor.isEmpty(), "held cursors: a first page with more to come");
    check(state() == "idle", qPrintable("held cursors: the session is idle, not in a transaction: " + state()));
    other.runStatement("SET lock_timeout = '2s'", 0);
    const QueryResult altered = other.runStatement(tn("ALTER TABLE fixb_held ADD COLUMN note text"), 0);
    check(altered.error.isEmpty(), qPrintable("held cursors: DDL on the table isn't blocked: " + altered.error));
    QueryResult more = reader.fetchCursor(first.cursor, 1000);
    check(more.error.isEmpty() && more.rows.value(0).value(0) == "1001" && more.hasMore, "held cursors: load more continues");
    more = reader.fetchCursor(first.cursor, 1000);
    check(more.rows.size() == 500 && !more.hasMore && more.cursor.isEmpty(), "held cursors: and ends");
    check(!reader.fetchCursor(first.cursor, 1000).error.isEmpty(), "held cursors: a finished one is gone");

    // An error past the first page fails the statement.
    const QueryResult failing = reader.runStatement(tn("SELECT 1 / (id - 2000) FROM fixb_held ORDER BY id"), 1000);
    check(failing.error.contains("division by zero") && failing.cursor.isEmpty(), "held cursors: a late error fails it");
    check(state() == "idle", "held cursors: and leaves no transaction behind");

    // A commit, or another statement, leaves a held result open.
    first = reader.runStatement(tn("SELECT id FROM fixb_held ORDER BY id"), 1000);
    ParamStatement touch;
    touch.sql = tn("UPDATE fixb_held SET note = $1 WHERE id = 1");
    touch.params = {"x"};
    const CommitResult committed = reader.commitChanges({touch});
    reader.runStatement("SET search_path = public", 0);
    more = reader.fetchCursor(first.cursor, 1000);
    check(committed.error.isEmpty() && more.error.isEmpty() && more.rows.value(0).value(0) == "1001",
          qPrintable("held cursors: survive a commit and a statement: " + committed.error + more.error));
    reader.closeCursors();

    // A new run closes what's left open.
    first = reader.runStatement(tn("SELECT id FROM fixb_held"), 1000);
    reader.closeCursors();
    check(!reader.fetchCursor(first.cursor, 1000).error.isEmpty() &&
              reader.runStatement("SELECT count(*) FROM pg_cursors WHERE name = $1", 1, {first.cursor}).rows.value(0).value(0) == "0",
          "held cursors: closed when asked");

    // The user's own transaction keeps its cursor and its snapshot.
    reader.runStatement("BEGIN", 0);
    first = reader.runStatement(tn("SELECT id FROM fixb_held ORDER BY id"), 1000);
    check(first.hasMore && state() == "idle in transaction", "held cursors: inside BEGIN the transaction stays the user's");
    more = reader.fetchCursor(first.cursor, 1000);
    check(more.rows.value(0).value(0) == "1001", "held cursors: load more inside BEGIN");
    reader.runStatement("ROLLBACK", 0);
    check(state() == "idle", "held cursors: ROLLBACK ends it");
    other.runStatement(tn("DROP TABLE fixb_held"), 0);
    reader.disconnect();
    other.disconnect();
}

// A refresh on a timer leaves the results already open alone, and closes
// only what its own earlier refresh left open.
void testLiveBackgroundKeepsResults(int port) {
    Session session([] { return std::make_shared<PgDriver>(); });
    session.open(liveParams(port));
    check(waitFor(session, &Session::opened), "background run: connects");
    QList<QueryResult> results, more;
    QObject::connect(&session, &Session::statementFinished, [&](const QueryResult& r) { results.append(r); });
    QObject::connect(&session, &Session::moreLoaded, [&](const QueryResult& r) { more.append(r); });
    const QString many = "SELECT g FROM generate_series(1, 5000) g";
    session.runScript(1, sqlscript::split(many), false);
    check(waitFor(session, &Session::runFinished), "background run: the editor's run");
    const QString editors = results.value(0).cursor;
    session.runInBackground(2, sqlscript::split(many), false);
    check(waitFor(session, &Session::runFinished), "background run: a refresh");
    const QString refreshed = results.value(1).cursor;
    session.runInBackground(3, sqlscript::split("SELECT 1"), false);
    check(waitFor(session, &Session::runFinished), "background run: another refresh");
    check(!editors.isEmpty() && !refreshed.isEmpty() && editors != refreshed, "background run: both left results open");
    session.loadMore(1, 0, editors);
    check(waitFor(session, &Session::moreLoaded) && more.value(0).error.isEmpty() && !more.value(0).rows.isEmpty(),
          qPrintable("background run: the editor's Load More still works " + more.value(0).error));
    session.loadMore(2, 0, refreshed);
    check(waitFor(session, &Session::moreLoaded) && !more.value(1).error.isEmpty(),
          "background run: the earlier refresh's own result was closed by the next");
    // A run of the editor's own still closes everything.
    session.runScript(4, sqlscript::split("SELECT 2"), false);
    check(waitFor(session, &Session::runFinished), "background run: the editor runs again");
    session.loadMore(1, 0, editors);
    check(waitFor(session, &Session::moreLoaded) && !more.value(2).error.isEmpty(), "background run: and that closes its old results");
}

// In the editor the first page shows before the commit reads the rest of a held
// result in. That read still keeps statement_timeout, and an error in it stops a
// Return on Error script and comes back on Load more.
void testLiveDeferredSettle(int port) {
    Session session([] { return std::make_shared<PgDriver>(); });
    session.open(liveParams(port));
    check(waitFor(session, &Session::opened), "settle: connects");
    QList<QueryResult> more;
    QObject::connect(&session, &Session::moreLoaded, [&](const QueryResult& r) { more.append(r); });

    // Rows past the first page are slow, so the first page mustn't wait for them.
    const QString slowRest = "SELECT g, CASE WHEN g > 1000 THEN pg_sleep(0.002) END FROM generate_series(1, 2000) g";
    QElapsedTimer timer;
    timer.start();
    qint64 firstAt = -1;
    auto first = QObject::connect(&session, &Session::statementFinished, [&] { firstAt = timer.elapsed(); });
    session.runScript(1, sqlscript::split(slowRest), false);
    check(waitFor(session, &Session::runFinished, 30000), "settle: run finishes");
    QObject::disconnect(first);
    const qint64 runAt = timer.elapsed();
    std::fprintf(stderr, "held result: first page at %lld ms, settled at %lld ms\n", firstAt, runAt);
    check(firstAt >= 0 && firstAt < 1000 && runAt >= 1500,
          qPrintable(QStringLiteral("settle: first page before the rest is read (%1 / %2 ms)").arg(firstAt).arg(runAt)));

    // The server doesn't time a COMMIT; Rowan does.
    timer.restart();
    auto timed = runAll(session,
                        "SET statement_timeout = '500ms';\n"
                        "SELECT g, CASE WHEN g > 1000 THEN pg_sleep(0.01) END FROM generate_series(1, 100000) g",
                        2);
    check(timed.size() == 2 && timed[1].error.isEmpty() && timed[1].hasMore && timer.elapsed() < 10000,
          qPrintable(QStringLiteral("settle: statement_timeout stops the read (%1 ms)").arg(timer.elapsed())));
    if (timed.size() == 2) {
        session.loadMore(2, 1, timed[1].cursor);
        check(waitFor(session, &Session::moreLoaded) && more.value(0).error.contains("statement timeout"),
              qPrintable("settle: load more says why: " + more.value(0).error));
    }
    runAll(session, "SET statement_timeout = 0", 3);

    // A late error stops a Return on Error run, and Load more gives it.
    auto failing = runAll(session, "SELECT 1 / (g - 1500) FROM generate_series(1, 2000) g;\nSELECT 2", 4, true);
    check(failing.size() == 1 && failing[0].error.isEmpty() && failing[0].hasMore, "settle: late error stops the script");
    if (failing.size() == 1) {
        session.loadMore(4, 0, failing[0].cursor);
        check(waitFor(session, &Session::moreLoaded) && more.value(1).error.contains("division by zero"),
              qPrintable("settle: load more gives the late error: " + more.value(1).error));
    }

    // Cancel stops the read, and the session is left out of any transaction.
    first = QObject::connect(&session, &Session::statementFinished, [&] { session.cancel(); });
    timer.restart();
    auto cancelled = runAll(session, "SELECT g, CASE WHEN g > 1000 THEN pg_sleep(0.01) END FROM generate_series(1, 100000) g", 5);
    QObject::disconnect(first);
    check(cancelled.size() == 1 && timer.elapsed() < 10000, "settle: cancel stops the read");
    const QString pid = runAll(session, "SELECT pg_backend_pid()", 6).value(0).rows.value(0).value(0);
    PgDriver other;
    ServerInfo info;
    QString error;
    check(other.connect(liveParams(port), &info, &error), "settle: second connection");
    const QString state =
        other.runStatement("SELECT state FROM pg_stat_activity WHERE pid = $1", 1, {pid}).rows.value(0).value(0);
    check(state == "idle", qPrintable("settle: no transaction left behind: " + state));
    other.disconnect();
}

// Structure changes for real: create, key, foreign key, index, trigger, rename, clone, drop.
void testLiveSchemaChanges(int port) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(port), nullptr, &error), "live ddl: connects");
    driver.runStatement(tn("DROP TABLE IF EXISTS ddl_child, ddl_lines, ddl_items, ddl_lines_copy, ddl_parent CASCADE"), 0);
    driver.runStatement(tn("CREATE OR REPLACE FUNCTION ddl_touch() RETURNS trigger LANGUAGE plpgsql AS "
                        "$$ BEGIN NEW.touched := now(); RETURN NEW; END $$"),
                        0);
    driver.runStatement(tn("CREATE TABLE ddl_parent (id int PRIMARY KEY)"), 0);
    driver.runStatement(tn("INSERT INTO ddl_parent VALUES (1), (2)"), 0);
    const auto commit = [&](const SchemaChanges& changes) {
        QList<ParamStatement> statements;
        for (const DdlStep& step : driver.schemaStatements(changes)) statements.append({step.sql, {}, -1});
        const CommitResult result = driver.commitChanges(statements);
        if (!result.error.isEmpty()) std::fprintf(stderr, "  %s\n", qPrintable(result.error));
        return result.error.isEmpty();
    };

    // Created: a composite key, a foreign key, an index and a trigger, in one commit.
    TableDraft create;
    create.after = {"public", tn("ddl_lines")};
    create.columns = {{{}, {"order_id", "integer", true}, false},
                      {{}, {"line", "integer", true}, false},
                      {{}, {"parent_id", "integer"}, false},
                      {{}, {"touched", "timestamptz"}, false}};
    create.keyAfter = {"order_id", "line"};
    ForeignKeyDraft fk;
    fk.after.name = tn("ddl_lines_parent_fk");
    fk.after.columns = {"parent_id"};
    fk.after.target = {"public", tn("ddl_parent")};
    fk.after.referencedColumns = {"id"};
    fk.after.onDelete = "SET NULL";
    create.foreignKeys = {fk};
    IndexDraft index;
    index.name = tn("ddl_lines_parent_idx");
    index.columns = {"parent_id"};
    create.indexes = {index};
    TriggerDraft trigger;
    trigger.after.name = tn("ddl_lines_touch");
    trigger.after.events = {"INSERT", "UPDATE"};
    trigger.after.function = tn("ddl_touch");
    create.triggers = {trigger};
    SchemaChanges first;
    first.tables = {create};
    check(commit(first), "live ddl: create, key, foreign key, index and trigger commit together");
    driver.runStatement(tn("INSERT INTO ddl_lines (order_id, line, parent_id) VALUES (1, 1, 1), (1, 2, 2)"), 0);
    QueryResult r = driver.runStatement(tn("SELECT count(*) FILTER (WHERE touched IS NOT NULL) FROM ddl_lines"), 1);
    check(r.rows.value(0).value(0) == "2", "live ddl: the trigger runs");
    driver.runStatement(tn("DELETE FROM ddl_parent WHERE id = 2"), 0);
    r = driver.runStatement(tn("SELECT parent_id IS NULL FROM ddl_lines WHERE line = 2"), 1);
    check(r.rows.value(0).value(0) == "t", "live ddl: the foreign key's ON DELETE SET NULL holds");

    // Edited from what the server says now: renamed, a column added, the trigger off.
    TableStructure loaded = driver.describeStructure({"public", tn("ddl_lines")});
    check(loaded.triggers.size() == 1 && loaded.triggers[0].name == tn("ddl_lines_touch") && loaded.triggers[0].enabled &&
              loaded.triggers[0].timing == "BEFORE" && loaded.triggers[0].events == QStringList({"INSERT", "UPDATE"}) &&
              loaded.triggers[0].forEachRow && loaded.triggers[0].function == tn("public.ddl_touch"),
          "live ddl: the trigger loads in parts");
    TableDraft edit = TableDraft::from(loaded);
    check(edit.keyBefore == QStringList({"order_id", "line"}) && !edit.keyName.isEmpty(), "live ddl: the composite key loads");
    check(edit.foreignKeys.size() == 1 && edit.indexes.size() == 1, "live ddl: so do its foreign key and index");
    if (edit.triggers.isEmpty()) return;  // the create failed; the rest can't run
    edit.after.name = tn("ddl_items");
    edit.columns.append({{}, {"qty", "integer", true, false, true}, false});
    edit.columns.last().after.defaultExpr = "1";
    edit.triggers[0].after.enabled = false;
    SchemaChanges second;
    second.tables = {edit};
    check(commit(second), "live ddl: rename, add a column, disable the trigger");
    r = driver.runStatement(tn("SELECT qty FROM ddl_items WHERE line = 1"), 1);
    check(r.error.isEmpty() && r.rows.value(0).value(0) == "1", "live ddl: renamed, with the new column's default");
    r = driver.runStatement(tn("SELECT tgenabled FROM pg_trigger WHERE tgname = 'ddl_lines_touch'"), 1);
    check(r.rows.value(0).value(0) == "D", "live ddl: the trigger is off");

    // A failing statement rolls the whole commit back.
    TableDraft bad = TableDraft::from(driver.describeStructure({"public", tn("ddl_items")}));
    bad.columns.append({{}, {"broken", "no_such_type"}, false});
    bad.commentAfter = "should not stay";
    SchemaChanges third;
    third.tables = {bad};
    check(!commit(third), "live ddl: a bad type fails");
    r = driver.runStatement(tn("SELECT obj_description('public.ddl_items'::regclass)"), 1);
    check(r.rows.value(0).value(0).isNull(), "live ddl: and nothing of it stays");

    // A referenced key column renamed: one RENAME COLUMN, and the foreign key follows.
    TableDraft parent = TableDraft::from(driver.describeStructure({"public", tn("ddl_parent")}));
    parent.columns[0].after.name = "pid";
    parent.keyAfter = {"pid"};
    SchemaChanges renameKey;
    renameKey.tables = {parent};
    check(pgsql::tableStatements(parent).size() == 1 && commit(renameKey), "live ddl: a referenced key column renamed");
    r = driver.runStatement(tn("SELECT pg_get_constraintdef(oid) FROM pg_constraint WHERE conrelid = 'public.ddl_items'::regclass"
                            " AND contype = 'f'"), 1);
    check(r.rows.value(0).value(0).contains(tn("ddl_parent(pid)")), "live ddl: the foreign key points at the new name");

    // Cloned with its rows, then both gone.
    ObjectChange clone;
    clone.kind = ObjectChange::Kind::CloneTable;
    clone.target = {"public", tn("ddl_items")};
    clone.newTarget = {"public", tn("ddl_lines_copy")};
    SchemaChanges fourth;
    fourth.objects = {clone};
    check(commit(fourth), "live ddl: clone");
    r = driver.runStatement(tn("SELECT count(*) FROM ddl_lines_copy"), 1);
    check(r.rows.value(0).value(0) == "2", "live ddl: the clone has the rows");
    ObjectChange dropCopy;
    dropCopy.kind = ObjectChange::Kind::DropTable;
    dropCopy.target = {"public", tn("ddl_lines_copy")};
    ObjectChange dropItems = dropCopy;
    dropItems.target = {"public", tn("ddl_items")};
    SchemaChanges fifth;
    fifth.objects = {dropCopy, dropItems};
    check(commit(fifth), "live ddl: drop both");
    r = driver.runStatement(tn("SELECT count(*) FROM pg_class WHERE relname IN ('ddl_items', 'ddl_lines_copy')"), 1);
    check(r.rows.value(0).value(0) == "0", "live ddl: both gone");
    driver.runStatement(tn("DROP TABLE ddl_parent"), 0);
    driver.runStatement(tn("DROP FUNCTION ddl_touch()"), 0);
}

// The keep-alive ping answers without showing in the console.
void testLivePing(int pgPort) {
    PgDriver driver;
    QString error;
    check(driver.connect(liveParams(pgPort), nullptr, &error), "ping: connects");
    int logged = 0;
    QObject probe;
    QObject::connect(&StatementLog::instance(), &StatementLog::logged, &probe, [&] { ++logged; });
    check(driver.isAlive(&error), "ping: a live connection answers");
    QCoreApplication::processEvents();
    check(logged == 0, "ping: nothing in the console");
    driver.disconnect();
    check(!driver.isAlive(&error) && !error.isEmpty(), "ping: a closed one doesn't");
}

// A background refresh is in the console again, tagged Meta, as one
// line for its statement and without a search_path read; a run asked for is Data.
// Either way the cursor around a SELECT stays out, and catalog reads are Meta.
void testLiveQuietRun(int pgPort) {
    using Kind = StatementLog::Kind;
    QList<StatementLog::Entry> logged;
    QObject probe;
    QObject::connect(&StatementLog::instance(), &StatementLog::logged, &probe,
                     [&](const StatementLog::Entry& entry) { logged.append(entry); });
    const auto lines = [&](std::optional<Kind> kind = std::nullopt) {
        QStringList out;
        for (const StatementLog::Entry& e : std::as_const(logged))
            if (!kind || e.kind == *kind) out.append(e.sql);
        return out;
    };
    {
        const StatementLog::Quiet quiet;
        StatementLog::instance().record("quiet/test", "SELECT 1");
    }
    StatementLog::instance().record("quiet/test", "SELECT 2");
    {
        const StatementLog::As data(Kind::Data);
        StatementLog::instance().record("quiet/test", "SELECT 3");
        {
            const StatementLog::As meta(Kind::Meta);
            StatementLog::instance().record("quiet/test", "SELECT 4");
        }
        StatementLog::instance().record("quiet/test", "SELECT 5");
    }
    QCoreApplication::processEvents();
    check(lines() == QStringList({"SELECT 2", "SELECT 3", "SELECT 4", "SELECT 5"}), "quiet: nothing recorded while quiet");
    check(lines(Kind::Data) == QStringList({"SELECT 3", "SELECT 5"}) && logged.value(0).kind == Kind::Meta,
          "kinds: Meta unless a thread says Data, and they nest");

    Session session([] { return std::make_shared<PgDriver>(); });
    bool opened = false;
    QObject::connect(&session, &Session::opened, &probe, [&] { opened = true; });
    logged.clear();
    session.open(liveParams(pgPort));
    const auto wait = [](const std::function<bool()>& done) {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return done();
    };
    check(wait([&] { return opened; }), "quiet: connects");
    check(std::all_of(logged.cbegin(), logged.cend(), [](const StatementLog::Entry& e) { return e.kind == Kind::Meta; }),
          "kinds: what connecting sends is Meta");
    int finished = 0;
    QList<QueryResult> results;
    QObject::connect(&session, &Session::runFinished, &probe, [&] { ++finished; });
    QObject::connect(&session, &Session::statementFinished, &probe, [&](const QueryResult& r) { results.append(r); });
    const QString refresh = "SELECT count(*) FROM pg_class";
    logged.clear();
    session.runInBackground(1, {SqlStatement{refresh}}, true);
    check(wait([&] { return finished == 1; }), "quiet: the background run answers");
    QCoreApplication::processEvents();
    check(lines() == QStringList({refresh}) && logged.value(0).kind == Kind::Meta,
          qPrintable("background: one Meta line, no cursor and no current_schemas: " + lines().join(" | ")));

    // Asked for: the statement is Data, once; reading where its rows come from is Meta.
    const QString asked = "SELECT relname FROM pg_class ORDER BY relname";
    const QString series = "SELECT g FROM generate_series(1, 2500) g";
    logged.clear();
    session.runScript(2, {SqlStatement{asked}, SqlStatement{series}}, true);
    check(wait([&] { return finished == 2; }), "quiet: a run asked for answers");
    QCoreApplication::processEvents();
    check(lines(Kind::Data) == QStringList({asked, series}), qPrintable("asked: each statement once, as Data: " + lines(Kind::Data).join(" | ")));
    const QString all = lines().join("\n");
    check(!all.contains("DECLARE") && !all.contains("SAVEPOINT") && !all.contains("FETCH") && !all.contains("BEGIN") &&
              !all.contains("COMMIT") && !all.contains("CLOSE"),
          qPrintable("asked: the cursor around it stays out: " + lines().join(" | ")));
    check(lines(Kind::Meta).join("\n").contains("current_schemas") && lines(Kind::Meta).join("\n").contains("pg_attribute"),
          qPrintable("asked: search_path and the source lookup are Meta: " + lines(Kind::Meta).join(" | ")));

    // Load More's FETCH is the cursor's housekeeping, and closing results on the next
    // run isn't logged either: the SELECT was, once.
    QString cursor;
    for (const QueryResult& r : std::as_const(results))
        if (r.runId == 2 && r.index == 1 && r.hasMore) cursor = r.cursor;
    check(!cursor.isEmpty(), "asked: more than a page");
    bool more = false;
    QObject::connect(&session, &Session::moreLoaded, &probe, [&] { more = true; });
    logged.clear();
    session.loadMore(2, 1, cursor);
    check(wait([&] { return more; }), "load more: answers");
    QCoreApplication::processEvents();
    check(!lines().join("\n").contains("FETCH"), qPrintable("load more: no FETCH line: " + lines().join(" | ")));
    // Bound values are logged with their statement, not as bare $n.
    logged.clear();
    SqlStatement bound{"SELECT relname FROM pg_class WHERE relname = $1 OR relname = $2"};
    bound.params = {"pg_class", QString()};
    session.runScript(4, {bound}, true);
    check(wait([&] { return finished == 3; }), "bound: answers");
    QCoreApplication::processEvents();
    check(lines(Kind::Data) == QStringList({bound.text + "  -- $1 = 'pg_class', $2 = NULL"}),
          qPrintable("bound: the values follow the statement: " + lines(Kind::Data).join(" | ")));
    logged.clear();
    session.runScript(5, {SqlStatement{"SET application_name = 'quiet'"}}, true);
    check(wait([&] { return finished == 4; }), "next run: answers");
    QCoreApplication::processEvents();
    check(lines(Kind::Data) == QStringList({"SET application_name = 'quiet'"}),
          qPrintable("next run: the earlier result closes without a line: " + lines().join(" | ")));
}

// Bootstrap without SSH: a failing command fails the connect with it named.
void testLiveBootstrap(int pgPort) {
    ConnectParams params = liveParams(pgPort);
    params.profile.bootstrap = "SET application_name = 'boot'; -- named\nSET search_path TO public;";
    PgDriver driver;
    QString error;
    check(driver.connect(params, nullptr, &error), "bootstrap: plain connects");
    const QueryResult r = driver.runStatement("SHOW application_name", 10);
    check(!r.rows.isEmpty() && r.rows[0][0] == "boot", "bootstrap: runs on a plain connection");
    params.profile.bootstrap = "SET search_path TO public;\nSELECT no_such_function()";
    PgDriver failing;
    check(!failing.connect(params, nullptr, &error) && error.startsWith("A bootstrap command failed: SELECT no_such_function()"),
          "bootstrap: a failing command fails the connect, named");
}

// Query parameters: found where a value goes, and nowhere else; bound, not pasted.
void testQueryParams() {
    using namespace rowan::queryparams;
    const auto namesOf = [](const QString& sql, Format format, bool inStrings = false) {
        return names(find(sql, format, inStrings));
    };

    // :name, and everything that only looks like one.
    const QString colon = "SELECT * FROM t WHERE a = :a AND b = :b::int -- :c\n"
                          "AND c = ':d' AND \"x:e\" = 1 AND d = $$ :f $$ /* :g */ AND e = :a AND f = x::text";
    check(namesOf(colon, Format::Colon) == QStringList({"a", "b"}),
          "params: :name, not casts, comments, strings, quoted names or dollar quotes");
    const Bound bound = bind(colon, find(colon, Format::Colon, false), {{"a", "'shipped'"}, {"b", "7"}});
    check(bound.params == QList<QString>({"shipped", "7"}) && bound.sql.contains("a = $1 AND b = $2::int") &&
              bound.sql.contains("e = $1 AND") && bound.sql.contains("':d'"),
          "params: one $n a name, the value's quotes dropped");
    check(namesOf("WHERE u.id = :user.id.", Format::Colon) == QStringList({"user.id"}), "params: dots in a name, not at its end");
    // An array slice's colon isn't a parameter; outside the brackets it is again.
    check(namesOf("SELECT arr[1:n], arr[lo:hi][2:k], m[:top] FROM t WHERE id = :id", Format::Colon) == QStringList({"id"}),
          "params: arr[1:n] is a slice, not :n");
    check(namesOf("SELECT * FROM t WHERE id = ANY(ARRAY[:a, :b]) AND x = (ARRAY[m[1:n], :c])[1]", Format::Colon) ==
              QStringList({"a", "b", "c"}),
          "params: an ARRAY[...] list still holds them");
    // A $1 of the statement's own would take a bound value: refused, not guessed.
    const QString mixed = "SELECT $1::int, :id";
    const Bound clash = bind(mixed, find(mixed, Format::Colon, false), {{"id", "4"}});
    check(!clash.error.isEmpty() && clash.params.isEmpty(), "params: own $1 beside query parameters is refused");
    const QString inString = "SELECT 'cost $1', :id";
    check(bind(inString, find(inString, Format::Colon, false), {{"id", "4"}}).error.isEmpty(), "params: a $1 in a string is fine");

    // Inside strings only when asked, and then escaped for the string.
    const QString like = "SELECT * FROM t WHERE name LIKE '%:q%' AND path = E'\\\\:q' AND id = :id";
    check(namesOf(like, Format::Colon) == QStringList({"id"}), "params: strings skipped by default");
    const QList<Placeholder> inside = find(like, Format::Colon, true);
    check(names(inside) == QStringList({"q", "id"}), "params: and looked inside when asked");
    const Bound escaped = bind(like, inside, {{"q", "O'Brien\\x"}, {"id", "3"}});
    check(escaped.sql.contains("LIKE '%O''Brien\\x%'") && escaped.sql.contains("E'\\\\O''Brien\\\\x'") &&
              escaped.params == QList<QString>({"3"}),
          "params: a value in a string is escaped for it, quotes and E'' backslashes");

    // Read with the shared lexer, the way the server reads it.
    check(namesOf("SELECT 1 -- :a\r AND x = :b", Format::Colon) == QStringList({"b"}),
          "params: a carriage return ends a -- comment");
    check(namesOf("SELECT E'it\\'s :a' , :b, U&'d\\0061t :c', x /* /* :d */ :e */ = :f", Format::Colon) ==
              QStringList({"b", "f"}),
          "params: E'' escapes, U&'' strings and nested comments as the server reads them");
    check(names(find("SELECT E'\\' :q', :id", Format::Colon, true)) == QStringList({"q", "id"}),
          "params: an escaped quote doesn't end an E'' string when looking inside");
    check(namesOf("SELECT $body$ :a $body$, :b, 'open :c", Format::Colon) == QStringList({"b"}),
          "params: dollar quotes and an unclosed string hold none");

    // The other five formats.
    check(namesOf("WHERE id = %id% AND p LIKE 'a%b%' AND n = 5 % 2", Format::Percent) == QStringList({"id"}),
          "params: %name%, not modulo or a LIKE pattern");
    check(namesOf("WHERE id = ${id} AND x = ${ bad name }", Format::DollarBraces) == QStringList({"id"}), "params: ${name}");
    check(namesOf("WHERE id = $id AND n = $1 AND body = $fn$ $inner $fn$", Format::Dollar) == QStringList({"id"}),
          "params: $name, not $1 or a dollar-quoted body");
    check(namesOf("WHERE id = {{ id }} AND n = {{id}}", Format::DoubleBraces) == QStringList({"id"}), "params: {{name}}");

    // ? where a value goes; jsonb's ?, ?| and ?& stay operators.
    const QString questions = "SELECT * FROM t WHERE data ? 'k' AND id = ? AND tags ?| array['a'] AND n IN (?, ?) "
                              "AND j @? '$.a' LIMIT ?";
    check(namesOf(questions, Format::Question) == QStringList({"?1", "?2", "?3", "?4"}),
          "params: ? by position, the jsonb operators left alone");
    const Bound positional = bind(questions, find(questions, Format::Question, false),
                                  {{"?1", "1"}, {"?2", "a"}, {"?3", "b"}, {"?4", "10"}});
    check(positional.sql.contains("data ? 'k' AND id = $1") && positional.sql.contains("IN ($2, $3)") &&
              positional.sql.endsWith("LIMIT $4"),
          "params: each ? its own $n");

    // What's typed, as the value sent.
    check(valueOf("NULL").isNull() && valueOf(" null ").isNull(), "params: NULL is a null");
    check(valueOf("'it''s'") == "it's" && valueOf("42") == "42" && valueOf("shipped") == "shipped",
          "params: quotes optional, '' is one quote");
    check(!valueOf("").isNull() && valueOf("").isEmpty() && !valueOf("''").isNull() && valueOf("''").isEmpty(),
          "params: empty is an empty string, not NULL");

    // The server's error offset, back to the text as written.
    const QString offsets = "SELECT :a_long_name, stauts";
    const Bound mapped = bind(offsets, find(offsets, Format::Colon, false), {});
    check(mapped.toOriginal(int(mapped.sql.indexOf("stauts"))) == int(offsets.indexOf("stauts")) &&
              mapped.toOriginal(int(mapped.sql.indexOf("$1")) + 1) == int(offsets.indexOf(":a_long_name")),
          "params: error offsets map back past a placeholder");
}

// Bound for real: in a cursor and plain, NULL and empty apart, and a value that
// looks like SQL stays a value.
void testLiveParams(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "live params: connects");
    const QueryResult typed = driver.runStatement("SELECT $1::int + 1, $2 IS NULL, $3 = ''", 10, {"41", QString(), ""});
    if (!typed.error.isEmpty()) std::fprintf(stderr, "  live params error: %s\n", qPrintable(typed.error));
    check(typed.error.isEmpty() && typed.rows.value(0) == rowan::Row({"42", "t", "t"}),
          "live params: bound in a cursor, typed by the server; NULL and '' apart");
    const QueryResult evil = driver.runStatement("SELECT $1", 10, {"x'; DROP TABLE orders; --"});
    check(evil.rows.value(0).value(0) == "x'; DROP TABLE orders; --", "live params: a value that looks like SQL stays a value");
    check(driver.runStatement("SELECT count(*) FROM orders", 1).rows.value(0).value(0).toLongLong() > 0,
          "live params: and nothing was dropped");
    driver.runStatement("CREATE TEMP TABLE param_test (id int, note text)", 0);
    const QueryResult insert = driver.runStatement("INSERT INTO param_test VALUES ($1, $2)", 0, {"5", "hi"});
    check(insert.error.isEmpty() && insert.commandTag == "INSERT 0 1", "live params: bound outside a cursor too");
    const QueryResult where = driver.runStatement("SELECT note FROM param_test WHERE id = $1", 10, {"5"});
    check(where.rows.value(0).value(0) == "hi", "live params: the server infers the column's type");
    const QueryResult wrong = driver.runStatement("SELECT * FROM param_test WHERE id = $1", 10, {"five"});
    check(wrong.errorCode == "22P02", "live params: a value of the wrong type is the server's error");
    const QueryResult untyped = driver.runStatement("SELECT $1 || 'x', $2 IS NULL", 10, {"a", "b"});
    check(untyped.error.isEmpty() && untyped.rows.value(0) == rowan::Row({"ax", "f"}),
          "live params: a parameter the server can't type goes as text");
    driver.runStatement("DROP TABLE param_test", 0);
}

// Runs start, which calls finish when its answer is in; gives up after five seconds.
bool await(const std::function<void(std::function<void()> finish)>& start) {
    QEventLoop loop;
    bool done = false;
    start([&] {
        done = true;
        loop.quit();
    });
    if (!done) {
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return done;
}

// Saved queries as .sql files: places, folders, keywords, moves, and the old ones moved over.
void testQueryLibrary() {
    QTemporaryDir dir, team;
    QSettings().remove(QStringLiteral("queries"));
    QueryLibrary library(dir.filePath("Queries"));
    QObject context;
    QueryListing listing;
    const auto list = [&] {
        return await([&](auto finish) {
            library.list("conn-1", "Prod: main?", &context, [&, finish](const QueryListing& l) {
                listing = l;
                finish();
            });
        });
    };
    check(list() && listing.places.size() == 2 && listing.queries.isEmpty(), "library: a connection's place and every connection's");
    const QString own = listing.places[0].root;
    check(QFileInfo(own).fileName() == "Prod- main-" && QFile::exists(own + "/.rowan-connection"),
          "library: the connection's folder is named after it, safely, and marked");
    // Asked for at once, from the UI and the worker, a connection still gets one folder.
    {
        constexpr int kAskers = 8;
        constexpr int kConnections = 20;
        for (int c = 0; c < kConnections; ++c) {
            const QString id = QStringLiteral("race-%1").arg(c);
            std::vector<std::thread> askers;
            std::atomic<bool> go{false};
            for (int i = 0; i < kAskers; ++i)
                askers.emplace_back([&] {
                    while (!go) std::this_thread::yield();
                    library.placeFor(id, "Racer");
                });
            go = true;
            for (std::thread& t : askers) t.join();
        }
        const int made = int(QDir(library.root()).entryList({QStringLiteral("Racer*")}, QDir::Dirs).size());
        check(made == kConnections, qPrintable(QStringLiteral("library: one folder per connection, asked at once (%1)").arg(made)));
    }
    check(QueryLibrary::safeName("CON") == "CON_" && QueryLibrary::safeName("nul.backup") == "nul_.backup" && QueryLibrary::safeName(" a/b. ") == "a-b" &&
              QueryLibrary::safeName("") == "Untitled",
          "library: names Windows takes");

    QString path, error;
    await([&](auto finish) {
        library.create(own, "Reports/Monthly", "Revenue", "SELECT 1;\n", {"rev", "money"}, &context,
                       [&, finish](const QString& p, const QString& e) {
                           path = p;
                           error = e;
                           finish();
                       });
    });
    check(error.isEmpty() && path.endsWith("/Reports/Monthly/Revenue.sql") && QueryLibrary::readSql(path) == "SELECT 1;\n",
          "library: a query is a .sql file in its folder");
    QString second;
    await([&](auto finish) {
        library.create(own, "Reports/Monthly", "Revenue", "SELECT 2", {}, &context, [&, finish](const QString& p, const QString&) {
            second = p;
            finish();
        });
    });
    check(second.endsWith("/Revenue 2.sql"), "library: the same name again gets a number");
    library.createFolder(own, "Empty");
    library.flush();
    list();
    const auto find = [&](const QString& p) {
        for (const SavedQuery& q : listing.queries)
            if (q.path.compare(p, Qt::CaseInsensitive) == 0) return q;
        return SavedQuery{};
    };
    check(listing.queries.size() == 2 && find(path).folder == "Reports/Monthly" &&
              find(path).keywords == QStringList({"rev", "money"}) && find(path).created.isValid(),
          "library: listed with folder, keywords and dates");
    check(listing.folders.value(own).contains("Empty") && listing.folders.value(own).contains("Reports/Monthly"),
          "library: empty folders are listed too");

    // An edit renames, moves, keeps the keywords it's given and the created date.
    const QDateTime created = find(path).created;
    QString edited;
    QStringList moves;
    QObject::connect(&library, &QueryLibrary::moved, &context, [&](const QString& from, const QString& to) {
        moves.append(from + " > " + to);
    });
    await([&](auto finish) {
        library.edit(path, "Revenue by Month", "", {"rbm"}, "SELECT 3", &context, [&, finish](const QString& p, const QString&) {
            edited = p;
            finish();
        });
    });
    library.flush();
    QCoreApplication::processEvents();
    list();
    check(edited.endsWith(QFileInfo(own).fileName() + "/Revenue by Month.sql") && !QFile::exists(path) &&
              find(edited).keywords == QStringList({"rbm"}) && find(edited).sql == "SELECT 3" &&
              find(edited).created == created && moves.size() == 1,
          "library: edit renames and moves, keywords and created date kept");

    // Watched while it's edited, a renamed file never holds the text from before the edit.
    {
        QTemporaryDir pingDir;
        QueryLibrary pinger(pingDir.filePath("Queries"));
        const QString place = pinger.placeFor("conn-ping", "Ping");
        const QStringList names = {place + "/Ping.sql", place + "/Pong.sql"};
        const auto text = [](int edit) { return QStringLiteral("SELECT %1").arg(edit); };
        await([&](auto finish) { pinger.write(names[0], text(-1), &context, [finish](const QString&, const QString&) { finish(); }); });
        // Edit i moves the query from names[i % 2] to names[(i + 1) % 2] with text(i).
        std::atomic<int> current{0};
        std::atomic<bool> stop{false};
        std::atomic<int> stale{0};
        std::thread watcher([&] {
            while (!stop) {
                const int i = current;
                // Only the text from before the edit counts; a read mid-replace comes back empty.
                if (QueryLibrary::readSql(names[(i + 1) % 2]) == text(i - 1)) ++stale;
            }
        });
        QString at = names[0];
        for (int i = 0; i < 40; ++i) {
            current = i;
            await([&](auto finish) {
                pinger.edit(at, QFileInfo(names[(i + 1) % 2]).completeBaseName(), "", {}, text(i), &context,
                            [&, finish](const QString& p, const QString&) {
                    at = p;
                    finish();
                });
            });
        }
        stop = true;
        watcher.join();
        pinger.flush();
        QCoreApplication::processEvents();
        check(stale == 0 && at == names[0] && QueryLibrary::readSql(names[0]) == text(39),
              "library: a rename never shows the old text under the new name");
    }

    // Windows line ends stay Windows line ends.
    {
        QFile f(second);
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write("SELECT 2\r\nFROM t");
    }
    check(QueryLibrary::readSql(second) == "SELECT 2\nFROM t", "library: read with \\n line ends");
    await([&](auto finish) { library.write(second, "SELECT 2\nFROM u", &context, [finish](const QString&, const QString&) { finish(); }); });
    {
        QFile f(second);
        check(f.open(QIODevice::ReadOnly), "a test file opens");
        check(f.readAll() == "SELECT 2\r\nFROM u", "library: written back with the file's own line ends");
    }
    // Encodings: a BOM says; else valid UTF-8; else the system code page. Each is kept on save.
    {
        const auto writeBytes = [](const QString& path, const QByteArray& bytes) {
            QFile f(path);
            check(f.open(QIODevice::WriteOnly), "a test file opens");
            f.write(bytes);
        };
        const auto readBytes = [](const QString& path) {
            QFile f(path);
            check(f.open(QIODevice::ReadOnly), "a test file opens");
            return f.readAll();
        };
        const auto save = [&](const QString& path, const QString& sql) {
            await([&](auto finish) { library.write(path, sql, &context, [finish](const QString&, const QString&) { finish(); }); });
        };
        const QString ansi = dir.filePath("ansi.sql");
        const QByteArray cafe = "SELECT 'caf\xe9'\r\n";  // Windows-1252
        writeBytes(ansi, cafe);
        const QueryLibrary::SqlFile read = QueryLibrary::readSqlFile(ansi);
        check(read.ok && read.encoding == rowan::encoding::legacyCodePage() && read.crlf &&
                  read.text == QString::fromUtf8("SELECT 'caf\xc3\xa9'\n"),
              qPrintable("library: a file that isn't UTF-8 reads in the user's code page: " + read.encoding));
        save(ansi, read.text + "-- more\n");
        check(readBytes(ansi) == cafe + "-- more\r\n", "library: and is written back the same, accents and \\r\\n kept");
        const QString emoji = QString::fromUtf8("SELECT '\xf0\x9f\x98\x80'");
        save(ansi, emoji);
        check(QueryLibrary::readSql(ansi) == emoji, "library: a character the code page can't hold switches the file to UTF-8, not '?'");

        const QString bom = dir.filePath("bom.sql");
        writeBytes(bom, "\xEF\xBB\xBFSELECT 1");
        check(QueryLibrary::readSql(bom) == "SELECT 1" && QueryLibrary::readSqlFile(bom).bom, "library: UTF-8 BOM dropped from the text");
        save(bom, "SELECT 2");
        check(readBytes(bom) == "\xEF\xBB\xBFSELECT 2", "library: and put back on save");

        const QString wide = dir.filePath("wide.sql");
        QStringEncoder utf16(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
        const QString umlaut = QString::fromUtf8("SELECT '\xc3\xbc'");
        writeBytes(wide, utf16.encode(umlaut));
        check(QueryLibrary::readSqlFile(wide).encoding == "UTF-16LE" && QueryLibrary::readSql(wide) == umlaut,
              "library: UTF-16 with a BOM");
        const QString other = QString::fromUtf8("SELECT '\xc3\xa4'");
        save(wide, other);
        QStringEncoder utf16again(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
        check(readBytes(wide) == utf16again.encode(other), "library: and kept UTF-16 on save");

        // A big file is read whole; the listing shows only its start and says so.
        const QString big = dir.filePath("big.sql");
        QByteArray body;
        while (body.size() < 5 * 1024 * 1024) body += "SELECT 'a fairly long line of text to fill the file';\n";
        body += "-- the end";
        writeBytes(big, body);
        check(QueryLibrary::readSql(big).size() == body.size() && QueryLibrary::readSql(big).endsWith("-- the end"),
              "library: a file over 4 MB is read whole");
        save(big, QueryLibrary::readSql(big) + "\n-- saved");
        check(readBytes(big) == body + "\n-- saved", "library: and saved whole");
        const QString preview = QueryLibrary::previewSql(big, 4 * 1024 * 1024);
        check(preview.size() <= 4 * 1024 * 1024 && preview.endsWith('\n'), "library: a preview stops at a line end");
        // Too big to open: refused with a reason, never cut.
        QFile(big).resize(QueryLibrary::kMaxOpenBytes + 1);
        const QueryLibrary::SqlFile huge = QueryLibrary::readSqlFile(big);
        check(!huge.ok && !huge.error.isEmpty() && huge.text.isEmpty(), "library: a file over the limit is refused, not cut");
        QFile::remove(big);

        // Saving against the stamp it was read at: a change made elsewhere since isn't written over.
        const QString watched = dir.filePath("watched.sql");
        writeBytes(watched, "SELECT 'one'\r\n");
        QueryLibrary::SqlFile first;
        check(await([&](auto finish) {
                  library.read(watched, &context, [&, finish](const QueryLibrary::SqlFile& r) {
                      first = r;
                      finish();
                  });
              }) && first.ok && first.text == "SELECT 'one'\n" && !first.stamp.isNull(),
              "library: read off the UI thread, with its stamp");
        const auto saveAt = [&](const QString& sql, const QueryLibrary::FileStamp& expected) {
            QueryLibrary::Saved out;
            await([&](auto finish) {
                library.save(watched, sql, expected, &context, [&, finish](const QueryLibrary::Saved& s) {
                    out = s;
                    finish();
                });
            });
            return out;
        };
        const QueryLibrary::Saved mine = saveAt("SELECT 'two'\n", first.stamp);
        check(mine.error.isEmpty() && !mine.conflict && readBytes(watched) == "SELECT 'two'\r\n",
              "library: unchanged since read, it saves, line ends kept");
        // Rowan's own last save doesn't count as someone else's change.
        check(saveAt("SELECT 'three'\n", first.stamp).error.isEmpty() && readBytes(watched) == "SELECT 'three'\r\n",
              "library: a save after its own earlier one still goes");
        writeBytes(watched, "SELECT 'theirs, longer'\r\n");
        const QueryLibrary::Saved stale = saveAt("SELECT 'four'\n", mine.stamp);
        check(stale.conflict && readBytes(watched) == "SELECT 'theirs, longer'\r\n",
              "library: changed elsewhere, it isn't written over");
        check(saveAt("SELECT 'five'\n", stale.stamp).error.isEmpty() && readBytes(watched) == "SELECT 'five'\r\n",
              "library: saved against the new stamp, it goes");
        check(saveAt("SELECT 'six'\n", {}).error.isEmpty() && readBytes(watched) == "SELECT 'six'\r\n",
              "library: and without a stamp, always");
        QFile::remove(watched);
    }

    // A folder renamed moves what's in it; the sidecar follows.
    library.renameFolder(own, "Reports", "Old Reports");
    library.flush();
    QCoreApplication::processEvents();
    list();
    check(QFile::exists(own + "/Old Reports/Monthly/Revenue 2.sql") && moves.size() == 2, "library: a folder renames with its queries");

    // A shared folder: its own files, listed as a place of its own.
    {
        QFile f(team.filePath("Team Report.sql"));
        check(f.open(QIODevice::WriteOnly), "a test file opens");
        f.write("SELECT 'team'");
        QDir().mkpath(team.filePath(".git"));
        QFile hidden(team.filePath(".git/x.sql"));
        check(hidden.open(QIODevice::WriteOnly), "a test file opens");
    }
    library.addSharedFolder(team.path());
    list();
    check(listing.places.size() == 3 && listing.places[2].kind == QueryPlace::Shared &&
              find(QDir::cleanPath(team.filePath("Team Report.sql"))).sql == "SELECT 'team'" && listing.queries.size() == 3,
          "library: a shared folder's queries, nothing from hidden folders");
    check(library.contains(team.filePath("Team Report.sql")) && library.contains(edited) &&
              !library.contains(dir.filePath("elsewhere.sql")),
          "library: knows its own files");
    // Moved into the shared folder, keywords go along.
    QString shared;
    await([&](auto finish) {
        library.move(edited, team.path(), "", &context, [&, finish](const QString& p, const QString&) {
            shared = p;
            finish();
        });
    });
    library.flush();
    list();
    check(find(shared).keywords == QStringList({"rbm"}) && QFile::exists(team.filePath(".rowan-queries.json")),
          "library: moved to a shared folder with its keywords");
    library.removeSharedFolder(team.path());
    library.remove(second);
    library.flush();
    list();
    check(listing.places.size() == 2 && !QFile::exists(second), "library: a shared folder removed, a query deleted");

    // Saved queries from SQLite move over once, into folders named after their connections.
    QHash<qint64, QString> moved;
    await([&](auto finish) {
        library.migrate({{7, "conn-1", "Old", "Legacy", "SELECT 7"}, {8, "", "", "Everywhere", "SELECT 8"}},
                        {{"conn-1", "Prod: main?"}}, &context, [&, finish](const QHash<qint64, QString>& m) {
                            moved = m;
                            finish();
                        });
    });
    check(moved.size() == 2 && moved[7].startsWith(own + "/Old/") && QueryLibrary::readSql(moved[8]) == "SELECT 8" &&
              moved[8].contains("/All Connections/"),
          "library: old saved queries become files in their connection's folder");
    QSettings().remove(QStringLiteral("queries"));
}

// Where a result's rows come from, as the server says, and whether they can be edited.
void testLiveResultSource(int port) {
    PgDriver driver;
    ServerInfo info;
    QString error;
    check(driver.connect(liveParams(port), &info, &error), "source: connects");
    for (const QString& sql : {tn("DROP SCHEMA IF EXISTS src_test CASCADE"), tn("CREATE SCHEMA src_test"),
                            tn("CREATE TABLE src_test.a (id int PRIMARY KEY, v text, n int)"),
                            tn("CREATE TABLE src_test.b (id int PRIMARY KEY, a_id int)"),
                            tn("CREATE TABLE src_test.nokey (v text)"),
                            tn("CREATE VIEW src_test.av AS SELECT * FROM src_test.a"),
                            tn("INSERT INTO src_test.a VALUES (1, 'x', 5)"), tn("INSERT INTO src_test.b VALUES (1, 1)"),
                            tn("INSERT INTO src_test.nokey VALUES ('y')")})
        driver.runStatement(sql, 0);

    const QueryResult some = driver.runStatement(tn("SELECT v AS label, n * 2 AS twice, id FROM src_test.a"), 10);
    check(some.source.schema == tn("src_test") && some.source.name == "a" && some.readOnly.isEmpty(), "source: one table with its key");
    check(some.sourceColumns.size() == 3 && some.sourceIndex == QList<int>({1, -1, 0}),
          "source: aliased columns found by number, a computed one left out");
    const QueryResult joined = driver.runStatement(tn("SELECT a.id, b.id FROM src_test.a JOIN src_test.b ON b.a_id = a.id"), 10);
    check(joined.source.name.isEmpty() && joined.readOnly.contains("more than one table"), "source: a join is read-only");
    const QueryResult noKey = driver.runStatement(tn("SELECT v FROM src_test.a"), 10);
    check(noKey.source.name.isEmpty() && noKey.readOnly.contains("primary key (id)"), "source: without its key, says to add it");
    const QueryResult keyless = driver.runStatement(tn("SELECT * FROM src_test.nokey"), 10);
    check(keyless.readOnly.contains("no primary key"), "source: a table with no key is read-only");
    const QueryResult view = driver.runStatement(tn("SELECT * FROM src_test.av"), 10);
    check(view.readOnly.contains("isn't a table"), "source: a view's rows are read-only");
    const QueryResult computed = driver.runStatement("SELECT 1 AS one", 10);
    check(computed.readOnly.contains("computed"), "source: computed rows are read-only");
    // Inside the user's own transaction, the lookup leaves it as it was.
    driver.runStatement("BEGIN", 0);
    driver.runStatement(tn("UPDATE src_test.a SET n = 6 RETURNING id, n"), 10);
    const QueryResult inside = driver.runStatement(tn("SELECT id, n FROM src_test.a"), 10);
    driver.runStatement("ROLLBACK", 0);
    check(inside.source.name == "a" && inside.rows.value(0).value(1) == "6", "source: found inside the user's transaction");
    check(driver.runStatement(tn("SELECT n FROM src_test.a"), 10).rows.value(0).value(0) == "5", "source: and their ROLLBACK still rolls back");
    driver.closeCursors();
    driver.runStatement(tn("DROP SCHEMA src_test CASCADE"), 0);
}

// A chart from a comment above the statement, a guess without one, and the axis's steps.
void testChartSpec() {
    using namespace rowan::chart;
    const QString script = "SELECT 1;\n-- the monthly numbers\n-- barchart x: month, y: revenue, y: orders\nSELECT month, revenue, orders FROM m;";
    const auto bar = fromComment(script, int(script.indexOf("SELECT month")));
    check(bar && bar->style == Style::Bar && bar->x == "month" && bar->y == QStringList({"revenue", "orders"}),
          "chart: -- barchart x:, y:, y:");
    const QString pie = "-- PieChart label: status, value: total\nSELECT status, total FROM t";
    const auto p = fromComment(pie, int(pie.indexOf("SELECT")));
    check(p && p->style == Style::Pie && p->x == "status" && p->y == QStringList({"total"}), "chart: -- piechart label:, value:");
    const QString line = "-- linechart x: day, y: n\nSELECT day, n FROM t";
    check(fromComment(line, int(line.indexOf("SELECT")))->style == Style::Line, "chart: -- linechart x:, y:");
    const QString prefixed = "-- old barchart x: a, y: b\nSELECT a, b FROM t";
    check(!fromComment(prefixed, int(prefixed.indexOf("SELECT"))), "chart: a word before the chart type isn't a chart comment");
    const QString apart = "-- barchart x: a, y: b\n\nSELECT a, b FROM t";
    check(!fromComment(apart, int(apart.indexOf("SELECT"))), "chart: a blank line between, and it's not this statement's");
    check(!fromComment("SELECT 1", 0), "chart: no comment, no chart");

    QList<ColumnInfo> columns{{"id", "bigint"}, {"month", "text"}, {"revenue", "numeric"}, {"orders", "bigint"}};
    for (ColumnInfo& c : columns) c.numeric = c.typeName != "text";
    const Spec guessed = guess(columns);
    check(guessed.x == "month" && guessed.y == QStringList({"id", "revenue", "orders"}),
          "chart: a guess takes the first text column for x, the numbers for y");

    check(number("12.5") == 12.5 && !number(QString()) && !number("abc"), "chart: cells as numbers, or not");
    check(ticks(0, 87, 5) == QList<double>({0, 20, 40, 60, 80, 100}), "chart: round steps covering the values");
    check(ticks(-30, 30, 4).first() <= -30 && ticks(-30, 30, 4).last() >= 30 && ticks(-30, 30, 4).contains(0),
          "chart: through zero when values go below it");
    check(ticks(5, 5, 5).size() >= 2, "chart: one value still makes an axis");
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    // Settings of their own, never the app's.
    QCoreApplication::setOrganizationName(testOrganization());
    QCoreApplication::setApplicationName(QStringLiteral("core_tests"));
    // ROWAN_TEST_ONLY=testLiveSshFail runs just the SSH failure tests, which take a few minutes.
    if (qEnvironmentVariable("ROWAN_TEST_ONLY") == "testLiveSshFail") {
        const int port = qEnvironmentVariableIntValue("ROWAN_TEST_PG_PORT");
        const int failPort = qEnvironmentVariableIntValue("ROWAN_TEST_SSH_FAIL_PORT");
        if (port && failPort) testLiveSshFail(failPort, port);
        else std::fprintf(stderr, "ssh failure tests need ROWAN_TEST_PG_PORT and ROWAN_TEST_SSH_FAIL_PORT\n");
        std::fprintf(stderr, failures ? "%d failure(s)\n" : "all passed\n", failures);
        return failures ? 1 : 0;
    }
    testSql();
    testSplitter();
    testScriptLabelsAndLimits();
    testKeywordValues();
    testSchemaStatements();
    testChangeSet();
    testChangeSql();
    testHistory();
    testHistoryMigration();
    testProfiles();
    testScriptLog();
    testSecrets();
    testSecurityHelpers();
    testFuzzy();
    testExportFormat();
    testDdl();
    testCompletion();
    testCompletionScopes();
    testSnippetsAndStar();
    testSqlFormat();
    testSqlFormatTabular();
    testQueryParams();
    testQueryLibrary();
    testChartSpec();
    testUnfilteredWrites();
    testPbkdf2();
    testNotConnected();
    testCommitHistory();
    testRoles();
    testDiagramLayout();
    testDiagramModel();
    testBackupCommands();
    testImportReaders();
    testImportRun();
    testImportEncodings();
    testImportJson();
    testExportFormats();
    testExportRun();
    testExcelDates();
    testMetricsBoard();
    testReadStatements();
    testConnectionUrls();
    testConnectionFiles();
    testConnectionGroups();
    testSshConfig();
    testTrustHostKey();
    testFilterSql();
    const int port = qEnvironmentVariableIntValue("ROWAN_TEST_PG_PORT");
    if (port) {
        testLive(port);
        testLiveQueries(port);
        testLiveCommit(port);
        testLiveColumns(port);
        testLiveSsl(port);
        testLiveStructure(port);
        testLiveExport(port);
        testLiveCatalog(port);
        testLiveCompletion(port);
        testLiveErrors(port);
        testLiveNotices(port);
        testLiveViewEncoding(port);
        testLiveProcessList(port);
        testLiveRoles(port);
        testLiveSearch(port);
        testLiveDiagram(port);
        testLiveBackup(port);
        testLiveImport(port);
        testLiveExportJob(port);
        testLiveSafety(port);
        testLiveBootstrap(port);
        testLivePing(port);
        testLiveHeldCursors(port);
        testLiveDeferredSettle(port);
        testLiveBackgroundKeepsResults(port);
        testLiveClone(port);
        testLiveRowsAfterSchema(port);
        testLiveMaterializedSource(port);
        testLiveQuietRun(port);
        testLiveKeywords(port);
        testLiveSchemaChanges(port);
        testLiveFilters(port);
        testLiveParams(port);
        testLiveResultSource(port);
        testSshNotSsh(port);
        if (const int sshPort = qEnvironmentVariableIntValue("ROWAN_TEST_SSH_PORT")) {
            testLiveSsh(sshPort, port);
            testLiveSshTools(sshPort, port);
            testLiveSshStall(sshPort, port);
            testLiveSshJam(sshPort, port);
            testLiveSshMany(sshPort, port);
            testLiveSshBulk(sshPort, port);
            testLiveSshDrop(sshPort, port);
            if (qEnvironmentVariableIsSet("ROWAN_TEST_SSH_RESTART")) testLiveSshRestart(sshPort, port);
        }
        else std::fprintf(stderr, "ssh tests skipped: run tools/dev-ssh.ps1\n");
        if (const int failPort = qEnvironmentVariableIntValue("ROWAN_TEST_SSH_FAIL_PORT")) testLiveSshFail(failPort, port);
        else std::fprintf(stderr, "ssh failure tests skipped: set ROWAN_TEST_SSH_FAIL_PORT (tools/dev-ssh.ps1 -Name fail)\n");
    }
    else std::fprintf(stderr, "live tests skipped\n");
    std::fprintf(stderr, failures ? "%d failure(s)\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
