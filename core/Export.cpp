#include "Export.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "SqlScript.h"
#include "tools/ExportJob.h"
#include "tools/Encoding.h"
#include "tools/Xlsx.h"

namespace rowan {
namespace exportformat {
namespace {

bool plainNumber(const QString& text) {
    static const QRegularExpression number(QStringLiteral(R"(^[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$)"));
    return number.match(text).hasMatch();
}

QByteArray jsonString(const QString& text) {
    QByteArray out;
    out.reserve(text.size() + 2);
    out += '"';
    for (const char c : text.toUtf8()) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) out += QByteArray("\\u00") + QByteArray::number(int(c), 16).rightJustified(2, '0');
            else out += c;
        }
    }
    out += '"';
    return out;
}

// NaN, Infinity and money's "$1.00" aren't JSON numbers; they stay strings.
bool isJsonNumber(const QString& text) {
    static const QRegularExpression number(QStringLiteral(R"(^-?(0|[1-9]\d*)(\.\d+)?([eE][+-]?\d+)?$)"));
    return number.match(text).hasMatch();
}

QByteArray jsonValue(const QString& value, const ColumnInfo& column) {
    if (value.isNull()) return "null";
    if (column.boolean && (value == u"t" || value == u"f")) return value == u"t" ? "true" : "false";
    if (column.numeric && isJsonNumber(value)) return value.toUtf8();
    if (column.json) return value.trimmed().toUtf8();  // the server already checked it
    return jsonString(value);
}

}  // namespace

// NULL stays a bare empty field, even when every value is quoted, so it's kept apart from "".
QString csvField(const QString& value, const ColumnInfo& column, const CsvStyle& style) {
    if (value.isNull()) return {};
    if (column.boolean && (value == u"t" || value == u"f")) return value == u"t" ? QStringLiteral("true") : QStringLiteral("false");
    QString v = value;
    if (column.numeric && style.decimal != u'.' && plainNumber(v)) v.replace(u'.', style.decimal);
    if (style.quote == CsvStyle::Quote::Never) return v;
    const QChar q = style.quoteChar();
    const bool quote = style.quote != CsvStyle::Quote::IfNeeded || v.isEmpty() || v.contains(style.delimiter) || v.contains(q) ||
                       v.contains(u'\n') || v.contains(u'\r');
    if (!quote) return v;
    v.replace(q, QString(q) + q);
    return q + v + q;
}

QByteArray csvHeader(const QList<ColumnInfo>& columns, const CsvStyle& style) {
    QStringList fields;
    for (const ColumnInfo& column : columns) fields.append(csvField(column.name, {}, style));
    return (fields.join(style.delimiter) + style.lineBreak).toUtf8();
}

QByteArray csvRows(const QList<ColumnInfo>& columns, const QList<Row>& rows, const CsvStyle& style) {
    QString out;
    for (const Row& row : rows) {
        for (int c = 0; c < columns.size(); ++c) {
            if (c) out += style.delimiter;
            out += csvField(row.value(c), columns[c], style);
        }
        out += style.lineBreak;
    }
    return out.toUtf8();
}

QByteArray jsonStart() { return "["; }

QByteArray jsonRows(const QList<ColumnInfo>& columns, const QList<Row>& rows, bool first) {
    QByteArray out;
    for (const Row& row : rows) {
        out += first ? "\n  {" : ",\n  {";
        first = false;
        for (int c = 0; c < columns.size(); ++c) {
            if (c) out += ", ";
            out += jsonString(columns[c].name) + ": " + jsonValue(row.value(c), columns[c]);
        }
        out += '}';
    }
    return out;
}

QByteArray jsonEnd(bool empty) { return empty ? "]\n" : "\n]\n"; }

}  // namespace exportformat

namespace {

constexpr int kInsertBatch = 100;  // rows per INSERT, as the export wizard writes them

// "orders" or "public.orders", each part quoted.
QString quotedTable(const QString& into) {
    const QString name = into.isEmpty() ? QStringLiteral("export") : into;
    if (!name.contains(u'.')) return sqlscript::quoteIdent(name);
    return sqlscript::quoteIdent(name.section(u'.', 0, 0)) + u'.' + sqlscript::quoteIdent(name.section(u'.', 1));
}

}  // namespace

ExportWriter::ExportWriter(const QString& path, ExportRequest::Format format, QList<ColumnInfo> columns)
    : file_(path), format_(format), columns_(std::move(columns)) {}

ExportWriter::ExportWriter(const ExportRequest& r)
    : file_(r.path), format_(r.format), columns_(r.columns), into_(r.into), csv_(r.csv), keep_(r.keep), header_(r.header),
      nullAsEmpty_(r.nullAsEmpty), flatten_(r.flattenLineBreaks), bom_(r.byteOrderMark), encoding_(r.encoding),
      datesAsText_(r.datesAsText), localTime_(r.localTime), zone_(r.zone) {
    if (!keep_.isEmpty()) {
        QList<ColumnInfo> chosen;
        for (int c : std::as_const(keep_)) chosen.append(r.columns.value(c));
        columns_ = chosen;
    }
}

// The rows as written: the chosen columns, line breaks flattened, NULL spelt out.
QList<Row> ExportWriter::kept(const QList<Row>& rows) const {
    if (keep_.isEmpty() && !flatten_ && (nullAsEmpty_ || format_ != ExportRequest::Format::Csv)) return rows;
    QList<Row> out;
    out.reserve(rows.size());
    for (const Row& row : rows) {
        Row r;
        if (keep_.isEmpty()) r = row;
        else
            for (int c : std::as_const(keep_)) r.append(row.value(c));
        for (QString& v : r) {
            if (v.isNull()) {
                if (!nullAsEmpty_ && format_ == ExportRequest::Format::Csv) v = QStringLiteral("NULL");
                continue;
            }
            if (flatten_) {
                v.replace(QLatin1String("\r\n"), QLatin1String(" "));
                v.replace(u'\n', u' ').replace(u'\r', u' ');
            }
        }
        out.append(r);
    }
    return out;
}

ExportWriter::~ExportWriter() = default;

void ExportWriter::cancel() {
    if (book_) book_->cancel();
    else file_.cancelWriting();
}

bool ExportWriter::put(const QByteArray& utf8, QString* error) {
    QByteArray bytes = utf8;
    if (encoder_ && !encoder_->encode(QString::fromUtf8(utf8), bytes, error)) {
        file_.cancelWriting();
        return false;
    }
    if (file_.write(bytes) == bytes.size()) return true;
    if (error) *error = file_.errorString();
    file_.cancelWriting();
    return false;
}

bool ExportWriter::open(QString* error) {
    if (format_ == ExportRequest::Format::Excel) {
        // One sheet named for the table, or the file; more past Excel's row limit.
        book_ = std::make_unique<xlsx::Writer>(file_.fileName());
        book_->setDates({datesAsText_, localTime_, zone_});
        const QString sheet = !into_.isEmpty() ? into_.section(u'.', -1) : QFileInfo(file_.fileName()).completeBaseName();
        return book_->open(error) && book_->beginSheet(sheet, columns_, header_, error);
    }
    if (!file_.open(QIODevice::WriteOnly)) {
        if (error) *error = file_.errorString();
        return false;
    }
    // Another encoding than UTF-8, and the mark that names it, when asked.
    const bool utf8 = encoding_.isEmpty() || encoding_.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0;
    if (!utf8) {
        encoder_ = std::make_unique<encoding::Encoder>();
        if (!encoder_->open(encoding_, error)) return false;
    }
    if (bom_) {
        const QByteArray mark = utf8 ? QByteArray("\xEF\xBB\xBF") : encoder_->byteOrderMark();
        if (file_.write(mark) != mark.size()) {
            if (error) *error = file_.errorString();
            return false;
        }
    }
    switch (format_) {
    case ExportRequest::Format::Csv: return header_ ? put(exportformat::csvHeader(columns_, csv_), error) : true;
    case ExportRequest::Format::Json: return put(exportformat::jsonStart(), error);
    case ExportRequest::Format::Sql:
        return put(QStringLiteral("-- Rows for %1, exported by Rowan\n\n").arg(quotedTable(into_)).toUtf8(), error);
    case ExportRequest::Format::Excel: break;
    }
    return true;
}

bool ExportWriter::write(const QList<Row>& given, QString* error) {
    if (given.isEmpty()) return true;
    const QList<Row> rows = kept(given);
    if (book_) {
        if (!book_->write(rows, error)) return false;
        rows_ += rows.size();
        return true;
    }
    QByteArray bytes;
    switch (format_) {
    case ExportRequest::Format::Csv: bytes = exportformat::csvRows(columns_, rows, csv_); break;
    case ExportRequest::Format::Json: bytes = exportformat::jsonRows(columns_, rows, rows_ == 0); break;
    case ExportRequest::Format::Sql: {
        // Multi-row INSERTs with literals by type, as the export wizard writes them.
        QStringList names;
        for (const ColumnInfo& c : columns_) names.append(sqlscript::quoteIdent(c.name));
        const QString head = QStringLiteral("INSERT INTO %1 (%2) VALUES\n").arg(quotedTable(into_), names.join(QStringLiteral(", ")));
        for (qsizetype start = 0; start < rows.size(); start += kInsertBatch) {
            QStringList tuples;
            for (qsizetype i = start; i < std::min<qsizetype>(rows.size(), start + kInsertBatch); ++i) {
                QStringList values;
                for (int c = 0; c < columns_.size(); ++c) values.append(exportjob::sqlLiteral(columns_[c], rows[i].value(c)));
                tuples.append(QStringLiteral("  (") + values.join(QStringLiteral(", ")) + u')');
            }
            bytes += (head + tuples.join(QStringLiteral(",\n")) + QStringLiteral(";\n")).toUtf8();
        }
        break;
    }
    case ExportRequest::Format::Excel: break;
    }
    if (!put(bytes, error)) return false;
    rows_ += rows.size();
    return true;
}

bool ExportWriter::commit(QString* error) {
    if (book_) return book_->commit(error);
    if (format_ == ExportRequest::Format::Json && !put(exportformat::jsonEnd(rows_ == 0), error)) return false;
    if (file_.commit()) return true;
    if (error) *error = file_.errorString();
    return false;
}

}  // namespace rowan
