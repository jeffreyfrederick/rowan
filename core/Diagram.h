#pragma once

#include <QHash>
#include <QList>
#include <QPointF>
#include <QSizeF>
#include <QString>

#include "SchemaChange.h"
#include "Types.h"

// The ER diagram's arithmetic, apart from drawing it: which tables share a color
// and where each box goes.
namespace rowan::diagram {

QString keyOf(const TableRef& table);  // "schema.name"

// What the diagram draws: one schema's tables and the keys between them, with
// what's staged drawn in: a table renamed or new, a table or key to be dropped.
struct Table {
    TableRef ref;     // as it'll be
    TableRef loaded;  // as the server has it; empty for a new one
    QList<CatalogColumn> columns;
    bool isNew = false;
    bool dropped = false;
    bool changed = false;  // renamed, or its columns or keys changed
};
struct Link {
    QString name;
    TableRef from;
    QStringList fromColumns;
    TableRef to;
    QStringList toColumns;
    bool isNew = false;
    bool dropped = false;
};
struct Model {
    QList<Table> tables;
    QList<Link> links;  // between the schema's own tables
};
Model model(const Catalog& catalog, const QString& schema, const SchemaChanges& staged);

// Tables joined by foreign keys, directly or through others, share a group and
// a color; a table with no foreign key either way has none (-1).
// Groups are numbered from 0, the biggest first, then by their first name.
QHash<QString, int> groups(const QList<CatalogTable>& tables, const QList<CatalogForeignKey>& keys);
QHash<QString, int> groups(const Model& model);  // the same, keys to be dropped left out

struct Box {
    QString key;
    QSizeF size;
    QString name;     // what Sort by Name orders by
    int columns = 0;  // what Sort by Column Count orders by
};
enum class Order {
    Groups,        // Rearrange: each group together, biggest first, then the rest
    Name,          // Sort > Name
    ColumnCount,   // Sort > Column Count, most first
};
// Boxes in rows, left to right, a new row when the next wouldn't fit in width.
QHash<QString, QPointF> layout(const QList<Box>& boxes, const QHash<QString, int>& groups, Order order, double width,
                               double gap);

}  // namespace rowan::diagram
