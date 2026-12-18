#pragma once

#include <atomic>
#include <QList>
#include <QMetaType>
#include <QSet>
#include <QString>

#include "TableFilter.h"
#include <QStringList>

namespace rowan {

inline constexpr int kPageSize = 1000;  // rows per page unless Settings says otherwise
// Rows per table page and per query batch, from Settings. Read on the worker too.
inline std::atomic<int> gPageSize{kPageSize};
inline int pageSize() { return gPageSize.load(std::memory_order_relaxed); }
inline void setPageSize(int rows) { gPageSize.store(rows > 0 ? rows : kPageSize, std::memory_order_relaxed); }

// Safe Mode: how much a connection asks before a query reaches the
// server. A tag sets it by default; Settings picks it for a new connection.
enum class SafeMode {
    Silent,  // sends everything without asking
    Alert1,  // lists the statements and asks before any query is sent
    Alert2,  // as Alert1, but SELECT, EXPLAIN and SHOW go without asking
    Safe1,   // as Alert1, and the database password is typed to send
    Safe2,   // as Alert2, and the database password is typed to send
};
QString safeModeKey(SafeMode mode);  // "silent", "alert1", "alert2", "safe1", "safe2"
SafeMode safeModeFromKey(const QString& key);
// Whether a statement is asked about before it's sent. plainRead: SELECT, EXPLAIN or SHOW.
inline bool safeModeAsks(SafeMode mode, bool plainRead) {
    switch (mode) {
    case SafeMode::Silent: return false;
    case SafeMode::Alert1:
    case SafeMode::Safe1: return true;
    case SafeMode::Alert2:
    case SafeMode::Safe2: return !plainRead;
    }
    return true;
}
inline bool safeModeWantsPassword(SafeMode mode) { return mode == SafeMode::Safe1 || mode == SafeMode::Safe2; }

// Where a connection's password comes from when it opens.
enum class PasswordMode {
    Keychain,  // stored in the OS keychain (the default)
    Ask,       // asked for each time
    None,      // the server wants none
    Command,   // the output of a command, for short-lived tokens
};
QString passwordModeKey(PasswordMode mode);  // "keychain", "ask", "none", "command"
PasswordMode passwordModeFromKey(const QString& key);

// Reaching the server through an SSH host first.
struct SshSettings {
    bool enabled = false;
    QString host;
    int port = 22;
    QString user;
    bool useKey = false;
    QString keyPath;  // empty: ~/.ssh/config, then the agent and the usual keys
    // Where the SSH password is kept: in the keychain, asked at each connect, or
    // none (a server that takes no password). Keychain, Ask or None only.
    PasswordMode passwordMode = PasswordMode::Keychain;
    bool operator==(const SshSettings&) const = default;
};

struct ConnectionProfile {
    QString id;
    QString name;
    QString host = QStringLiteral("localhost");
    int port = 5432;
    QString database = QStringLiteral("postgres");
    QString user;
    QString sslMode = QStringLiteral("prefer");
    QString sslRootCert;  // CA file for the verify modes; empty trusts the system roots
    QString sslCert;      // client certificate, for servers that ask for one
    QString sslKey;
    qint64 lastUsed = 0;  // ms since epoch
    SafeMode safeMode = SafeMode::Silent;
    bool readOnlyConnection = false;  // edits are off, and the server refuses writes
    bool readOnly() const { return readOnlyConnection; }
    QString color;          // a tag like "red" so production is always obvious; empty for none
    QString label;          // its tag, like "Local" or "Production", shown with the color; empty for none
    QString group;          // the welcome window's folder, like "Clients/Acme"; empty for none
    QString source;         // not saved: the connection source it was read from; empty for this computer's
    // Connection > View Using Encoding: how stored bytes are read, for databases whose
    // text isn't in the encoding they say (SQL_ASCII ones, mostly). Empty: UTF-8, converted by the server.
    QString viewEncoding;
    PasswordMode passwordMode = PasswordMode::Keychain;
    QString passwordCommand;  // for PasswordMode::Command
    QString bootstrap;        // SQL run right after every connect
    SshSettings ssh;
};

struct ConnectParams {
    ConnectionProfile profile;
    QString password;
    QString sslKeyPassword;  // for an encrypted client key
    QString sshSecret;       // the SSH password, or the key's passphrase
};

struct ServerInfo {
    QString version;      // e.g. "PostgreSQL 17"
    bool encrypted = false;
    QString tlsProtocol;  // e.g. "TLSv1.3"
    bool certificateVerified = false;
    bool hostVerified = false;
    bool clientCertificate = false;
    int backendPid = 0;  // the server process serving this connection, as the process list shows it
};

struct ColumnInfo {
    QString name;
    QString typeName;
    bool notNull = false;
    bool primaryKey = false;
    bool numeric = false;
    bool boolean = false;
    QString defaultExpr;          // the server's default, empty when there is none
    bool identity = false;        // identity or serial: the server numbers new rows
    bool identityAlways = false;  // GENERATED ALWAYS AS IDENTITY: no value may be given
    bool generated = false;       // GENERATED ALWAYS AS (...) STORED: computed, never written
    bool json = false;            // json or jsonb: exported as JSON, not as a string
    bool timestamp = false;       // timestamp or timestamptz: the grid can show it to the second
    QString expression;           // a generated column's formula; structure view only
    QString comment;              // structure view only
    // A query result's column: the table it came from (its pg_class oid) and its
    // number there; 0 for one the query computed.
    unsigned sourceTable = 0;
    int sourceColumn = 0;

    bool writable() const { return !identityAlways && !generated; }
    bool operator==(const ColumnInfo&) const = default;
    // Left out of an INSERT, the server would have nothing to put here.
    bool required() const { return notNull && defaultExpr.isEmpty() && !identity && !generated; }
};

struct TableRef {
    QString schema;
    QString name;
    bool operator==(const TableRef&) const = default;
};

struct TableInfo {
    enum class Kind { Table, View, MaterializedView, Foreign };
    TableRef ref;
    Kind kind = Kind::Table;
    qint64 estimatedRows = -1;  // -1 until the server has statistics
    qint64 totalBytes = -1;     // with indexes and TOAST; -1 when unknown
    QString comment;
};

struct SchemaInfo {
    QString name;
    QList<TableInfo> tables;
    bool system = false;  // pg_catalog and information_schema, hidden unless asked for
    bool loaded = true;   // false: listed by name only, its items not read yet (lazy loading)
};

// A null cell is a null QString, distinct from an empty one.
using Row = QList<QString>;

// One column of a sort past the first.
struct SortKey {
    QString column;
    bool ascending = true;
    bool operator==(const SortKey&) const = default;
};

// Set Value's DEFAULT and now() stage as these markers (a private-use character no
// text column holds, then the keyword); the commit writes the keyword itself.
namespace sqlvalue {
inline QString defaultValue() { return QStringLiteral("\uE000DEFAULT"); }
inline QString now() { return QStringLiteral("\uE000now()"); }
inline bool isKeyword(const QString& value) { return value == defaultValue() || value == now(); }
inline QString keyword(const QString& value) { return isKeyword(value) ? value.mid(1) : QString(); }
}  // namespace sqlvalue

struct PageRequest {
    TableRef table;
    QStringList columns;
    QStringList keyColumns;  // full ordering; empty means no stable order
    QString sortColumn;      // empty means key order
    bool ascending = true;
    QList<SortKey> thenBy;  // Sort Multiple Columns: after sortColumn, before the key
    QStringList wktColumns; // PostGIS columns read as WKT text, by ST_AsText
    QStringList rowOrder;   // with no sort or key to order by: the table's stored order (ctid), so pages don't overlap
    bool keysetSafe = false;  // every order column is NOT NULL
    TableFilter where;  // the filter bar's, all bound parameters but Raw SQL
    Row after;  // last key of the previous page; empty for the first
    qint64 offset = 0;
    int limit = kPageSize;  // 0 reads every row, for export
    quint64 generation = 0;
    int page = 0;
};

struct PageResult {
    QList<Row> rows;
    QString error;
    int page = 0;
    int elapsedMs = 0;
    quint64 generation = 0;
};

// One statement's outcome. A SELECT that may have more rows keeps a server-side
// cursor open under cursor until it's read to the end or closed.
struct QueryResult {
    int runId = 0;
    int index = 0;  // position among the run's statements
    QString sql;
    QList<ColumnInfo> columns;
    QList<Row> rows;
    bool hasMore = false;
    QString cursor;
    QString commandTag;   // e.g. "INSERT 0 1"
    bool truncated = false;  // a non-cursor statement returned more than was kept
    QString error;         // the server's whole message, as libpq formats it
    QString errorMessage;  // its parts, when the server sent them apart
    QString errorDetail;
    QString errorHint;
    QString errorCode;     // SQLSTATE, e.g. 42703
    int errorOffset = -1;  // into the script, when the server gave a position
    int elapsedMs = 0;
    // What the server said while it ran, in order: RAISE NOTICE, warnings, "NOTICE:  ..."
    // with any DETAIL and HINT on lines of their own.
    QStringList notices;
    // Rows that can be edited: every table column is from source, which has its primary
    // key in the result. sourceIndex maps each result column to its place in
    // sourceColumns (the table's own), or -1 for one the query computed. When the rows
    // can't be edited, readOnly says why.
    TableRef source;
    QList<ColumnInfo> sourceColumns;
    QList<int> sourceIndex;
    QString readOnly;
};

struct CellValue {
    QString column;
    QString value;  // a null QString is SQL NULL
};

struct RowChange {
    QList<CellValue> key;       // primary key, as loaded
    QList<CellValue> values;    // what to write
    QList<CellValue> original;  // as loaded: an update's changed columns, every column of a deleted row
};

struct TableChanges {
    TableRef table;
    QStringList columns;  // every column in table order, so writes can return the saved row
    QList<RowChange> deletes;
    QList<RowChange> updates;
    QList<RowChange> inserts;
};

// One parameterized statement. expectedRows < 0 means any count is fine.
struct ParamStatement {
    QString sql;
    Row params;
    int expectedRows = -1;
};

struct CommitResult {
    QString error;
    int failedStatement = -1;
    int statements = 0;
    QList<Row> returned;  // per statement: the row as saved, empty when none came back
    int elapsedMs = 0;
};

struct TableDescription {
    TableRef table;
    QList<ColumnInfo> columns;
    // System columns that keep its rows in stored order: ctid, with tableoid across a
    // partitioned table's partitions. Empty for a view or foreign table, which has none.
    QStringList rowOrder;
    QString error;
};

struct IndexInfo {
    QString name;
    QString columns;     // as written, expressions included
    QString method;      // btree, gin, ...
    bool unique = false;
    bool primary = false;
    bool constraint = false;  // backs a constraint, which creates it
    QString predicate;   // a partial index's WHERE
    QString definition;  // the full CREATE INDEX
    QStringList uses;    // every column it reads, expressions and condition included
};

struct ConstraintInfo {
    enum class Kind { PrimaryKey, Unique, ForeignKey, Check, Exclusion };
    QString name;
    Kind kind = Kind::Check;
    QString definition;  // e.g. FOREIGN KEY (customer_id) REFERENCES customers(id)
    QStringList columns; // this table's columns it covers; a CHECK lists those it reads
    QString table;       // for referencedBy: the table whose foreign key points here
    TableRef from;       // the same, unquoted, to open it
    // Foreign keys only.
    QString references;            // schema.table it points at
    TableRef target;               // the same, unquoted, to open it
    QStringList referencedColumns;
    QString onDelete;              // NO ACTION, RESTRICT, CASCADE, SET NULL or SET DEFAULT
    QString onUpdate;
};

// A table's trigger, as the Triggers view shows and edits it.
struct TriggerInfo {
    QString name;
    QString timing = QStringLiteral("BEFORE");  // BEFORE, AFTER, INSTEAD OF
    QStringList events;                          // INSERT, UPDATE, DELETE, TRUNCATE
    bool forEachRow = true;
    QString function;   // schema.name, called with ()
    QString condition;  // WHEN (...)
    bool enabled = true;
    QString definition;  // pg_get_triggerdef, as loaded
    bool operator==(const TriggerInfo&) const = default;
};

// Everything the structure view shows, DDL included.
struct TableStructure {
    TableRef table;
    TableInfo::Kind kind = TableInfo::Kind::Table;
    QString comment;
    QList<ColumnInfo> columns;
    QList<IndexInfo> indexes;
    QList<ConstraintInfo> constraints;
    QList<ConstraintInfo> referencedBy;  // other tables' foreign keys into this one
    QList<TriggerInfo> triggers;
    QString partitionKey;  // a partitioned table's, as pg_get_partkeydef writes it: "RANGE (at)"
    QString ddl;
    QString error;
};

// The schema cache autocomplete reads while typing. Loaded once on the worker,
// then only ever read on the UI thread.
struct CatalogColumn {
    QString name;
    QString type;
    bool primaryKey = false;  // part of the table's primary key, for the diagram's key mark
};

struct CatalogTable {
    TableRef ref;
    TableInfo::Kind kind = TableInfo::Kind::Table;
    QList<CatalogColumn> columns;
};

struct CatalogFunction {
    QString schema;
    QString name;
    QString arguments;  // as declared, e.g. "text, integer DEFAULT 0"
    QString result;
};

// A sequence or a type, for the sidebar. detail: a sequence's owner column
// (orders.id) or data type; a type's kind (enum, domain, composite, range).
struct CatalogObject {
    QString schema;
    QString name;
    QString detail;
};

// Whose source objectSource reads.
enum class SourceKind { View, Function, Sequence, Type };

struct CatalogForeignKey {
    QString name;
    TableRef from;
    QStringList fromColumns;
    TableRef to;
    QStringList toColumns;  // pairs with fromColumns, in order
};

struct Catalog {
    QStringList schemas;
    QStringList searchPath;  // current_schemas(true) for the connection that loaded it
    QList<CatalogTable> tables;
    QList<CatalogFunction> functions;  // callable ones, for autocomplete
    // The sidebar's too: trigger functions and procedures aren't called in an
    // expression, so autocomplete leaves them out.
    QList<CatalogFunction> triggerFunctions;
    QList<CatalogFunction> procedures;
    QList<CatalogObject> sequences;
    QList<CatalogObject> userTypes;
    QList<CatalogForeignKey> foreignKeys;
    QStringList types;      // the database's own domains and enums, for the column type menu
    QStringList keywords;   // every SQL keyword, lower case
    QSet<QString> reserved; // the ones a name must be quoted to use
    QString error;
};

// How CSV is written: Settings > General > CSV File.
struct CsvStyle {
    // Double and Single wrap every value; Never wraps none, as DataGrip and DBeaver offer,
    // so a value holding the delimiter, a quote or a line break breaks the file.
    enum class Quote { IfNeeded, Double, Single, Never };
    QChar delimiter = u',';
    Quote quote = Quote::IfNeeded;
    QString lineBreak = QStringLiteral("\r\n");  // RFC 4180's
    QChar decimal = u'.';
    QChar quoteIfNeeded = u'"';  // the character IfNeeded quotes with; the export wizard can pick '
    QChar quoteChar() const { return quote == Quote::Single ? u'\'' : quote == Quote::Double ? u'"' : quoteIfNeeded; }
    bool operator==(const CsvStyle&) const = default;
};

// Where an export goes and what it holds. Rows are written as they arrive, so a
// table never has to fit in memory.
struct ExportRequest {
    enum class Format { Csv, Json, Sql, Excel };
    QString path;
    Format format = Format::Csv;
    QList<ColumnInfo> columns;
    PageRequest table;        // a table export: every row, in this order and filter
    QList<Row> rows;          // a result export: what's loaded so far...
    QString cursor;           // ...and the rest of its cursor, if any
    // SQL: the table the INSERTs go into, as schema.name or a bare name. Excel: the
    // sheet's name too.
    QString into;
    CsvStyle csv;
    // The export wizard's options, for a query result exported through it.
    QList<int> keep;            // the columns written, by index; empty: all
    bool header = true;         // CSV and Excel: field names first
    bool nullAsEmpty = true;    // CSV: NULL an empty field; off, NULL written out
    bool flattenLineBreaks = false;
    bool byteOrderMark = false;
    QString encoding = QStringLiteral("UTF-8");
    // Excel: dates as text, timestamptz in this computer's zone, and that zone's name.
    bool datesAsText = false;
    bool localTime = false;
    QString zone;
};

struct ExportResult {
    QString path;
    qint64 rows = 0;
    QString error;
    bool cancelled = false;
    int elapsedMs = 0;
};

}  // namespace rowan

Q_DECLARE_METATYPE(rowan::ConnectParams)
Q_DECLARE_METATYPE(rowan::ServerInfo)
Q_DECLARE_METATYPE(rowan::TableRef)
Q_DECLARE_METATYPE(rowan::PageRequest)
Q_DECLARE_METATYPE(rowan::PageResult)
Q_DECLARE_METATYPE(rowan::QueryResult)
Q_DECLARE_METATYPE(rowan::ParamStatement)
Q_DECLARE_METATYPE(rowan::CommitResult)
Q_DECLARE_METATYPE(rowan::TableDescription)
Q_DECLARE_METATYPE(rowan::TableStructure)
Q_DECLARE_METATYPE(rowan::ExportRequest)
Q_DECLARE_METATYPE(rowan::ExportResult)
Q_DECLARE_METATYPE(rowan::Catalog)
