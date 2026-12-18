#pragma once

#include <QSaveFile>
#include <QTemporaryFile>

#include <memory>
#include <optional>
#include <vector>

#include "Types.h"

namespace rowan::compress {
class Deflater;
}

// An Excel workbook, written by hand: a zip of a few XML parts. Each sheet is
// compressed into a temp file as rows arrive, so a big table never sits in
// memory; commit puts the zip together. Numbers and booleans keep their type.
namespace rowan::xlsx {

constexpr qint64 kMaxRows = 1048576;    // Excel's rows per sheet, header included
constexpr int kMaxCellChars = 32767;    // Excel's characters per cell

// "orders" as a sheet name: at most 31 characters, none of []:*?/\.
QString sheetName(const QString& name, int part = 1);
// A cell's XML text: escaped, with characters XML can't hold written as _xHHHH_.
QString cellText(const QString& value);

// Dates go in as Excel's own: a serial number of days since 1899-12-30 with the
// time as a fraction, shown through an ISO format. Excel has no time zones, so a
// timestamptz is wall time in one zone, named in its header.
struct DateOptions {
    bool asText = false;     // as Postgres writes them, exactly
    bool localTime = false;  // timestamptz in this computer's zone; else as the server sent it
    QString zone;            // that zone's name, for the header
};
enum class Temporal { None, Date, Timestamp, TimestampZoned, Time };
Temporal temporalOf(const QString& typeName);
// The serial for a Postgres value of that kind, or nothing when Excel can't hold it
// as a date (before 1 March 1900, BC, infinity, past 9999) and it goes in as text.
// fraction says whether it has fractional seconds, for the format that shows them.
std::optional<double> serial(Temporal kind, const QString& value, bool localTime, bool* fraction = nullptr);

class Writer {
public:
    explicit Writer(const QString& path);
    ~Writer();

    bool open(QString* error);
    // A sheet for a table; its rows follow. More sheets are added past Excel's limit.
    bool beginSheet(const QString& name, const QList<ColumnInfo>& columns, bool header, QString* error);
    bool write(const QList<Row>& rows, QString* error);
    bool commit(QString* error);
    void cancel();
    qint64 rows() const { return rows_; }
    // Rows per sheet; Excel's limit unless a test wants a smaller one.
    void setRowLimit(qint64 limit) { limit_ = limit; }
    void setDates(const DateOptions& dates) { dates_ = dates; }
    qint64 truncated() const { return truncated_; }  // values cut to Excel's cell limit
    int sheets() const { return int(sheets_.size()); }

private:
    struct Sheet {
        QString name;
        std::unique_ptr<QTemporaryFile> file;
        quint32 crc = 0;
        quint64 size = 0;        // uncompressed
        quint64 compressed = 0;
    };
    QString columnsXml() const;
    bool startPart(QString* error);
    bool endPart(QString* error);
    bool put(const QString& xml, QString* error);
    QByteArray headerRow() const;

    QSaveFile file_;
    QString base_;
    QList<ColumnInfo> columns_;
    QList<Temporal> kinds_;
    DateOptions dates_;
    bool header_ = true;
    std::vector<Sheet> sheets_;
    std::unique_ptr<compress::Deflater> deflater_;
    qint64 rowsInSheet_ = 0;
    int part_ = 0;
    qint64 rows_ = 0;
    qint64 truncated_ = 0;
    qint64 limit_ = kMaxRows;
};

}  // namespace rowan::xlsx
