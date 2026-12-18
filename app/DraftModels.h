#pragma once

#include <QAbstractTableModel>

#include "SchemaChange.h"

// The Index view's list: indexes a constraint made (the primary key's) first and
// fixed, then the draft's, editable. Each edit hands back the whole draft.
class IndexesModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name, Columns, Method, Unique, Condition, Concurrently, ColumnCount };
    static QStringList methods() { return {"btree", "hash", "gin", "gist", "brin", "spgist"}; }

    explicit IndexesModel(QObject* parent = nullptr);
    void setDraft(const rowan::TableDraft& draft, const QList<rowan::IndexInfo>& fixed, bool editable);
    const rowan::TableDraft& draft() const { return draft_; }
    bool isEditable() const { return editable_; }
    int fixedCount() const { return int(fixed_.size()); }
    int addIndex();  // a new one on the first column, named for the table
    void removeIndexes(QList<int> rows);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

signals:
    void draftEdited(const rowan::TableDraft& draft);

private:
    void edited();
    // Postgres's way: table_column_idx, then a number when it's taken.
    QString defaultName(const QStringList& columns, int skip) const;
    rowan::TableDraft draft_;
    QList<rowan::IndexInfo> fixed_;
    bool editable_ = false;
};

// The Triggers view's list over the draft's triggers.
class TriggersModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name, Timing, Events, Level, Function, Condition, Enabled, ColumnCount };
    static QStringList timings() { return {"BEFORE", "AFTER", "INSTEAD OF"}; }
    static QStringList levels() { return {"ROW", "STATEMENT"}; }

    explicit TriggersModel(QObject* parent = nullptr);
    void setDraft(const rowan::TableDraft& draft, bool editable);
    const rowan::TableDraft& draft() const { return draft_; }
    bool isEditable() const { return editable_; }
    int addTrigger(const QString& function);
    void removeTriggers(QList<int> rows);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

signals:
    void draftEdited(const rowan::TableDraft& draft);

private:
    void edited();
    rowan::TableDraft draft_;
    bool editable_ = false;
};
