#include "ResultModel.h"

#include "TableGridModel.h"

#include <algorithm>
#include <functional>

#include "ChangeSet.h"

ResultModel::ResultModel(QObject* parent) : QAbstractTableModel(parent) {}

void ResultModel::setResult(const QList<rowan::ColumnInfo>& columns, const QList<rowan::Row>& rows) {
    beginResetModel();
    columns_ = columns;
    rows_ = rows;
    shownInserts_ = 0;
    endResetModel();
}

void ResultModel::appendRows(const QList<rowan::Row>& rows) {
    if (rows.isEmpty()) return;
    const int first = rowCount();
    beginInsertRows({}, first, first + int(rows.size()) - 1);
    rows_.append(rows);
    endInsertRows();
}

// New rows for the table sit on top, as in its grid: a row below them is rows_[row - inserts].
int ResultModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : shownInserts_ + int(rows_.size());
}

int ResultModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : int(columns_.size());
}

int ResultModel::loaded(int row) const { return row - shownInserts_; }

bool ResultModel::isInserted(int row) const { return row >= 0 && row < shownInserts_; }

int ResultModel::liveInserts() const {
    const rowan::ChangeSet* set = isEditable() ? changes() : nullptr;
    return set ? set->insertCount() : 0;
}

// What a new row's unset cell will get, as the grid says it.
QString ResultModel::placeholder(int at) const {
    const rowan::ColumnInfo& info = tableColumns_[at];
    if (info.identity || info.generated) return QStringLiteral("generated");
    if (info.required()) return QStringLiteral("required");
    return info.defaultExpr;  // empty for NULL
}

QVariant ResultModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const rowan::ColumnInfo& column = columns_[index.column()];
    const int at = isEditable() ? index_.value(index.column(), -1) : -1;
    const rowan::ChangeSet* set = isEditable() ? changes() : nullptr;
    QString value;
    if (isInserted(index.row())) {
        const int insert = index.row();
        const bool known = set && insert < set->insertCount() && at >= 0;
        const bool unset = !known || !set->insertHasCell(insert, at);
        switch (role) {
        case TableGridModel::EditStateRole: return TableGridModel::InsertedRow;
        case TableGridModel::RowEditedRole: return false;
        case TableGridModel::DefaultRole: return unset;
        case TableGridModel::PlaceholderRole: return unset && at >= 0 ? QVariant(placeholder(at)) : QVariant();
        case TableGridModel::RequiredRole: return unset && at >= 0 && tableColumns_[at].required();
        default: break;
        }
        if (!unset) value = set->insertCell(insert, at);
    } else {
        const int row = loaded(index.row());
        if (row < 0 || row >= rows_.size()) return {};
        value = rows_[row][index.column()];
        if (role == TableGridModel::RowEditedRole)
            return set && set->rowState(fullRow(row)) == rowan::ChangeSet::RowState::Edited;
        if (role == TableGridModel::EditStateRole) {
            if (!set) return TableGridModel::Clean;
            const rowan::Row full = fullRow(row);
            if (set->rowState(full) == rowan::ChangeSet::RowState::Deleted) return TableGridModel::DeletedRow;
            return at >= 0 && set->isCellEdited(full, at) ? TableGridModel::EditedCell : TableGridModel::Clean;
        }
        if (set && at >= 0) value = set->cell(fullRow(row), at);
    }
    switch (role) {
    case Qt::DisplayRole:
    case Qt::EditRole:
        if (rowan::sqlvalue::isKeyword(value)) return rowan::sqlvalue::keyword(value);
        return value.isNull() && role == Qt::DisplayRole ? QStringLiteral("") : value;
    case Qt::TextAlignmentRole:
        return int(cellAlignment(column));
    case TableGridModel::NullRole:
        return value.isNull();
    case TableGridModel::KeywordRole:
        return rowan::sqlvalue::isKeyword(value);
    case TableGridModel::BooleanRole:
        return column.boolean;
    case TableGridModel::TimestampRole:
        return column.timestamp;
    case TableGridModel::NumericRole:
        return column.numeric;
    default:
        return {};
    }
}

void ResultModel::setSource(rowan::PendingChanges* staged, const rowan::TableRef& table,
                            const QList<rowan::ColumnInfo>& tableColumns, const QList<int>& index) {
    staged_ = staged;
    table_ = table;
    tableColumns_ = tableColumns;
    index_ = index;
    readOnly_.clear();
    syncInserts();
}

rowan::ChangeSet* ResultModel::changes() const { return staged_ ? staged_->find(table_) : nullptr; }

rowan::Row ResultModel::fullRow(int row) const {
    rowan::Row full(tableColumns_.size());
    for (int c = 0; c < index_.size() && c < rows_[row].size(); ++c)
        if (index_[c] >= 0) full[index_[c]] = rows_[row][c];
    return full;
}

bool ResultModel::isColumnEditable(int column) const {
    const int at = isEditable() ? index_.value(column, -1) : -1;
    return at >= 0 && tableColumns_[at].writable();
}

bool ResultModel::isDeleted(int row) const {
    const rowan::ChangeSet* set = changes();
    const int r = loaded(row);
    return set && !isInserted(row) && r >= 0 && r < rows_.size() &&
           set->rowState(fullRow(r)) == rowan::ChangeSet::RowState::Deleted;
}

Qt::ItemFlags ResultModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags flags = QAbstractTableModel::flags(index);
    if (index.isValid() && isColumnEditable(index.column()) && !isDeleted(index.row())) flags |= Qt::ItemIsEditable;
    return flags;
}

bool ResultModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (role != Qt::EditRole) return false;
    // Typed empty text can't mean NULL, so it leaves a NULL alone.
    const QString text = value.toString();
    if (text.isEmpty() && index.data(TableGridModel::NullRole).toBool() && !isInserted(index.row())) return false;
    return setValues({{index, text}}) > 0;
}

int ResultModel::setValues(const QList<std::pair<QModelIndex, QString>>& values) {
    QList<std::pair<QModelIndex, QString>> changed;
    for (const auto& [index, value] : values) {
        if (!index.isValid() || !(flags(index) & Qt::ItemIsEditable)) continue;
        const bool unset = index.data(TableGridModel::DefaultRole).toBool();
        const QString shown = index.data(Qt::EditRole).toString();
        const bool shownNull = index.data(TableGridModel::NullRole).toBool();
        if (!unset && shownNull == value.isNull() && shown == value) continue;
        changed.append({index, value});
    }
    if (changed.isEmpty()) return 0;
    staged_->snapshot();
    rowan::ChangeSet& set = staged_->forTable(table_, tableColumns_);
    for (const auto& [index, value] : changed) {
        if (isInserted(index.row())) set.setInsertCell(index.row(), index_[index.column()], value);
        else set.setCell(fullRow(loaded(index.row())), index_[index.column()], value);
    }
    for (const auto& [index, value] : changed) emit dataChanged(index, index);
    emit changesChanged();
    return int(changed.size());
}

// Like a checkbox column in a spreadsheet: all on unless they already are.
void ResultModel::toggleBooleans(const QModelIndexList& indexes) {
    QModelIndexList targets;
    for (const QModelIndex& index : indexes)
        if (index.data(TableGridModel::BooleanRole).toBool() && (flags(index) & Qt::ItemIsEditable)) targets.append(index);
    if (targets.isEmpty()) return;
    bool allOn = true;
    for (const QModelIndex& index : targets)
        if (index.data(TableGridModel::DefaultRole).toBool() || index.data(Qt::EditRole).toString() != u"t") allOn = false;
    const QString value = allOn ? QStringLiteral("f") : QStringLiteral("t");
    QList<std::pair<QModelIndex, QString>> values;
    for (const QModelIndex& index : targets) values.append({index, value});
    setValues(values);
}

// Why a copy of a row couldn't be saved, or empty when it could: a required column
// of the table that the result doesn't have would be left with nothing.
QString ResultModel::duplicateBlocker() const {
    if (!isEditable()) return readOnly_;
    for (int c = 0; c < tableColumns_.size(); ++c)
        if (tableColumns_[c].required() && !index_.contains(c))
            return tr("%1 needs a value and isn't in the result, so a copy couldn't be saved. Add it to the SELECT.")
                .arg(tableColumns_[c].name);
    return {};
}

// Copies on top, staged as new rows. The key and computed columns are left for the
// server, as the grid's Duplicate leaves them.
void ResultModel::duplicateRows(const QList<int>& rows) {
    if (!duplicateBlocker().isEmpty() || rows.isEmpty()) return;
    QList<int> sources;
    for (int row : rows)
        if (row >= 0 && row < rowCount()) sources.append(row);
    if (sources.isEmpty()) return;
    std::sort(sources.begin(), sources.end());
    // The values first, as shown: an insert shifts every row below it.
    QList<QHash<int, QString>> copies;
    for (int row : sources) {
        QHash<int, QString> copy;
        for (int c = 0; c < columns_.size(); ++c) {
            const int at = index_.value(c, -1);
            if (at < 0) continue;
            const rowan::ColumnInfo& column = tableColumns_[at];
            if (column.identity || !column.writable()) continue;
            const QModelIndex cell = index(row, c);
            if (cell.data(TableGridModel::DefaultRole).toBool()) continue;
            copy.insert(at, cell.data(TableGridModel::NullRole).toBool() ? QString() : cell.data(Qt::EditRole).toString());
        }
        copies.append(copy);
    }
    staged_->snapshot();
    rowan::ChangeSet& set = staged_->forTable(table_, tableColumns_);
    // Each new row goes on top, so add the last first to keep their order.
    for (auto it = copies.crbegin(); it != copies.crend(); ++it) {
        set.addInsert();
        for (auto cell = it->begin(); cell != it->end(); ++cell) set.setInsertCell(0, cell.key(), cell.value());
    }
    syncInserts();
    emit changesChanged();
}

void ResultModel::deleteRows(const QList<int>& rows) {
    if (!isEditable() || rows.isEmpty()) return;
    staged_->snapshot();
    rowan::ChangeSet& set = staged_->forTable(table_, tableColumns_);
    QList<int> sorted = rows;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());  // new rows shift as they go
    for (int row : sorted) {
        if (isInserted(row)) {
            if (row < set.insertCount()) set.removeInsert(row);
        } else if (const int r = loaded(row); r >= 0 && r < rows_.size()) {
            set.deleteRow(fullRow(r));
        }
    }
    syncInserts();
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    emit changesChanged();
}

void ResultModel::restoreRows(const QList<int>& rows) {
    rowan::ChangeSet* set = changes();
    if (!set || rows.isEmpty()) return;
    staged_->snapshot();
    for (int row : rows)
        if (const int r = loaded(row); !isInserted(row) && r >= 0 && r < rows_.size()) set->restoreRow(fullRow(r));
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    emit changesChanged();
}

// The table's new rows, staged here or in its grid, shown on top. More of them came
// in at the top; fewer, and they're redrawn from scratch.
void ResultModel::syncInserts() {
    const int live = liveInserts();
    if (live == shownInserts_) return;
    if (live > shownInserts_) {
        beginInsertRows({}, 0, live - shownInserts_ - 1);
        shownInserts_ = live;
        endInsertRows();
        return;
    }
    beginResetModel();
    shownInserts_ = live;
    endResetModel();
}

void ResultModel::stagedChangedElsewhere() {
    if (!isEditable()) return;
    syncInserts();
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
}

bool ResultModel::matches(int row, const QList<rowan::CellValue>& key) const {
    if (key.isEmpty()) return false;
    const rowan::Row full = fullRow(row);
    for (const rowan::CellValue& part : key) {
        int c = 0;
        while (c < tableColumns_.size() && tableColumns_[c].name != part.column) ++c;
        if (c == tableColumns_.size() || full[c].isNull() != part.value.isNull() || full[c] != part.value) return false;
    }
    return true;
}

// The rows as the server saved them: updated in place, deleted ones gone, new ones
// on top as rows of the result.
void ResultModel::applyCommitted(const QList<Committed>& committed) {
    if (!isEditable()) return;
    beginResetModel();
    for (const Committed& table : committed) {
        if (table.table.schema != table_.schema || table.table.name != table_.name) continue;
        for (const Committed::Update& update : table.updated) {
            for (int r = 0; r < rows_.size(); ++r) {
                if (!matches(r, update.key)) continue;
                for (int c = 0; c < index_.size(); ++c) {
                    if (index_[c] < 0) continue;
                    if (!update.saved.isEmpty()) {
                        if (index_[c] < update.saved.size()) rows_[r][c] = update.saved[index_[c]];
                        continue;
                    }
                    for (const rowan::CellValue& value : update.values)
                        if (value.column == tableColumns_[index_[c]].name && !rowan::sqlvalue::isKeyword(value.value))
                            rows_[r][c] = value.value;
                }
            }
        }
        for (const QList<rowan::CellValue>& key : table.deleted)
            for (int r = int(rows_.size()) - 1; r >= 0; --r)
                if (matches(r, key)) rows_.removeAt(r);
        QList<rowan::Row> added;
        for (const rowan::Row& saved : table.inserted) {
            if (saved.isEmpty()) continue;
            rowan::Row row(columns_.size());
            for (int c = 0; c < index_.size(); ++c)
                if (index_[c] >= 0 && index_[c] < saved.size()) row[c] = saved[index_[c]];
            added.append(row);
        }
        rows_ = added + rows_;
    }
    shownInserts_ = liveInserts();
    endResetModel();
}

QVariant ResultModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || section >= columns_.size()) return {};
    if (role == Qt::DisplayRole) return columns_[section].name;
    if (role == Qt::TextAlignmentRole)
        return int(cellAlignment(columns_[section]));
    return {};
}
