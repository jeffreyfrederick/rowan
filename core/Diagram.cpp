#include "Diagram.h"

#include <QMap>
#include <QSet>

#include <functional>

#include <algorithm>

namespace rowan::diagram {

QString keyOf(const TableRef& table) { return table.schema + u'.' + table.name; }

QHash<QString, int> groups(const QList<CatalogTable>& tables, const QList<CatalogForeignKey>& keys) {
    // Union-find over the tables shown; a key to a table not shown links nothing.
    QHash<QString, QString> parent;
    for (const CatalogTable& t : tables) parent.insert(keyOf(t.ref), keyOf(t.ref));
    std::function<QString(const QString&)> root = [&](const QString& k) -> QString {
        QString r = k;
        while (parent.value(r) != r) r = parent.value(r);
        return r;
    };
    QSet<QString> linked;
    for (const CatalogForeignKey& key : keys) {
        const QString a = keyOf(key.from), b = keyOf(key.to);
        if (!parent.contains(a) || !parent.contains(b) || a == b) continue;
        linked.insert(a);
        linked.insert(b);
        const QString ra = root(a), rb = root(b);
        if (ra != rb) parent[std::max(ra, rb)] = std::min(ra, rb);
    }
    QMap<QString, QStringList> members;  // by root, in name order
    for (const CatalogTable& t : tables)
        if (linked.contains(keyOf(t.ref))) members[root(keyOf(t.ref))].append(keyOf(t.ref));
    QList<QStringList> ordered = members.values();
    std::stable_sort(ordered.begin(), ordered.end(), [](const QStringList& a, const QStringList& b) {
        if (a.size() != b.size()) return a.size() > b.size();
        return *std::min_element(a.begin(), a.end()) < *std::min_element(b.begin(), b.end());
    });
    QHash<QString, int> out;
    for (const CatalogTable& t : tables) out.insert(keyOf(t.ref), -1);
    for (int g = 0; g < ordered.size(); ++g)
        for (const QString& k : ordered[g]) out.insert(k, g);
    return out;
}

QHash<QString, QPointF> layout(const QList<Box>& boxes, const QHash<QString, int>& groups, Order order, double width,
                               double gap) {
    QList<Box> sorted = boxes;
    const auto byName = [](const Box& a, const Box& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; };
    switch (order) {
    case Order::Name: std::stable_sort(sorted.begin(), sorted.end(), byName); break;
    case Order::ColumnCount:
        std::stable_sort(sorted.begin(), sorted.end(), [&](const Box& a, const Box& b) {
            return a.columns != b.columns ? a.columns > b.columns : byName(a, b);
        });
        break;
    case Order::Groups:
        // Each group together, in its own order, then the tables with no keys.
        std::stable_sort(sorted.begin(), sorted.end(), [&](const Box& a, const Box& b) {
            const int ga = groups.value(a.key, -1), gb = groups.value(b.key, -1);
            if (ga != gb) return ga < 0 ? false : gb < 0 ? true : ga < gb;
            return byName(a, b);
        });
        break;
    }
    QHash<QString, QPointF> out;
    double x = 0, y = 0, rowHeight = 0;
    for (const Box& box : std::as_const(sorted)) {
        if (x > 0 && x + box.size.width() > width) {  // full: the next row
            x = 0;
            y += rowHeight + gap;
            rowHeight = 0;
        }
        out.insert(box.key, QPointF(x, y));
        x += box.size.width() + gap;
        rowHeight = std::max(rowHeight, box.size.height());
    }
    return out;
}

Model model(const Catalog& catalog, const QString& schema, const SchemaChanges& staged) {
    Model out;
    QHash<QString, int> at;  // by the loaded key
    for (const CatalogTable& t : catalog.tables) {
        if (t.ref.schema != schema || t.kind != TableInfo::Kind::Table) continue;
        at.insert(keyOf(t.ref), int(out.tables.size()));
        out.tables.append({t.ref, t.ref, t.columns});
    }
    for (const CatalogForeignKey& key : catalog.foreignKeys)
        if (at.contains(keyOf(key.from)) && at.contains(keyOf(key.to)))
            out.links.append({key.name, key.from, key.fromColumns, key.to, key.toColumns});
    for (const ObjectChange& change : staged.objects)
        if (change.kind == ObjectChange::Kind::DropTable && at.contains(keyOf(change.target)))
            out.tables[at.value(keyOf(change.target))].dropped = true;
    QHash<QString, TableRef> renamed;  // loaded key → as it'll be
    for (const TableDraft& draft : staged.tables) {
        if (draft.after.schema != schema && draft.before.schema != schema) continue;
        Table* t = nullptr;
        if (draft.isNew()) {
            out.tables.append({draft.after, {}, {}, true});
            t = &out.tables.last();
        } else if (at.contains(keyOf(draft.before))) {
            t = &out.tables[at.value(keyOf(draft.before))];
            t->ref = draft.after;
            t->changed = true;
            renamed.insert(keyOf(draft.before), draft.after);
        }
        if (!t) continue;
        if (!draft.columns.isEmpty()) {
            t->columns.clear();
            for (const ColumnDraft& c : draft.columns)
                if (!c.dropped) t->columns.append({c.after.name, c.after.typeName, draft.keyAfter.contains(c.after.name)});
        }
        for (const ForeignKeyDraft& key : draft.foreignKeys) {
            if (key.isNew()) {
                if (!key.dropped && key.after.target.schema == schema)
                    out.links.append({key.after.name, draft.after, key.after.columns, key.after.target, key.after.referencedColumns, true});
                continue;
            }
            for (Link& link : out.links)
                if (link.name == key.before.name && link.from == draft.before) {
                    link.dropped = key.dropped;
                    link.fromColumns = key.after.columns;
                    link.toColumns = key.after.referencedColumns;
                }
        }
    }
    // A renamed table's keys, both ways, follow its new name.
    for (Link& link : out.links) {
        if (renamed.contains(keyOf(link.from))) link.from = renamed.value(keyOf(link.from));
        if (renamed.contains(keyOf(link.to))) link.to = renamed.value(keyOf(link.to));
    }
    return out;
}

QHash<QString, int> groups(const Model& model) {
    QList<CatalogTable> tables;
    for (const Table& t : model.tables) tables.append({t.ref, TableInfo::Kind::Table, t.columns});
    QList<CatalogForeignKey> keys;
    for (const Link& link : model.links)
        if (!link.dropped) keys.append({link.name, link.from, link.fromColumns, link.to, link.toColumns});
    return groups(tables, keys);
}

}  // namespace rowan::diagram
