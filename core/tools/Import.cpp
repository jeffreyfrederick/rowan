#include "tools/Import.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>

#include <optional>

#include <rapidjson/error/en.h>
#include <rapidjson/reader.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include "IDriver.h"
#include "SqlScript.h"
#include "tools/Encoding.h"

namespace rowan::import {

namespace {

constexpr qint64 kReadBytes = 64 * 1024;
constexpr int kCopyChunk = 256 * 1024;  // bytes of COPY data sent at a time
constexpr qint64 kIntMax = 2147483647;
constexpr qint64 kIntMin = -2147483648LL;
const QString kStaging = QStringLiteral("rowan_import");

QString tr(const char* text) { return QCoreApplication::translate("Import", text); }

// A file's bytes, its encoding worked out first when it's Auto.
class ByteFile {
public:
    bool open(const QString& path, const QString& encoding, QString* error) {
        file_.setFileName(path);
        if (!file_.open(QIODevice::ReadOnly)) {
            if (error) *error = tr("%1 couldn't be opened: %2").arg(QFileInfo(path).fileName(), file_.errorString());
            return false;
        }
        guessed_ = encoding.isEmpty() || encoding == encoding::kAuto;
        encoding_ = guessed_ ? encoding::detect(file_.peek(kReadBytes), file_.size() <= kReadBytes) : encoding;
        return true;
    }
    QByteArray read() { return file_.read(kReadBytes); }
    bool atEnd() const { return file_.atEnd(); }
    qint64 bytesRead() const { return file_.pos(); }
    qint64 size() const { return file_.size(); }
    QString encoding() const { return encoding_; }
    bool guessed() const { return guessed_; }

private:
    QFile file_;
    QString encoding_;
    bool guessed_ = false;
};

// A file's text in pieces, decoded as it's read; a byte that isn't valid in the
// encoding stops it with error().
class TextReader {
public:
    bool open(const QString& path, const QString& encoding, QString* error) {
        if (!file_.open(path, encoding, error) || !decoder_.open(file_.encoding(), error)) return false;
        decoder_.setGuessed(file_.guessed());
        return true;
    }
    // The next piece of text; false at the end or on an error.
    bool read(QString& out) {
        if (pos_ < buffer_.size()) {
            out = buffer_.mid(pos_);
            pos_ = buffer_.size();
            return true;
        }
        return next(out);
    }
    bool fill() {
        while (pos_ >= buffer_.size()) {
            if (!next(buffer_)) return false;
            pos_ = 0;
        }
        return true;
    }
    QChar take() { return buffer_[pos_++]; }
    // What's read and not yet taken: the first piece, for a look before parsing.
    QString lookahead() { return fill() ? buffer_.mid(pos_) : QString(); }
    QChar peek() { return fill() ? buffer_[pos_] : QChar(); }
    bool atEnd() { return !fill(); }
    qint64 bytesRead() const { return file_.bytesRead(); }
    qint64 size() const { return file_.size(); }
    QString encoding() const { return file_.encoding(); }
    QString error() const { return error_; }

private:
    bool next(QString& out) {
        while (error_.isEmpty() && !flushed_) {
            const bool last = file_.atEnd();
            const QByteArray bytes = last ? QByteArray() : file_.read();
            if (!decoder_.decode(bytes, out, last, &error_)) return false;
            flushed_ = last;
            if (!out.isEmpty()) return true;
        }
        return false;
    }

    ByteFile file_;
    encoding::Decoder decoder_;
    QString buffer_;
    qsizetype pos_ = 0;
    bool flushed_ = false;
    QString error_;
};

QStringList numbered(int count) {
    QStringList out;
    for (int i = 1; i <= count; ++i) out.append(QStringLiteral("column%1").arg(i));
    return out;
}

// RFC 4180, with the wizard's delimiter and quote; line breaks inside quotes are kept.
class CsvSource : public Source {
public:
    bool open(const QString& path, const CsvOptions& options, const QString& encoding, QString* error) {
        options_ = options;
        if (!text_.open(path, encoding, error)) return false;
        if (options_.delimiter.isNull()) options_.delimiter = sniffDelimiter(text_.lookahead(), options_.quote);
        Row first;
        if (!readRow(first)) return true;
        if (options_.header) {
            for (int i = 0; i < first.size(); ++i)
                columns_.append(first[i].trimmed().isEmpty() ? QStringLiteral("column%1").arg(i + 1) : first[i].trimmed());
        } else {
            columns_ = numbered(int(first.size()));
            pending_ = first;
            hasPending_ = true;
        }
        return true;
    }
    QStringList columns() const override { return columns_; }
    bool next(Row& row) override {
        if (hasPending_) {
            row = pending_;
            hasPending_ = false;
            return true;
        }
        return readRow(row);
    }
    QString error() const override { return !error_.isEmpty() ? error_ : text_.error(); }
    QString encoding() const override { return text_.encoding(); }
    qint64 bytesRead() const override { return text_.bytesRead(); }
    qint64 size() const override { return text_.size(); }
    qint64 line() const override { return rowLine_; }
    QChar delimiter() const { return options_.delimiter; }

private:
    bool readRow(Row& row) {
        row.clear();
        rowLine_ = line_;
        QString field;
        bool quoted = false;
        bool inQuotes = false;
        qint64 quoteLine = 0;
        const auto push = [&] {
            row.append(quoted ? (field.isNull() ? QStringLiteral("") : field) : (field.isEmpty() ? QString() : field));
            field = QString();
            quoted = false;
        };
        while (true) {
            if (text_.atEnd()) {
                if (!text_.error().isEmpty()) return false;
                // A quote never closed would swallow the rest of the file: say so.
                if (inQuotes) {
                    error_ = tr("The quote opened on line %1 is never closed.").arg(quoteLine);
                    return false;
                }
                if (row.isEmpty() && field.isEmpty() && !quoted) return false;
                push();
                return true;
            }
            const QChar c = text_.take();
            if (inQuotes) {
                if (c == u'\n') ++line_;
                if (c == options_.quote) {
                    if (text_.peek() == options_.quote) {
                        text_.take();
                        field += c;
                    } else {
                        inQuotes = false;
                    }
                } else {
                    field += c;
                }
            } else if (c == options_.quote && field.isEmpty() && !quoted) {
                inQuotes = true;
                quoted = true;
                quoteLine = line_;
            } else if (c == options_.delimiter) {
                push();
            } else if (c == u'\n' || c == u'\r') {
                if (c == u'\r' && text_.peek() == u'\n') text_.take();
                ++line_;
                if (row.isEmpty() && field.isEmpty() && !quoted) {  // a blank line
                    rowLine_ = line_;
                    continue;
                }
                push();
                return true;
            } else {
                field += c;
            }
        }
    }

    CsvOptions options_;
    TextReader text_;
    QStringList columns_;
    Row pending_;
    bool hasPending_ = false;
    qint64 line_ = 1;
    qint64 rowLine_ = 1;
    QString error_;
};

// --- JSON ---------------------------------------------------------------------

// UTF-8 for RapidJSON, a piece at a time: straight from the file when it's UTF-8,
// else decoded and turned into UTF-8. Counts lines for error messages.
class JsonStream {
public:
    using Ch = char;

    bool open(const QString& path, const QString& encoding, QString* error) {
        if (!bytes_.open(path, encoding, error)) return false;
        raw_ = encoding::isUtf8(bytes_.encoding());
        if (raw_) return true;
        if (!decoder_.open(bytes_.encoding(), error)) return false;
        decoder_.setGuessed(bytes_.guessed());
        return true;
    }
    Ch Peek() { return fill() ? buffer_[pos_] : '\0'; }
    Ch Take() {
        if (!fill()) return '\0';
        const Ch c = buffer_[pos_++];
        ++tell_;
        if (c == '\n') {
            ++line_;
            column_ = 0;
        } else {
            ++column_;
        }
        return c;
    }
    size_t Tell() const { return tell_; }
    // Writing in place isn't used.
    Ch* PutBegin() { return nullptr; }
    void Put(Ch) {}
    void Flush() {}
    size_t PutEnd(Ch*) { return 0; }

    qint64 line() const { return line_; }
    qint64 column() const { return column_ + 1; }
    qint64 bytesRead() const { return bytes_.bytesRead(); }
    qint64 size() const { return bytes_.size(); }
    QString encoding() const { return bytes_.encoding(); }
    QString error() const { return error_; }

private:
    bool fill() {
        while (pos_ >= buffer_.size()) {
            if (!error_.isEmpty() || flushed_) return false;
            const bool last = bytes_.atEnd();
            const QByteArray piece = last ? QByteArray() : bytes_.read();
            flushed_ = last;
            if (raw_) {
                buffer_ = piece;
                // A byte-order mark marks the encoding; it isn't JSON.
                if (!started_ && buffer_.startsWith("\xEF\xBB\xBF")) buffer_.remove(0, 3);
            } else {
                QString text;
                if (!decoder_.decode(piece, text, last, &error_)) return false;
                buffer_ = text.toUtf8();
            }
            started_ = started_ || !buffer_.isEmpty();
            pos_ = 0;
            // The parser reads NUL as the end; valid JSON never holds a raw one.
            if (buffer_.contains('\0')) {
                error_ = tr("This isn't valid JSON: it holds a NUL byte.");
                buffer_.clear();
                return false;
            }
        }
        return true;
    }

    ByteFile bytes_;
    encoding::Decoder decoder_;
    bool raw_ = false;
    bool started_ = false;
    bool flushed_ = false;
    QByteArray buffer_;
    qsizetype pos_ = 0;
    size_t tell_ = 0;
    qint64 line_ = 1;
    qint64 column_ = 0;
    QString error_;
};

// Numbers stay the text they were written as, so 64-bit ids and long decimals
// arrive exactly; the file is checked to be valid UTF-8 as it's read.
constexpr unsigned kJsonFlags = rapidjson::kParseIterativeFlag | rapidjson::kParseNumbersAsStringsFlag |
                                rapidjson::kParseValidateEncodingFlag | rapidjson::kParseStopWhenDoneFlag;

// Where the records are: the elements of a top-level array; each top-level value
// (JSON Lines); the elements of a top-level object's member that holds an array of
// objects ({"data": [...]}); or one top-level object on its own.
enum class Shape { Unknown, Array, Lines, Wrapper, Single };

// One container level as the parser walks the file.
struct Frame {
    bool array = false;
    int members = 0;  // keys seen so far, in an object
};

// The walk over the file, calling the handler's events in order. Shared by both
// passes: the first finds the shape and the keys, the second reads the records.
template <typename Handler>
QString walk(JsonStream& stream, Handler& handler, const std::function<bool()>& more) {
    rapidjson::Reader reader;
    while (true) {
        rapidjson::SkipWhitespace(stream);
        if (stream.Peek() == '\0') break;
        reader.IterativeParseInit();
        while (!reader.IterativeParseComplete()) {
            if (!reader.IterativeParseNext<kJsonFlags>(stream, handler)) {
                if (!stream.error().isEmpty()) return stream.error();
                if (handler.stopped) return {};
                return tr("This isn't valid JSON: %1 (line %2, column %3)")
                    .arg(QString::fromUtf8(rapidjson::GetParseError_En(reader.GetParseErrorCode())))
                    .arg(stream.line())
                    .arg(stream.column());
            }
            if (!more()) return {};
        }
    }
    return stream.error();
}

// Pass one: the shape, and every key in the order it's first written.
struct ScanHandler : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, ScanHandler> {
    QList<Frame> stack;
    int tops = 0;
    bool topArray = false, topObject = false;
    int wrapper = -1;              // the top object's member holding an array of objects
    bool wrapperDecided = false;
    int width = 0;                 // the widest array record, for column1, column2…
    bool scalars = false;          // records that are plain values
    QStringList arrayKeys, selfKeys, wrapperKeys;
    QHash<QString, bool> seenArray, seenSelf, seenWrapper;
    bool stopped = false;

    void add(QStringList& keys, QHash<QString, bool>& seen, const QString& key) {
        if (seen.contains(key)) return;
        seen.insert(key, true);
        keys.append(key);
    }
    // A value is starting where the stack says.
    void value(bool container, bool isArray) {
        const int d = int(stack.size());
        if (d == 0) {
            ++tops;
            topArray = isArray;
            topObject = container && !isArray;
        } else if (d == 1 && stack[0].array) {
            if (!container) scalars = true;
        } else if (d == 2 && !stack[0].array && stack[1].array && !wrapperDecided && stack[1].members == 0) {
            // The first element of one of the top object's arrays: objects make it the records.
            if (container && !isArray) wrapper = stack[0].members - 1;
            wrapperDecided = wrapper >= 0;
        }
        if (d >= 1 && stack.back().array) ++stack.back().members;  // elements counted as members
        if (d == 2 && stack[0].array && stack[1].array) width = std::max(width, stack[1].members);
    }
    bool Null() { return value(false, false), true; }
    bool Bool(bool) { return value(false, false), true; }
    bool RawNumber(const char*, rapidjson::SizeType, bool) { return value(false, false), true; }
    bool String(const char*, rapidjson::SizeType, bool) { return value(false, false), true; }
    bool StartObject() {
        value(true, false);
        stack.append({false, 0});
        return true;
    }
    bool Key(const char* s, rapidjson::SizeType n, bool) {
        const QString key = QString::fromUtf8(s, n);
        ++stack.back().members;
        const int d = int(stack.size());
        if (d == 1) add(selfKeys, seenSelf, key);
        else if (d == 2 && stack[0].array) add(arrayKeys, seenArray, key);
        else if (d == 3 && !stack[0].array && stack[1].array && stack[0].members - 1 == wrapper) add(wrapperKeys, seenWrapper, key);
        return true;
    }
    bool EndObject(rapidjson::SizeType) {
        stack.removeLast();
        return true;
    }
    bool StartArray() {
        value(true, true);
        stack.append({true, 0});
        return true;
    }
    bool EndArray(rapidjson::SizeType) {
        stack.removeLast();
        return true;
    }
};

// Pass two: one record at a time, values as text; nested values as compact JSON.
struct RowHandler : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, RowHandler> {
    Shape shape = Shape::Unknown;
    int wrapper = -1;
    QHash<QString, int> columnOf;
    int columnCount = 0;

    QList<Frame> stack;
    int recordDepth = -1;  // the stack size inside the record being read; -1 when outside one
    bool recordIsArray = false;
    int column = -1;       // where the next value goes
    Row row;
    bool ready = false;    // a record is complete
    bool stopped = false;
    // A nested value being written out whole.
    rapidjson::StringBuffer nested;
    rapidjson::Writer<rapidjson::StringBuffer> writer{nested};
    int nestedDepth = 0;

    bool startsRecord() const {
        const int d = int(stack.size());
        switch (shape) {
        case Shape::Array: return d == 1 && stack[0].array;
        case Shape::Lines:
        case Shape::Single: return d == 0;
        case Shape::Wrapper: return d == 2 && !stack[0].array && stack[1].array && stack[0].members - 1 == wrapper;
        case Shape::Unknown: break;
        }
        return false;
    }
    void put(const QString& text) {
        if (column >= 0 && column < row.size()) row[column] = text;
    }
    // A plain value: the record itself, a field of one, or part of a nested value.
    template <typename Write>
    bool scalar(const QString& text, Write write) {
        if (nestedDepth > 0) return write();
        if (recordDepth < 0) {
            if (startsRecord()) {  // a record that's just a value
                row = Row(columnCount);
                column = 0;
                put(text);
                ready = true;
            }
            countElement();
            return true;
        }
        if (recordIsArray) column = stack.back().members;
        put(text);
        countElement();
        return true;
    }
    void countElement() {
        if (!stack.isEmpty() && stack.back().array) ++stack.back().members;
    }
    template <typename Write>
    bool open(bool isArray, Write write) {
        if (nestedDepth > 0) {
            ++nestedDepth;
            return write();
        }
        if (recordDepth >= 0 && int(stack.size()) == recordDepth) {
            // A field holding an object or array: kept as JSON text.
            if (recordIsArray) column = stack.back().members;
            nested.Clear();
            writer.Reset(nested);
            nestedDepth = 1;
            return write();
        }
        if (recordDepth < 0 && startsRecord()) {
            row = Row(columnCount);
            recordIsArray = isArray;
            column = -1;
            stack.append({isArray, 0});
            recordDepth = int(stack.size());
            return true;
        }
        stack.append({isArray, 0});
        return true;
    }
    template <typename Write>
    bool close(Write write) {
        if (nestedDepth > 0) {
            const bool ok = write();
            if (--nestedDepth == 0) {
                put(QString::fromUtf8(nested.GetString(), qsizetype(nested.GetSize())));
                countElement();
            }
            return ok;
        }
        if (recordDepth >= 0 && int(stack.size()) == recordDepth) {
            stack.removeLast();
            recordDepth = -1;
            countElement();
            ready = true;
            return true;
        }
        stack.removeLast();
        countElement();
        return true;
    }

    bool Null() { return scalar(QString(), [&] { return writer.Null(); }); }
    bool Bool(bool b) { return scalar(b ? QStringLiteral("true") : QStringLiteral("false"), [&] { return writer.Bool(b); }); }
    bool RawNumber(const char* s, rapidjson::SizeType n, bool copy) {
        // RawValue, not RawNumber, which Writer quotes as if it were a string.
        (void)copy;
        return scalar(QString::fromLatin1(s, n), [&] { return writer.RawValue(s, n, rapidjson::kNumberType); });
    }
    bool String(const char* s, rapidjson::SizeType n, bool copy) {
        return scalar(QString::fromUtf8(s, n), [&] { return writer.String(s, n, copy); });
    }
    bool StartObject() { return open(false, [&] { return writer.StartObject(); }); }
    bool StartArray() { return open(true, [&] { return writer.StartArray(); }); }
    bool EndObject(rapidjson::SizeType n) { return close([&] { return writer.EndObject(n); }); }
    bool EndArray(rapidjson::SizeType n) { return close([&] { return writer.EndArray(n); }); }
    bool Key(const char* s, rapidjson::SizeType n, bool copy) {
        if (nestedDepth > 0) return writer.Key(s, n, copy);
        ++stack.back().members;
        if (recordDepth >= 0 && int(stack.size()) == recordDepth) column = columnOf.value(QString::fromUtf8(s, n), -1);
        return true;
    }
};

class JsonSource : public Source {
public:
    bool open(const QString& path, const QString& encoding, QString* error) {
        path_ = path;
        encoding_ = encoding;
        // Pass one, over the whole file: the shape and every key.
        JsonStream scan;
        if (!scan.open(path, encoding, error)) return false;
        ScanHandler found;
        if (const QString e = walk(scan, found, [] { return true; }); !e.isEmpty()) {
            if (error) *error = e;
            return false;
        }
        resolved_ = scan.encoding();
        if (found.tops > 1) {
            handler_.shape = Shape::Lines;
            columns_ = found.selfKeys;
        } else if (found.topArray) {
            handler_.shape = Shape::Array;
            columns_ = !found.arrayKeys.isEmpty() ? found.arrayKeys : found.width > 0 ? numbered(found.width) : QStringList{QStringLiteral("value")};
        } else if (found.topObject && found.wrapper >= 0) {
            handler_.shape = Shape::Wrapper;
            handler_.wrapper = found.wrapper;
            columns_ = found.wrapperKeys;
        } else if (found.topObject) {
            handler_.shape = Shape::Single;
            columns_ = found.selfKeys;
        } else if (found.tops == 0) {
            columns_ = {};
        } else {
            if (error) *error = tr("This JSON is a single value, not records to import.");
            return false;
        }
        if (columns_.isEmpty() && found.tops > 0 && (found.width > 0 || found.scalars)) columns_ = numbered(std::max(found.width, 1));
        for (int i = 0; i < columns_.size(); ++i) handler_.columnOf.insert(columns_[i], i);
        handler_.columnCount = int(columns_.size());
        // Pass two starts: records as they come.
        return stream_.open(path, resolved_, error);
    }
    QStringList columns() const override { return columns_; }
    bool next(Row& row) override {
        if (done_) return false;
        handler_.ready = false;
        handler_.stopped = false;
        // Parse token by token until a record is complete.
        while (!handler_.ready) {
            if (!parsing_) {
                rapidjson::SkipWhitespace(stream_);
                if (stream_.Peek() == '\0') {
                    done_ = true;
                    error_ = stream_.error();
                    return false;
                }
                reader_.IterativeParseInit();
                parsing_ = true;
            }
            if (reader_.IterativeParseComplete()) {
                parsing_ = false;
                continue;
            }
            if (!reader_.IterativeParseNext<kJsonFlags>(stream_, handler_)) {
                done_ = true;
                error_ = !stream_.error().isEmpty() ? stream_.error()
                                                    : tr("This isn't valid JSON: %1 (line %2, column %3)")
                                                          .arg(QString::fromUtf8(rapidjson::GetParseError_En(reader_.GetParseErrorCode())))
                                                          .arg(stream_.line())
                                                          .arg(stream_.column());
                return false;
            }
        }
        row = handler_.row;
        return true;
    }
    QString error() const override { return error_; }
    QString encoding() const override { return resolved_; }
    qint64 bytesRead() const override { return stream_.bytesRead(); }
    qint64 size() const override { return stream_.size(); }

private:
    QString path_, encoding_, resolved_;
    QStringList columns_;
    JsonStream stream_;
    rapidjson::Reader reader_;
    RowHandler handler_;
    bool parsing_ = false;
    bool done_ = false;
    QString error_;
};

}  // namespace

namespace {

bool all(const QList<QString>& values, const std::function<bool(const QString&)>& test) {
    bool any = false;
    for (const QString& v : values) {
        if (v.isNull() || v.trimmed().isEmpty()) continue;
        if (!test(v.trimmed())) return false;
        any = true;
    }
    return any;
}

QString quoted(const TableRef& table) { return sqlscript::quoteIdent(table.schema) + u'.' + sqlscript::quoteIdent(table.name); }

QString extraFieldsText(qint64 line, int fields, int columns) {
    return tr("Line %1 has %2 fields, more than the %3 columns. Turn on Ignore extra fields to leave them out, "
              "or fix the file.").arg(line).arg(fields).arg(columns);
}

// Whether a value goes into a column of this type as Postgres reads it; for the
// types a guess from the first rows can get wrong. Others are left to the server.
bool fitsType(const QString& value, const QString& type) {
    static const QRegularExpression integer(QStringLiteral(R"(^\s*[+-]?\d+\s*$)"));
    static const QRegularExpression number(
        QStringLiteral(R"(^\s*([+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?|[+-]?(NaN|Infinity|inf))\s*$)"), QRegularExpression::CaseInsensitiveOption);
    static const QStringList booleans = {"t", "f", "true", "false", "y", "n", "yes", "no", "on", "off", "1", "0"};
    if (value.isNull()) return true;
    if (type == u"integer" || type == u"bigint" || type == u"smallint") {
        if (!integer.match(value).hasMatch()) return false;
        bool ok = false;
        const qint64 n = value.trimmed().toLongLong(&ok);
        return ok && (type == u"bigint" || (n >= kIntMin && n <= kIntMax));
    }
    if (type == u"numeric") return number.match(value).hasMatch();
    if (type == u"boolean") return booleans.contains(value.trimmed().toLower());
    return true;
}

QString columnList(const Plan& plan) {
    QStringList names;
    for (const Target& t : plan.columns) names.append(sqlscript::quoteIdent(t.column));
    return names.join(QStringLiteral(", "));
}

// pg_dump's COPY … FROM stdin; its data follows on the next line, up to \.
bool isCopyFromStdin(const QString& statement) {
    static const QRegularExpression copy(QStringLiteral(R"(^COPY\s.+\sFROM\s+stdin\b)"),
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    return copy.match(statement).hasMatch();
}

}  // namespace

QString defaultEncoding() { return encoding::kAuto; }

QChar sniffDelimiter(const QString& text, QChar quote) {
    constexpr int kSampleLines = 20;
    static const QList<QChar> candidates = {u',', u';', u'\t', u'|'};
    // Each candidate's count on each line, outside quotes.
    QList<QList<int>> counts(candidates.size());
    QList<int> line(candidates.size(), 0);
    bool inQuotes = false;
    bool any = false;
    bool decimalOnly = true;  // every comma sits between digits, as in 3,50
    int lines = 0;
    const auto endLine = [&] {
        if (any)
            for (int i = 0; i < candidates.size(); ++i) counts[i].append(line[i]);
        line.fill(0);
        any = false;
        ++lines;
    };
    for (qsizetype i = 0; i < text.size() && lines < kSampleLines; ++i) {
        const QChar c = text[i];
        if (c == quote) inQuotes = !inQuotes;
        if (inQuotes) continue;
        if (c == u'\n') {
            endLine();
            continue;
        }
        if (c == u'\r') continue;
        any = true;
        if (const qsizetype at = candidates.indexOf(c); at >= 0) ++line[at];
        if (c == u',' && !(i > 0 && text[i - 1].isDigit() && i + 1 < text.size() && text[i + 1].isDigit())) decimalOnly = false;
    }
    if (any && lines < kSampleLines && text.size() < kReadBytes) endLine();  // the last line, when the sample is the whole file
    // The best splits the most lines the same number of ways, then into the most fields.
    int best = -1, bestSame = 0, bestCount = 0;
    for (int i = 0; i < candidates.size(); ++i) {
        if (counts[i].isEmpty() || counts[i].first() == 0) continue;
        const int first = counts[i].first();
        const int same = int(std::count(counts[i].begin(), counts[i].end(), first));
        if (same > bestSame || (same == bestSame && first > bestCount)) {
            best = i;
            bestSame = same;
            bestCount = first;
        }
    }
    // Commas that are all decimal marks lose to another candidate that splits every line alike.
    if (best == 0 && decimalOnly)
        for (int i = 1; i < candidates.size(); ++i)
            if (!counts[i].isEmpty() && counts[i].first() > 0 && std::count(counts[i].begin(), counts[i].end(), counts[i].first()) == counts[i].size())
                return candidates[i];
    return best < 0 ? QChar(u',') : candidates[best];
}

QString checkJson(const QString& path, const QString& encoding) {
    JsonStream stream;
    QString error;
    if (!stream.open(path, encoding, &error)) return error;
    constexpr unsigned kOneDocument = kJsonFlags & ~unsigned(rapidjson::kParseStopWhenDoneFlag);
    rapidjson::Reader reader;
    rapidjson::BaseReaderHandler<> any;
    reader.IterativeParseInit();
    while (!reader.IterativeParseComplete())
        if (!reader.IterativeParseNext<kOneDocument>(stream, any))
            return !stream.error().isEmpty() ? stream.error()
                                             : QString::fromUtf8(rapidjson::GetParseError_En(reader.GetParseErrorCode()));
    return stream.error();
}

std::unique_ptr<Source> open(Kind kind, const QString& path, const CsvOptions& csv, const QString& encoding, QString* error) {
    if (kind == Kind::Json) {
        auto source = std::make_unique<JsonSource>();
        if (!source->open(path, encoding, error)) return nullptr;
        return source;
    }
    auto source = std::make_unique<CsvSource>();
    if (!source->open(path, csv, encoding, error)) return nullptr;
    return source;
}

Preview preview(Kind kind, const QString& path, const CsvOptions& csv, const QString& encoding) {
    Preview out;
    if (kind == Kind::Sql) {
        TextReader text;
        if (!text.open(path, encoding, &out.error)) return out;
        out.encoding = text.encoding();
        QString piece;
        while (out.text.size() < kPreviewChars && text.read(piece)) out.text += piece;
        out.text.truncate(kPreviewChars);
        if (out.text.size() < kPreviewChars) out.error = text.error();
        return out;
    }
    std::unique_ptr<Source> source = open(kind, path, csv, encoding, &out.error);
    if (!source) return out;
    out.columns = source->columns();
    out.encoding = source->encoding();
    if (kind == Kind::Csv) out.delimiter = static_cast<CsvSource*>(source.get())->delimiter();
    Row row;
    while (out.rows.size() < kPreviewRows && source->next(row)) {
        if (kind == Kind::Csv && out.extraFields.isEmpty() && row.size() > out.columns.size())
            out.extraFields = extraFieldsText(source->line(), int(row.size()), int(out.columns.size()));
        out.rows.append(row);
    }
    out.error = source->error();
    return out;
}

QString detectType(const QList<QString>& values) {
    static const QRegularExpression integer(QStringLiteral(R"(^[+-]?\d+$)"));
    static const QRegularExpression number(QStringLiteral(R"(^[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$)"));
    static const QRegularExpression date(QStringLiteral(R"(^\d{4}-\d{2}-\d{2}$)"));
    static const QRegularExpression stamp(QStringLiteral(R"(^\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}(:\d{2}(\.\d+)?)?$)"));
    static const QRegularExpression zoned(QStringLiteral(R"(^\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}(:?\d{2})?)$)"));
    if (all(values, [](const QString& v) { return integer.match(v).hasMatch(); })) {
        const bool small = all(values, [](const QString& v) {
            bool ok = false;
            const qint64 n = v.toLongLong(&ok);
            return ok && n >= kIntMin && n <= kIntMax;
        });
        return small ? QStringLiteral("integer") : QStringLiteral("bigint");
    }
    if (all(values, [](const QString& v) { return number.match(v).hasMatch(); })) return QStringLiteral("numeric");
    if (all(values, [](const QString& v) {
            const QString l = v.toLower();
            return l == u"true" || l == u"false" || l == u"t" || l == u"f";
        }))
        return QStringLiteral("boolean");
    if (all(values, [](const QString& v) { return date.match(v).hasMatch(); })) return QStringLiteral("date");
    if (all(values, [](const QString& v) { return stamp.match(v).hasMatch(); })) return QStringLiteral("timestamp");
    if (all(values, [](const QString& v) { return zoned.match(v).hasMatch(); })) return QStringLiteral("timestamptz");
    return QStringLiteral("text");
}

QStringList typeChoices() {
    return {QStringLiteral("text"), QStringLiteral("integer"), QStringLiteral("bigint"), QStringLiteral("numeric"),
            QStringLiteral("boolean"), QStringLiteral("date"), QStringLiteral("timestamp"), QStringLiteral("timestamptz"),
            QStringLiteral("jsonb"), QStringLiteral("uuid")};
}

QList<int> match(const QStringList& fileColumns, const QStringList& tableColumns, Match how, bool ignoreCase) {
    QList<int> out(fileColumns.size(), -1);
    QList<bool> taken(tableColumns.size(), false);
    const Qt::CaseSensitivity cs = ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
    if (how != Match::Order) {
        for (int i = 0; i < fileColumns.size(); ++i)
            for (int j = 0; j < tableColumns.size(); ++j)
                if (!taken[j] && fileColumns[i].trimmed().compare(tableColumns[j], cs) == 0) {
                    out[i] = j;
                    taken[j] = true;
                    break;
                }
    }
    if (how != Match::Name) {
        // By position, for whatever names didn't settle.
        for (int i = 0; i < fileColumns.size() && i < tableColumns.size(); ++i)
            if (out[i] < 0 && !taken[i]) {
                out[i] = i;
                taken[i] = true;
            }
    }
    return out;
}

QString createSql(const Plan& plan) {
    QStringList columns;
    for (const Target& t : plan.columns)
        columns.append(sqlscript::quoteIdent(t.column) + u' ' + (t.type.isEmpty() ? QStringLiteral("text") : t.type));
    return QStringLiteral("CREATE TABLE %1 (%2)").arg(quoted(plan.table), columns.join(QStringLiteral(", ")));
}

QString stagingSql(const Plan& plan) {
    return QStringLiteral("CREATE TEMP TABLE %1 ON COMMIT DROP AS SELECT %2 FROM %3 WITH NO DATA")
        .arg(sqlscript::quoteIdent(kStaging), columnList(plan), quoted(plan.table));
}

QString copySql(const Plan& plan) {
    const QString into = plan.option == InsertOption::UpdateOnDuplicate ? sqlscript::quoteIdent(kStaging) : quoted(plan.table);
    return QStringLiteral("COPY %1 (%2) FROM STDIN (FORMAT csv)").arg(into, columnList(plan));
}

QString mergeSql(const Plan& plan) {
    QStringList keys, updates;
    for (const QString& k : plan.key) keys.append(sqlscript::quoteIdent(k));
    for (const Target& t : plan.columns)
        if (!plan.key.contains(t.column))
            updates.append(QStringLiteral("%1 = EXCLUDED.%1").arg(sqlscript::quoteIdent(t.column)));
    const QString action = updates.isEmpty() ? QStringLiteral("NOTHING") : QStringLiteral("UPDATE SET ") + updates.join(QStringLiteral(", "));
    return QStringLiteral("INSERT INTO %1 (%2) SELECT %2 FROM %3 ON CONFLICT (%4) DO %5")
        .arg(quoted(plan.table), columnList(plan), sqlscript::quoteIdent(kStaging), keys.join(QStringLiteral(", ")), action);
}

QByteArray csvRecord(const Row& values) {
    QByteArray out;
    for (int i = 0; i < values.size(); ++i) {
        if (i) out += ',';
        if (values[i].isNull()) continue;  // NULL
        QByteArray v = values[i].toUtf8();
        v.replace('"', "\"\"");
        out += '"' + v + '"';
    }
    out += '\n';
    return out;
}

QString tableNameFor(const QString& path) {
    QString name = QFileInfo(path).completeBaseName().toLower();
    if (name.endsWith(QLatin1String(".csv")) || name.endsWith(QLatin1String(".json"))) name = QFileInfo(name).completeBaseName();
    static const QRegularExpression other(QStringLiteral("[^a-z0-9_]+"));
    name.replace(other, QStringLiteral("_"));
    while (name.contains(QLatin1String("__"))) name.replace(QLatin1String("__"), QLatin1String("_"));
    name = name.trimmed();
    if (name.startsWith(u'_')) name.remove(0, 1);
    if (name.endsWith(u'_')) name.chop(1);
    if (name.isEmpty()) name = QStringLiteral("imported");
    if (name[0].isDigit()) name.prepend(QStringLiteral("t_"));
    return name;
}

namespace {

Result runRows(IDriver& driver, const Request& request, const Progress& progress) {
    Result out;
    std::unique_ptr<Source> source = open(request.kind, request.path, request.csv, request.encoding, &out.error);
    if (!source) return out;
    const Plan& plan = request.plan;
    const bool csv = request.kind == Kind::Csv;
    const int width = int(source->columns().size());
    // A new table's types came from the first rows; a later value that doesn't fit
    // would fail the whole import, so the file is checked first and the rows named.
    if (plan.create) {
        constexpr int kShownBad = 5;
        QStringList bad;
        Row row;
        qint64 seen = 0;
        while (bad.size() < kShownBad && source->next(row)) {
            if (csv && !request.csv.ignoreExtraFields && row.size() > width) {
                out.error = extraFieldsText(source->line(), int(row.size()), width);
                return out;
            }
            for (const Target& t : plan.columns) {
                const QString value = t.source >= 0 && t.source < row.size() ? row[t.source] : QString();
                if (fitsType(value, t.type)) continue;
                const QString where = source->line() > 0 ? tr("Line %1").arg(source->line()) : tr("Row %1").arg(seen + 1);
                bad.append(tr("%1: %2 in %3 isn't %4.").arg(where, value.left(40), t.column, t.type));
                break;
            }
            if (++seen % 10000 == 0 && !progress(0, source->bytesRead(), source->size())) {
                out.cancelled = true;
                return out;
            }
        }
        if (!source->error().isEmpty()) {
            out.error = source->error();
            return out;
        }
        if (!bad.isEmpty()) {
            out.error = bad.join(u'\n') + u'\n' +
                        tr("The types were guessed from the first rows. Pick text (or a wider type) for those columns, or fix the file.");
            return out;
        }
        source = open(request.kind, request.path, request.csv, request.encoding, &out.error);  // from the top for the import
        if (!source) return out;
    }
    const auto step = [&](const QString& sql) {
        if (!out.error.isEmpty()) return false;
        const QString e = driver.execute(sql);
        if (!e.isEmpty()) {
            out.error = e;
            out.statement = sql;
        }
        return e.isEmpty();
    };
    step(QStringLiteral("BEGIN"));
    if (plan.create) step(createSql(plan));
    if (plan.option == InsertOption::UpdateOnDuplicate) step(stagingSql(plan));
    if (out.error.isEmpty()) {
        Row row, values;
        QString stopped;
        const QString copy = copySql(plan);
        const QString e = driver.copyIn(copy, [&](QByteArray& chunk) {
            while (chunk.size() < kCopyChunk && source->next(row)) {
                if (csv && !request.csv.ignoreExtraFields && row.size() > width) {
                    stopped = extraFieldsText(source->line(), int(row.size()), width);
                    return -1;
                }
                values.clear();
                for (const Target& t : plan.columns) values.append(t.source >= 0 && t.source < row.size() ? row[t.source] : QString());
                chunk += csvRecord(values);
                ++out.rows;
            }
            if (!source->error().isEmpty()) {
                stopped = source->error();
                return -1;
            }
            if (!progress(out.rows, source->bytesRead(), source->size())) {
                out.cancelled = true;
                return -1;
            }
            return chunk.isEmpty() ? 0 : 1;
        });
        if (!stopped.isEmpty()) out.error = stopped;
        else if (!out.cancelled && !e.isEmpty()) {
            out.error = e;
            out.statement = copy;
        }
    }
    if (plan.option == InsertOption::UpdateOnDuplicate && !out.cancelled) step(mergeSql(plan));
    if (out.error.isEmpty() && !out.cancelled) step(QStringLiteral("COMMIT"));
    if (!out.error.isEmpty() || out.cancelled) {
        driver.execute(QStringLiteral("ROLLBACK"));
        if (out.cancelled) out.rows = 0;
    }
    return out;
}

// Where a psql backslash command starts at or after from, when only blank lines and
// -- comments come before it; -1 when a statement does.
qsizetype metaCommandAt(const QString& text, qsizetype from) {
    qsizetype at = from;
    while (at < text.size()) {
        if (text[at].isSpace()) {
            ++at;
        } else if (text[at] == u'-' && at + 1 < text.size() && text[at + 1] == u'-') {
            const qsizetype end = text.indexOf(u'\n', at);
            if (end < 0) return -1;
            at = end + 1;
        } else {
            return text[at] == u'\\' && (at == 0 || text[at - 1] == u'\n') ? at : -1;
        }
    }
    return -1;
}

// What \connect asks for, as psql reads [dbname [username [host [port]]]] or a
// connection string; an empty part, or -, keeps the current one.
struct ConnectTarget {
    QString database;
    QString user;
    bool server = false;  // a host, port or URI: maybe another server
};
ConnectTarget connectTarget(const QStringList& args) {
    ConnectTarget out;
    QStringList positional;
    for (const QString& arg : args)
        if (!arg.startsWith(QLatin1String("-reuse-previous"))) positional.append(arg == u"-" ? QString() : arg);
    const QString first = positional.value(0);
    if (first.startsWith(QLatin1String("postgres://")) || first.startsWith(QLatin1String("postgresql://"))) {
        out.server = true;
    } else if (first.contains(u'=')) {
        static const QRegularExpression pair(QStringLiteral(R"re((\w+)\s*=\s*('((?:[^'\\]|\\.)*)'|(\S+)))re"));
        for (auto it = pair.globalMatch(first); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            QString value = m.captured(3).isNull() ? m.captured(4) : m.captured(3);
            value.replace(QStringLiteral("\\'"), QStringLiteral("'")).replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
            if (m.captured(1) == u"dbname") out.database = value;
            else if (m.captured(1) == u"user") out.user = value;
            else out.server = true;
        }
    } else {
        out.database = first;
        out.user = positional.value(1);
        out.server = !positional.value(2).isEmpty() || !positional.value(3).isEmpty();
    }
    return out;
}

// One of psql's backslash commands, as psql would take it. Dumps carry a few:
// \restrict and \unrestrict (pg_dump 17.6 and later), \connect (pg_dumpall, and
// pg_dump --create), \set ON_ERROR_STOP. What only prints or sets psql's own state
// is skipped; what would need psql itself stops the import and says so.
QString runMetaCommand(IDriver& driver, const QString& line) {
    // Words as psql splits them: quotes keep spaces in, and "" or '' is one quote.
    QStringList words;
    QString word;
    QChar quote;
    bool any = false;
    bool several = false;
    for (qsizetype i = 1; i < line.size(); ++i) {
        const QChar ch = line[i];
        if (!quote.isNull()) {
            if (ch == quote && i + 1 < line.size() && line[i + 1] == quote) {
                word += ch;
                ++i;
            } else if (ch == quote) {
                quote = QChar();
            } else {
                word += ch;
            }
        } else if (ch == u'"' || ch == u'\'') {
            quote = ch;
            any = true;
        } else if (ch == u'\\') {
            several = true;
            break;
        } else if (ch.isSpace()) {
            if (any || !word.isEmpty()) words.append(word);
            word.clear();
            any = false;
        } else {
            word += ch;
        }
    }
    if (any || !word.isEmpty()) words.append(word);
    const QString command = words.value(0);
    const QStringList args = words.mid(1);
    static const QStringList skipped = {
        "restrict", "unrestrict",               // guard psql against a dump's own content
        "set", "unset", "pset", "timing",        // psql's variables and display; imports always stop on an error
        "echo", "qecho", "warn", "encoding",     // output, and the file's encoding is already read
    };
    // psql starts another command at an unquoted backslash; one line, one command here.
    if (several)
        return tr("The dump has more than one psql command on a line, which an import can't run. "
                  "Put each on its own line, or restore the file with psql.");
    if (skipped.contains(command)) return {};
    if (command == u"connect" || command == u"c") {
        const ConnectTarget target = connectTarget(args);
        const QueryResult current = driver.runStatement(QStringLiteral("SELECT current_database(), current_user"), 1);
        const Row here = current.rows.value(0);
        if (target.server || (!target.user.isEmpty() && target.user != here.value(1)))
            return tr("The dump connects as another user or to another server (\\connect). An import runs on this "
                      "connection only; restore the file with psql.");
        if (target.database.isEmpty() || target.database == here.value(0)) return {};  // already here
        return tr("The dump switches to the database %1 (\\connect). An import runs in this database only; "
                  "import a pg_dumpall file one database at a time, or restore it with psql.")
            .arg(target.database);
    }
    return tr("The dump uses psql's \\%1, which an import can't run. Remove that line, or restore the file with psql.")
        .arg(command);
}

// The dump in pieces: complete statements run as they're found; a COPY's data
// goes straight to the server; a statement that may be cut off waits for more.
Result runSql(IDriver& driver, const Request& request, const Progress& progress) {
    Result out;
    TextReader text;
    if (!text.open(request.path, request.encoding, &out.error)) return out;
    QString buffer;
    bool eof = false;
    const auto more = [&] {
        QString piece;
        if (text.read(piece)) {
            buffer += piece;
            return true;
        }
        eof = true;
        if (!text.error().isEmpty() && out.error.isEmpty()) out.error = text.error();
        return false;
    };
    const auto fail = [&](const QString& error, const QString& sql) {
        out.error = error;
        out.statement = sql;
    };
    if (request.oneTransaction) {
        const QString e = driver.execute(QStringLiteral("BEGIN"));
        if (!e.isEmpty()) fail(e, QStringLiteral("BEGIN"));
    }
    more();
    while (out.error.isEmpty() && !out.cancelled) {
        // A backslash command is a line of its own, run (or skipped) before what follows.
        if (const qsizetype meta = metaCommandAt(buffer, 0); meta >= 0) {
            qsizetype end = buffer.indexOf(u'\n', meta);
            while (end < 0 && more()) end = buffer.indexOf(u'\n', meta);
            const QString line = buffer.mid(meta, (end < 0 ? buffer.size() : end) - meta).trimmed();
            const QString e = runMetaCommand(driver, line);
            if (!e.isEmpty()) {
                fail(e, line);
                break;
            }
            buffer.remove(0, end < 0 ? buffer.size() : end + 1);
            continue;
        }
        const QList<SqlStatement> statements = sqlscript::split(buffer);
        qsizetype consumed = 0;
        bool copied = false;
        for (int i = 0; i < statements.size() && out.error.isEmpty(); ++i) {
            const SqlStatement& s = statements[i];
            const qsizetype after = s.offset + s.text.size();
            if (const qsizetype meta = metaCommandAt(buffer, consumed); meta >= 0 && meta < after) {
                copied = true;  // the command first, then split what follows it again
                break;
            }
            qsizetype semicolon = after;
            while (semicolon < buffer.size() && buffer[semicolon].isSpace()) ++semicolon;
            const bool terminated = semicolon < buffer.size() && buffer[semicolon] == u';';
            const bool copy = isCopyFromStdin(s.text);
            if (!(i < statements.size() - 1 || eof || (copy && terminated))) break;  // may be cut off
            if (!copy) {
                const QString e = driver.execute(s.text);
                if (!e.isEmpty()) {
                    fail(e, s.text);
                    break;
                }
                ++out.statements;
                consumed = terminated ? semicolon + 1 : after;
                if (!progress(out.statements, text.bytesRead(), text.size())) out.cancelled = true;
                if (out.cancelled) break;
                continue;
            }
            // COPY: its data starts on the next line and ends at a line holding \.
            qsizetype data = buffer.indexOf(u'\n', semicolon);
            while (data < 0 && more()) data = buffer.indexOf(u'\n', semicolon);
            data = data < 0 ? buffer.size() : data + 1;
            bool finished = false;
            qsizetype resume = data;
            const QString e = driver.copyIn(s.text, [&](QByteArray& chunk) {
                if (finished) return 0;
                while (true) {
                    // The end marker, alone on its line.
                    qsizetype end = -1;
                    for (qsizetype from = data; (from = buffer.indexOf(QStringLiteral("\\."), from)) >= 0; from += 2) {
                        const bool lineStart = from == data || buffer[from - 1] == u'\n';
                        const qsizetype next = from + 2;
                        const bool lineEnd = next >= buffer.size() ? eof : buffer[next] == u'\n' || buffer[next] == u'\r';
                        if (lineStart && lineEnd) {
                            end = from;
                            break;
                        }
                    }
                    if (end >= 0) {
                        chunk = buffer.mid(data, end - data).toUtf8();
                        qsizetype past = buffer.indexOf(u'\n', end);
                        resume = past < 0 ? buffer.size() : past + 1;
                        finished = true;
                        return chunk.isEmpty() ? 0 : 1;
                    }
                    // Whole lines so far; a partial one waits, so a marker is never split.
                    const qsizetype lastLine = buffer.lastIndexOf(u'\n');
                    if (lastLine >= data && lastLine + 1 - data >= kCopyChunk) {
                        chunk = buffer.mid(data, lastLine + 1 - data).toUtf8();
                        buffer.remove(0, lastLine + 1);
                        data = 0;
                        if (!progress(out.statements, text.bytesRead(), text.size())) {
                            out.cancelled = true;
                            return -1;
                        }
                        return 1;
                    }
                    if (!more()) {
                        if (lastLine >= data) {
                            chunk = buffer.mid(data, lastLine + 1 - data).toUtf8();
                            buffer.remove(0, lastLine + 1);
                            data = 0;
                            return 1;
                        }
                        return -1;  // no \. before the end of the file
                    }
                }
            });
            if (out.cancelled) break;
            if (!e.isEmpty() || !finished) {
                fail(e.isEmpty() ? QCoreApplication::translate("Import", "The file ends inside COPY data, before its \\. line.") : e, s.text);
                break;
            }
            ++out.statements;
            consumed = resume;
            copied = true;
            break;  // what follows was split before the data was known: split again
        }
        if (!out.error.isEmpty() || out.cancelled) break;
        buffer.remove(0, consumed);
        if (copied) continue;
        if (eof) break;
        if (!more() && sqlscript::split(buffer).isEmpty()) break;
    }
    if (request.oneTransaction) {
        if (out.error.isEmpty() && !out.cancelled) {
            const QString e = driver.execute(QStringLiteral("COMMIT"));
            if (!e.isEmpty()) fail(e, QStringLiteral("COMMIT"));
        } else {
            driver.execute(QStringLiteral("ROLLBACK"));
        }
    }
    // A dump sets search_path and the like for the whole session; the next run on
    // this connection starts clean.
    driver.execute(QStringLiteral("RESET ALL"));
    return out;
}

}  // namespace

Result run(IDriver& driver, const Request& request, const Progress& progress) {
    QElapsedTimer timer;
    timer.start();
    Result out = request.kind == Kind::Sql ? runSql(driver, request, progress) : runRows(driver, request, progress);
    out.elapsedMs = int(timer.elapsed());
    return out;
}

}  // namespace rowan::import
