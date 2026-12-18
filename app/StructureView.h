#pragma once

#include <QSet>
#include <QWidget>

#include "SchemaChange.h"
#include "Types.h"

class ColumnsModel;
class IndexesModel;
class TriggersModel;
class QLabel;
class QLineEdit;
class QScrollArea;
class QStackedWidget;
class QTableView;
class QTimer;
class SqlEditor;

namespace uikit {
class EmptyState;
class IconButton;
class SearchField;
}

// Read-only look at one table: columns, indexes and constraints as plain tables,
// then the DDL with a copy button.
class StructureView : public QWidget {
    Q_OBJECT
public:
    explicit StructureView(QWidget* parent = nullptr);

    void setStructure(const rowan::TableStructure& structure);
    // What the columns, name and key show: a staged draft, or the table as loaded.
    // Not editable for views, or on a read-only connection.
    void setDraft(const rowan::TableDraft& draft, bool editable);
    ColumnsModel* columnsModel() const { return columnsModel_; }
    IndexesModel* indexesModel() const { return indexesModel_; }
    TriggersModel* triggersModel() const { return triggersModel_; }
    QTableView* triggersTable() const { return triggers_; }

    // The bottom bar's Structure, Index, Triggers and DDL: one table, in parts.
    enum class Page { Columns, Indexes, Triggers, Ddl };
    void setPage(Page page);
    Page page() const { return page_; }
    void addIndex();
    void addTrigger();
    // Functions for the trigger's menu; the ones returning trigger come first.
    void setFunctions(const QStringList& triggerFunctions);
    QStringList triggerFunctions() const { return functions_; }
    QLineEdit* nameField() const { return name_; }
    QLineEdit* keyField() const { return key_; }
    uikit::SearchField* columnSearch() const { return search_; }
    void addColumn();             // Ctrl+I, double-click below the last row
    void removeSelectedColumns(); // Delete
    void showKeyMenu();
    // Types for the data_type menu: the common ones and the database's own.
    void setTypes(const QStringList& types);
    // For a default's Advanced…: the database's sequences, as schema.name.
    void setSequences(const QStringList& sequences) { sequences_ = sequences; }
    // Advanced… on row's default: Expression… or one of the sequences.
    void showAdvancedDefault(int row);
    QStringList types() const { return types_; }
    void focusSearch();
    void showColumnsMenu(const QPoint& pos);
    void showListMenu(QTableView* list, const QPoint& pos);  // Index or Triggers: New, Delete

    // Alt+Return: the current cell's menu, as its arrow opens it.
    void openCellMenu(QTableView* table);
    void showMessage(const QString& icon, const QString& text);
    const rowan::TableStructure& structure() const { return structure_; }
    bool hasStructure() const { return !structure_.table.name.isEmpty(); }

    void copyDdl();
    QTableView* columnsTable() const { return columns_; }
    QTableView* indexesTable() const { return indexes_; }
    QTableView* constraintsTable() const { return constraints_; }
    SqlEditor* ddlView() const { return ddl_; }

    // The words the lists use, so the inspector says the same.
    static QString defaultText(const rowan::ColumnInfo& column);
    static QString constraintKind(rowan::ConstraintInfo::Kind kind);

    enum class Selected { None, Column, Index, Constraint };
    // What the user last picked in one of the three lists, for the inspector.
    Selected selected() const;
    int selectedRow() const;
    QList<int> selectedColumnRows() const;  // every column picked, in order
    // Picks the named index or constraint in its list. False when there's none by that name.
    bool select(Selected list, const QString& name);

signals:
    void selectionChanged();
    // Each edit, as the whole draft, for the workspace to stage.
    void draftEdited(const rowan::TableDraft& draft);
    // The foreign_key cell: open the sheet for this row's column.
    void foreignKeyRequested(int row);
    void inspectRequested();  // Space, on a cell that isn't a checkbox: the right sidebar
    // Advanced… > Expression…: ask for one for row's default.
    void defaultExpressionRequested(int row);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QTableView* makeTable(const QStringList& headings);
    void fill(QTableView* table, QLabel* none, const QList<QStringList>& rows, const QSet<int>& keyRows = {},
              bool iconSlot = false);
    void fitHeight(QTableView* table);
    void fitDdl();

    rowan::TableStructure structure_;
    QStackedWidget* stack_;
    uikit::EmptyState* message_;
    QScrollArea* scroll_;
    QLabel* comment_;
    QTableView* columns_;
    QStringList sequences_;
    QTableView* triggers_ = nullptr;
    IndexesModel* indexesModel_;
    TriggersModel* triggersModel_;
    QWidget* columnSection_ = nullptr;
    QWidget* triggerSection_ = nullptr;
    QLabel* noTriggers_ = nullptr;
    QWidget* fieldsRow_ = nullptr;
    Page page_ = Page::Columns;
    QStringList functions_;
    void showPage();
    QList<QWidget*> ddlWidgets_;
    QLabel* ddlHeading_ = nullptr;
    bool viewHasNoKeys_ = false;
    void removeSelectedIndexes();
    void removeSelectedTriggers();
    ColumnsModel* columnsModel_;
    QLineEdit* name_;
    QLineEdit* key_;
    uikit::IconButton* keyMenu_;
    uikit::SearchField* search_;
    QStringList types_;
    bool fitted_ = false;  // a table's columns are fitted on its first fill
    void filterColumns();
    void showKey();
    QTableView* indexes_;
    QTableView* constraints_;
    QLabel* noColumns_;
    QLabel* noIndexes_;
    QLabel* noConstraints_;
    QWidget* indexSection_;
    QWidget* constraintSection_;
    SqlEditor* ddl_;
    uikit::IconButton* copy_;
    QLabel* copied_;
    QTimer* copiedTimer_;
    QTableView* active_ = nullptr;  // the list with the selection; picking in one clears the others
};
