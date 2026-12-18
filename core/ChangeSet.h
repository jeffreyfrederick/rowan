#pragma once

#include <QHash>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

#include "SchemaChange.h"
#include "Types.h"

namespace rowan {

// Staged edits to one table, keyed by primary key. Nothing here touches a server;
// see PendingChanges and rule 6.
class ChangeSet {
public:
    enum class RowState { Clean, Edited, Deleted };

    ChangeSet() = default;
    ChangeSet(const TableRef& table, const QList<ColumnInfo>& columns);

    const TableRef& table() const { return table_; }
    const QList<ColumnInfo>& columns() const { return columns_; }
    bool hasPrimaryKey() const { return !keyIndexes_.isEmpty(); }

    // row is the row as loaded from the server. Setting a cell back to its loaded
    // value removes the edit. A null QString means SQL NULL.
    void setCell(const Row& row, int column, const QString& value);
    void deleteRow(const Row& row);
    void restoreRow(const Row& row);

    int insertCount() const { return int(inserts_.size()); }
    void addInsert();
    void removeInsert(int index);
    void setInsertCell(int index, int column, const QString& value);
    bool insertHasCell(int index, int column) const;
    QString insertCell(int index, int column) const;

    RowState rowState(const Row& row) const;
    bool isCellEdited(const Row& row, int column) const;
    QString cell(const Row& row, int column) const;  // the value to show

    bool isEmpty() const { return changeCount() == 0; }
    int changeCount() const;  // rows touched
    TableChanges changes() const;

    // The change that stopped the last commit, by its place in changes():
    // deletes, then updates, then inserts. Stays marked until the next try.
    void markFailed(int change);
    void markInsertFailed(int index);

    // The first new row (as shown, newest first) the server couldn't save as it
    // stands, and the columns it still needs. insert is -1 when every row is complete.
    struct Missing {
        int insert = -1;
        QStringList columns;
    };
    Missing firstIncomplete() const;
    void clearFailure();
    bool hasFailure() const { return !failedKey_.isNull() || failedInsert_ >= 0; }
    bool isRowFailed(const Row& row) const;
    bool isInsertFailed(int index) const { return index == failedInsert_; }

private:
    struct RowEdit {
        Row loaded;
        QHash<int, QString> cells;
    };

    QString keyOf(const Row& row) const;

    TableRef table_;
    QList<ColumnInfo> columns_;
    QList<int> keyIndexes_;
    QMap<QString, RowEdit> edits_;
    QMap<QString, Row> deletes_;
    QList<QHash<int, QString>> inserts_;
    QString failedKey_;  // null when no loaded row failed
    int failedInsert_ = -1;
};

// All staged work on a connection, across tables, with undo and redo.
class PendingChanges {
public:
    static constexpr int kUndoLimit = 100;

    ChangeSet& forTable(const TableRef& table, const QList<ColumnInfo>& columns);
    ChangeSet* find(const TableRef& table);

    void snapshot();  // call before each user action; a new action ends redo
    bool undo();
    bool redo();
    bool canUndo() const { return !undo_.isEmpty(); }
    bool canRedo() const { return !redo_.isEmpty(); }

    int changeCount() const;
    int changeCount(const TableRef& table) const;  // that table's rows and structure
    bool isEmpty() const { return changeCount() == 0; }
    QList<TableChanges> changes() const;

    // Structure edits, staged and undone with the row edits. A draft that ends up
    // the same as it loaded is dropped.
    const TableDraft* draft(const TableRef& table) const;
    void setDraft(const TableDraft& draft);
    void removeDraft(const TableRef& table);
    void stageObject(const ObjectChange& change);
    void unstageObject(int index);
    SchemaChanges schemaChanges() const;
    bool hasSchemaChanges() const { return !schemaChanges().isEmpty(); }
    void clear();    // after a commit; nothing left to undo
    void discard();  // the user's choice, so undo can bring it back
    void discard(const TableRef& table);  // one table's, as its tab closes; undoable too

    // statement indexes changes() one to one, which every driver keeps to.
    // Returns the table holding the failed row, if it can be placed.
    std::optional<TableRef> markFailed(int statement, const QString& error);
    void clearFailure();
    std::optional<TableRef> failedTable() const;
    // Checks new rows for values only the user can give, before anything is sent,
    // and marks the first one short as the failure. Returns its table.
    std::optional<TableRef> markIncomplete();
    // Called after each edit: an incomplete-row marker follows the current state.
    void recheckIncomplete();
    bool isIncompleteMarked() const { return incomplete_; }
    QString failureMessage() const { return failure_; }
    QString failureRow() const { return failureRow_; }  // "id = 42", or empty for a new row

private:
    using Tables = QMap<QString, ChangeSet>;
    static QString keyFor(const TableRef& table);
    // What undo steps through: rows and structure together.
    struct State {
        Tables tables;
        QMap<QString, TableDraft> drafts;  // by the table's name as loaded
        QList<ObjectChange> objects;
    };
    State current() const { return {tables_, drafts_, objects_}; }
    void restore(const State& state);

    Tables tables_;
    QMap<QString, TableDraft> drafts_;
    QList<ObjectChange> objects_;
    QList<State> undo_;
    QList<State> redo_;
    QString failure_;
    QString failureRow_;
    bool incomplete_ = false;  // the failure is a missing value, not a server error
};

}  // namespace rowan
