#pragma once

#include <QAbstractTableModel>

#include "Types.h"

namespace rowan {
class ChangeSet;
class PendingChanges;
}

// Rows of one query result. Only ever holds what the user has loaded so far.
// Rows read from one table with its key can be edited: the edits are staged with
// the workspace's other changes, keyed the same way as the table's own grid, and
// sent by the same Commit.
class ResultModel : public QAbstractTableModel {
    Q_OBJECT
public:
    explicit ResultModel(QObject* parent = nullptr);

    // Where edits go: the table, its columns as the grid has them, and each result
    // column's place among them (-1 for a computed one).
    void setSource(rowan::PendingChanges* staged, const rowan::TableRef& table, const QList<rowan::ColumnInfo>& tableColumns,
                   const QList<int>& index);
    bool isEditable() const { return staged_ && !index_.isEmpty(); }
    const rowan::TableRef& source() const { return table_; }
    // Why the rows can't be edited, when they can't.
    QString readOnlyReason() const { return readOnly_; }
    void setReadOnlyReason(const QString& reason) { readOnly_ = reason; }
    bool isColumnEditable(int column) const;

    // Values as typed (a null QString is NULL), one undo step.
    int setValues(const QList<std::pair<QModelIndex, QString>>& values);
    void deleteRows(const QList<int>& rows);
    void restoreRows(const QList<int>& rows);
    bool isDeleted(int row) const;
    bool isInserted(int row) const;  // a new row, on top: a copy staged by Duplicate
    void toggleBooleans(const QModelIndexList& indexes);
    // Duplicate: copies staged as new rows of the table, or why they can't be.
    void duplicateRows(const QList<int>& rows);
    QString duplicateBlocker() const;
    void stagedChangedElsewhere();  // undo, redo, discard: repaint from the staged changes

    // After a commit: the rows the server saved, by their key, and the rows deleted.
    struct Committed {
        rowan::TableRef table;
        struct Update {
            QList<rowan::CellValue> key;
            rowan::Row saved;                 // the table's whole row, as the server returned it
            QList<rowan::CellValue> values;   // what was written, for when it returned nothing
        };
        QList<Update> updated;
        QList<QList<rowan::CellValue>> deleted;
        QList<rowan::Row> inserted;  // new rows as the server saved them, the table's whole row
    };
    void applyCommitted(const QList<Committed>& committed);

    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

signals:
    void changesChanged();  // something was staged or unstaged here

public:

    void setResult(const QList<rowan::ColumnInfo>& columns, const QList<rowan::Row>& rows);
    void appendRows(const QList<rowan::Row>& rows);
    const QList<rowan::ColumnInfo>& columns() const { return columns_; }
    const QList<rowan::Row>& rows() const { return rows_; }

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    rowan::ChangeSet* changes() const;
    rowan::Row fullRow(int row) const;  // a loaded row as the table's whole row, with what the result has of it
    int loaded(int row) const;          // a model row past the new ones, as an index into rows_
    int liveInserts() const;
    QString placeholder(int tableColumn) const;
    void syncInserts();
    int shownInserts_ = 0;              // new rows on top, as the view knows them
    bool matches(int row, const QList<rowan::CellValue>& key) const;
    QList<rowan::ColumnInfo> columns_;
    QList<rowan::Row> rows_;
    rowan::PendingChanges* staged_ = nullptr;
    rowan::TableRef table_;
    QList<rowan::ColumnInfo> tableColumns_;
    QList<int> index_;
    QString readOnly_;
};
