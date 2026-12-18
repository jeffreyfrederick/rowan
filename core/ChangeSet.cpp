#include "ChangeSet.h"

#include <algorithm>
#include <iterator>

#include <QStringList>

namespace rowan {
namespace {

// Same text must mean same key, and NULL must differ from empty.
void appendKeyPart(QString* key, const QString& value) {
    if (value.isNull()) key->append(QChar(0x1));
    else *key += value;
    key->append(QChar(0x1F));
}

}  // namespace

ChangeSet::ChangeSet(const TableRef& table, const QList<ColumnInfo>& columns) : table_(table), columns_(columns) {
    for (int i = 0; i < columns.size(); ++i)
        if (columns[i].primaryKey) keyIndexes_.append(i);
}

QString ChangeSet::keyOf(const Row& row) const {
    QString key;
    for (int index : keyIndexes_) appendKeyPart(&key, row[index]);
    return key;
}

void ChangeSet::setCell(const Row& row, int column, const QString& value) {
    if (!hasPrimaryKey()) return;  // rule 7: never guess a row identity
    if (!columns_[column].writable()) return;  // the server owns it
    const QString key = keyOf(row);
    if (deletes_.contains(key)) return;  // restore it first
    const QString& loaded = row[column];
    const bool same = loaded.isNull() == value.isNull() && loaded == value;

    auto it = edits_.find(key);
    if (same) {
        if (it == edits_.end()) return;
        it->cells.remove(column);
        if (it->cells.isEmpty()) edits_.erase(it);
        return;
    }
    if (it == edits_.end()) it = edits_.insert(key, {row, {}});
    it->cells.insert(column, value);
}

void ChangeSet::deleteRow(const Row& row) {
    if (!hasPrimaryKey()) return;
    const QString key = keyOf(row);
    edits_.remove(key);  // a deleted row's edits no longer mean anything
    deletes_.insert(key, row);
}

void ChangeSet::restoreRow(const Row& row) { deletes_.remove(keyOf(row)); }

void ChangeSet::addInsert() {
    inserts_.prepend({});
    if (failedInsert_ >= 0) ++failedInsert_;  // new rows go on top
}

void ChangeSet::removeInsert(int index) {
    inserts_.removeAt(index);
    if (index == failedInsert_) failedInsert_ = -1;
    else if (index < failedInsert_) --failedInsert_;
}

void ChangeSet::setInsertCell(int index, int column, const QString& value) {
    if (columns_[column].writable()) inserts_[index].insert(column, value);
}

ChangeSet::Missing ChangeSet::firstIncomplete() const {
    for (int i = 0; i < inserts_.size(); ++i) {
        Missing missing;
        for (int c = 0; c < columns_.size(); ++c) {
            const ColumnInfo& column = columns_[c];
            const auto cell = inserts_[i].find(c);
            // Unset needs a default to fall back on; an explicit NULL never fits NOT NULL.
            const bool empty = cell == inserts_[i].end() ? column.required() : column.notNull && cell->isNull();
            if (empty) missing.columns.append(column.name);
        }
        if (!missing.columns.isEmpty()) {
            missing.insert = i;
            return missing;
        }
    }
    return {};
}

void ChangeSet::markInsertFailed(int index) {
    clearFailure();
    failedInsert_ = index;
}

bool ChangeSet::insertHasCell(int index, int column) const { return inserts_[index].contains(column); }

QString ChangeSet::insertCell(int index, int column) const { return inserts_[index].value(column); }

ChangeSet::RowState ChangeSet::rowState(const Row& row) const {
    const QString key = keyOf(row);
    if (deletes_.contains(key)) return RowState::Deleted;
    return edits_.contains(key) ? RowState::Edited : RowState::Clean;
}

bool ChangeSet::isCellEdited(const Row& row, int column) const {
    const auto it = edits_.find(keyOf(row));
    return it != edits_.end() && it->cells.contains(column);
}

QString ChangeSet::cell(const Row& row, int column) const {
    const auto it = edits_.find(keyOf(row));
    if (it != edits_.end()) {
        const auto cell = it->cells.find(column);
        if (cell != it->cells.end()) return *cell;
    }
    return row[column];
}

int ChangeSet::changeCount() const { return int(edits_.size() + deletes_.size() + inserts_.size()); }

TableChanges ChangeSet::changes() const {
    TableChanges out;
    out.table = table_;
    for (const ColumnInfo& column : columns_) out.columns.append(column.name);

    const auto keyFields = [this](const Row& row) {
        QList<CellValue> key;
        for (int index : keyIndexes_) key.append({columns_[index].name, row[index]});
        return key;
    };
    for (const Row& row : deletes_) {
        RowChange change{keyFields(row), {}, {}};
        for (int column = 0; column < columns_.size() && column < row.size(); ++column)
            change.original.append({columns_[column].name, row[column]});
        out.deletes.append(change);
    }
    for (const RowEdit& edit : edits_) {
        RowChange change;
        change.key = keyFields(edit.loaded);
        QList<int> columns = edit.cells.keys();
        std::sort(columns.begin(), columns.end());
        for (int column : columns) {
            change.values.append({columns_[column].name, edit.cells[column]});
            change.original.append({columns_[column].name, edit.loaded.value(column)});
        }
        out.updates.append(change);
    }
    for (auto insert = inserts_.rbegin(); insert != inserts_.rend(); ++insert) {
        RowChange change;
        QList<int> columns = insert->keys();
        std::sort(columns.begin(), columns.end());
        for (int column : columns) change.values.append({columns_[column].name, insert->value(column)});
        out.inserts.append(change);
    }
    return out;
}

void ChangeSet::markFailed(int change) {
    clearFailure();
    const int deletes = int(deletes_.size());
    const int updates = int(edits_.size());
    if (change < 0) return;
    if (change < deletes) failedKey_ = std::next(deletes_.begin(), change).key();
    else if (change < deletes + updates) failedKey_ = std::next(edits_.begin(), change - deletes).key();
    else if (change < changeCount()) failedInsert_ = int(inserts_.size()) - 1 - (change - deletes - updates);  // oldest first
}

void ChangeSet::clearFailure() {
    failedKey_ = QString();
    failedInsert_ = -1;
}

bool ChangeSet::isRowFailed(const Row& row) const { return !failedKey_.isNull() && keyOf(row) == failedKey_; }

QString PendingChanges::keyFor(const TableRef& table) { return table.schema + QChar(0x1F) + table.name; }

ChangeSet& PendingChanges::forTable(const TableRef& table, const QList<ColumnInfo>& columns) {
    const QString key = keyFor(table);
    auto it = tables_.find(key);
    if (it == tables_.end()) it = tables_.insert(key, ChangeSet(table, columns));
    return *it;
}

ChangeSet* PendingChanges::find(const TableRef& table) {
    const auto it = tables_.find(keyFor(table));
    return it == tables_.end() ? nullptr : &*it;
}

void PendingChanges::restore(const State& state) {
    tables_ = state.tables;
    drafts_ = state.drafts;
    objects_ = state.objects;
}

void PendingChanges::snapshot() {
    undo_.append(current());
    if (undo_.size() > kUndoLimit) undo_.removeFirst();
    redo_.clear();
}

bool PendingChanges::undo() {
    if (undo_.isEmpty()) return false;
    redo_.append(current());
    restore(undo_.takeLast());
    return true;
}

bool PendingChanges::redo() {
    if (redo_.isEmpty()) return false;
    undo_.append(current());
    restore(redo_.takeLast());
    return true;
}

int PendingChanges::changeCount() const {
    int total = 0;
    for (const ChangeSet& set : tables_) total += set.changeCount();
    for (const TableDraft& draft : drafts_) total += draft.changeCount();
    return total + int(objects_.size());
}

const TableDraft* PendingChanges::draft(const TableRef& table) const {
    const auto it = drafts_.constFind(keyFor(table));
    return it == drafts_.constEnd() ? nullptr : &*it;
}

void PendingChanges::setDraft(const TableDraft& draft) {
    const QString key = keyFor(draft.isNew() ? draft.after : draft.before);
    if (!draft.changed()) drafts_.remove(key);
    else drafts_.insert(key, draft);
}

void PendingChanges::removeDraft(const TableRef& table) { drafts_.remove(keyFor(table)); }

void PendingChanges::stageObject(const ObjectChange& change) {
    // A table going away takes its staged edits with it.
    if (change.kind == ObjectChange::Kind::DropTable) {
        drafts_.remove(keyFor(change.target));
        tables_.remove(keyFor(change.target));
    }
    if (!objects_.contains(change)) objects_.append(change);
}

void PendingChanges::unstageObject(int index) {
    if (index >= 0 && index < objects_.size()) objects_.removeAt(index);
}

SchemaChanges PendingChanges::schemaChanges() const {
    SchemaChanges out;
    for (const TableDraft& draft : drafts_)
        if (draft.changed()) out.tables.append(draft);
    out.objects = objects_;
    return out;
}

QList<TableChanges> PendingChanges::changes() const {
    QList<TableChanges> out;
    for (const ChangeSet& set : tables_)
        if (!set.isEmpty()) out.append(set.changes());
    return out;
}

void PendingChanges::discard() {
    snapshot();
    tables_.clear();
    drafts_.clear();
    objects_.clear();
}

int PendingChanges::changeCount(const TableRef& table) const {
    const QString key = keyFor(table);
    const auto set = tables_.constFind(key);
    int total = set == tables_.constEnd() ? 0 : set->changeCount();
    if (const auto it = drafts_.constFind(key); it != drafts_.constEnd()) total += it->changeCount();
    return total;
}

void PendingChanges::discard(const TableRef& table) {
    if (changeCount(table) == 0) return;
    snapshot();
    tables_.remove(keyFor(table));
    drafts_.remove(keyFor(table));
}

void PendingChanges::clear() {
    tables_.clear();
    drafts_.clear();
    objects_.clear();
    undo_.clear();
    redo_.clear();
    failure_.clear();
    failureRow_.clear();
    incomplete_ = false;
}

std::optional<TableRef> PendingChanges::markIncomplete() {
    for (auto it = tables_.begin(); it != tables_.end(); ++it) {
        const ChangeSet::Missing missing = it->firstIncomplete();
        if (missing.insert < 0) continue;
        clearFailure();
        it->markInsertFailed(missing.insert);
        incomplete_ = true;
        failure_ = missing.columns.size() == 1
                       ? QStringLiteral("%1 needs a value.").arg(missing.columns.first())
                       : QStringLiteral("%1 need values.").arg(missing.columns.join(QStringLiteral(", ")));
        return it->table();
    }
    return std::nullopt;
}

void PendingChanges::recheckIncomplete() {
    if (!incomplete_) return;
    clearFailure();
    markIncomplete();
}

std::optional<TableRef> PendingChanges::markFailed(int statement, const QString& error) {
    clearFailure();
    failure_ = error;
    int first = 0;
    for (ChangeSet& set : tables_) {
        if (set.isEmpty()) continue;
        const int count = set.changeCount();
        if (statement >= first && statement < first + count) {
            const int change = statement - first;
            set.markFailed(change);
            const TableChanges changes = set.changes();
            const int deletes = int(changes.deletes.size());
            const int updates = int(changes.updates.size());
            const RowChange* row = change < deletes             ? &changes.deletes[change]
                                   : change < deletes + updates ? &changes.updates[change - deletes]
                                                                : nullptr;
            if (row) {
                QStringList parts;
                for (const CellValue& key : row->key) parts.append(key.column + QStringLiteral(" = ") + key.value);
                failureRow_ = parts.join(QStringLiteral(", "));
            }
            return set.table();
        }
        first += count;
    }
    return std::nullopt;
}

void PendingChanges::clearFailure() {
    failure_.clear();
    incomplete_ = false;
    failureRow_.clear();
    // Undo history too, so stepping back can't bring an old marker back.
    const auto clearAll = [](Tables& tables) {
        QStringList marked;  // detach only when needed
        for (auto it = tables.cbegin(); it != tables.cend(); ++it)
            if (it->hasFailure()) marked.append(it.key());
        for (const QString& key : marked) tables[key].clearFailure();
    };
    clearAll(tables_);
    for (State& state : undo_) clearAll(state.tables);
    for (State& state : redo_) clearAll(state.tables);
}

std::optional<TableRef> PendingChanges::failedTable() const {
    for (const ChangeSet& set : tables_)
        if (set.hasFailure()) return set.table();
    return std::nullopt;
}

}  // namespace rowan
