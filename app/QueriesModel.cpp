#include "QueriesModel.h"

#include <QMimeData>

namespace {

const char kPathsType[] = "application/x-rowan-query-paths";

}  // namespace

QStringList QueriesModel::mimeTypes() const { return {QString::fromLatin1(kPathsType)}; }

QMimeData* QueriesModel::mimeData(const QModelIndexList& indexes) const {
    QStringList paths;
    for (const QModelIndex& index : indexes) {
        const QString path = index.data(PathRole).toString();
        if (!path.isEmpty() && !paths.contains(path)) paths.append(path);
    }
    if (paths.isEmpty()) return nullptr;
    auto* data = new QMimeData;
    data->setData(QString::fromLatin1(kPathsType), paths.join(u'\n').toUtf8());
    return data;
}

// Onto a folder or a place; onto a query means its folder.
bool QueriesModel::canDropMimeData(const QMimeData* data, Qt::DropAction, int, int, const QModelIndex& parent) const {
    return data && data->hasFormat(QString::fromLatin1(kPathsType)) && parent.isValid() &&
           !parent.data(RootRole).toString().isEmpty();
}

bool QueriesModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) {
    if (!canDropMimeData(data, action, row, column, parent) || !onDrop_) return false;
    const QStringList paths = QString::fromUtf8(data->data(QString::fromLatin1(kPathsType))).split(u'\n', Qt::SkipEmptyParts);
    onDrop_(paths, parent.data(RootRole).toString(), parent.data(FolderRole).toString());
    return false;  // the files move; the tree is read again from disk
}
