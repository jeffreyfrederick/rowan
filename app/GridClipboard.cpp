#include "GridClipboard.h"

#include <QAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QHeaderView>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMap>
#include <QSet>
#include <QTableView>
#include <QtCore/qnumeric.h>

#include <algorithm>

#include "Export.h"
#include "GeneralOptions.h"
#include "TableGridModel.h"

namespace gridclipboard {
namespace {

QString cellText(const QModelIndex& index) {
    if (index.data(TableGridModel::NullRole).toBool() || index.data(TableGridModel::DefaultRole).toBool()) return {};
    const QString value = index.data(Qt::DisplayRole).toString();
    if (index.data(TableGridModel::BooleanRole).toBool()) {
        if (value == u"t") return QStringLiteral("true");
        if (value == u"f") return QStringLiteral("false");
    }
    return value;
}

QString quoted(const QString& text) {
    if (!text.contains(QLatin1Char('\t')) && !text.contains(QLatin1Char('\n')) && !text.contains(QLatin1Char('\r')) &&
        !text.startsWith(QLatin1Char('"')))
        return text;
    QString out = text;
    out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

}  // namespace

QString selectionText(const QTableView* view) {
    QModelIndexList indexes = view->selectionModel() ? view->selectionModel()->selectedIndexes() : QModelIndexList();
    if (indexes.isEmpty() && view->currentIndex().isValid()) indexes.append(view->currentIndex());
    if (indexes.isEmpty()) return {};

    // Columns go in the order the user has them on screen.
    const QHeaderView* header = view->horizontalHeader();
    QList<int> rows;
    QList<int> visuals;
    QMap<std::pair<int, int>, QString> cells;
    for (const QModelIndex& index : indexes) {
        if (view->isColumnHidden(index.column())) continue;
        const int visual = header->visualIndex(index.column());
        if (!rows.contains(index.row())) rows.append(index.row());
        if (!visuals.contains(visual)) visuals.append(visual);
        cells.insert({index.row(), visual}, cellText(index));
    }
    std::sort(rows.begin(), rows.end());
    std::sort(visuals.begin(), visuals.end());

    QStringList lines;
    for (int row : rows) {
        QStringList line;
        for (int visual : visuals) line.append(quoted(cells.value({row, visual})));
        lines.append(line.join(QLatin1Char('\t')));
    }
    return lines.join(QLatin1Char('\n'));
}

namespace {

QList<QStringList> split(const QString& text, QChar sep, QChar quote) {
    QList<QStringList> rows;
    QStringList row;
    QString cell;
    bool inQuotes = false;
    bool cellStarted = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (inQuotes) {
            if (c == quote && i + 1 < text.size() && text[i + 1] == quote) {
                cell += c;
                ++i;
            } else if (c == quote) {
                inQuotes = false;
            } else {
                cell += c;
            }
            continue;
        }
        if (c == quote && !cellStarted) {
            inQuotes = true;
            cellStarted = true;
        } else if (c == sep) {
            row.append(cell);
            cell.clear();
            cellStarted = false;
        } else if (c == u'\n' || c == u'\r') {
            if (c == u'\r' && i + 1 < text.size() && text[i + 1] == u'\n') ++i;
            row.append(cell);
            rows.append(row);
            row.clear();
            cell.clear();
            cellStarted = false;
        } else {
            cell += c;
            cellStarted = true;
        }
    }
    // Spreadsheets end a copy with a newline; that isn't another row.
    if (cellStarted || !row.isEmpty()) {
        row.append(cell);
        rows.append(row);
    }
    if (rows.isEmpty() && !text.isEmpty()) rows.append(QStringList{QString()});
    return rows;
}

}  // namespace

// Tab-separated, as Rowan and spreadsheets copy. Text with no tab is CSV (Settings >
// General's delimiter and quote) only when it really is a table: two lines or more, each
// with the same number of fields. "Smith, John" stays one value.
QList<QStringList> parse(const QString& text) {
    const rowan::CsvStyle csv = GeneralOptions::instance().csv();
    if (!text.contains(u'\t') && csv.delimiter != u'\t' && text.contains(csv.delimiter)) {
        const QChar quote = csv.quote != rowan::CsvStyle::Quote::Never ? csv.quoteChar() : QChar(u'"');
        const QList<QStringList> rows = split(text, csv.delimiter, quote);
        const bool table = rows.size() >= 2 && rows.first().size() >= 2 &&
                           std::all_of(rows.cbegin(), rows.cend(), [&](const QStringList& row) { return row.size() == rows.first().size(); });
        if (table) return rows;
    }
    return split(text, u'\t', u'"');
}

bool takesEmptyText(const rowan::ColumnInfo& column) {
    if (column.typeName.endsWith(QLatin1String("[]"))) return false;  // '' isn't an array
    static const QStringList textual = {QStringLiteral("text"),  QStringLiteral("character"), QStringLiteral("varchar"),
                                        QStringLiteral("char"),  QStringLiteral("bpchar"),    QStringLiteral("citext"),
                                        QStringLiteral("name"),  QStringLiteral("\"char\""),  QStringLiteral("bytea"),
                                        QStringLiteral("xml")};
    for (const QString& type : textual)
        if (column.typeName == type || column.typeName.startsWith(type + u'(') || column.typeName.startsWith(type + u' '))
            return true;
    return false;
}

std::optional<QString> pastedValue(const QString& field, const rowan::ColumnInfo& column) {
    if (field == QLatin1String(kNullText) || field == QLatin1String(kNullEscape)) return QString();  // NULL
    if (!field.isEmpty()) return field;
    if (takesEmptyText(column)) return QStringLiteral("");  // empty, not NULL
    return std::nullopt;
}

QList<int> selectedRows(const QTableView* view) {
    QList<int> rows;
    QModelIndexList indexes = view->selectionModel() ? view->selectionModel()->selectedIndexes() : QModelIndexList();
    if (indexes.isEmpty() && view->currentIndex().isValid()) indexes.append(view->currentIndex());
    for (const QModelIndex& index : indexes)
        if (!rows.contains(index.row())) rows.append(index.row());
    std::sort(rows.begin(), rows.end());
    return rows;
}

QList<std::pair<Format, QString>> formats() {
    return {{Format::Text, QObject::tr("Plain Text")},     {Format::Json, QObject::tr("JSON")},
            {Format::Html, QObject::tr("HTML")},            {Format::Markdown, QObject::tr("Markdown Table")},
            {Format::Csv, QObject::tr("CSV")},              {Format::CsvHeader, QObject::tr("CSV include fields name")},
            {Format::Insert, QObject::tr("SQL Insert Statement")}};
}

namespace {

QString csvField(const QString& text, bool numeric = false) {
    rowan::ColumnInfo column;
    column.numeric = numeric;
    return rowan::exportformat::csvField(text, column, GeneralOptions::instance().csv());
}

QString sqlLiteral(const QModelIndex& index) {
    // A new row's unset cell, or a staged DEFAULT or now(), goes in as that SQL.
    if (index.data(TableGridModel::DefaultRole).toBool()) return QStringLiteral("DEFAULT");
    if (index.data(TableGridModel::NullRole).toBool()) return QStringLiteral("NULL");
    const QString value = index.data(Qt::EditRole).toString();
    if (index.data(TableGridModel::KeywordRole).toBool()) return value;
    if (index.data(TableGridModel::BooleanRole).toBool())
        return value == u"t" ? QStringLiteral("TRUE") : value == u"f" ? QStringLiteral("FALSE") : QStringLiteral("NULL");
    // NaN and Infinity are numbers to Postgres but not SQL literals: they go quoted.
    bool number = false;
    const double asNumber = value.toDouble(&number);
    if (index.data(TableGridModel::NumericRole).toBool() && number && qIsFinite(asNumber)) return value;
    QString out = value;
    out.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

QString quoteName(const QString& name) {
    QString out = name;
    out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

}  // namespace

namespace {
QString formatted(const QTableView* view, Format format, const QString& table, bool selectedOnly);
}  // namespace

QString rowsText(const QTableView* view, Format format, const QString& table) { return formatted(view, format, table, false); }
QString cellsText(const QTableView* view, Format format, const QString& table) { return formatted(view, format, table, true); }

namespace {

QString formatted(const QTableView* view, Format format, const QString& table, bool selectedOnly) {
    const QList<int> rows = selectedRows(view);
    if (rows.isEmpty() || !view->model()) return {};
    const QAbstractItemModel* model = view->model();
    // Shown columns in the order they're shown; just the selection's, for cells.
    QSet<int> picked;
    if (selectedOnly && view->selectionModel())
        for (const QModelIndex& index : view->selectionModel()->selectedIndexes()) picked.insert(index.column());
    if (selectedOnly && picked.isEmpty() && view->currentIndex().isValid()) picked.insert(view->currentIndex().column());
    const QHeaderView* header = view->horizontalHeader();
    QList<int> columns;
    for (int visual = 0; visual < header->count(); ++visual) {
        const int logical = header->logicalIndex(visual);
        if (logical >= 0 && !view->isColumnHidden(logical) && (!selectedOnly || picked.contains(logical))) columns.append(logical);
    }
    QStringList names;
    for (int c : columns) names.append(model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString());
    const auto at = [model](int row, int column) { return model->index(row, column); };

    switch (format) {
    case Format::Text: {
        QStringList lines;
        for (int row : rows) {
            QStringList line;
            for (int c : columns) line.append(quoted(cellText(at(row, c))));
            lines.append(line.join(QLatin1Char('\t')));
        }
        return lines.join(QLatin1Char('\n'));
    }
    case Format::Json: {
        QJsonArray out;
        for (int row : rows) {
            QJsonObject object;
            for (int i = 0; i < columns.size(); ++i) {
                const QModelIndex index = at(row, columns[i]);
                if (index.data(TableGridModel::NullRole).toBool() || index.data(TableGridModel::DefaultRole).toBool()) {
                    object.insert(names[i], QJsonValue::Null);
                    continue;
                }
                const QString value = index.data(Qt::EditRole).toString();
                bool number = false;
                const double asNumber = value.toDouble(&number);
                if (index.data(TableGridModel::BooleanRole).toBool()) object.insert(names[i], value == u"t");
                // Past 15 digits a double would round it, and JSON has no NaN or Infinity: keep the text.
                else if (index.data(TableGridModel::NumericRole).toBool() && number && value.size() < 16 && qIsFinite(asNumber))
                    object.insert(names[i], asNumber);
                else object.insert(names[i], value);
            }
            out.append(object);
        }
        return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Indented)).trimmed();
    }
    case Format::Html: {
        QString out = QStringLiteral("<table>\n<thead><tr>");
        for (const QString& name : names) out += QStringLiteral("<th>") + name.toHtmlEscaped() + QStringLiteral("</th>");
        out += QStringLiteral("</tr></thead>\n<tbody>\n");
        for (int row : rows) {
            out += QStringLiteral("<tr>");
            for (int c : columns) out += QStringLiteral("<td>") + cellText(at(row, c)).toHtmlEscaped() + QStringLiteral("</td>");
            out += QStringLiteral("</tr>\n");
        }
        return out + QStringLiteral("</tbody>\n</table>");
    }
    case Format::Markdown: {
        const auto cell = [](QString text) {
            text.replace(QLatin1Char('|'), QStringLiteral("\\|"));
            text.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
            return text;
        };
        QStringList lines;
        QStringList head;
        QStringList rule;
        for (const QString& name : names) {
            head.append(cell(name));
            rule.append(QStringLiteral("---"));
        }
        lines.append(QStringLiteral("| ") + head.join(QStringLiteral(" | ")) + QStringLiteral(" |"));
        lines.append(QStringLiteral("| ") + rule.join(QStringLiteral(" | ")) + QStringLiteral(" |"));
        for (int row : rows) {
            QStringList line;
            for (int c : columns) line.append(cell(cellText(at(row, c))));
            lines.append(QStringLiteral("| ") + line.join(QStringLiteral(" | ")) + QStringLiteral(" |"));
        }
        return lines.join(QLatin1Char('\n'));
    }
    case Format::Csv:
    case Format::CsvHeader: {
        QStringList lines;
        if (format == Format::CsvHeader) {
            QStringList head;
            for (const QString& name : names) head.append(csvField(name));
            lines.append(head.join(GeneralOptions::instance().csv().delimiter));
        }
        for (int row : rows) {
            QStringList line;
            for (int c : columns) line.append(csvField(cellText(at(row, c)), at(row, c).data(TableGridModel::NumericRole).toBool()));
            lines.append(line.join(GeneralOptions::instance().csv().delimiter));
        }
        return lines.join(QLatin1Char('\n'));
    }
    case Format::Insert: {
        QStringList quotedNames;
        for (const QString& name : names) quotedNames.append(quoteName(name));
        QStringList values;
        for (int row : rows) {
            QStringList line;
            for (int c : columns) line.append(sqlLiteral(at(row, c)));
            values.append(QLatin1Char('(') + line.join(QStringLiteral(", ")) + QLatin1Char(')'));
        }
        return QStringLiteral("INSERT INTO %1 (%2) VALUES\n%3;")
            .arg(table.isEmpty() ? QStringLiteral("table_name") : table, quotedNames.join(QStringLiteral(", ")),
                 values.join(QStringLiteral(",\n")));
    }
    }
    return {};
}

}  // namespace

void installCopy(QTableView* view) {
    auto* copy = new QAction(view);
    copy->setObjectName(QStringLiteral("CopyRows"));
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);  // pinned columns are a child view
    view->addAction(copy);
    QObject::connect(copy, &QAction::triggered, view, [view] {
        const QString text = rowsText(view, Format::Text);
        if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
    });
    auto* cells = new QAction(view);
    cells->setObjectName(QStringLiteral("CopyCells"));
    cells->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    cells->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    view->addAction(cells);
    QObject::connect(cells, &QAction::triggered, view, [view] {
        const QString text = selectionText(view);
        if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
    });
}

}  // namespace gridclipboard
