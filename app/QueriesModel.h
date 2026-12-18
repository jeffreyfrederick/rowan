#pragma once

#include <QStandardItemModel>

#include <functional>

// The Queries tab's tree: places, folders and saved queries. A query dragged onto
// a folder or place is moved there as a file; the tree is rebuilt from disk after,
// so the model never moves rows itself.
class QueriesModel : public QStandardItemModel {
    Q_OBJECT
public:
    enum Role {
        PathRole = Qt::UserRole + 60,  // a query's .sql file
        RootRole,                      // the place a row belongs to
        FolderRole,                    // the folder inside it: a folder's own, a query's parent
    };
    using Drop = std::function<void(const QStringList& paths, const QString& root, const QString& folder)>;

    using QStandardItemModel::QStandardItemModel;
    void setOnDrop(Drop drop) { onDrop_ = std::move(drop); }

    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    bool canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                         const QModelIndex& parent) const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) override;

private:
    Drop onDrop_;
};
