#include "PgSql.h"

#include <QRegularExpression>

#include "SqlScript.h"

namespace rowan::pgsql {
namespace {

QStringList quoted(const QStringList& names) {
    QStringList out;
    out.reserve(names.size());
    for (const QString& name : names) out.append(quoteIdent(name));
    return out;
}

QString placeholder(Row* params, const QString& value) {
    params->append(value);
    return QLatin1Char('$') + QString::number(params->size());
}

// IN's values go as one array parameter.
QString arrayLiteral(const QStringList& values) {
    QStringList parts;
    for (QString value : values) {
        value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        value.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        parts.append(QLatin1Char('"') + value + QLatin1Char('"'));
    }
    return QLatin1Char('{') + parts.join(QLatin1Char(',')) + QLatin1Char('}');
}

QString likePattern(FilterOp op, const QString& value) {
    switch (op) {
    case FilterOp::Contains:
    case FilterOp::NotContains:
    case FilterOp::ContainsCi:
    case FilterOp::NotContainsCi: return QLatin1Char('%') + escapeLike(value) + QLatin1Char('%');
    case FilterOp::HasPrefix:
    case FilterOp::HasPrefixCi: return escapeLike(value) + QLatin1Char('%');
    case FilterOp::HasSuffix:
    case FilterOp::HasSuffixCi: return QLatin1Char('%') + escapeLike(value);
    default: return value;  // LIKE and ILIKE take the pattern as typed
    }
}

const char* likeOperator(FilterOp op) {
    switch (op) {
    case FilterOp::Like:
    case FilterOp::Contains:
    case FilterOp::HasPrefix:
    case FilterOp::HasSuffix: return "LIKE";
    case FilterOp::NotLike:
    case FilterOp::NotContains: return "NOT LIKE";
    case FilterOp::ILike:
    case FilterOp::ContainsCi:
    case FilterOp::HasPrefixCi:
    case FilterOp::HasSuffixCi: return "ILIKE";
    case FilterOp::NotILike:
    case FilterOp::NotContainsCi: return "NOT ILIKE";
    default: return nullptr;
    }
}

const char* comparison(FilterOp op) {
    switch (op) {
    case FilterOp::Equal: return "=";
    case FilterOp::NotEqual: return "<>";
    case FilterOp::Less: return "<";
    case FilterOp::Greater: return ">";
    case FilterOp::LessEqual: return "<=";
    case FilterOp::GreaterEqual: return ">=";
    default: return nullptr;
    }
}

// One condition on one column. asText compares as text, for Any column, where
// one value meets columns of every type.
QString conditionOn(const QString& column, const FilterCondition& c, bool asText, Row* params) {
    const QString cast = asText ? QStringLiteral("::text") : QString();
    if (const char* symbol = comparison(c.op))
        return QStringLiteral("%1%2 %3 %4%2").arg(column, cast, QLatin1String(symbol), placeholder(params, c.value));
    if (const char* like = likeOperator(c.op))
        return QStringLiteral("%1::text %2 %3").arg(column, QLatin1String(like), placeholder(params, likePattern(c.op, c.value)));
    switch (c.op) {
    case FilterOp::IsNull: return column + QStringLiteral(" IS NULL");
    case FilterOp::IsNotNull: return column + QStringLiteral(" IS NOT NULL");
    case FilterOp::In:
    case FilterOp::NotIn: {
        const QString array = placeholder(params, arrayLiteral(splitFilterList(c.value)));
        return QStringLiteral("%1%2 %3(%4%5)")
            .arg(column, cast, c.op == FilterOp::In ? QStringLiteral("= ANY") : QStringLiteral("<> ALL"), array,
                 asText ? QStringLiteral("::text[]") : QString());
    }
    case FilterOp::Between:
    case FilterOp::NotBetween: {
        const QString low = placeholder(params, c.value);
        const QString high = placeholder(params, c.value2);
        return QStringLiteral("%1%2 %3 %4%2 AND %5%2")
            .arg(column, cast, c.op == FilterOp::Between ? QStringLiteral("BETWEEN") : QStringLiteral("NOT BETWEEN"), low,
                 high);
    }
    default: return {};
    }
}

bool negates(FilterOp op) {
    switch (op) {
    case FilterOp::NotEqual:
    case FilterOp::NotIn:
    case FilterOp::NotBetween:
    case FilterOp::NotLike:
    case FilterOp::NotILike:
    case FilterOp::NotContains:
    case FilterOp::NotContainsCi:
    case FilterOp::IsNotNull: return true;
    default: return false;
    }
}

}  // namespace

QString filterSql(const TableFilter& filter, const QStringList& columns, Row* params) {
    QStringList terms;
    for (const FilterCondition& c : filter.active()) {
        switch (c.target) {
        case FilterCondition::Target::RawSql:
            // The one place typed text becomes SQL, as the user asked.
            terms.append(QLatin1Char('(') + c.value.trimmed() + QLatin1Char(')'));
            break;
        case FilterCondition::Target::Column:
            terms.append(conditionOn(quoteIdent(c.column), c, false, params));
            break;
        case FilterCondition::Target::AnyColumn: {
            // The everyday search: one quick scan of the whole row's text.
            if (c.op == FilterOp::ContainsCi) {
                terms.append(QStringLiteral("r::text ILIKE ") + placeholder(params, likePattern(c.op, c.value)));
                break;
            }
            // A negation has to hold for every column; the rest for any one.
            QStringList each;
            for (const QString& column : columns) each.append(conditionOn(quoteIdent(column), c, true, params));
            if (!each.isEmpty())
                terms.append(QLatin1Char('(') + each.join(negates(c.op) ? u" AND " : u" OR ") + QLatin1Char(')'));
            break;
        }
        }
    }
    if (terms.isEmpty()) return {};
    if (terms.size() == 1) return terms.first();
    return QLatin1Char('(') + terms.join(filter.matchAll ? u" AND " : u" OR ") + QLatin1Char(')');
}

QString displaySql(const Statement& statement) {
    // One pass over the statement: a value or a quoted name holding "$1" is left as it is.
    const QString& sql = statement.sql;
    QString out;
    out.reserve(sql.size());
    for (int i = 0; i < sql.size();) {
        const sqlscript::Lex lex = sqlscript::lexAt(sql, i);
        if (lex.kind != sqlscript::Lexeme::None) {
            out += QStringView(sql).mid(i, lex.end - i);
            i = lex.end;
            continue;
        }
        if (sql[i] == u'$' && (i == 0 || !sqlscript::isNameChar(sql[i - 1]))) {
            int end = i + 1;
            while (end < sql.size() && sql[end].isDigit()) ++end;
            const int n = end > i + 1 ? QStringView(sql).mid(i + 1, end - i - 1).toInt() : 0;
            if (n >= 1 && n <= statement.params.size()) {
                const QString& value = statement.params[n - 1];
                out += value.isNull() ? QStringLiteral("NULL") : sqlscript::quoteLiteral(value);
                i = end;
                continue;
            }
        }
        if (sqlscript::isNameChar(sql[i])) {
            const int from = i;
            while (i < sql.size() && sqlscript::isNameChar(sql[i])) ++i;  // a$1 is a name
            out += QStringView(sql).mid(from, i - from);
            continue;
        }
        out += sql[i++];
    }
    return out;
}

QString quoteIdent(const QString& name) {
    QString out = name;
    out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

QString escapeLike(const QString& text) {
    QString out = text;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('%'), QStringLiteral("\\%"));
    out.replace(QLatin1Char('_'), QStringLiteral("\\_"));
    return out;
}

Statement countStatement(const PageRequest& r) {
    Statement st;
    st.sql = QStringLiteral("SELECT count(*) FROM %1.%2 AS r").arg(quoteIdent(r.table.schema), quoteIdent(r.table.name));
    if (const QString filtered = filterSql(r.where, r.columns, &st.params); !filtered.isEmpty())
        st.sql += QStringLiteral(" WHERE ") + filtered;
    return st;
}

Statement pageStatement(const PageRequest& r) {
    Statement st;
    // Each column with its direction; the key breaks ties in the first one's.
    QStringList order;
    QList<bool> ascending;
    const auto add = [&](const QString& column, bool up) {
        if (column.isEmpty() || order.contains(column)) return;
        order.append(column);
        ascending.append(up);
    };
    add(r.sortColumn, r.ascending);
    for (const SortKey& then : r.thenBy) add(then.column, then.ascending);
    for (const QString& key : r.keyColumns) add(key, r.ascending);
    // A row comparison pages by key only when every column runs the same way.
    const bool oneWay = !ascending.contains(!r.ascending);

    QStringList where;
    if (const QString filtered = filterSql(r.where, r.columns, &st.params); !filtered.isEmpty()) where.append(filtered);

    const bool keyset = r.keysetSafe && oneWay && !r.after.isEmpty() && r.after.size() == order.size();
    if (keyset) {
        QStringList placeholders;
        for (const QString& value : r.after) {
            st.params.append(value);
            placeholders.append(QLatin1Char('$') + QString::number(st.params.size()));
        }
        where.append(QStringLiteral("(%1) %2 (%3)")
                         .arg(quoted(order).join(u", "), r.ascending ? u">" : u"<", placeholders.join(u", ")));
    }

    QStringList selected;
    for (const QString& column : r.columns)
        selected.append(r.wktColumns.contains(column)
                            ? QStringLiteral("ST_AsText(%1) AS %1").arg(quoteIdent(column))
                            : quoteIdent(column));
    QString sql = QStringLiteral("SELECT %1 FROM %2.%3 AS r")
                      .arg(selected.join(u", "), quoteIdent(r.table.schema), quoteIdent(r.table.name));
    if (!where.isEmpty()) sql += QStringLiteral(" WHERE ") + where.join(u" AND ");
    if (!order.isEmpty()) {
        QStringList terms;
        for (int i = 0; i < order.size(); ++i)
            terms.append(quoteIdent(order[i]) + (ascending[i] ? QStringLiteral(" ASC") : QStringLiteral(" DESC")));
        sql += QStringLiteral(" ORDER BY ") + terms.join(u", ");
    } else if (!r.rowOrder.isEmpty() && (r.limit > 0 || r.offset > 0)) {
        // Nothing to sort by: the stored order, so each page starts where the last ended.
        // Without an ORDER BY, OFFSET can repeat or skip rows from one page to the next.
        QStringList terms;
        for (const QString& column : r.rowOrder) terms.append(QStringLiteral("r.") + column + (r.ascending ? QString() : QStringLiteral(" DESC")));
        sql += QStringLiteral(" ORDER BY ") + terms.join(u", ");
    }
    if (r.limit > 0) sql += QStringLiteral(" LIMIT %1").arg(r.limit);  // 0 reads it all, for export
    if (!keyset && r.offset > 0) sql += QStringLiteral(" OFFSET %1").arg(r.offset);
    st.sql = sql;
    return st;
}

namespace {

QString tableName(const TableRef& table) { return quoteIdent(table.schema) + QLatin1Char('.') + quoteIdent(table.name); }

// WHERE on the primary key, appending to the statement's parameters.
QString whereKey(const QList<CellValue>& key, Row* params) {
    QStringList terms;
    for (const CellValue& part : key) {
        params->append(part.value);
        // Joined, not a chained arg(): a name holding %1 would take the number.
        terms.append(quoteIdent(part.column) + QStringLiteral(" = $") + QString::number(params->size()));
    }
    return terms.join(u" AND ");
}

}  // namespace

// Deletes first, so a row can be replaced by an insert with the same key.
QList<ParamStatement> changeStatements(const QList<TableChanges>& changes) {
    QList<ParamStatement> out;
    for (const TableChanges& table : changes) {
        const QString name = tableName(table.table);
        // The saved row comes back, with whatever the server filled in.
        const QString returning =
            table.columns.isEmpty() ? QString() : QStringLiteral(" RETURNING ") + quoted(table.columns).join(u", ");
        for (const RowChange& row : table.deletes) {
            ParamStatement st;
            st.sql = QStringLiteral("DELETE FROM %1 WHERE %2").arg(name, whereKey(row.key, &st.params));
            st.expectedRows = 1;
            out.append(st);
        }
        for (const RowChange& row : table.updates) {
            ParamStatement st;
            QStringList sets;
            for (const CellValue& cell : row.values) {
                if (sqlvalue::isKeyword(cell.value)) {
                    sets.append(quoteIdent(cell.column) + QStringLiteral(" = ") + sqlvalue::keyword(cell.value));
                    continue;
                }
                st.params.append(cell.value);
                sets.append(quoteIdent(cell.column) + QStringLiteral(" = $") + QString::number(st.params.size()));
            }
            st.sql = QStringLiteral("UPDATE %1 SET %2 WHERE %3").arg(name, sets.join(u", "), whereKey(row.key, &st.params)) +
                     returning;
            st.expectedRows = 1;
            out.append(st);
        }
        for (const RowChange& row : table.inserts) {
            ParamStatement st;
            st.expectedRows = 1;
            if (row.values.isEmpty()) {
                st.sql = QStringLiteral("INSERT INTO %1 DEFAULT VALUES").arg(name) + returning;
                out.append(st);
                continue;
            }
            QStringList columns;
            QStringList slots_;
            for (const CellValue& cell : row.values) {
                columns.append(quoteIdent(cell.column));
                if (sqlvalue::isKeyword(cell.value)) {
                    slots_.append(sqlvalue::keyword(cell.value));
                    continue;
                }
                st.params.append(cell.value);
                slots_.append(QLatin1Char('$') + QString::number(st.params.size()));
            }
            st.sql = QStringLiteral("INSERT INTO %1 (%2) VALUES (%3)").arg(name, columns.join(u", "), slots_.join(u", ")) +
                     returning;
            out.append(st);
        }
    }
    return out;
}

QString quoteIdentIfNeeded(const QString& name, const QSet<QString>& keywords) {
    static const QRegularExpression plain(QStringLiteral("^[a-z_][a-z0-9_$]*$"));
    if (plain.match(name).hasMatch() && !keywords.contains(name)) return name;
    return quoteIdent(name);
}

namespace {

QString literal(const QString& text) {
    QString out = text;
    out.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

QString columnLine(const ColumnInfo& c, const QSet<QString>& keywords) {
    QString line = quoteIdentIfNeeded(c.name, keywords) + QLatin1Char(' ') + c.typeName;
    if (c.generated) line += QStringLiteral(" GENERATED ALWAYS AS (%1) STORED").arg(c.expression);
    else if (c.identityAlways) line += QStringLiteral(" GENERATED ALWAYS AS IDENTITY");
    else if (c.identity && c.defaultExpr.isEmpty()) line += QStringLiteral(" GENERATED BY DEFAULT AS IDENTITY");
    else if (!c.defaultExpr.isEmpty()) line += QStringLiteral(" DEFAULT ") + c.defaultExpr;
    if (c.notNull) line += QStringLiteral(" NOT NULL");
    return line;
}

}  // namespace

// Laid out the way pg_dump writes it, so it reads as familiar and pastes as-is.
QString tableDdl(const TableStructure& s, const DdlParts& parts, const QSet<QString>& keywords) {
    const QString name = quoteIdentIfNeeded(s.table.schema, keywords) + QLatin1Char('.') +
                         quoteIdentIfNeeded(s.table.name, keywords);
    const QString indent = QStringLiteral("    ");
    QStringList blocks;

    if (s.kind == TableInfo::Kind::View || s.kind == TableInfo::Kind::MaterializedView) {
        const QString keyword = s.kind == TableInfo::Kind::View ? QStringLiteral("VIEW") : QStringLiteral("MATERIALIZED VIEW");
        QString body = parts.viewDefinition.trimmed();
        if (body.endsWith(QLatin1Char(';'))) body.chop(1);
        blocks.append(QStringLiteral("CREATE %1 %2 AS\n%3;").arg(keyword, name, body));
    } else {
        QStringList lines;
        for (const ColumnInfo& column : s.columns) lines.append(indent + columnLine(column, keywords));
        for (const ConstraintInfo& constraint : s.constraints)
            lines.append(indent + QStringLiteral("CONSTRAINT %1 %2")
                                      .arg(quoteIdentIfNeeded(constraint.name, keywords), constraint.definition));
        const QString keyword = s.kind == TableInfo::Kind::Foreign ? QStringLiteral("FOREIGN TABLE") : QStringLiteral("TABLE");
        QString create = QStringLiteral("CREATE %1 %2 (\n%3\n)").arg(keyword, name, lines.join(QStringLiteral(",\n")));
        if (!parts.partitionKey.isEmpty()) create += QStringLiteral("\nPARTITION BY ") + parts.partitionKey;
        if (!parts.foreignServer.isEmpty())
            create += QStringLiteral("\nSERVER ") + quoteIdentIfNeeded(parts.foreignServer, keywords);
        blocks.append(create + QLatin1Char(';'));
    }

    QStringList indexes;
    for (const IndexInfo& index : s.indexes)
        if (!index.constraint && !index.definition.isEmpty()) indexes.append(index.definition + QLatin1Char(';'));
    if (!indexes.isEmpty()) blocks.append(indexes.join(QLatin1Char('\n')));

    QStringList comments;
    if (!s.comment.isEmpty()) {
        const QString keyword = s.kind == TableInfo::Kind::View               ? QStringLiteral("VIEW")
                                : s.kind == TableInfo::Kind::MaterializedView ? QStringLiteral("MATERIALIZED VIEW")
                                : s.kind == TableInfo::Kind::Foreign          ? QStringLiteral("FOREIGN TABLE")
                                                                              : QStringLiteral("TABLE");
        comments.append(QStringLiteral("COMMENT ON %1 %2 IS %3;").arg(keyword, name, literal(s.comment)));
    }
    for (const ColumnInfo& column : s.columns)
        if (!column.comment.isEmpty())
            comments.append(QStringLiteral("COMMENT ON COLUMN %1.%2 IS %3;")
                                .arg(name, quoteIdentIfNeeded(column.name, keywords), literal(column.comment)));
    if (!comments.isEmpty()) blocks.append(comments.join(QLatin1Char('\n')));

    return blocks.join(QStringLiteral("\n\n")) + QLatin1Char('\n');
}

QString withoutRepeats(const QString& libpqError) {
    QStringList messages;
    for (const QString& line : libpqError.split(QLatin1Char('\n'))) {
        const bool continued = !line.isEmpty() && line.front().isSpace();
        if (continued && !messages.isEmpty()) messages.last() += QLatin1Char('\n') + line;
        else messages.append(line);
    }
    QStringList kept;
    for (const QString& message : std::as_const(messages))
        if (message.trimmed().isEmpty() || !kept.contains(message)) kept.append(message);
    return kept.join(QLatin1Char('\n'));
}

}  // namespace rowan::pgsql
