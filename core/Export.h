#pragma once

#include <QByteArray>
#include <QSaveFile>

#include <memory>

#include "Types.h"

namespace rowan {

namespace xlsx {
class Writer;
}
namespace encoding {
class Encoder;
}

// Text for an export, a batch of rows at a time. Pure, so it tests on its own.
namespace exportformat {

// CSV keeps NULL and empty apart the way COPY does: NULL is a bare empty field,
// an empty string is "".
QByteArray csvHeader(const QList<ColumnInfo>& columns, const CsvStyle& style = {});
QByteArray csvRows(const QList<ColumnInfo>& columns, const QList<Row>& rows, const CsvStyle& style = {});
// One value as a field, for the grid's Copy as CSV too.
QString csvField(const QString& value, const ColumnInfo& column, const CsvStyle& style);

// An array of objects. Numbers, booleans and json columns keep their type.
QByteArray jsonStart();
QByteArray jsonRows(const QList<ColumnInfo>& columns, const QList<Row>& rows, bool first);
QByteArray jsonEnd(bool empty);

}  // namespace exportformat

// Writes beside the target and renames on commit, so a failed or cancelled
// export never leaves half a file behind.
class ExportWriter {
public:
    ExportWriter(const QString& path, ExportRequest::Format format, QList<ColumnInfo> columns);
    // SQL's table and Excel's dates, from the request.
    ExportWriter(const ExportRequest& request);
    ~ExportWriter();

    bool open(QString* error);
    bool write(const QList<Row>& rows, QString* error);
    bool commit(QString* error);
    void cancel();
    qint64 rows() const { return rows_; }

private:
    bool put(const QByteArray& bytes, QString* error);

    QSaveFile file_;
    ExportRequest::Format format_;
    QList<ColumnInfo> columns_;
    QString into_;
    CsvStyle csv_;
    QList<int> keep_;
    bool header_ = true, nullAsEmpty_ = true, flatten_ = false, bom_ = false;
    QString encoding_;
    std::unique_ptr<encoding::Encoder> encoder_;  // only for an encoding other than UTF-8
    QList<Row> kept(const QList<Row>& rows) const;
    std::unique_ptr<xlsx::Writer> book_;  // Excel writes through its own zip
    bool datesAsText_ = false, localTime_ = false;
    QString zone_;
    qint64 rows_ = 0;
};

}  // namespace rowan
