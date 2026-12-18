#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

#include "Types.h"

// What a result's Chart view draws: a style, the x column and the y columns (for a
// pie, its label and value). Pure, so it tests alone.
namespace rowan::chart {

enum class Style { Line, Bar, Pie };

struct Spec {
    Style style = Style::Bar;
    QString x;      // the label column
    QStringList y;  // the plotted columns; a pie uses the first
    bool operator==(const Spec&) const = default;
};

// A chart named in the comment lines directly above a statement:
// -- barchart x: month, y: revenue, y: orders
// Also linechart and piechart; a pie takes label: and value:.
std::optional<Spec> fromComment(const QString& script, int offset);

// A start for a result with no comment: the first column that isn't a number for x
// (or the first column), and the number columns after it for y.
Spec guess(const QList<ColumnInfo>& columns);

// A cell as a number for plotting; nullopt for NULL or text that isn't one.
std::optional<double> number(const QString& cell);

// Round steps for an axis from low to high: about count of them, 1, 2, 2.5 or 5 times
// a power of ten apart, covering both ends.
QList<double> ticks(double low, double high, int count);

}  // namespace rowan::chart
