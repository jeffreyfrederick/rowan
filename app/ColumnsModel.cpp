#include "ColumnsModel.h"

#include <QIcon>
#include <QSet>
#include <QPixmap>

#include "TableGridModel.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

using rowan::ColumnDraft;
using rowan::ColumnInfo;

namespace {

bool sameNullable(const ColumnDraft& c) { return c.before.notNull == c.after.notNull; }

}  // namespace

ColumnsModel::ColumnsModel(QObject* parent) : QAbstractTableModel(parent) {}

QStringList ColumnsModel::commonTypes() {
    return {"integer", "bigint", "smallint", "serial", "bigserial", "numeric", "numeric(10,2)", "real", "double precision",
            "text", "varchar(255)", "char(1)", "boolean", "date", "time", "timestamp", "timestamptz", "interval",
            "uuid", "json", "jsonb", "bytea", "inet", "cidr", "text[]", "integer[]"};
}

QStringList ColumnsModel::commonDefaults() {
    return {QString(), "NULL", "CURRENT_TIMESTAMP", "now()", "gen_random_uuid()", "0", "''", "true", "false", advancedChoice()};
}

QString ColumnsModel::advancedChoice() { return tr("Advanced…"); }

void ColumnsModel::setDraft(const rowan::TableDraft& draft, bool editable) {
    beginResetModel();
    draft_ = draft;
    editable_ = editable;
    endResetModel();
}

int ColumnsModel::rowOf(const QString& name) const {
    for (int r = 0; r < draft_.columns.size(); ++r)
        if (draft_.columns[r].after.name == name) return r;
    return -1;
}

int ColumnsModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(draft_.columns.size()); }
int ColumnsModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QString ColumnsModel::foreignKeyText(const rowan::ConstraintInfo& key) {
    return QStringLiteral("%1(%2)").arg(key.target.name, key.referencedColumns.join(QStringLiteral(", ")));
}

int ColumnsModel::foreignKeyFor(int row) const {
    if (row < 0 || row >= draft_.columns.size()) return -1;
    const QString name = draft_.columns[row].after.name;
    for (int k = 0; k < draft_.foreignKeys.size(); ++k)
        if (!draft_.foreignKeys[k].dropped && draft_.foreignKeys[k].after.columns.contains(name)) return k;
    return -1;
}

QVariant ColumnsModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case Name: return tr("column_name");
    case Type: return tr("data_type");
    case Nullable: return tr("is_nullable");
    case Default: return tr("column_default");
    case ForeignKey: return tr("foreign_key");
    case Comment: return tr("comment");
    default: return {};
    }
}

QVariant ColumnsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= draft_.columns.size()) return {};
    const ColumnDraft& c = draft_.columns[index.row()];
    const ColumnInfo& a = c.after;
    // Generated and identity columns show what they are; their own forms come later.
    const auto value = [&]() -> QString {
        switch (index.column()) {
        case Name: return a.name;
        case Type: return a.typeName;
        case Nullable: return a.notNull ? QStringLiteral("f") : QStringLiteral("t");  // is_nullable
        case Default:
            if (a.generated) return tr("generated: %1").arg(a.expression);
            if (a.identityAlways) return tr("identity, always");
            if (a.identity && a.defaultExpr.isEmpty()) return tr("identity");
            return a.defaultExpr;
        case ForeignKey: {
            const int key = foreignKeyFor(index.row());
            return key < 0 ? QString() : foreignKeyText(draft_.foreignKeys[key].after);
        }
        case Comment: return a.comment;
        default: return {};
        }
    };
    const QString text = value();
    // Empty reads as a faint dash, so it can't pass for not loaded yet; editing starts empty.
    const bool dash = text.isEmpty() && index.column() != Name && index.column() != Type;
    switch (role) {
    case Qt::DisplayRole: return dash ? QStringLiteral("—") : text;
    case Qt::EditRole: return text;
    case KeyRole: return index.column() == Name && draft_.keyAfter.contains(a.name);
    case TableGridModel::KeywordRole: return dash;
    case Qt::ToolTipRole: return index.column() == ForeignKey ? tr("Double-click to set where it points") : QVariant();
    case TableGridModel::BooleanRole: return index.column() == Nullable;
    case TableGridModel::NullRole: return false;
    case TableGridModel::ForeignKeyRole: return false;
    case TableGridModel::EditStateRole: {
        if (c.dropped) return TableGridModel::DeletedRow;
        if (c.isNew()) return TableGridModel::InsertedRow;
        bool edited = false;
        switch (index.column()) {
        case Name: edited = a.name != c.before.name; break;
        case Type: edited = a.typeName != c.before.typeName; break;
        case Nullable: edited = !sameNullable(c); break;
        case Default: edited = a.defaultExpr != c.before.defaultExpr; break;
        case Comment: edited = a.comment != c.before.comment; break;
        case ForeignKey: {
            const int key = foreignKeyFor(index.row());
            edited = key >= 0 && draft_.foreignKeyChanged(draft_.foreignKeys[key]);
            break;
        }
        default: break;
        }
        return edited ? TableGridModel::EditedCell : TableGridModel::Clean;
    }
    case Qt::DecorationRole: {
        if (index.column() != Name) return {};
        if (draft_.keyAfter.contains(a.name))
            return uikit::icons::icon(QStringLiteral("key-round"), uikit::color(uikit::Token::Warning), uikit::metric::iconSmall);
        // Every name keeps the key's room, so keyed and plain names line up.
        QPixmap blank(uikit::metric::iconSmall, uikit::metric::iconSmall);
        blank.fill(Qt::transparent);
        return QIcon(blank);
    }
    case Qt::TextAlignmentRole: return int(Qt::AlignLeft | Qt::AlignVCenter);
    default: return {};
    }
}

Qt::ItemFlags ColumnsModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags out = QAbstractTableModel::flags(index);
    if (!editable_ || !index.isValid()) return out;
    const ColumnDraft& c = draft_.columns[index.row()];
    // A dropped column waits to be restored; the foreign key edits in its own sheet.
    if (c.dropped || index.column() == ForeignKey) return out;
    if (index.column() == Default && (c.after.generated || c.after.identityAlways)) return out;
    return out | Qt::ItemIsEditable;
}

bool ColumnsModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (role != Qt::EditRole || !(flags(index) & Qt::ItemIsEditable)) return false;
    ColumnInfo& a = draft_.columns[index.row()].after;
    const QString text = value.toString();
    switch (index.column()) {
    case Name: {
        const QString name = text.trimmed();
        if (name.isEmpty() || name == a.name) return false;
        if (rowOf(name) >= 0) return false;  // two columns can't share a name
        // The key and foreign keys follow the column to its new name.
        for (QString& key : draft_.keyAfter)
            if (key == a.name) key = name;
        for (rowan::ForeignKeyDraft& fk : draft_.foreignKeys) {
            for (QString& column : fk.after.columns)
                if (column == a.name) column = name;
            if (fk.after.target == draft_.before || fk.after.target == draft_.after)  // pointing at this table
                for (QString& column : fk.after.referencedColumns)
                    if (column == a.name) column = name;
        }
        for (rowan::IndexDraft& ix : draft_.indexes) {
            for (QString& column : ix.columns) column = rowan::TableDraft::renameInIndexPart(column, a.name, name);
            ix.predicate = rowan::TableDraft::renameColumnsInExpression(ix.predicate, {{a.name, name}});
        }
        a.name = name;
        break;
    }
    case Type:
        if (text.trimmed().isEmpty() || text.trimmed() == a.typeName) return false;
        a.typeName = text.trimmed();
        break;
    case Nullable: {
        // As text: a QVariant of "f" would read as true.
        const bool nullable = value.typeId() == QMetaType::Bool ? value.toBool() : (text == u"t" || text == u"true");
        if (nullable == !a.notNull) return false;
        a.notNull = !nullable;
        break;
    }
    case Default:
        if (text.trimmed() == a.defaultExpr) return false;
        a.defaultExpr = text.trimmed() == u"NULL" && !a.defaultExpr.isEmpty() ? QString() : text.trimmed();
        break;
    case Comment:
        if (text == a.comment) return false;
        a.comment = text;
        break;
    default: return false;
    }
    edited();
    return true;
}

int ColumnsModel::addColumn() {
    if (!editable_) return -1;
    int n = 1;
    while (rowOf(QStringLiteral("column_%1").arg(n)) >= 0) ++n;
    ColumnInfo column;
    column.name = QStringLiteral("column_%1").arg(n);
    column.typeName = QStringLiteral("text");
    const int row = int(draft_.columns.size());
    beginInsertRows({}, row, row);
    draft_.columns.append({{}, column, false});
    endInsertRows();
    edited();
    return row;
}

void ColumnsModel::removeColumns(QList<int> rows) {
    if (!editable_ || rows.isEmpty()) return;
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    // Rows stay where they are (the list keeps its place); only new ones go.
    for (int row : rows) {
        if (row < 0 || row >= draft_.columns.size()) continue;
        if (draft_.columns[row].isNew()) {
            beginRemoveRows({}, row, row);
            draft_.columns.removeAt(row);
            endRemoveRows();
            continue;
        }
        rowan::ColumnDraft& column = draft_.columns[row];
        if (column.dropped) continue;
        column.dropped = true;
        // Its place in the key, its foreign keys and its indexes go with it, as
        // DROP COLUMN takes them; noted, so restoring it brings them back.
        const QString name = column.after.name;
        column.tookKey = draft_.keyAfter.removeAll(name) > 0;
        column.tookForeignKeys.clear();
        column.tookIndexes.clear();
        // One already taken by another column is noted too, so either one's restore
        // can bring it back; one the user dropped stays dropped.
        for (rowan::ForeignKeyDraft& fk : draft_.foreignKeys) {
            if (!fk.after.columns.contains(name) || fk.isNew()) {
                if (fk.after.columns.contains(name)) fk.dropped = true;
                continue;
            }
            if (fk.dropped && !takenByColumn(&ColumnDraft::tookForeignKeys, fk.before.name)) continue;
            fk.dropped = true;
            column.tookForeignKeys.append(fk.before.name);
        }
        for (rowan::IndexDraft& ix : draft_.indexes) {
            if (!indexUses(ix, column)) continue;
            if (ix.isNew()) {
                ix.dropped = true;
                continue;
            }
            if (ix.dropped && !takenByColumn(&ColumnDraft::tookIndexes, ix.before.name)) continue;
            ix.dropped = true;
            column.tookIndexes.append(ix.before.name);
        }
    }
    edited();
}

bool ColumnsModel::takenByColumn(QStringList ColumnDraft::*list, const QString& name) const {
    for (const ColumnDraft& c : draft_.columns)
        if (c.dropped && (c.*list).contains(name)) return true;
    return false;
}

bool ColumnsModel::indexUses(const rowan::IndexDraft& index, const ColumnDraft& column) {
    bool uses = !index.isNew() && index.before.uses.contains(column.before.name);
    for (const QString& part : index.columns) uses |= rowan::TableDraft::indexPartIs(part, column.after.name);
    return uses;
}

// Whether a key or index still needs a column that's dropped.
bool ColumnsModel::needsDropped(const rowan::IndexDraft* index, const rowan::ForeignKeyDraft* key) const {
    for (const ColumnDraft& c : draft_.columns) {
        if (!c.dropped) continue;
        if (index && indexUses(*index, c)) return true;
        if (key && key->after.columns.contains(c.after.name)) return true;
    }
    return false;
}

void ColumnsModel::restoreColumns(const QList<int>& rows) {
    if (!editable_) return;
    bool any = false;
    for (int row : rows) {
        if (row < 0 || row >= draft_.columns.size() || !draft_.columns[row].dropped) continue;
        rowan::ColumnDraft& column = draft_.columns[row];
        column.dropped = false;
        any = true;
        const QString name = column.after.name;
        if (std::exchange(column.tookKey, false) && !draft_.keyAfter.contains(name)) {
            // Back in its place when the key is otherwise as loaded.
            QStringList key = draft_.keyAfter;
            key.append(name);
            const QStringList loaded = draft_.renamedColumns(draft_.keyBefore);
            draft_.keyAfter = QSet<QString>(key.begin(), key.end()) == QSet<QString>(loaded.begin(), loaded.end()) ? loaded : key;
        }
        const QStringList keys = std::exchange(column.tookForeignKeys, {});
        const QStringList indexes = std::exchange(column.tookIndexes, {});
        // By name, so keys and indexes added or removed meanwhile don't shift them.
        for (rowan::ForeignKeyDraft& fk : draft_.foreignKeys) {
            if (!fk.dropped || !fk.after.columns.contains(name) || needsDropped(nullptr, &fk)) continue;
            if (fk.isNew() || keys.contains(fk.before.name) || takenByColumn(&ColumnDraft::tookForeignKeys, fk.before.name))
                fk.dropped = false;
        }
        for (rowan::IndexDraft& ix : draft_.indexes) {
            if (!ix.dropped || !indexUses(ix, column) || needsDropped(&ix, nullptr)) continue;
            if (ix.isNew() || indexes.contains(ix.before.name) || takenByColumn(&ColumnDraft::tookIndexes, ix.before.name))
                ix.dropped = false;
        }
    }
    if (!any) return;
    emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
    edited();
}

void ColumnsModel::edited() {
    emit dataChanged(index(0, 0), index(qMax(0, rowCount() - 1), ColumnCount - 1));
    emit draftEdited(draft_);
}
