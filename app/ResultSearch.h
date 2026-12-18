#pragma once

#include <QPointer>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableView;
class ResultModel;

// Search in a query result (Ctrl+F on the result): a column or Any
// column, Contains, Not contains, Has prefix or Has suffix, Match Case. Rows that
// don't match are hidden; only rows already loaded are searched. Replace and Replace
// All stage edits like typing would, so Ctrl+S commits them, on results that can be
// edited.
class ResultSearch : public QWidget {
    Q_OBJECT
public:
    enum class Op { Contains, NotContains, Prefix, Suffix };

    explicit ResultSearch(QWidget* parent = nullptr);

    // The grid it searches, and its rows; again whenever the result shown changes.
    void attach(QTableView* table, ResultModel* model);
    void open();
    void closeSearch();
    bool isOpen() const { return open_; }

    // Whether row's value in column matches, for the column chosen (-1: any).
    bool matches(int row, int column) const;
    int matchCount() const { return matched_.size(); }
    // Replace: the next match from the current cell on; Replace All: every one.
    int replaceNext();
    int replaceAll();

    QComboBox* columnBox() const { return column_; }
    QComboBox* opBox() const { return op_; }
    QLineEdit* findField() const { return find_; }
    QLineEdit* replaceField() const { return replace_; }
    QCheckBox* matchCase() const { return case_; }
    QLabel* status() const { return status_; }

signals:
    void closed();
    void message(const QString& text);  // why a replace couldn't be done

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void refill();  // the column list, from the model
    void apply();   // hide what doesn't match
    void showAllRows();
    QString replaced(const QString& value) const;
    QList<int> searchedColumns() const;
    Op op() const;

    QPointer<QTableView> table_;
    QPointer<ResultModel> model_;
    QComboBox* column_;
    QComboBox* op_;
    QLineEdit* find_;
    QCheckBox* case_;
    QLineEdit* replace_;
    QPushButton* replaceOne_;
    QPushButton* replaceEvery_;
    QLabel* status_;
    QList<int> matched_;  // rows shown
    bool open_ = false;
};
