#pragma once

#include <QWidget>

#include "Types.h"

class QLabel;
class QSortFilterProxyModel;
class QStandardItemModel;
class QTableView;

// A sidebar section as a tab: every table (or view, or function) in a schema,
// with its rows, size and comment. Double-click or Enter opens one.
class ItemOverview : public QWidget {
    Q_OBJECT
public:
    enum class Section { Tables, Views, Functions, Procedures, Sequences, Types };

    explicit ItemOverview(QWidget* parent = nullptr);

    void showTables(const QString& schema, const QList<rowan::TableInfo>& items, bool views);
    void showFunctions(const QString& schema, const QList<rowan::CatalogFunction>& functions, bool procedures = false);
    void showObjects(const QString& schema, const QList<rowan::CatalogObject>& objects, bool types);
    Section section() const { return section_; }
    QString schema() const { return schema_; }
    QTableView* table() const { return table_; }
    QStandardItemModel* model() const { return model_; }

signals:
    void tableChosen(const rowan::TableRef& table);
    void functionChosen(const rowan::TableRef& function, const QString& arguments);
    void objectChosen(const rowan::TableRef& object, rowan::SourceKind kind);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void choose(const QModelIndex& index);
    void fit();

    QLabel* title_;
    QLabel* summary_;
    QTableView* table_;
    QStandardItemModel* model_;
    QSortFilterProxyModel* sorted_;
    Section section_ = Section::Tables;
    QString schema_;
};

// "734 MB", "392 KB": sizes as Finder shows them.
QString formatBytes(qint64 bytes);
