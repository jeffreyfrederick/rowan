#include "TableFilter.h"

#include <QCoreApplication>
#include <QJsonObject>

namespace rowan {
namespace {

struct OpInfo {
    FilterOp op;
    const char* key;
    const char* label;
};

// Symbols stay as SQL spells them; words read as plain English.
constexpr OpInfo kOps[] = {
    {FilterOp::Equal, "eq", "="},
    {FilterOp::NotEqual, "ne", "<>"},
    {FilterOp::Less, "lt", "<"},
    {FilterOp::Greater, "gt", ">"},
    {FilterOp::LessEqual, "le", "<="},
    {FilterOp::GreaterEqual, "ge", ">="},
    {FilterOp::In, "in", "IN"},
    {FilterOp::NotIn, "notIn", "NOT IN"},
    {FilterOp::IsNull, "isNull", "IS NULL"},
    {FilterOp::IsNotNull, "isNotNull", "IS NOT NULL"},
    {FilterOp::Between, "between", "BETWEEN"},
    {FilterOp::NotBetween, "notBetween", "NOT BETWEEN"},
    {FilterOp::Like, "like", "LIKE"},
    {FilterOp::NotLike, "notLike", "NOT LIKE"},
    {FilterOp::ILike, "ilike", "ILIKE"},
    {FilterOp::NotILike, "notIlike", "NOT ILIKE"},
    {FilterOp::Contains, "contains", "Contains"},
    {FilterOp::NotContains, "notContains", "Not contains"},
    {FilterOp::HasPrefix, "prefix", "Has prefix"},
    {FilterOp::HasSuffix, "suffix", "Has suffix"},
    {FilterOp::ContainsCi, "containsCi", "Contains (any case)"},
    {FilterOp::NotContainsCi, "notContainsCi", "Not contains (any case)"},
    {FilterOp::HasPrefixCi, "prefixCi", "Has prefix (any case)"},
    {FilterOp::HasSuffixCi, "suffixCi", "Has suffix (any case)"},
};

const OpInfo& info(FilterOp op) {
    for (const OpInfo& each : kOps)
        if (each.op == op) return each;
    return kOps[0];
}

QString targetKey(FilterCondition::Target target) {
    switch (target) {
    case FilterCondition::Target::AnyColumn: return QStringLiteral("any");
    case FilterCondition::Target::RawSql: return QStringLiteral("sql");
    case FilterCondition::Target::Column: break;
    }
    return QStringLiteral("column");
}

}  // namespace

namespace filterop {

QList<FilterOp> all() {
    QList<FilterOp> out;
    for (const OpInfo& each : kOps) out.append(each.op);
    return out;
}

QString label(FilterOp op) { return QCoreApplication::translate("FilterOp", info(op).label); }
QString key(FilterOp op) { return QString::fromLatin1(info(op).key); }

FilterOp fromKey(const QString& key, FilterOp fallback) {
    for (const OpInfo& each : kOps)
        if (key == QLatin1String(each.key)) return each.op;
    return fallback;
}

int valueCount(FilterOp op) {
    switch (op) {
    case FilterOp::IsNull:
    case FilterOp::IsNotNull: return 0;
    case FilterOp::Between:
    case FilterOp::NotBetween: return 2;
    default: return 1;
    }
}

bool takesList(FilterOp op) { return op == FilterOp::In || op == FilterOp::NotIn; }

}  // namespace filterop

QList<FilterCondition> TableFilter::active() const {
    QList<FilterCondition> out;
    for (const FilterCondition& c : conditions) {
        if (!c.enabled) continue;
        if (c.target == FilterCondition::Target::RawSql) {
            if (!c.value.trimmed().isEmpty()) out.append(c);
            continue;
        }
        if (c.target == FilterCondition::Target::Column && c.column.isEmpty()) continue;
        // A row left blank filters nothing; Raw SQL can still ask for col = ''.
        if (filterop::valueCount(c.op) >= 1 && c.value.isEmpty()) continue;
        if (filterop::takesList(c.op) && splitFilterList(c.value).isEmpty()) continue;
        if (filterop::valueCount(c.op) == 2 && c.value2.isEmpty()) continue;
        out.append(c);
    }
    return out;
}

TableFilter TableFilter::search(const QString& text) {
    TableFilter out;
    if (text.isEmpty()) return out;
    FilterCondition c;
    c.target = FilterCondition::Target::AnyColumn;
    c.op = FilterOp::ContainsCi;
    c.value = text;
    out.conditions.append(c);
    return out;
}

QJsonArray TableFilter::toJson() const {
    QJsonArray out;
    for (const FilterCondition& c : conditions) {
        QJsonObject o{{"on", c.enabled}, {"target", targetKey(c.target)}, {"op", filterop::key(c.op)}, {"value", c.value}};
        if (c.target == FilterCondition::Target::Column) o.insert("column", c.column);
        if (!c.value2.isEmpty()) o.insert("value2", c.value2);
        out.append(o);
    }
    return out;
}

TableFilter TableFilter::fromJson(const QJsonArray& json, bool matchAll) {
    TableFilter out;
    out.matchAll = matchAll;
    for (const QJsonValue& each : json) {
        const QJsonObject o = each.toObject();
        FilterCondition c;
        c.enabled = o.value("on").toBool(true);
        const QString target = o.value("target").toString();
        c.target = target == u"any"   ? FilterCondition::Target::AnyColumn
                   : target == u"sql" ? FilterCondition::Target::RawSql
                                      : FilterCondition::Target::Column;
        c.column = o.value("column").toString();
        c.op = filterop::fromKey(o.value("op").toString());
        c.value = o.value("value").toString();
        c.value2 = o.value("value2").toString();
        out.conditions.append(c);
    }
    return out;
}

QStringList splitFilterList(const QString& text) {
    QStringList out;
    QString part;
    bool quoted = false;
    bool any = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch == u'"') {
            // "" inside quotes is a quote.
            if (quoted && i + 1 < text.size() && text[i + 1] == u'"') {
                part += ch;
                ++i;
            } else {
                if (!quoted && part.trimmed().isEmpty()) part.clear();  // spaces before an opening quote
                quoted = !quoted;
                any = true;
            }
        } else if (ch == u',' && !quoted) {
            if (any || !part.trimmed().isEmpty()) out.append(any ? part : part.trimmed());
            part.clear();
            any = false;
        } else if (!quoted && any && ch.isSpace()) {
            continue;  // spaces after a closing quote
        } else {
            part += ch;
        }
    }
    if (any || !part.trimmed().isEmpty()) out.append(any ? part : part.trimmed());
    return out;
}

}  // namespace rowan
