#pragma once

#include <QList>
#include <QWidget>

#include "TableFilter.h"
#include "Types.h"

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace uikit {
class IconButton;
class SegmentedControl;
}

// The filter bar, under the grid: one row per condition (checkbox, column,
// operator, value, Apply, − and +), then AND or OR, SQL, Export, Clear and Apply All.
// What it shows and what's applied can differ until Apply.
class FilterBar : public QWidget {
    Q_OBJECT
public:
    explicit FilterBar(QWidget* parent = nullptr);

    // The table's columns; a new row starts on defaultColumn (empty: Any column).
    void setColumns(const QList<rowan::ColumnInfo>& columns, const QString& defaultColumn);
    // Shows these conditions, one row each (an empty filter shows one fresh row),
    // and marks applied as what the grid is filtered by.
    void setFilter(const rowan::TableFilter& shown, const rowan::TableFilter& applied);
    rowan::TableFilter filter() const;  // what the rows say now, applied or not
    rowan::TableFilter applied() const { return applied_; }
    int rowCount() const { return int(rows_.size()); }
    int currentRow() const;

    // Ctrl+I: another row, copying the one with focus.
    void addCondition(int after = -1);
    void removeCondition(int row);        // the last one left is cleared instead
    void toggleCondition(int row);        // Ctrl+B
    void applyRow(int row);               // that one alone
    void applyAll();                      // every checked row, joined by AND
    void applyAllWithOr();                // or by OR, from Apply All's arrow
    void clear();                         // one empty row, nothing applied
    void focusValue(int row = 0);

    // A quick filter from the grid: this condition alone, applied.
    void applyCondition(const rowan::FilterCondition& condition);

signals:
    void applyRequested(const rowan::TableFilter& filter);
    void sqlRequested();
    void exportRequested();
    void closeRequested();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

protected:
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void applyChecked();
    void showSettingsMenu(QWidget* anchor);
    // Narrow, as in a split pane: SQL, Export and Clear fold into a More menu.
    void reflowFooter();
    QList<QPushButton*> foldable_;
    class QAbstractButton* footerMore_ = nullptr;
    struct Row {
        QWidget* widget = nullptr;
        QCheckBox* enabled = nullptr;
        QComboBox* column = nullptr;
        QComboBox* op = nullptr;
        QLineEdit* value = nullptr;
        QLineEdit* value2 = nullptr;
        QPushButton* apply = nullptr;
        uikit::IconButton* remove = nullptr;
        uikit::IconButton* add = nullptr;
        QHBoxLayout* line = nullptr;   // the row's first line
        QHBoxLayout* below = nullptr;  // the values, when they wrap
    };
    Row makeRow(const rowan::FilterCondition& condition);
    rowan::FilterCondition conditionAt(int row) const;

public:
    // The row the focus is in, or the first.
    rowan::FilterCondition focusedCondition() const;

private:
    void setCondition(const Row& row, const rowan::FilterCondition& condition);
    void updateRow(const Row& row);
    void fitRow(const Row& row);
    void updateApplied();
    void fillColumns(QComboBox* box) const;
    rowan::FilterCondition freshCondition() const;
    int rowOf(QObject* widget) const;
    void emitApply(const rowan::TableFilter& filter);

    QScrollArea* rowsArea_;
    QVBoxLayout* rowsLayout_;
    QList<Row> rows_;
    QList<rowan::ColumnInfo> columns_;
    QString defaultColumn_;
    rowan::TableFilter applied_;
    uikit::SegmentedControl* join_;
    QWidget* footer_;
};
