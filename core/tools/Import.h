#pragma once

#include <QStringList>

#include <functional>
#include <memory>

#include "Types.h"

namespace rowan {
class IDriver;
}

// The import wizards: CSV and JSON into a table, and SQL dumps run as a
// script. Readers stream the file, so a big one is never held whole (JSON aside,
// which has to be parsed in one piece).
namespace rowan::import {

enum class Kind { Csv, Json, Sql };

// Files are read in any encoding the encoding module knows; Auto by default.
QString defaultEncoding();
// Whether a file is one valid JSON document, by the same parser imports use: the
// error, or empty. For conformance checks.
QString checkJson(const QString& path, const QString& encoding);

struct CsvOptions {
    QChar delimiter = u',';  // a null QChar: the preview works it out from the file
    QChar quote = u'"';
    bool header = true;  // First line is header
    // A row with more fields than there are columns stops the import, saying where;
    // with this on, the extra fields are left out instead.
    bool ignoreExtraFields = false;
};

// The delimiter a CSV file uses, from its first lines, as spreadsheet apps sniff
// it: the one of , ; tab and | that splits them most consistently; , when unsure.
QChar sniffDelimiter(const QString& text, QChar quote = u'"');

// Rows from a file, one at a time. A value that's a null QString is NULL: an
// unquoted empty CSV field, or a JSON null.
class Source {
public:
    virtual ~Source() = default;
    // Column names: the header, the JSON keys, or column1, column2… when there are none.
    virtual QStringList columns() const = 0;
    virtual bool next(Row& row) = 0;  // false at the end, or on an error
    virtual QString error() const = 0;
    virtual QString encoding() const = 0;  // what it's read as, Auto worked out
    virtual qint64 bytesRead() const = 0;
    virtual qint64 size() const = 0;
    virtual qint64 line() const { return 0; }  // the file line the last row started on, when known
};
std::unique_ptr<Source> open(Kind kind, const QString& path, const CsvOptions& csv, const QString& encoding, QString* error);

struct Preview {
    QStringList columns;
    QList<Row> rows;
    QString text;  // an SQL dump's first characters
    QString encoding;  // what it was read as, Auto worked out
    QString error;
    QChar delimiter;   // a CSV's, as given or as worked out
    QString extraFields;  // where a row has more fields than columns, when one does
};
constexpr int kPreviewRows = 100;            // the first 100 rows or records
constexpr int kPreviewChars = 100000;        // and an SQL dump's first 100,000 characters
Preview preview(Kind kind, const QString& path, const CsvOptions& csv, const QString& encoding);

// A column type for a new table, from sample values: integer, bigint, numeric,
// boolean, date, timestamp, timestamptz, or text.
QString detectType(const QList<QString>& values);
QStringList typeChoices();

// Which table column each file column goes to, -1 for none.
enum class Match { NameAndOrder, Name, Order };
QList<int> match(const QStringList& fileColumns, const QStringList& tableColumns, Match how, bool ignoreCase);

enum class InsertOption { StopOnError, UpdateOnDuplicate };

// One file column going into the table.
struct Target {
    int source = -1;  // its index in the file's columns
    QString column;   // the table's column
    QString type;     // for a new table
};

struct Plan {
    TableRef table;
    bool create = false;
    QList<Target> columns;
    InsertOption option = InsertOption::StopOnError;
    QStringList key;  // the primary key, for Update on Duplicate
};

// The statements a plan runs, for the wizard to show and the worker to send.
QString createSql(const Plan& plan);
QString stagingSql(const Plan& plan);  // a temp table shaped like the target's columns
QString copySql(const Plan& plan);     // into the table, or the staging table
QString mergeSql(const Plan& plan);    // staging into the table, updating duplicates
// One COPY CSV record: every value quoted, NULL left empty.
QByteArray csvRecord(const Row& values);
// A file name as a table name: "Orders 2026.csv" → orders_2026.
QString tableNameFor(const QString& path);

struct Request {
    Kind kind = Kind::Csv;
    QString path;
    CsvOptions csv;
    QString encoding;
    Plan plan;
    bool oneTransaction = true;  // SQL dumps can run statement by statement
};

struct Result {
    qint64 rows = 0;        // rows sent, for CSV and JSON
    qint64 statements = 0;  // statements run, for SQL
    QString error;
    QString statement;      // the SQL statement that failed
    bool cancelled = false;
    int elapsedMs = 0;
};

// Runs on the connection's worker. progress gets rows (or statements) and bytes
// read so far; returning false stops it, rolling back what one transaction holds.
using Progress = std::function<bool(qint64 done, qint64 bytes, qint64 size)>;
Result run(IDriver& driver, const Request& request, const Progress& progress);

}  // namespace rowan::import

Q_DECLARE_METATYPE(rowan::import::Request)
Q_DECLARE_METATYPE(rowan::import::Result)
