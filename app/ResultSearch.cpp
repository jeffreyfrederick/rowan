#include "ResultSearch.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTableView>

#include "ResultModel.h"
#include "TableGridModel.h"
#include "uikit/IconButton.h"
#include "uikit/Theme.h"

namespace metric = uikit::metric;

ResultSearch::ResultSearch(QWidget* parent)
    : QWidget(parent), column_(new QComboBox(this)), op_(new QComboBox(this)), find_(new QLineEdit(this)),
      case_(new QCheckBox(tr("Match Case"), this)), replace_(new QLineEdit(this)), replaceOne_(new QPushButton(tr("Replace"), this)),
      replaceEvery_(new QPushButton(tr("Replace All"), this)), status_(new QLabel(this)) {
    setObjectName(QStringLiteral("ResultSearch"));
    column_->setObjectName(QStringLiteral("ResultSearchColumn"));
    column_->setAccessibleName(tr("Column"));
    op_->setObjectName(QStringLiteral("ResultSearchOperator"));
    op_->setAccessibleName(tr("Operator"));
    op_->addItems({tr("Contains"), tr("Not contains"), tr("Has prefix"), tr("Has suffix")});
    find_->setObjectName(QStringLiteral("ResultSearchFind"));
    find_->setPlaceholderText(tr("Search loaded rows"));
    find_->setClearButtonEnabled(true);
    case_->setObjectName(QStringLiteral("ResultSearchCase"));
    replace_->setObjectName(QStringLiteral("ResultSearchReplace"));
    replace_->setPlaceholderText(tr("Replace with"));
    replaceOne_->setObjectName(QStringLiteral("ResultReplace"));
    replaceEvery_->setObjectName(QStringLiteral("ResultReplaceAll"));
    status_->setObjectName(QStringLiteral("ResultSearchStatus"));
    status_->setProperty("role", "secondary");
    auto* close = new uikit::IconButton(QStringLiteral("x"), tr("Close (Esc)"), this);
    close->setObjectName(QStringLiteral("ResultSearchClose"));

    auto* top = new QHBoxLayout;
    top->setSpacing(metric::s8);
    top->addWidget(column_);
    top->addWidget(op_);
    top->addWidget(find_, 1);
    top->addWidget(case_);
    top->addWidget(status_);
    top->addWidget(close);
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(metric::s8);
    bottom->addWidget(replace_, 1);
    bottom->addWidget(replaceOne_);
    bottom->addWidget(replaceEvery_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s8);
    layout->setSpacing(metric::s8);
    layout->addLayout(top);
    layout->addLayout(bottom);
    hide();

    connect(find_, &QLineEdit::textChanged, this, &ResultSearch::apply);
    connect(column_, &QComboBox::currentIndexChanged, this, &ResultSearch::apply);
    connect(op_, &QComboBox::currentIndexChanged, this, &ResultSearch::apply);
    connect(case_, &QCheckBox::toggled, this, &ResultSearch::apply);
    connect(find_, &QLineEdit::returnPressed, this, [this] {
        // Return steps to the next match, as Find does.
        if (!table_ || matched_.isEmpty()) return;
        const int current = table_->currentIndex().row();
        int next = matched_.first();
        for (int row : std::as_const(matched_))
            if (row > current) {
                next = row;
                break;
            }
        table_->setCurrentIndex(table_->model()->index(next, qMax(0, table_->currentIndex().column())));
    });
    connect(replaceOne_, &QPushButton::clicked, this, &ResultSearch::replaceNext);
    connect(replaceEvery_, &QPushButton::clicked, this, &ResultSearch::replaceAll);
    connect(close, &uikit::IconButton::clicked, this, &ResultSearch::closeSearch);
}

void ResultSearch::attach(QTableView* table, ResultModel* model) {
    if (table_ && model_ && model_ != model) showAllRows();
    table_ = table;
    model_ = model;
    refill();
    if (open_) apply();
}

void ResultSearch::refill() {
    const QString was = column_->currentText();
    const QSignalBlocker block(column_);
    column_->clear();
    column_->addItem(tr("Any column"), -1);
    if (model_)
        for (int c = 0; c < model_->columns().size(); ++c) column_->addItem(model_->columns()[c].name, c);
    column_->setCurrentIndex(qMax(0, column_->findText(was)));
}

void ResultSearch::open() {
    open_ = true;
    show();
    find_->setFocus();
    find_->selectAll();
    apply();
}

void ResultSearch::closeSearch() {
    if (!open_) return;
    open_ = false;
    showAllRows();
    hide();
    matched_.clear();
    if (table_) table_->setFocus();
    emit closed();
}

void ResultSearch::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        closeSearch();
        return;
    }
    QWidget::keyPressEvent(event);
}

ResultSearch::Op ResultSearch::op() const { return Op(qMax(0, op_->currentIndex())); }

QList<int> ResultSearch::searchedColumns() const {
    QList<int> out;
    if (!model_) return out;
    const int chosen = column_->currentData().toInt();
    if (chosen >= 0) return {chosen};
    for (int c = 0; c < model_->columnCount(); ++c) out.append(c);
    return out;
}

// NULL matches nothing, not even Not contains: it has no text to look in.
bool ResultSearch::matches(int row, int column) const {
    const QModelIndex index = model_->index(row, column);
    if (index.data(TableGridModel::NullRole).toBool()) return false;
    const QString value = index.data(Qt::EditRole).toString();
    const QString needle = find_->text();
    const Qt::CaseSensitivity cs = case_->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    switch (op()) {
    case Op::Contains: return value.contains(needle, cs);
    case Op::NotContains: return !value.contains(needle, cs);
    case Op::Prefix: return value.startsWith(needle, cs);
    case Op::Suffix: return value.endsWith(needle, cs);
    }
    return false;
}

void ResultSearch::apply() {
    matched_.clear();
    if (!table_ || !model_ || !open_) return;
    const bool any = !find_->text().isEmpty();
    const QList<int> columns = searchedColumns();
    for (int row = 0; row < model_->rowCount(); ++row) {
        bool hit = !any;
        for (int c : columns)
            if (!hit && matches(row, c)) hit = true;
        table_->setRowHidden(row, !hit);
        if (hit) matched_.append(row);
    }
    // Replace needs text to look for, and something it can replace in place.
    const bool replaceable = any && op() != Op::NotContains;
    replace_->setEnabled(replaceable);
    replaceOne_->setEnabled(replaceable && !matched_.isEmpty());
    replaceEvery_->setEnabled(replaceable && !matched_.isEmpty());
    status_->setText(any ? (matched_.size() == 1 ? tr("1 row") : tr("%1 rows").arg(QLocale().toString(matched_.size()))) : QString());
}

void ResultSearch::showAllRows() {
    if (!table_ || !table_->model()) return;
    for (int row = 0; row < table_->model()->rowCount(); ++row) table_->setRowHidden(row, false);
}

// The matched text swapped for the replacement: every occurrence for Contains, the
// start or end for the prefix and suffix.
QString ResultSearch::replaced(const QString& value) const {
    const QString needle = find_->text();
    const Qt::CaseSensitivity cs = case_->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    QString out = value;
    switch (op()) {
    case Op::Contains: return out.replace(needle, replace_->text(), cs);
    case Op::Prefix: return value.startsWith(needle, cs) ? replace_->text() + value.mid(needle.size()) : value;
    case Op::Suffix: return value.endsWith(needle, cs) ? value.left(value.size() - needle.size()) + replace_->text() : value;
    case Op::NotContains: break;
    }
    return value;
}

int ResultSearch::replaceNext() {
    if (!table_ || !model_ || matched_.isEmpty()) return 0;
    if (!model_->isEditable()) {
        emit message(model_->readOnlyReason());
        return 0;
    }
    // From the current cell on: the next matching cell, wrapping round.
    const QModelIndex current = table_->currentIndex();
    const QList<int> columns = searchedColumns();
    QList<QModelIndex> cells;
    for (int row : std::as_const(matched_))
        for (int c : columns)
            if (matches(row, c) && model_->isColumnEditable(c)) cells.append(model_->index(row, c));
    if (cells.isEmpty()) {
        emit message(tr("The matches are in columns the query worked out, so they can't be replaced."));
        return 0;
    }
    QModelIndex target = cells.first();
    for (const QModelIndex& cell : std::as_const(cells))
        if (!current.isValid() || cell.row() > current.row() || (cell.row() == current.row() && cell.column() >= current.column())) {
            target = cell;
            break;
        }
    model_->setValues({{target, replaced(target.data(Qt::EditRole).toString())}});
    table_->setCurrentIndex(target);
    apply();
    return 1;
}

int ResultSearch::replaceAll() {
    if (!table_ || !model_ || matched_.isEmpty()) return 0;
    if (!model_->isEditable()) {
        emit message(model_->readOnlyReason());
        return 0;
    }
    QList<std::pair<QModelIndex, QString>> values;
    const QList<int> columns = searchedColumns();
    for (int row : std::as_const(matched_))
        for (int c : columns)
            if (matches(row, c) && model_->isColumnEditable(c)) {
                const QModelIndex cell = model_->index(row, c);
                values.append({cell, replaced(cell.data(Qt::EditRole).toString())});
            }
    if (values.isEmpty()) {
        emit message(tr("The matches are in columns the query worked out, so they can't be replaced."));
        return 0;
    }
    model_->setValues(values);  // one undo step
    apply();
    return int(values.size());
}
