#include "tools/ExportJob.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimeZone>

#include <memory>

#include "Export.h"
#include "IDriver.h"
#include "QueryLibrary.h"
#include "SqlScript.h"
#include "tools/Compress.h"
#include "tools/Encoding.h"
#include "tools/Xlsx.h"

namespace rowan::exportjob {

namespace {

constexpr int kInsertBatch = 100;  // rows per INSERT in an SQL file
constexpr qsizetype kFlushBytes = 256 * 1024;

QString tr(const char* text) { return QCoreApplication::translate("Export", text); }

QString quoted(const TableRef& t) { return sqlscript::quoteIdent(t.schema) + u'.' + sqlscript::quoteIdent(t.name); }

// What a file name may not hold on Windows.
QString safeName(QString name) {
    static const QRegularExpression banned(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]"));
    name.replace(banned, QStringLiteral("_"));
    name = name.trimmed();
    while (name.endsWith(u'.')) name.chop(1);
    name = QueryLibrary::notDevice(name);  // nul.csv would go nowhere
    return name.isEmpty() ? QStringLiteral("export") : name;
}

QString expand(const Plan& plan, const Item* item) {
    QString name = plan.pattern.isEmpty() ? defaultPattern(plan.format) : plan.pattern;
    const QDateTime at = plan.at.isValid() ? plan.at : QDateTime::currentDateTime();
    name.replace(QLatin1String("{connection}"), plan.connection)
        .replace(QLatin1String("{database}"), plan.database)
        .replace(QLatin1String("{schema}"), item ? item->table.schema : QString())
        .replace(QLatin1String("{table}"), item ? item->table.name : plan.database)
        .replace(QLatin1String("{tag}"), plan.tag)
        .replace(QLatin1String("{date}"), at.toString(QStringLiteral("yyyy-MM-dd")))
        .replace(QLatin1String("{time}"), at.toString(QStringLiteral("HH-mm-ss")));
    return safeName(name);
}

bool isNumber(const QString& v) {
    static const QRegularExpression number(QStringLiteral(R"(^-?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$)"));
    return number.match(v).hasMatch();
}

// One output file: written beside its name and put in place only when the whole
// export succeeds, so a failed one leaves what was there before.
class Output {
public:
    explicit Output(const QString& path) : file_(path) {}
    bool open(bool gzip, QString* error) {
        if (!file_.open(QIODevice::WriteOnly)) {
            if (error) *error = file_.errorString();
            return false;
        }
        if (gzip) deflater_ = std::make_unique<compress::Deflater>(&file_, compress::Deflater::Kind::Gzip);
        return true;
    }
    bool write(const QByteArray& bytes, QString* error) {
        pending_ += bytes;
        return pending_.size() < kFlushBytes || flush(error);
    }
    bool flush(QString* error) {
        if (pending_.isEmpty()) return true;
        const bool ok = deflater_ ? deflater_->write(pending_, error) : file_.write(pending_) == pending_.size();
        if (!ok && error && error->isEmpty()) *error = file_.errorString();
        pending_.clear();
        return ok;
    }
    bool finish(QString* error) { return flush(error) && (!deflater_ || deflater_->finish(error)); }
    bool commit(QString* error) {
        if (!file_.commit()) {
            if (error) *error = file_.errorString();
            return false;
        }
        return true;
    }
    void cancel() { file_.cancelWriting(); }
    QString path() const { return file_.fileName(); }

private:
    QSaveFile file_;
    std::unique_ptr<compress::Deflater> deflater_;
    QByteArray pending_;
};

}  // namespace

QString defaultPattern(Format format) {
    return format == Format::Sql ? QStringLiteral("{database}") : QStringLiteral("{table}");
}

QString extension(Format format, bool gzip) {
    switch (format) {
    case Format::Csv: return QStringLiteral(".csv");
    case Format::Json: return QStringLiteral(".json");
    case Format::Excel: return QStringLiteral(".xlsx");
    case Format::Sql: return gzip ? QStringLiteral(".sql.gz") : QStringLiteral(".sql");
    }
    return {};
}

QString folderFor(const Plan& plan, const QString& chosen) {
    if (plan.format == Format::Sql || plan.items.size() < 2) return chosen;
    Plan named = plan;
    named.pattern = QStringLiteral("{database} {date} {time}");
    return QDir(chosen).filePath(expand(named, nullptr));
}

QStringList outputs(const Plan& plan) {
    const QString ext = extension(plan.format, plan.gzip);
    if (plan.format == Format::Sql) return {QDir(plan.folder).filePath(expand(plan, nullptr) + ext)};
    QStringList out;
    for (const Item& item : plan.items) {
        // Two items with one name (the same table in two schemas) get the schema too.
        QString name = expand(plan, &item);
        QString path = QDir(plan.folder).filePath(name + ext);
        if (out.contains(path, Qt::CaseInsensitive)) path = QDir(plan.folder).filePath(safeName(item.table.schema + u'.' + name) + ext);
        for (int n = 2; out.contains(path, Qt::CaseInsensitive); ++n) path = QDir(plan.folder).filePath(name + QStringLiteral(" %1").arg(n) + ext);
        out.append(path);
    }
    return out;
}

QByteArray csvRecord(const QList<ColumnInfo>& columns, const Row& row, const CsvOptions& o) {
    QString line;
    for (int i = 0; i < columns.size(); ++i) {
        if (i) line += o.delimiter;
        QString v = row.value(i);
        if (v.isNull()) {
            if (!o.nullAsEmpty) line += QLatin1String("NULL");
            continue;  // bare empty: NULL, kept apart from "" for an empty string
        }
        if (o.flattenLineBreaks) {
            v.replace(QLatin1String("\r\n"), QLatin1String(" "));
            v.replace(u'\n', u' ').replace(u'\r', u' ');
        }
        if (columns[i].numeric && o.decimal != u'.' && isNumber(v)) v.replace(u'.', o.decimal);
        const bool quote = v.isEmpty() || v.contains(o.delimiter) || v.contains(o.quote) || v.contains(u'\n') ||
                           v.contains(u'\r') || (!o.nullAsEmpty && v == u"NULL");
        if (quote) {
            v.replace(o.quote, QString(o.quote) + o.quote);
            line += o.quote + v + o.quote;
        } else {
            line += v;
        }
    }
    line += o.lineBreak;
    return line.toUtf8();
}

QString sqlLiteral(const ColumnInfo& column, const QString& value) {
    if (value.isNull()) return QStringLiteral("NULL");
    if (column.boolean && (value == u"t" || value == u"f")) return value == u"t" ? QStringLiteral("TRUE") : QStringLiteral("FALSE");
    if (column.numeric && isNumber(value)) return value;
    return sqlscript::quoteLiteral(value);
}

QString insertStatement(const TableRef& table, const QList<ColumnInfo>& columns, const QList<Row>& rows) {
    QStringList names, tuples;
    for (const ColumnInfo& c : columns) names.append(sqlscript::quoteIdent(c.name));
    for (const Row& row : rows) {
        QStringList values;
        for (int i = 0; i < columns.size(); ++i) values.append(sqlLiteral(columns[i], row.value(i)));
        tuples.append(QStringLiteral("  (") + values.join(QStringLiteral(", ")) + u')');
    }
    return QStringLiteral("INSERT INTO %1 (%2) VALUES\n%3;\n").arg(quoted(table), names.join(QStringLiteral(", ")), tuples.join(QStringLiteral(",\n")));
}

Result run(IDriver& driver, const Plan& plan, const Progress& progress) {
    QElapsedTimer timer;
    timer.start();
    Result out;
    const QStringList paths = outputs(plan);
    std::vector<std::unique_ptr<Output>> files;
    std::vector<std::unique_ptr<xlsx::Writer>> books;
    encoding::Encoder encoder;
    const bool csv = plan.format == Format::Csv;
    const bool reencode = csv && !encoding::isUtf8(plan.csv.encoding);
    const auto fail = [&](const QString& error, const QString& item) {
        out.error = error;
        out.item = item;
    };
    if (reencode && !encoder.open(plan.csv.encoding, &out.error)) return out;
    // Text out, in the chosen encoding for CSV, else UTF-8.
    const auto bytes = [&](const QString& text, QByteArray& b) {
        if (!reencode) {
            b = text.toUtf8();
            return true;
        }
        QString error;
        if (!encoder.encode(text, b, &error)) {
            out.error = error;
            return false;
        }
        return true;
    };

    QString zone;  // timestamptz's zone for Excel headers, found once
    std::unique_ptr<Output> sql;
    if (plan.format == Format::Sql) {
        sql = std::make_unique<Output>(paths.value(0));
        if (!sql->open(plan.gzip, &out.error)) return out;
        const QString head = QStringLiteral("-- %1 · %2\n-- Exported by Rowan on %3\n\n")
                                 .arg(plan.connection, plan.database, (plan.at.isValid() ? plan.at : QDateTime::currentDateTime()).toString(Qt::ISODate));
        sql->write(head.toUtf8(), &out.error);
    }

    for (int i = 0; i < plan.items.size() && out.error.isEmpty() && !out.cancelled; ++i) {
        const Item& item = plan.items[i];
        const QString label = item.table.schema + u'.' + item.table.name;
        // Its columns, the selection kept in the table's own order.
        const TableDescription described = driver.describeTable(item.table);
        if (!described.error.isEmpty()) {
            fail(described.error, label);
            break;
        }
        QList<ColumnInfo> columns;
        QStringList keys;
        for (const ColumnInfo& c : described.columns) {
            if (c.primaryKey) keys.append(c.name);
            if (item.columns.isEmpty() || item.columns.contains(c.name)) columns.append(c);
        }
        if (columns.isEmpty()) {
            fail(tr("No columns are picked for %1.").arg(item.table.name), label);
            break;
        }
        // The tab's own request when it came from one; only the columns change.
        PageRequest read;
        if (item.read) {
            read = *item.read;
        } else {
            read.keyColumns = keys;
            read.limit = 0;
            if (plan.geometryAsWkt)
                for (const ColumnInfo& c : columns)
                    if (c.typeName.startsWith(QLatin1String("geometry")) || c.typeName.startsWith(QLatin1String("geography")))
                        read.wktColumns.append(c.name);
        }
        read.table = item.table;
        read.columns.clear();
        for (const ColumnInfo& c : columns) read.columns.append(c.name);
        read.wktColumns.removeIf([&](const QString& c) { return !read.columns.contains(c); });

        if (plan.format == Format::Sql) {
            QString text = QStringLiteral("-- %1\n").arg(label);
            const bool view = item.kind != TableInfo::Kind::Table;
            const QString what = item.kind == TableInfo::Kind::MaterializedView ? QStringLiteral("MATERIALIZED VIEW")
                                 : item.kind == TableInfo::Kind::Foreign      ? QStringLiteral("FOREIGN TABLE")
                                 : view                                       ? QStringLiteral("VIEW")
                                                                              : QStringLiteral("TABLE");
            if (item.drop) text += QStringLiteral("DROP %1 IF EXISTS %2;\n").arg(what, quoted(item.table));
            if (item.structure) {
                const TableStructure s = driver.describeStructure(item.table);
                if (!s.error.isEmpty()) {
                    fail(s.error, label);
                    break;
                }
                QString ddl = s.ddl.trimmed();
                if (!ddl.endsWith(u';')) ddl += u';';
                text += ddl + u'\n';
            }
            if (!sql->write((text + u'\n').toUtf8(), &out.error)) break;
            if (item.data) {
                QList<Row> pending;
                QString writeError;
                const QString error = driver.readTable(read, [&](const QList<Row>& rows) {
                    for (const Row& r : rows) {
                        pending.append(r);
                        if (pending.size() == kInsertBatch) {
                            if (!sql->write(insertStatement(item.table, columns, pending).toUtf8(), &writeError)) return false;
                            pending.clear();
                        }
                    }
                    out.rows += rows.size();
                    if (!progress(i, out.rows)) out.cancelled = true;
                    return !out.cancelled;
                });
                if (!writeError.isEmpty()) out.error = writeError;
                else if (!out.cancelled && !error.isEmpty()) fail(error, label);
                if (out.error.isEmpty() && !out.cancelled && !pending.isEmpty() &&
                    !sql->write(insertStatement(item.table, columns, pending).toUtf8(), &out.error))
                    break;
                if (out.error.isEmpty() && !out.cancelled) sql->write("\n", &out.error);
            }
            if (out.error.isEmpty() && !out.cancelled) ++out.items;
            progress(out.items, out.rows);
            continue;
        }

        if (plan.format == Format::Excel) {
            auto book = std::make_unique<xlsx::Writer>(paths[i]);
            // The zone timestamptz columns are shown in, named in their headers.
            if (zone.isEmpty() && !plan.excelDatesAsText &&
                std::any_of(columns.begin(), columns.end(), [](const ColumnInfo& c) {
                    return xlsx::temporalOf(c.typeName) == xlsx::Temporal::TimestampZoned;
                })) {
                zone = plan.localTime ? QString::fromUtf8(QTimeZone::systemTimeZoneId())
                                      : driver.runStatement(QStringLiteral("SHOW TimeZone"), 1).rows.value(0).value(0);
                if (zone.isEmpty()) zone = plan.localTime ? tr("local time") : tr("server time");
            }
            book->setDates({plan.excelDatesAsText, plan.localTime, zone});
            QString error;
            if (!book->open(&error) || !book->beginSheet(item.table.name, columns, plan.csv.header, &error)) {
                fail(error, label);
                break;
            }
            const QString readError = driver.readTable(read, [&](const QList<Row>& rows) {
                if (!book->write(rows, &error)) return false;
                out.rows += rows.size();
                if (!progress(i, out.rows)) out.cancelled = true;
                return !out.cancelled;
            });
            out.truncated += book->truncated();
            books.push_back(std::move(book));
            if (!error.isEmpty()) fail(error, label);
            else if (!out.cancelled && !readError.isEmpty()) fail(readError, label);
            if (out.error.isEmpty() && !out.cancelled) ++out.items;
            continue;
        }

        // CSV and JSON: a file each.
        auto file = std::make_unique<Output>(paths[i]);
        if (!file->open(false, &out.error)) {
            out.item = label;
            break;
        }
        QByteArray b;
        bool first = true;
        if (csv) {
            if (plan.csv.byteOrderMark) {
                encoding::Encoder bom;
                QString ignored;
                if (bom.open(plan.csv.encoding, &ignored)) file->write(bom.byteOrderMark(), &out.error);
            }
            if (plan.csv.header) {
                Row names;
                for (const ColumnInfo& c : columns) names.append(c.name);
                QList<ColumnInfo> text = columns;
                for (ColumnInfo& c : text) c.numeric = false;
                if (!bytes(QString::fromUtf8(csvRecord(text, names, plan.csv)), b) || !file->write(b, &out.error)) {
                    out.item = label;
                    files.push_back(std::move(file));
                    break;
                }
            }
        } else {
            file->write(exportformat::jsonStart(), &out.error);
        }
        QString writeError;
        const QString readError = driver.readTable(read, [&](const QList<Row>& rows) {
            if (csv) {
                QString text;
                for (const Row& r : rows) text += QString::fromUtf8(csvRecord(columns, r, plan.csv));
                if (!bytes(text, b)) return false;
                if (!file->write(b, &writeError)) return false;
            } else {
                if (!file->write(exportformat::jsonRows(columns, rows, first), &writeError)) return false;
                first = first && rows.isEmpty();
            }
            out.rows += rows.size();
            if (!progress(i, out.rows)) out.cancelled = true;
            return !out.cancelled;
        });
        if (!csv && out.error.isEmpty() && writeError.isEmpty()) file->write(exportformat::jsonEnd(first), &writeError);
        if (!writeError.isEmpty()) out.error = writeError;
        else if (out.error.isEmpty() && !out.cancelled && !readError.isEmpty()) out.error = readError;
        if (!out.error.isEmpty()) out.item = label;
        if (out.error.isEmpty() && !out.cancelled && !file->finish(&out.error)) out.item = label;
        files.push_back(std::move(file));
        if (out.error.isEmpty() && !out.cancelled) ++out.items;
        progress(out.items, out.rows);
    }

    // All or nothing: put every file in place, or none.
    const bool ok = out.error.isEmpty() && !out.cancelled;
    if (ok && sql && !sql->finish(&out.error)) out.item.clear();
    if (out.error.isEmpty() && !out.cancelled) {
        for (auto& f : files)
            if (out.error.isEmpty() && f->commit(&out.error)) out.files.append(f->path());
        for (auto& book : books)
            if (out.error.isEmpty() && book->commit(&out.error)) out.files.append(paths.value(int(out.files.size())));
        if (sql && out.error.isEmpty() && sql->commit(&out.error)) out.files.append(sql->path());
    }
    if (!out.error.isEmpty() || out.cancelled) {
        for (auto& f : files) f->cancel();
        for (auto& book : books) book->cancel();
        if (sql) sql->cancel();
        // A file already put in place before a later one failed goes again.
        for (const QString& f : std::as_const(out.files)) QFile::remove(f);
        out.files.clear();
        if (out.cancelled) out.rows = 0;
    }
    out.elapsedMs = int(timer.elapsed());
    return out;
}

}  // namespace rowan::exportjob
