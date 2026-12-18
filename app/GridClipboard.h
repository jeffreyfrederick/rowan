#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <utility>

#include "Types.h"

class QTableView;

// Cells travel as tab-separated text, the format every spreadsheet reads and writes.
namespace gridclipboard {

// The selection in on-screen order. NULL copies as empty, booleans as true/false.
QString selectionText(const QTableView* view);

// Copy As: the selected rows, every shown column, in one of these.
enum class Format { Text, Json, Html, Markdown, Csv, CsvHeader, Insert };
QList<std::pair<Format, QString>> formats();  // with their menu titles
// table is the INSERT's target, already quoted ("public"."orders").
QString rowsText(const QTableView* view, Format format, const QString& table = {});
// The same, but only the selected cells' columns: Copy Selected Cells As.
QString cellsText(const QTableView* view, Format format, const QString& table = {});
// The rows the selection touches, top to bottom.
QList<int> selectedRows(const QTableView* view);

// Tab-separated text back into rows of cells. Quoted cells may hold tabs and newlines.
QList<QStringList> parse(const QString& text);

// What a pasted field stages. NULL is written NULL or \N, as COPY writes it;
// an empty field is an empty string where the column's type takes one, and nullopt
// (DEFAULT in a new row, NULL in an existing cell) where it doesn't.
inline constexpr const char* kNullText = "NULL";
inline constexpr const char* kNullEscape = "\\N";
std::optional<QString> pastedValue(const QString& field, const rowan::ColumnInfo& column);
// Text, character, citext, bytea and the like, where '' is a value; not numbers or arrays.
bool takesEmptyText(const rowan::ColumnInfo& column);

// Ctrl+C copies the rows the selection touches; Ctrl+Shift+C only the selected cells.
void installCopy(QTableView* view);

}  // namespace gridclipboard
