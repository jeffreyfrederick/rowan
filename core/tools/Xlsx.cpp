#include "tools/Xlsx.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTimeZone>

#include "tools/Compress.h"

namespace rowan::xlsx {

namespace {

constexpr int kSheetNameMax = 31;
constexpr quint32 kZip64Marker = 0xFFFFFFFF;
constexpr quint16 kUtf8Names = 0x0800;      // general purpose flag: names are UTF-8
constexpr quint16 kDeflated = 8;
constexpr quint16 kVersion = 20;            // 2.0: deflate
constexpr quint16 kVersionZip64 = 45;       // 4.5: ZIP64
constexpr int kMaxExactDigits = 15;         // what an Excel number holds without rounding
constexpr int kSecondsPerDay = 86400;
constexpr int kSerialDigits = 17;           // every digit a double holds
// Cell styles, as cellXfs lists them in styles.xml.
enum Style { Plain = 0, Header = 1, DateStyle = 2, StampStyle = 3, StampMsStyle = 4, TimeStyle = 5, TimeMsStyle = 6 };
// Column widths for dates, in Excel's characters, so none shows as ####.
constexpr double kDateWidth = 12;
constexpr double kStampWidth = 24;          // room for milliseconds
constexpr double kTimeWidth = 14;
const QString kMain = QStringLiteral("http://schemas.openxmlformats.org/spreadsheetml/2006/main");
const QString kRelations = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
const QString kPackage = QStringLiteral("http://schemas.openxmlformats.org/package/2006/relationships");
const QString kXmlHead = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n");

QString tr(const char* text) { return QCoreApplication::translate("Xlsx", text); }

QString escaped(const QString& text) {
    QString out = text;
    out.replace(u'&', QLatin1String("&amp;")).replace(u'<', QLatin1String("&lt;")).replace(u'>', QLatin1String("&gt;"))
        .replace(u'"', QLatin1String("&quot;"));
    return out;
}

// Little-endian numbers, as zip wants them.
void put16(QByteArray& b, quint16 v) {
    b.append(char(v & 0xFF)).append(char(v >> 8));
}
void put32(QByteArray& b, quint32 v) {
    for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xFF));
}
void put64(QByteArray& b, quint64 v) {
    for (int i = 0; i < 8; ++i) b.append(char((v >> (8 * i)) & 0xFF));
}

// One file in the zip, for the directory at its end.
struct Entry {
    QByteArray name;
    quint32 crc = 0;
    quint64 size = 0;
    quint64 compressed = 0;
    quint64 offset = 0;
    bool zip64() const { return size >= kZip64Marker || compressed >= kZip64Marker || offset >= kZip64Marker; }
};

struct DosTime {
    quint16 time = 0;
    quint16 date = 0;
};

DosTime dosTime(const QDateTime& at) {
    const QDate d = at.date();
    const QTime t = at.time();
    constexpr int kDosEpoch = 1980;
    return {quint16((t.hour() << 11) | (t.minute() << 5) | (t.second() / 2)),
            quint16(((d.year() - kDosEpoch) << 9) | (d.month() << 5) | d.day())};
}

bool isExactNumber(const QString& v) {
    static const QRegularExpression number(QStringLiteral(R"(^-?(\d+)(\.(\d+))?([eE][+-]?\d+)?$)"));
    const QRegularExpressionMatch m = number.match(v);
    if (!m.hasMatch()) return false;
    QString digits = m.captured(1) + m.captured(3);
    while (digits.size() > 1 && digits.startsWith(u'0')) digits.remove(0, 1);
    return digits.size() <= kMaxExactDigits;
}

}  // namespace

QString sheetName(const QString& name, int part) {
    QString clean = name;
    static const QRegularExpression banned(QStringLiteral(R"([\[\]:*?/\\])"));
    clean.replace(banned, QStringLiteral("_"));
    if (clean.startsWith(u'\'')) clean[0] = u'_';
    const QString suffix = part > 1 ? QStringLiteral(" (%1)").arg(part) : QString();
    clean = clean.left(kSheetNameMax - int(suffix.size())) + suffix;
    return clean.trimmed().isEmpty() ? QStringLiteral("Sheet%1").arg(part) : clean;
}

Temporal temporalOf(const QString& typeName) {
    const QString t = typeName.toLower();
    if (t == u"date") return Temporal::Date;
    if (t.startsWith(QLatin1String("timestamp")))
        return t.contains(QLatin1String("with time zone")) ? Temporal::TimestampZoned : Temporal::Timestamp;
    // timetz has a zone but no date to place it on; Excel can't hold that, so it stays text.
    if (t.startsWith(QLatin1String("time")) && !t.contains(QLatin1String("with time zone"))) return Temporal::Time;
    return Temporal::None;
}

std::optional<double> serial(Temporal kind, const QString& value, bool localTime, bool* fraction) {
    static const QRegularExpression time(QStringLiteral(R"(^(\d\d):(\d\d):(\d\d)(\.\d+)?$)"));
    // ISO, as Postgres writes with DateStyle ISO. A BC date, infinity or a year past
    // 9999 doesn't match, and stays text.
    static const QRegularExpression stamp(
        QStringLiteral(R"(^(\d{4})-(\d\d)-(\d\d)(?: (\d\d):(\d\d):(\d\d)(\.\d+)?)?(([+-])(\d\d)(?::(\d\d))?(?::(\d\d))?)?$)"));
    if (fraction) *fraction = false;
    if (kind == Temporal::None) return std::nullopt;
    if (kind == Temporal::Time) {
        const QRegularExpressionMatch m = time.match(value);
        if (!m.hasMatch()) return std::nullopt;
        const double seconds = m.captured(1).toInt() * 3600 + m.captured(2).toInt() * 60 + m.captured(3).toInt() + m.captured(4).toDouble();
        if (fraction) *fraction = !m.captured(4).isEmpty();
        return seconds / kSecondsPerDay;
    }
    const QRegularExpressionMatch m = stamp.match(value);
    if (!m.hasMatch()) return std::nullopt;
    QDate date(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
    QTime clock(m.captured(4).toInt(), m.captured(5).toInt(), m.captured(6).toInt());
    if (!date.isValid() || !clock.isValid()) return std::nullopt;
    const double extra = m.captured(7).toDouble();
    // timestamptz in this computer's zone, when that's how the grid shows it.
    if (kind == Temporal::TimestampZoned && localTime && !m.captured(8).isEmpty()) {
        int offset = m.captured(10).toInt() * 3600 + m.captured(11).toInt() * 60 + m.captured(12).toInt();
        if (m.captured(9) == u"-") offset = -offset;
        const QDateTime local = QDateTime(date, clock, QTimeZone::fromSecondsAheadOfUtc(offset)).toLocalTime();
        date = local.date();
        clock = local.time();
    }
    // Excel counts a 29 February 1900 that never was, so its serials only line up
    // from 1 March 1900; earlier dates go in as text rather than a day off.
    if (date < QDate(1900, 3, 1) || date > QDate(9999, 12, 31)) return std::nullopt;
    if (fraction) *fraction = !m.captured(7).isEmpty();
    const double seconds = clock.msecsSinceStartOfDay() / 1000.0 + extra;
    return double(QDate(1899, 12, 30).daysTo(date)) + seconds / kSecondsPerDay;
}

QString cellText(const QString& value) {
    QString out;
    out.reserve(value.size());
    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar c = value[i];
        const char16_t u = c.unicode();
        // A literal _xHHHH_ would be read back as an escape: escape its underscore.
        if (u == u'_' && i + 6 < value.size() && value[i + 1] == u'x' && value[i + 6] == u'_') {
            bool hex = true;
            for (int k = 2; k < 6; ++k) hex = hex && isxdigit(value[i + k].toLatin1());
            if (hex) {
                out += QLatin1String("_x005F_");
                continue;
            }
        }
        const bool surrogate = c.isSurrogate() &&
                               !(c.isHighSurrogate() && i + 1 < value.size() && value[i + 1].isLowSurrogate()) &&
                               !(c.isLowSurrogate() && i > 0 && value[i - 1].isHighSurrogate());
        if ((u < 0x20 && u != 0x09 && u != 0x0A && u != 0x0D) || u == 0xFFFE || u == 0xFFFF || surrogate) {
            out += QStringLiteral("_x%1_").arg(int(u), 4, 16, QLatin1Char('0')).toUpper().replace(QLatin1String("_X"), QLatin1String("_x"));
            continue;
        }
        switch (u) {
        case u'&': out += QLatin1String("&amp;"); break;
        case u'<': out += QLatin1String("&lt;"); break;
        case u'>': out += QLatin1String("&gt;"); break;
        default: out += c;
        }
    }
    return out;
}

Writer::Writer(const QString& path) : file_(path) {}
Writer::~Writer() { cancel(); }

bool Writer::open(QString* error) {
    if (!file_.open(QIODevice::WriteOnly)) {
        if (error) *error = file_.errorString();
        return false;
    }
    return true;
}

QByteArray Writer::headerRow() const {
    QString xml = QStringLiteral("<row>");
    for (int i = 0; i < columns_.size(); ++i) {
        // A timestamptz column says which zone its times are in.
        QString name = columns_[i].name;
        if (kinds_.value(i) == Temporal::TimestampZoned && !dates_.asText && !dates_.zone.isEmpty())
            name += QStringLiteral(" (%1)").arg(dates_.zone);
        xml += QStringLiteral("<c t=\"inlineStr\" s=\"1\"><is><t xml:space=\"preserve\">%1</t></is></c>").arg(cellText(name));
    }
    xml += QStringLiteral("</row>");
    return xml.toUtf8();
}

bool Writer::beginSheet(const QString& name, const QList<ColumnInfo>& columns, bool header, QString* error) {
    if (deflater_ && !endPart(error)) return false;
    base_ = name;
    columns_ = columns;
    kinds_.clear();
    for (const ColumnInfo& c : columns) kinds_.append(dates_.asText ? Temporal::None : temporalOf(c.typeName));
    header_ = header;
    part_ = 0;
    return startPart(error);
}

bool Writer::startPart(QString* error) {
    Sheet sheet;
    sheet.name = sheetName(base_, ++part_);
    // Two tables can share a name across schemas; Excel wants every sheet name once.
    QString unique = sheet.name;
    for (int n = 2; std::any_of(sheets_.begin(), sheets_.end(), [&](const Sheet& s) { return s.name.compare(unique, Qt::CaseInsensitive) == 0; }); ++n)
        unique = sheetName(base_ + QStringLiteral(" %1").arg(n), part_);
    sheet.name = unique;
    sheet.file = std::make_unique<QTemporaryFile>(QDir::temp().filePath(QStringLiteral("rowan-sheet-XXXXXX")));
    if (!sheet.file->open()) {
        if (error) *error = sheet.file->errorString();
        return false;
    }
    sheets_.push_back(std::move(sheet));
    deflater_ = std::make_unique<compress::Deflater>(sheets_.back().file.get(), compress::Deflater::Kind::Raw);
    rowsInSheet_ = 0;
    QString start = kXmlHead + QStringLiteral("<worksheet xmlns=\"%1\"><sheetViews><sheetView workbookViewId=\"0\">").arg(kMain);
    // The header row stays put while scrolling.
    if (header_) start += QStringLiteral("<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>");
    start += QStringLiteral("</sheetView></sheetViews>") + columnsXml() + QStringLiteral("<sheetData>");
    if (!put(start, error)) return false;
    if (header_) {
        if (!deflater_->write(headerRow(), error)) return false;
        ++rowsInSheet_;
    }
    return true;
}

// Date columns wide enough to show their values; Excel shows #### otherwise.
QString Writer::columnsXml() const {
    QString cols;
    for (int i = 0; i < kinds_.size(); ++i) {
        double width = 0;
        switch (kinds_[i]) {
        case Temporal::Date: width = kDateWidth; break;
        case Temporal::Timestamp:
        case Temporal::TimestampZoned: width = kStampWidth; break;
        case Temporal::Time: width = kTimeWidth; break;
        case Temporal::None: break;
        }
        if (width > 0) cols += QStringLiteral("<col min=\"%1\" max=\"%1\" width=\"%2\" customWidth=\"1\"/>").arg(i + 1).arg(width);
    }
    return cols.isEmpty() ? QString() : QStringLiteral("<cols>") + cols + QStringLiteral("</cols>");
}

bool Writer::endPart(QString* error) {
    if (!put(QStringLiteral("</sheetData></worksheet>"), error) || !deflater_->finish(error)) return false;
    Sheet& sheet = sheets_.back();
    sheet.crc = deflater_->crc();
    sheet.size = deflater_->bytesIn();
    sheet.compressed = deflater_->bytesOut();
    deflater_.reset();
    return true;
}

bool Writer::put(const QString& xml, QString* error) { return deflater_->write(xml.toUtf8(), error); }

bool Writer::write(const QList<Row>& rows, QString* error) {
    QString xml;
    for (const Row& row : rows) {
        if (rowsInSheet_ >= limit_) {
            // Past Excel's limit: the rest on the next sheet, "orders (2)".
            if (!put(xml, error) || !endPart(error) || !startPart(error)) return false;
            xml.clear();
        }
        xml += QStringLiteral("<row>");
        for (int c = 0; c < columns_.size(); ++c) {
            QString v = row.value(c);
            if (v.isNull()) {
                xml += QStringLiteral("<c/>");
                continue;
            }
            const ColumnInfo& column = columns_[c];
            const Temporal kind = kinds_.value(c);
            bool fraction = false;
            const std::optional<double> date = serial(kind, v, dates_.localTime, &fraction);
            if (date) {
                const int style = kind == Temporal::Date ? DateStyle
                                  : kind == Temporal::Time ? (fraction ? TimeMsStyle : TimeStyle)
                                                           : (fraction ? StampMsStyle : StampStyle);
                xml += QStringLiteral("<c s=\"%1\"><v>%2</v></c>").arg(style).arg(QString::number(*date, 'g', kSerialDigits));
            } else if (column.boolean && (v == u"t" || v == u"f" || v == u"true" || v == u"false")) {
                xml += QStringLiteral("<c t=\"b\"><v>%1</v></c>").arg(v.startsWith(u't') ? 1 : 0);
            } else if (column.numeric && isExactNumber(v)) {
                xml += QStringLiteral("<c><v>%1</v></c>").arg(v);
            } else {
                if (v.size() > kMaxCellChars) {
                    v.truncate(kMaxCellChars);
                    ++truncated_;
                }
                xml += QStringLiteral("<c t=\"inlineStr\"><is><t xml:space=\"preserve\">%1</t></is></c>").arg(cellText(v));
            }
        }
        xml += QStringLiteral("</row>");
        ++rowsInSheet_;
        ++rows_;
    }
    return put(xml, error);
}

bool Writer::commit(QString* error) {
    if (deflater_ && !endPart(error)) return false;
    const DosTime stamp = dosTime(QDateTime::currentDateTime());
    QList<Entry> entries;
    quint64 offset = 0;
    const auto fail = [&](const QString& why) {
        if (error) *error = why.isEmpty() ? file_.errorString() : why;
        return false;
    };
    const auto writeRaw = [&](const QByteArray& b) {
        if (file_.write(b) != b.size()) return false;
        offset += quint64(b.size());
        return true;
    };
    const auto localHeader = [&](const Entry& e) {
        QByteArray h;
        const bool big = e.size >= kZip64Marker || e.compressed >= kZip64Marker;
        put32(h, 0x04034b50);
        put16(h, big ? kVersionZip64 : kVersion);
        put16(h, kUtf8Names);
        put16(h, kDeflated);
        put16(h, stamp.time);
        put16(h, stamp.date);
        put32(h, e.crc);
        put32(h, big ? kZip64Marker : quint32(e.compressed));
        put32(h, big ? kZip64Marker : quint32(e.size));
        put16(h, quint16(e.name.size()));
        put16(h, big ? 20 : 0);
        h += e.name;
        if (big) {
            put16(h, 0x0001);
            put16(h, 16);
            put64(h, e.size);
            put64(h, e.compressed);
        }
        return h;
    };
    // A small part, compressed here.
    const auto addPart = [&](const QString& name, const QString& xml) {
        QBuffer packed;
        packed.open(QIODevice::WriteOnly);
        compress::Deflater d(&packed, compress::Deflater::Kind::Raw);
        QString why;
        if (!d.write(xml.toUtf8(), &why) || !d.finish(&why)) return fail(why);
        Entry e{name.toUtf8(), d.crc(), d.bytesIn(), d.bytesOut(), offset};
        if (!writeRaw(localHeader(e)) || !writeRaw(packed.data())) return fail({});
        entries.append(e);
        return true;
    };

    QString types = kXmlHead + QStringLiteral("<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                                              "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                                              "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                                              "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
                                              "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>");
    QString sheetsXml, relations;
    for (int i = 0; i < int(sheets_.size()); ++i) {
        types += QStringLiteral("<Override PartName=\"/xl/worksheets/sheet%1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>").arg(i + 1);
        sheetsXml += QStringLiteral("<sheet name=\"%1\" sheetId=\"%2\" r:id=\"rId%2\"/>").arg(escaped(sheets_[i].name)).arg(i + 1);
        relations += QStringLiteral("<Relationship Id=\"rId%1\" Type=\"%2/worksheet\" Target=\"worksheets/sheet%1.xml\"/>").arg(i + 1).arg(kRelations);
    }
    types += QStringLiteral("</Types>");
    relations += QStringLiteral("<Relationship Id=\"rId%1\" Type=\"%2/styles\" Target=\"styles.xml\"/>").arg(sheets_.size() + 1).arg(kRelations);
    const QString workbook = kXmlHead + QStringLiteral("<workbook xmlns=\"%1\" xmlns:r=\"%2\"><sheets>%3</sheets></workbook>").arg(kMain, kRelations, sheetsXml);
    const QString workbookRelations = kXmlHead + QStringLiteral("<Relationships xmlns=\"%1\">%2</Relationships>").arg(kPackage, relations);
    const QString rootRelations = kXmlHead + QStringLiteral("<Relationships xmlns=\"%1\"><Relationship Id=\"rId1\" Type=\"%2/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>").arg(kPackage, kRelations);
    // Two fonts: the usual, and bold for the header row.
    const QString styles = kXmlHead + QStringLiteral(
        "<styleSheet xmlns=\"%1\"><numFmts count=\"5\"><numFmt numFmtId=\"164\" formatCode=\"yyyy-mm-dd\"/>"
        "<numFmt numFmtId=\"165\" formatCode=\"yyyy-mm-dd hh:mm:ss\"/><numFmt numFmtId=\"166\" formatCode=\"yyyy-mm-dd hh:mm:ss.000\"/>"
        "<numFmt numFmtId=\"167\" formatCode=\"hh:mm:ss\"/><numFmt numFmtId=\"168\" formatCode=\"hh:mm:ss.000\"/></numFmts>"
        "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font>"
        "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
        "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
        "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
        "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
        "<cellXfs count=\"7\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/>"
        "<xf numFmtId=\"164\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"165\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"166\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"167\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"168\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/></cellXfs>"
        "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>").arg(kMain);

    if (!addPart(QStringLiteral("[Content_Types].xml"), types) || !addPart(QStringLiteral("_rels/.rels"), rootRelations) ||
        !addPart(QStringLiteral("xl/workbook.xml"), workbook) || !addPart(QStringLiteral("xl/_rels/workbook.xml.rels"), workbookRelations) ||
        !addPart(QStringLiteral("xl/styles.xml"), styles))
        return false;
    // The sheets, copied in from their temp files.
    for (int i = 0; i < int(sheets_.size()); ++i) {
        Sheet& s = sheets_[i];
        Entry e{QStringLiteral("xl/worksheets/sheet%1.xml").arg(i + 1).toUtf8(), s.crc, s.size, s.compressed, offset};
        if (!writeRaw(localHeader(e))) return fail({});
        s.file->seek(0);
        constexpr qint64 kCopy = 1 << 20;
        while (!s.file->atEnd())
            if (!writeRaw(s.file->read(kCopy))) return fail({});
        entries.append(e);
        s.file.reset();
    }

    // The central directory, then its end record (ZIP64 when anything is too big).
    const quint64 directory = offset;
    bool big = entries.size() >= 0xFFFF;
    QByteArray dir;
    for (const Entry& e : entries) {
        const bool z = e.zip64();
        big = big || z;
        QByteArray extra;
        if (z) {
            QByteArray values;
            if (e.size >= kZip64Marker) put64(values, e.size);
            if (e.compressed >= kZip64Marker) put64(values, e.compressed);
            if (e.offset >= kZip64Marker) put64(values, e.offset);
            put16(extra, 0x0001);
            put16(extra, quint16(values.size()));
            extra += values;
        }
        put32(dir, 0x02014b50);
        put16(dir, z ? kVersionZip64 : kVersion);
        put16(dir, z ? kVersionZip64 : kVersion);
        put16(dir, kUtf8Names);
        put16(dir, kDeflated);
        put16(dir, stamp.time);
        put16(dir, stamp.date);
        put32(dir, e.crc);
        put32(dir, e.compressed >= kZip64Marker ? kZip64Marker : quint32(e.compressed));
        put32(dir, e.size >= kZip64Marker ? kZip64Marker : quint32(e.size));
        put16(dir, quint16(e.name.size()));
        put16(dir, quint16(extra.size()));
        put16(dir, 0);  // comment
        put16(dir, 0);  // disk
        put16(dir, 0);  // internal attributes
        put32(dir, 0);  // external attributes
        put32(dir, e.offset >= kZip64Marker ? kZip64Marker : quint32(e.offset));
        dir += e.name + extra;
    }
    if (!writeRaw(dir)) return fail({});
    const quint64 directorySize = quint64(dir.size());
    big = big || directory >= kZip64Marker || directorySize >= kZip64Marker;
    QByteArray end;
    if (big) {
        const quint64 record = offset;
        put32(end, 0x06064b50);
        put64(end, 44);
        put16(end, kVersionZip64);
        put16(end, kVersionZip64);
        put32(end, 0);
        put32(end, 0);
        put64(end, quint64(entries.size()));
        put64(end, quint64(entries.size()));
        put64(end, directorySize);
        put64(end, directory);
        put32(end, 0x07064b50);
        put32(end, 0);
        put64(end, record);
        put32(end, 1);
    }
    put32(end, 0x06054b50);
    put16(end, 0);
    put16(end, 0);
    put16(end, big ? 0xFFFF : quint16(entries.size()));
    put16(end, big ? 0xFFFF : quint16(entries.size()));
    put32(end, big ? kZip64Marker : quint32(directorySize));
    put32(end, big ? kZip64Marker : quint32(directory));
    put16(end, 0);
    if (!writeRaw(end)) return fail({});
    if (!file_.commit()) return fail({});
    return true;
}

void Writer::cancel() {
    deflater_.reset();
    sheets_.clear();
    if (file_.isOpen()) file_.cancelWriting();
}

}  // namespace rowan::xlsx
