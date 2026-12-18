#pragma once

#include <QDateTime>
#include <QStringList>

#include <functional>
#include <optional>

#include "TableFilter.h"
#include "Types.h"

namespace rowan {
class IDriver;
}

// The export wizard: tables and views to CSV, JSON or Excel, a file each
// in a folder, or to one SQL file. Runs on a connection's worker.
namespace rowan::exportjob {

enum class Format { Csv, Json, Sql, Excel };

struct CsvOptions {
    QChar delimiter = u',';
    QChar quote = u'"';
    QString lineBreak = QStringLiteral("\r\n");  // RFC 4180's
    QChar decimal = u'.';
    bool nullAsEmpty = true;         // Convert NULL to EMPTY; off writes NULL
    bool flattenLineBreaks = false;  // Convert line break to space
    bool header = true;              // Put field names in the first row
    QString encoding = QStringLiteral("UTF-8");
    bool byteOrderMark = false;      // so Excel reads a UTF-8 file as UTF-8
};

// One table or view, and what of it goes out.
struct Item {
    TableRef table;
    TableInfo::Kind kind = TableInfo::Kind::Table;
    QStringList columns;   // a column selection; empty is every column
    bool structure = true; // SQL: CREATE
    bool drop = false;     // SQL: DROP … IF EXISTS first
    bool data = true;      // SQL: INSERTs
    // The rows as a table tab reads them: its filter, every sort column, its
    // default order, geometry as WKT, and a page when that's all that goes. Empty:
    // every row, by the primary key.
    std::optional<PageRequest> read;
};

struct Plan {
    Format format = Format::Csv;
    QList<Item> items;
    CsvOptions csv;
    bool gzip = false;  // SQL: Compress the file using Gzip
    QString folder;
    QString pattern;    // file name, from patterns: {connection} {database} {schema} {table} {tag} {date} {time}
    QString connection, database, tag;
    QDateTime at;
    bool geometryAsWkt = false;  // PostGIS columns as WKT, as Settings has the grid show them
    // Excel: dates as Excel's own date values, or as text exactly as Postgres writes
    // them; timestamptz in this computer's zone, or as the server sends it, as the grid shows.
    bool excelDatesAsText = false;
    bool localTime = false;
};

QString defaultPattern(Format format);  // {table}, or {database} for one SQL file
QString extension(Format format, bool gzip);
// Each file the plan writes, in item order (one for SQL), for the overwrite check.
QStringList outputs(const Plan& plan);
// Where a plan writes in the folder chosen: several CSV, JSON or Excel files go in a
// folder of their own inside it, named "{database} {date} {time}".
QString folderFor(const Plan& plan, const QString& chosen);

// Pure: tested on their own.
QByteArray csvRecord(const QList<ColumnInfo>& columns, const Row& row, const CsvOptions& options);
QString insertStatement(const TableRef& table, const QList<ColumnInfo>& columns, const QList<Row>& rows);
QString sqlLiteral(const ColumnInfo& column, const QString& value);

struct Result {
    qint64 rows = 0;
    int items = 0;
    QStringList files;
    QString error;
    QString item;          // the table it was on when it failed
    bool cancelled = false;
    qint64 truncated = 0;  // Excel: values cut to its cell limit
    int elapsedMs = 0;
};

// done: items finished; rows: rows written so far. Returning false stops it.
using Progress = std::function<bool(int done, qint64 rows)>;
Result run(IDriver& driver, const Plan& plan, const Progress& progress);

}  // namespace rowan::exportjob

Q_DECLARE_METATYPE(rowan::exportjob::Plan)
Q_DECLARE_METATYPE(rowan::exportjob::Result)
