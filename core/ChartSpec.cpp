#include "ChartSpec.h"

#include <QRegularExpression>

#include <cmath>

namespace rowan::chart {

std::optional<Spec> fromComment(const QString& script, int offset) {
    // The lines directly above, nearest first; a blank line or code ends them.
    int lineEnd = int(script.lastIndexOf(QLatin1Char('\n'), qMax(0, offset - 1)));
    if (lineEnd >= 0 && !script.mid(lineEnd + 1, offset - lineEnd - 1).trimmed().isEmpty()) return std::nullopt;
    static const QRegularExpression head(QStringLiteral(R"(^--\s*(bar|line|pie)chart\b(.*)$)"),
                                         QRegularExpression::CaseInsensitiveOption);
    while (lineEnd >= 0) {
        const int lineStart = lineEnd > 0 ? int(script.lastIndexOf(QLatin1Char('\n'), lineEnd - 1)) + 1 : 0;
        const QString line = script.mid(lineStart, lineEnd - lineStart).trimmed();
        if (!line.startsWith(QLatin1String("--"))) return std::nullopt;
        const QRegularExpressionMatch match = head.match(line);
        if (match.hasMatch()) {
            Spec spec;
            const QString kind = match.captured(1).toLower();
            spec.style = kind == u"line" ? Style::Line : kind == u"pie" ? Style::Pie : Style::Bar;
            for (const QString& part : match.captured(2).split(u',', Qt::SkipEmptyParts)) {
                const QString key = part.section(u':', 0, 0).trimmed().toLower();
                const QString value = part.section(u':', 1).trimmed();
                if (value.isEmpty()) continue;
                if (key == u"x" || key == u"label") spec.x = value;
                else if (key == u"y" || key == u"value") spec.y.append(value);
            }
            return spec;
        }
        lineEnd = lineStart - 1;
    }
    return std::nullopt;
}

Spec guess(const QList<ColumnInfo>& columns) {
    Spec spec;
    int x = 0;
    for (int c = 0; c < columns.size(); ++c)
        if (!columns[c].numeric) {
            x = c;
            break;
        }
    if (columns.isEmpty()) return spec;
    spec.x = columns[x].name;
    for (int c = 0; c < columns.size(); ++c)
        if (c != x && columns[c].numeric) spec.y.append(columns[c].name);
    return spec;
}

std::optional<double> number(const QString& cell) {
    if (cell.isNull()) return std::nullopt;
    bool ok = false;
    const double value = cell.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(value)) return std::nullopt;
    return value;
}

QList<double> ticks(double low, double high, int count) {
    if (count < 1) count = 1;
    if (high < low) std::swap(low, high);
    if (high == low) {
        high = low == 0 ? 1 : low + std::abs(low);
        if (low > 0) low = 0;
    }
    const double raw = (high - low) / count;
    const double power = std::pow(10.0, std::floor(std::log10(raw)));
    double step = power;
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0}) {
        step = m * power;
        if (step >= raw) break;
    }
    QList<double> out;
    const double first = std::floor(low / step) * step;
    // Up to the first step at or past the top, so the highest value is inside.
    for (double v = first;; v += step) {
        out.append(std::abs(v) < step * 1e-9 ? 0.0 : v);
        if (v >= high - step * 1e-9 || out.size() > 4 * count + 4) break;  // the guard never trips with a sane step
    }
    if (out.size() == 1) out.append(out[0] + step);
    return out;
}

}  // namespace rowan::chart
