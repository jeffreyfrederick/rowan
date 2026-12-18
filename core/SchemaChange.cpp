#include "SchemaChange.h"

#include "Completion.h"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

namespace rowan {
namespace {

bool sameColumn(const ColumnInfo& a, const ColumnInfo& b) {
    return a.name == b.name && a.typeName == b.typeName && a.notNull == b.notNull && a.defaultExpr == b.defaultExpr &&
           a.comment == b.comment;
}

bool sameKey(const ConstraintInfo& a, const ConstraintInfo& b) {
    return a.name == b.name && a.columns == b.columns && a.target == b.target &&
           a.referencedColumns == b.referencedColumns && a.onUpdate == b.onUpdate && a.onDelete == b.onDelete;
}

// An index's column list, split at its top-level commas: "lower(a, b), c DESC".
QStringList splitColumns(const QString& text) {
    QStringList out;
    QString part;
    int depth = 0;
    bool quoted = false;
    for (const QChar ch : text) {
        if (ch == u'"') quoted = !quoted;
        if (!quoted && ch == u'(') ++depth;
        if (!quoted && ch == u')') --depth;
        if (!quoted && depth == 0 && ch == u',') {
            out.append(part.trimmed());
            part.clear();
            continue;
        }
        part += ch;
    }
    if (!part.trimmed().isEmpty()) out.append(part.trimmed());
    return out;
}

}  // namespace

bool ColumnDraft::changed() const { return dropped || isNew() || !sameColumn(before, after); }

bool ForeignKeyDraft::changed() const { return dropped || isNew() || !sameKey(before, after); }

bool IndexDraft::changed() const {
    if (dropped || isNew()) return true;
    return name != before.name || unique != before.unique || method != before.method || predicate != before.predicate ||
           columns != splitColumns(before.columns);
}

bool TriggerDraft::changed() const { return dropped || isNew() || !(before == after); }

bool TriggerDraft::onlyEnabling() const {
    if (isNew() || dropped) return false;
    TriggerInfo same = after;
    same.enabled = before.enabled;
    return same == before && after.enabled != before.enabled;
}

bool TableDraft::changed() const { return changeCount() > 0; }

int TableDraft::changeCount() const {
    if (isNew()) return 1;  // the new table, columns and all
    int count = 0;
    if (after != before) ++count;
    if (commentAfter != commentBefore) ++count;
    if (keyChanged()) ++count;
    for (const ColumnDraft& c : columns) count += (c.changed() && !(c.isNew() && c.dropped)) ? 1 : 0;
    for (const ForeignKeyDraft& k : foreignKeys) count += (foreignKeyChanged(k) && !(k.isNew() && k.dropped)) ? 1 : 0;
    for (const IndexDraft& i : indexes) count += (indexTouched(i) && !(i.isNew() && i.dropped)) ? 1 : 0;
    for (const TriggerDraft& t : triggers) count += (t.changed() && !(t.isNew() && t.dropped)) ? 1 : 0;
    return count;
}

QString TableDraft::renamedColumn(const QString& loaded) const {
    for (const ColumnDraft& c : columns)
        if (!c.isNew() && c.before.name == loaded) return c.after.name;
    return loaded;
}

QStringList TableDraft::renamedColumns(const QStringList& loaded) const {
    QStringList out;
    out.reserve(loaded.size());
    for (const QString& name : loaded) out.append(renamedColumn(name));
    return out;
}

bool TableDraft::keyChanged() const { return keyAfter != renamedColumns(keyBefore); }

bool TableDraft::foreignKeyChanged(const ForeignKeyDraft& key) const {
    if (key.dropped || key.isNew()) return true;
    ConstraintInfo now = key.before;
    now.columns = renamedColumns(now.columns);
    if (now.target == before) {  // pointing at its own table, whose columns may be renamed too
        now.referencedColumns = renamedColumns(now.referencedColumns);
        now.target = after;
    }
    ConstraintInfo compared = key.after;
    if (compared.target == before) compared.target = after;
    return !sameKey(now, compared);
}

namespace {
QString quotedName(QString name) { return QLatin1Char('"') + name.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"'); }
}  // namespace

bool TableDraft::indexPartIs(const QString& part, const QString& column) {
    const QString first = part.section(QLatin1Char(' '), 0, 0);
    return first == column || first == quotedName(column);
}

QString TableDraft::renameInIndexPart(const QString& part, const QString& from, const QString& to) {
    const QString first = part.section(QLatin1Char(' '), 0, 0);
    const QString rest = part.mid(first.size());
    if (first == from) {
        static const QRegularExpression plain(QStringLiteral("^[a-z_][a-z0-9_$]*$"));
        return (plain.match(to).hasMatch() ? to : quotedName(to)) + rest;
    }
    // Quoted as Postgres writes it: "Mixed Case" stays quoted under its new name.
    if (first == quotedName(from)) return quotedName(to) + rest;
    // An expression, like lower(email) or (a + b).
    return renameColumnsInExpression(part, {{from, to}});
}

QString TableDraft::renameColumnsInExpression(const QString& text, const QHash<QString, QString>& renames) {
    using completion::Token;
    if (renames.isEmpty() || text.isEmpty()) return text;
    // Words an operand follows. After any other word, or after an operand, a name is
    // an operator class, a collation, NULLS FIRST's FIRST or a type, not a column.
    static const QSet<QString> leading{
        QStringLiteral("and"), QStringLiteral("or"), QStringLiteral("not"), QStringLiteral("is"), QStringLiteral("in"),
        QStringLiteral("case"), QStringLiteral("when"), QStringLiteral("then"), QStringLiteral("else"),
        QStringLiteral("between"), QStringLiteral("like"), QStringLiteral("ilike"), QStringLiteral("similar"),
        QStringLiteral("to"), QStringLiteral("escape"), QStringLiteral("from"), QStringLiteral("distinct"),
        QStringLiteral("any"), QStringLiteral("all"), QStringLiteral("some"), QStringLiteral("array"),
        QStringLiteral("where"), QStringLiteral("by"), QStringLiteral("on"), QStringLiteral("select")};
    QList<Token> tokens;
    for (const Token& t : completion::tokenize(text))
        if (t.kind != Token::Kind::Comment) tokens.append(t);
    QString out;
    int copied = 0;
    for (int i = 0; i < tokens.size(); ++i) {
        const Token& t = tokens[i];
        if (t.kind != Token::Kind::Word && t.kind != Token::Kind::Quoted) continue;
        const QString name = t.kind == Token::Kind::Quoted ? t.text : t.text.toLower();
        const auto to = renames.constFind(name);
        if (to == renames.cend()) continue;
        const Token* prev = i > 0 ? &tokens[i - 1] : nullptr;
        const Token* next = i + 1 < tokens.size() ? &tokens[i + 1] : nullptr;
        if (next && (next->kind == Token::Kind::Open || next->kind == Token::Kind::Dot)) continue;  // a function, a qualifier
        if (prev) {
            if (prev->kind == Token::Kind::Dot || prev->kind == Token::Kind::Quoted || prev->kind == Token::Kind::Close)
                continue;  // a field, or an operator class after an operand
            if (prev->kind == Token::Kind::Word && !leading.contains(prev->text.toLower())) continue;
            if (prev->text == u":" && i > 1 && tokens[i - 2].text == u":" && tokens[i - 2].end == prev->start)
                continue;  // a type after ::
        }
        out += QStringView(text).mid(copied, t.start - copied);
        out += quotedName(*to);  // quoted: the new name may be a keyword
        copied = t.end;
    }
    if (copied == 0) return text;
    out += QStringView(text).mid(copied);
    return out;
}

bool TableDraft::indexChanged(const IndexDraft& index) const {
    if (index.dropped || index.isNew()) return true;
    QStringList loaded = splitColumns(index.before.columns);
    QHash<QString, QString> renames;
    for (const ColumnDraft& c : columns)
        if (!c.isNew() && c.after.name != c.before.name) renames.insert(c.before.name, c.after.name);
    for (QString& part : loaded) {
        bool bare = false;
        for (const ColumnDraft& c : columns) {
            if (c.isNew() || c.after.name == c.before.name || !indexPartIs(part, c.before.name)) continue;
            part = renameInIndexPart(part, c.before.name, c.after.name);
            bare = true;
            break;
        }
        if (!bare) part = renameColumnsInExpression(part, renames);  // every name at once, so a swap stays a swap
    }
    const QString predicate = renameColumnsInExpression(index.before.predicate, renames);
    const QString method = index.before.method.isEmpty() ? QStringLiteral("btree") : index.before.method;
    return index.unique != index.before.unique || index.method != method || index.predicate != predicate ||
           index.columns != loaded;
}

bool TableDraft::indexOnlyRenamed(const IndexDraft& index) const {
    return !index.isNew() && !index.dropped && index.name != index.before.name && !indexChanged(index);
}

TableDraft TableDraft::from(const TableStructure& structure) {
    TableDraft draft;
    draft.before = draft.after = structure.table;
    draft.commentBefore = draft.commentAfter = structure.comment;
    for (const ColumnInfo& column : structure.columns) {
        draft.columns.append({column, column, false});
        if (column.primaryKey) draft.keyBefore.append(column.name);
    }
    for (const ConstraintInfo& c : structure.constraints) {
        if (c.kind == ConstraintInfo::Kind::PrimaryKey) {
            draft.keyName = c.name;
            if (!c.columns.isEmpty()) draft.keyBefore = c.columns;  // in the key's own order
        } else if (c.kind == ConstraintInfo::Kind::ForeignKey) {
            draft.foreignKeys.append({c, c, false});
        }
    }
    draft.keyAfter = draft.keyBefore;
    // Indexes a constraint made come and go with it.
    for (const IndexInfo& index : structure.indexes) {
        if (index.constraint || index.primary) continue;
        IndexDraft d;
        d.before = index;
        d.name = index.name;
        d.columns = splitColumns(index.columns);
        d.method = index.method.isEmpty() ? QStringLiteral("btree") : index.method;
        d.unique = index.unique;
        d.predicate = index.predicate;
        draft.indexes.append(d);
    }
    for (const TriggerInfo& trigger : structure.triggers) draft.triggers.append({trigger, trigger, false});
    return draft;
}

CommitPlan planCommit(const QList<DdlStep>& schema, const QList<ParamStatement>& rows) {
    CommitPlan plan;
    for (const DdlStep& step : schema) {
        if (!step.transactional) {
            plan.after.append(step);
            continue;
        }
        plan.statements.append({step.sql, {}, -1});
        plan.titles.append(step.title);
    }
    plan.schemaCount = int(plan.statements.size());
    plan.statements += rows;
    return plan;
}

QList<TableChanges> followSchema(const QList<TableChanges>& rows, const SchemaChanges& schema, QString* conflict) {
    QStringList problems;
    QList<TableChanges> out = rows;
    for (TableChanges& t : out) {
        const QString shown = t.table.schema + QLatin1Char('.') + t.table.name;
        bool droppedTable = false;
        for (const ObjectChange& o : schema.objects)
            droppedTable |= (o.kind == ObjectChange::Kind::DropTable && o.target == t.table) ||
                            (o.kind == ObjectChange::Kind::DropSchema && o.target.schema == t.table.schema);
        if (droppedTable) {
            problems.append(QCoreApplication::translate("SchemaChange", "%1 has row edits and is being deleted.").arg(shown));
            continue;
        }
        const TableDraft* draft = nullptr;
        for (const TableDraft& d : schema.tables)
            if (!d.isNew() && d.before == t.table) draft = &d;
        if (draft) {
            QSet<QString> dropped;
            for (const ColumnDraft& c : draft->columns)
                if (!c.isNew() && c.dropped) dropped.insert(c.before.name);
            const auto follow = [&](QList<CellValue>& cells, bool keep) {
                QList<CellValue> kept;
                for (CellValue cell : cells) {
                    if (dropped.contains(cell.column)) {
                        if (keep)
                            problems.append(QCoreApplication::translate("SchemaChange", "%1.%2 has row edits and is being dropped.")
                                                .arg(shown, cell.column));
                        else continue;  // only what it held, for History
                    }
                    cell.column = draft->renamedColumn(cell.column);
                    kept.append(cell);
                }
                cells = kept;
            };
            for (QList<RowChange>* list : {&t.deletes, &t.updates, &t.inserts})
                for (RowChange& row : *list) {
                    follow(row.key, true);
                    follow(row.values, true);
                    follow(row.original, false);
                }
            QStringList columns;
            for (const QString& c : std::as_const(t.columns))
                if (!dropped.contains(c)) columns.append(draft->renamedColumn(c));
            t.columns = columns;
            t.table = draft->after;
        }
        for (const ObjectChange& o : schema.objects)
            if (o.kind == ObjectChange::Kind::RenameSchema && o.target.schema == t.table.schema) t.table.schema = o.newTarget.schema;
    }
    problems.removeDuplicates();
    if (conflict) *conflict = problems.join(QLatin1Char('\n'));
    return problems.isEmpty() ? out : rows;
}

int SchemaChanges::changeCount() const {
    int count = int(objects.size());
    for (const TableDraft& t : tables) count += t.changeCount();
    return count;
}

namespace {

QString historyLiteral(const QString& value) {
    if (value.isNull()) return QStringLiteral("NULL");
    QString out = value;
    out.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

QString historyCells(const QList<CellValue>& cells) {
    QStringList parts;
    for (const CellValue& cell : cells) parts.append(cell.column + QStringLiteral(" = ") + historyLiteral(cell.value));
    return parts.join(QStringLiteral(", "));
}

}  // namespace

QString commitHistoryText(const CommitPlan& plan, const QList<TableChanges>& changes) {
    QStringList out;
    const auto statement = [&](int at) {
        if (at >= plan.statements.size()) return;
        const ParamStatement& st = plan.statements[at];
        QStringList params;
        for (int i = 0; i < st.params.size(); ++i)
            params.append(QStringLiteral("$%1 = %2").arg(i + 1).arg(historyLiteral(st.params[i])));
        out.append(st.sql + QLatin1Char(';') + (params.isEmpty() ? QString() : QStringLiteral("  -- ") + params.join(QStringLiteral(", "))));
    };
    int at = 0;
    for (; at < plan.schemaCount; ++at) statement(at);
    // Row statements follow the changes one to one: deletes, updates, inserts, table by table.
    for (const TableChanges& table : changes) {
        for (const RowChange& row : table.deletes) {
            statement(at++);
            if (!row.original.isEmpty()) out.append(QStringLiteral("-- was: ") + historyCells(row.original));
        }
        for (const RowChange& row : table.updates) {
            statement(at++);
            if (!row.original.isEmpty()) out.append(QStringLiteral("-- was: ") + historyCells(row.original));
        }
        for (qsizetype i = 0; i < table.inserts.size(); ++i) statement(at++);
    }
    for (; at < plan.statements.size(); ++at) statement(at);
    for (const DdlStep& step : plan.after) out.append(step.sql + QLatin1Char(';'));
    return out.join(QLatin1Char('\n'));
}

}  // namespace rowan
