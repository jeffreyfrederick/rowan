#pragma once

#include <QJsonArray>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>

namespace rowan {

// The filter bar's operators, in the order its menu lists them.
enum class FilterOp {
    Equal, NotEqual, Less, Greater, LessEqual, GreaterEqual,
    In, NotIn, IsNull, IsNotNull, Between, NotBetween,
    Like, NotLike, ILike, NotILike,
    Contains, NotContains, HasPrefix, HasSuffix,
    ContainsCi, NotContainsCi, HasPrefixCi, HasSuffixCi,
};

namespace filterop {
QList<FilterOp> all();
QString label(FilterOp op);  // as the menu shows it: "=", "Contains", "Has prefix (any case)"
QString key(FilterOp op);    // stable, for saved filters
FilterOp fromKey(const QString& key, FilterOp fallback = FilterOp::Equal);
int valueCount(FilterOp op);  // 0 for IS NULL, 2 for BETWEEN, else 1
bool takesList(FilterOp op);  // IN and NOT IN: comma-separated values
}  // namespace filterop

struct FilterCondition {
    enum class Target { Column, AnyColumn, RawSql };
    bool enabled = true;  // the row's checkbox
    Target target = Target::Column;
    QString column;
    FilterOp op = FilterOp::Equal;
    QString value;   // Raw SQL's text, too
    QString value2;  // BETWEEN's upper end
    bool operator==(const FilterCondition&) const = default;
};

// What's applied to a table: the checked conditions, joined by AND or OR.
struct TableFilter {
    QList<FilterCondition> conditions;
    bool matchAll = true;  // AND; false is OR
    bool operator==(const TableFilter&) const = default;
    // The conditions that count: checked, and complete enough to mean something.
    QList<FilterCondition> active() const;
    bool isEmpty() const { return active().isEmpty(); }

    // Any column containing text, in any case: what typing in a search does.
    static TableFilter search(const QString& text);

    QJsonArray toJson() const;
    static TableFilter fromJson(const QJsonArray& json, bool matchAll = true);
};

// IN's values: split on commas, a quoted part keeping its commas ("a, b", c).
QStringList splitFilterList(const QString& text);

}  // namespace rowan

Q_DECLARE_METATYPE(rowan::TableFilter)
