#pragma once

#include <QAbstractTableModel>

#include "SchemaChange.h"

// The Structure view's column list over a table draft: what loaded, what's been
// changed, what's new and what's going. Each edit hands back the whole draft, for
// the workspace to stage as one undo step.
class ColumnsModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name, Type, Nullable, Default, ForeignKey, Comment, ColumnCount };
    static constexpr int KeyRole = Qt::UserRole + 40;  // the column is in the primary key

    explicit ColumnsModel(QObject* parent = nullptr);

    void setDraft(const rowan::TableDraft& draft, bool editable);
    const rowan::TableDraft& draft() const { return draft_; }
    bool isEditable() const { return editable_; }
    // Where a draft column sits as a row, and back.
    int rowOf(const QString& name) const;

    // A new column at the end, named so it's unique: column_1, column_2...
    int addColumn();
    // Marks loaded columns to drop and takes new ones away.
    void removeColumns(QList<int> rows);
    void restoreColumns(const QList<int>& rows);

    // The column's foreign key, as it now stands; -1 when it has none.
    int foreignKeyFor(int row) const;
    static QString foreignKeyText(const rowan::ConstraintInfo& key);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

    // Types for the menu: the common ones, then the database's own.
    static QStringList commonTypes();
    // Defaults the menu offers before typing one.
    static QStringList commonDefaults();
    static QString advancedChoice();  // the default menu's last entry: an expression or a sequence

signals:
    void draftEdited(const rowan::TableDraft& draft);

private:
    void edited();
    bool takenByColumn(QStringList rowan::ColumnDraft::*list, const QString& name) const;
    static bool indexUses(const rowan::IndexDraft& index, const rowan::ColumnDraft& column);
    bool needsDropped(const rowan::IndexDraft* index, const rowan::ForeignKeyDraft* key) const;

    rowan::TableDraft draft_;
    bool editable_ = false;
};
