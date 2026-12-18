#include "FilterBar.h"

#include <QApplication>
#include <QMenu>
#include <QActionGroup>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>

#include "FilterOptions.h"
#include "GridDelegate.h"
#include "uikit/EdgeFade.h"
#include "uikit/IconButton.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Theme.h"

using rowan::FilterCondition;
using rowan::FilterOp;
using rowan::TableFilter;
namespace metric = uikit::metric;

namespace {

// The column menu's choices beside real columns.
const QString kAnyColumn = QStringLiteral("\x01any");
const QString kRawSql = QStringLiteral("\x01sql");
// Wide enough for most column names before the menu scrolls sideways.
constexpr int kColumnChars = 12;
constexpr int kOpChars = 8;
// Short of room, the menus shrink to this many characters before the values wrap.
constexpr int kColumnMinChars = 7;
constexpr int kOpMinChars = 5;
// A value field never gets narrower than this, so what's typed stays readable.
constexpr int kValueMinChars = 14;
// With the operator on their line as well, they may give up a little more.
constexpr int kValueTightChars = 10;
// How a row fits its width: one line, the values on a second, or the operator there too.
constexpr int kOneLine = 0;
constexpr int kValuesBelow = 1;
constexpr int kOperatorBelow = 2;
constexpr auto kFitProperty = "rowFit";

QString targetData(const FilterCondition& c) {
    switch (c.target) {
    case FilterCondition::Target::AnyColumn: return kAnyColumn;
    case FilterCondition::Target::RawSql: return kRawSql;
    case FilterCondition::Target::Column: break;
    }
    return c.column;
}

// The rows, scrolling when a short window can't give them their full height, so
// they're never squeezed over each other. It asks for every row, and settles for
// the first.
class RowsArea : public QScrollArea {
public:
    explicit RowsArea(QWidget* parent) : QScrollArea(parent) {
        setObjectName(QStringLiteral("FilterRows"));
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        viewport()->setAutoFillBackground(false);
        auto* rows = new QWidget;
        rows->setObjectName(QStringLiteral("FilterRowsHost"));
        setWidget(rows);
        rows->setAutoFillBackground(false);
        rows->installEventFilter(this);  // told when the rows change height
        uikit::EdgeFade::install(this, uikit::Token::BgWindow, Qt::Vertical);
    }

    QSize sizeHint() const override { return {QScrollArea::sizeHint().width(), widget()->sizeHint().height()}; }
    QSize minimumSizeHint() const override {
        const QLayout* rows = widget()->layout();
        const QLayoutItem* first = rows && rows->count() > 0 ? rows->itemAt(0) : nullptr;
        return {0, qMin(widget()->sizeHint().height(), first ? first->minimumSize().height() : 0)};
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == widget() && event->type() == QEvent::LayoutRequest) updateGeometry();
        return QScrollArea::eventFilter(watched, event);
    }
};

}  // namespace

FilterBar::FilterBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("FilterBar"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::s8, metric::s8, metric::s8, metric::s8);
    layout->setSpacing(metric::s4);
    rowsArea_ = new RowsArea(this);
    rowsLayout_ = new QVBoxLayout(rowsArea_->widget());
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(metric::s4);
    layout->addWidget(rowsArea_, 1);
    // Tabbing into a row scrolled out of view brings it in.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (now && rowsArea_->widget()->isAncestorOf(now)) rowsArea_->ensureWidgetVisible(now, 0, metric::s4);
    });

    footer_ = new QWidget(this);
    auto* footer = new QHBoxLayout(footer_);
    footer->setContentsMargins(0, 0, 0, 0);
    footer->setSpacing(metric::s8);
    // How the applied filters join: Apply All is AND, its arrow's item OR.
    // Kept here, unseen, so a table's filters come back joined as they were.
    join_ = new uikit::SegmentedControl({tr("Match All"), tr("Match Any")}, footer_);
    join_->setObjectName(QStringLiteral("FilterJoin"));
    join_->setAccessibleName(tr("Join filters with AND or OR"));
    join_->hide();
    connect(join_, &uikit::SegmentedControl::currentChanged, this, [this] { updateApplied(); });
    const auto button = [this](const QString& text, const QString& name, const QString& tip) {
        auto* b = new QPushButton(text, footer_);
        b->setObjectName(name);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        b->setFocusPolicy(Qt::TabFocus);
        return b;
    };
    auto* settings = new uikit::IconButton(QStringLiteral("settings"), tr("Filter Settings"), footer_);
    settings->setObjectName(QStringLiteral("FilterSettings"));
    settings->setProperty("noShortcut", true);  // a menu of defaults
    connect(settings, &QAbstractButton::clicked, this, [this, settings] { showSettingsMenu(settings); });
    auto* sql = button(tr("SQL"), QStringLiteral("FilterSql"), tr("Show the query these filters make"));
    auto* exportButton = button(tr("Export…"), QStringLiteral("FilterExport"), tr("Export the filtered rows"));
    auto* clearButton = button(tr("Clear"), QStringLiteral("FilterClear"), tr("Remove every filter"));
    auto* applyAll = button(tr("Apply All"), QStringLiteral("FilterApplyAll"), tr("Apply every checked filter (Ctrl+Enter)"));
    applyAll->setProperty("primary", true);
    auto* close = new uikit::IconButton(QStringLiteral("x"), tr("Hide Filters (Esc)"), footer_);
    close->setObjectName(QStringLiteral("FilterClose"));
    footer->addWidget(join_);
    footer->addWidget(settings);
    footer->addStretch(1);
    footer->addWidget(sql);
    footer->addWidget(exportButton);
    footer->addWidget(clearButton);
    auto* more = new uikit::IconButton(QStringLiteral("ellipsis"), tr("More"), footer_);
    more->setObjectName(QStringLiteral("FilterMore"));
    more->setProperty("noShortcut", true);  // a menu of what doesn't fit
    more->hide();
    footerMore_ = more;
    foldable_ = {sql, exportButton, clearButton};
    connect(more, &QAbstractButton::clicked, this, [this, more] {
        QMenu menu(this);
        for (QPushButton* b : std::as_const(foldable_))
            if (b->isHidden()) menu.addAction(b->text(), b, &QPushButton::click);
        menu.exec(more->mapToGlobal(QPoint(0, more->height())));
    });
    footer->addWidget(more);
    footer->addWidget(applyAll);
    auto* applyMenu = new uikit::IconButton(QStringLiteral("chevron-down"), tr("Apply Options"), footer_);
    applyMenu->setObjectName(QStringLiteral("FilterApplyMenu"));
    applyMenu->setProperty("noShortcut", true);  // its items have keys or none
    connect(applyMenu, &QAbstractButton::clicked, this, [this, applyMenu] {
        auto* menu = new QMenu(applyMenu);
        menu->setObjectName(QStringLiteral("FilterApplyOptions"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction(tr("Apply All Checked Filters"), this, &FilterBar::applyAll)
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return));
        menu->addAction(tr("Apply All Checked Filters with OR"), this, &FilterBar::applyAllWithOr);
        menu->popup(applyMenu->mapToGlobal(QPoint(0, applyMenu->height())));
    });
    footer->addWidget(applyMenu);
    footer->addWidget(close);
    layout->addWidget(footer_);
    connect(sql, &QPushButton::clicked, this, &FilterBar::sqlRequested);
    connect(exportButton, &QPushButton::clicked, this, &FilterBar::exportRequested);
    connect(clearButton, &QPushButton::clicked, this, [this] {
        clear();
        emitApply({});
    });
    connect(applyAll, &QPushButton::clicked, this, &FilterBar::applyAll);
    connect(close, &uikit::IconButton::clicked, this, &FilterBar::closeRequested);
    connect(&FilterOptions::instance(), &FilterOptions::changed, this, [this] {
        for (const Row& row : std::as_const(rows_)) {
            const FilterCondition c = conditionAt(int(&row - rows_.constData()));
            fillColumns(row.column);
            setCondition(row, c);
        }
    });
    setFilter({}, {});
}

void FilterBar::setColumns(const QList<rowan::ColumnInfo>& columns, const QString& defaultColumn) {
    columns_ = columns;
    defaultColumn_ = defaultColumn;
    for (int i = 0; i < rows_.size(); ++i) {
        const FilterCondition c = conditionAt(i);
        fillColumns(rows_[i].column);
        setCondition(rows_[i], c);
    }
}

void FilterBar::fillColumns(QComboBox* box) const {
    QStringList names;
    for (const rowan::ColumnInfo& column : columns_) names.append(column.name);
    if (FilterOptions::instance().sortColumnsByName())
        std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    box->blockSignals(true);
    box->clear();
    box->addItem(tr("Any column"), kAnyColumn);
    box->insertSeparator(1);
    for (const QString& name : std::as_const(names)) box->addItem(name, name);
    box->insertSeparator(box->count());
    box->addItem(tr("Raw SQL"), kRawSql);
    box->blockSignals(false);
}

FilterCondition FilterBar::freshCondition() const {
    FilterCondition c;
    c.op = FilterOptions::instance().defaultOp();
    switch (FilterOptions::instance().defaultColumn()) {
    case FilterOptions::Column::AnyColumn: c.target = FilterCondition::Target::AnyColumn; break;
    case FilterOptions::Column::RawSql: c.target = FilterCondition::Target::RawSql; break;
    case FilterOptions::Column::PrimaryKey:
        c.column = defaultColumn_;
        if (c.column.isEmpty()) c.target = FilterCondition::Target::AnyColumn;
        break;
    }
    // Any column and = rarely mean anything together; it's a search.
    if (c.target == FilterCondition::Target::AnyColumn && c.op == FilterOp::Equal) c.op = FilterOp::ContainsCi;
    return c;
}

FilterBar::Row FilterBar::makeRow(const FilterCondition& condition) {
    Row row;
    row.widget = new QWidget(this);
    row.widget->setObjectName(QStringLiteral("FilterRowItem"));
    // One line, or two when the values wouldn't fit beside the pop-ups (see fitRow).
    // The row takes the bar's width, whatever its controls would like.
    auto* stack = new QVBoxLayout(row.widget);
    stack->setContentsMargins(0, 0, 0, 0);
    stack->setSpacing(metric::s4);
    stack->setSizeConstraint(QLayout::SetNoConstraint);
    row.widget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row.line = new QHBoxLayout;
    row.line->setSpacing(metric::s8);
    row.below = new QHBoxLayout;
    row.below->setSpacing(metric::s8);
    stack->addLayout(row.line);
    stack->addLayout(row.below);
    QHBoxLayout* layout = row.line;
    row.enabled = new QCheckBox(row.widget);
    row.enabled->setObjectName(QStringLiteral("FilterEnabled"));
    row.enabled->setToolTip(tr("Use this filter in Apply All (Ctrl+B)"));
    row.column = new QComboBox(row.widget);
    row.column->setObjectName(QStringLiteral("FilterColumn"));
    row.column->setAccessibleName(tr("Column"));
    row.column->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    row.column->setMinimumContentsLength(kColumnChars);
    fillColumns(row.column);
    row.op = new QComboBox(row.widget);
    row.op->setObjectName(QStringLiteral("FilterOperator"));
    row.op->setAccessibleName(tr("Operator"));
    row.op->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    row.op->setMinimumContentsLength(kOpChars);
    for (FilterOp op : rowan::filterop::all()) {
        row.op->addItem(rowan::filterop::label(op), rowan::filterop::key(op));
        // Symbols, then null and range tests, then LIKE, then the plain-word family.
        if (op == FilterOp::GreaterEqual || op == FilterOp::NotBetween || op == FilterOp::NotILike ||
            op == FilterOp::HasSuffix)
            row.op->insertSeparator(row.op->count());
    }
    row.value = new QLineEdit(row.widget);
    row.value->setObjectName(QStringLiteral("FilterValue"));
    row.value->setAccessibleName(tr("Value"));
    row.value2 = new QLineEdit(row.widget);
    row.value2->setObjectName(QStringLiteral("FilterValue2"));
    row.value2->setAccessibleName(tr("Upper value"));
    row.value2->setPlaceholderText(tr("and"));
    row.apply = new QPushButton(tr("Apply"), row.widget);
    row.apply->setObjectName(QStringLiteral("FilterApply"));
    row.apply->setAutoDefault(false);
    row.apply->setFocusPolicy(Qt::TabFocus);
    row.remove = new uikit::IconButton(QStringLiteral("minus"), tr("Remove Filter (Ctrl+Shift+I)"), row.widget);
    row.remove->setObjectName(QStringLiteral("FilterRemove"));
    row.add = new uikit::IconButton(QStringLiteral("plus"), tr("Add Filter (Ctrl+I)"), row.widget);
    row.add->setObjectName(QStringLiteral("FilterAdd"));
    // The values take the room. Short of it, the menus give some up first, then
    // the values go to a line of their own.
    row.column->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    row.op->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    layout->addWidget(row.enabled);
    layout->addWidget(row.column);
    layout->addWidget(row.op);
    layout->addWidget(row.value, 3);
    layout->addWidget(row.value2, 2);
    layout->addWidget(row.apply);
    layout->addWidget(row.remove);
    layout->addWidget(row.add);
    setCondition(row, condition);
    row.widget->installEventFilter(this);  // its width decides one line or two

    QWidget* w = row.widget;
    connect(row.column, &QComboBox::currentIndexChanged, this, [this, w] {
        const int at = rowOf(w);
        if (at >= 0) updateRow(rows_[at]);
    });
    connect(row.op, &QComboBox::currentIndexChanged, this, [this, w] {
        const int at = rowOf(w);
        if (at < 0) return;
        updateRow(rows_[at]);
        // A test with nothing to type applies as soon as it's picked.
        if (rowan::filterop::valueCount(conditionAt(at).op) == 0) applyRow(at);
    });
    for (QLineEdit* field : {row.value, row.value2}) {
        connect(field, &QLineEdit::textChanged, this, [this] { updateApplied(); });
        connect(field, &QLineEdit::returnPressed, this, [this, w] { applyRow(rowOf(w)); });
    }
    connect(row.enabled, &QCheckBox::toggled, this, [this] { updateApplied(); });
    connect(row.apply, &QPushButton::clicked, this, [this, w] { applyRow(rowOf(w)); });
    connect(row.remove, &uikit::IconButton::clicked, this, [this, w] { removeCondition(rowOf(w)); });
    connect(row.add, &uikit::IconButton::clicked, this, [this, w] { addCondition(rowOf(w)); });
    return row;
}

void FilterBar::setCondition(const Row& row, const FilterCondition& c) {
    QSignalBlocker a(row.column), b(row.op), d(row.value), e(row.value2), f(row.enabled);
    row.enabled->setChecked(c.enabled);
    int at = row.column->findData(targetData(c));
    if (at < 0) at = 0;  // a column the table no longer has: Any column
    row.column->setCurrentIndex(at);
    row.op->setCurrentIndex(qMax(0, row.op->findData(rowan::filterop::key(c.op))));
    row.value->setText(c.value);
    row.value2->setText(c.value2);
    updateRow(row);
}

FilterCondition FilterBar::conditionAt(int at) const {
    FilterCondition c;
    if (at < 0 || at >= rows_.size()) return c;
    const Row& row = rows_[at];
    const QString target = row.column->currentData().toString();
    c.enabled = row.enabled->isChecked();
    c.target = target == kAnyColumn ? FilterCondition::Target::AnyColumn
               : target == kRawSql  ? FilterCondition::Target::RawSql
                                    : FilterCondition::Target::Column;
    if (c.target == FilterCondition::Target::Column) c.column = target;
    c.op = rowan::filterop::fromKey(row.op->currentData().toString());
    c.value = row.value->text();
    if (rowan::filterop::valueCount(c.op) == 2) c.value2 = row.value2->text();
    if (c.target == FilterCondition::Target::RawSql) c.op = FilterOp::Equal;  // not used; kept steady for comparisons
    return c;
}

// Fields follow the operator: none for IS NULL, two for BETWEEN, one SQL box for Raw SQL.
void FilterBar::updateRow(const Row& row) {
    const bool raw = row.column->currentData().toString() == kRawSql;
    const FilterOp op = rowan::filterop::fromKey(row.op->currentData().toString());
    const int values = raw ? 1 : rowan::filterop::valueCount(op);
    row.op->setVisible(!raw);
    row.value->setVisible(values >= 1);
    row.value2->setVisible(values == 2);
    row.value->setPlaceholderText(raw                               ? tr("status = 'paid' AND total > 10")
                                  : rowan::filterop::takesList(op) ? tr("Values, separated by commas")
                                  : values == 2                    ? tr("From")
                                                                   : tr("Value"));
    updateApplied();
    fitRow(row);
}

// Values keep a usable width. When the row is too narrow for everything at its
// smallest on one line, the values move to a second line under the pop-ups; narrower
// still, the operator goes down with them, so nothing is squeezed over its neighbor.
void FilterBar::fitRow(const Row& row) {
    if (!row.line) return;
    const int character = QFontMetrics(row.value->font()).averageCharWidth();
    for (QLineEdit* field : {row.value, row.value2}) field->setMinimumWidth(kValueMinChars * character + 2 * metric::s8);
    // The menus can give up some of their width, down to a few characters.
    row.column->setMinimumWidth(row.column->sizeHint().width() - (kColumnChars - kColumnMinChars) * character);
    row.op->setMinimumWidth(row.op->sizeHint().width() - (kOpChars - kOpMinChars) * character);

    // Each control's least width, as the layout reckons it, for those that show.
    const auto least = [](const QWidget* w) {
        if (w->minimumWidth() > 0) return w->minimumWidth();
        return (w->sizePolicy().horizontalPolicy() & QSizePolicy::ShrinkFlag) ? w->minimumSizeHint().width() : w->sizeHint().width();
    };
    const auto needed = [&](std::initializer_list<const QWidget*> widgets) {
        int need = 0, shown = 0;
        for (const QWidget* w : widgets)
            if (!w->isHidden()) {
                need += least(w);
                ++shown;
            }
        return need + (shown - 1) * row.line->spacing();
    };
    const int width = row.widget->width();
    const bool values = !row.value->isHidden();
    const int fit = !values ? kOneLine
                    : width >= needed({row.enabled, row.column, row.op, row.value, row.value2, row.apply, row.remove, row.add}) ? kOneLine
                    : width >= needed({row.enabled, row.column, row.op, row.apply, row.remove, row.add}) ? kValuesBelow
                                                                                                          : kOperatorBelow;
    if (fit == kOperatorBelow)
        for (QLineEdit* field : {row.value, row.value2}) field->setMinimumWidth(kValueTightChars * character + 2 * metric::s8);
    if (fit == row.widget->property(kFitProperty).toInt()) return;
    row.widget->setProperty(kFitProperty, fit);
    // Laid out again from scratch: a widget's slot goes, the widget stays.
    while (QLayoutItem* item = row.line->takeAt(0)) delete item;
    while (QLayoutItem* item = row.below->takeAt(0)) delete item;
    row.line->addWidget(row.enabled);
    row.line->addWidget(row.column);
    if (fit != kOperatorBelow) row.line->addWidget(row.op);
    if (fit == kOneLine) {
        row.line->addWidget(row.value, 3);
        row.line->addWidget(row.value2, 2);
    } else {
        row.line->addStretch(1);  // Apply and the buttons stay right
        // Under the column pop-up, past the check box.
        row.below->addSpacing(row.enabled->sizeHint().width() + row.line->spacing());
        if (fit == kOperatorBelow) row.below->addWidget(row.op);
        row.below->addWidget(row.value, 3);
        row.below->addWidget(row.value2, 2);
    }
    row.line->addWidget(row.apply);
    row.line->addWidget(row.remove);
    row.line->addWidget(row.add);
}

bool FilterBar::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Resize)
        if (const int at = rowOf(watched); at >= 0 && rows_[at].widget == watched) fitRow(rows_[at]);
    return QWidget::eventFilter(watched, event);
}

// Apply reads Applied while its row is part of what the grid shows.
void FilterBar::updateApplied() {
    const QList<FilterCondition> applied = applied_.active();
    for (int i = 0; i < rows_.size(); ++i) {
        const bool on = applied.contains(conditionAt(i));
        rows_[i].apply->setText(on ? tr("Applied") : tr("Apply"));
        rows_[i].apply->setProperty("primary", !on);
        rows_[i].apply->style()->unpolish(rows_[i].apply);
        rows_[i].apply->style()->polish(rows_[i].apply);
        fitRow(rows_[i]);  // "Applied" is wider than "Apply"
    }
}

void FilterBar::setFilter(const TableFilter& shown, const TableFilter& applied) {
    for (const Row& row : std::as_const(rows_)) row.widget->deleteLater();
    rows_.clear();
    applied_ = applied;
    join_->blockSignals(true);
    join_->setCurrentIndex(shown.matchAll ? 0 : 1);
    join_->blockSignals(false);
    const QList<FilterCondition> conditions = shown.conditions.isEmpty() ? QList{freshCondition()} : shown.conditions;
    for (const FilterCondition& c : conditions) {
        rows_.append(makeRow(c));
        rowsLayout_->addWidget(rows_.last().widget);
    }
    updateApplied();
}

TableFilter FilterBar::filter() const {
    TableFilter out;
    out.matchAll = join_->currentIndex() == 0;
    for (int i = 0; i < rows_.size(); ++i) out.conditions.append(conditionAt(i));
    return out;
}

int FilterBar::rowOf(QObject* widget) const {
    for (int i = 0; i < rows_.size(); ++i)
        for (QObject* o = widget; o; o = o->parent())
            if (o == rows_[i].widget) return i;
    return -1;
}

int FilterBar::currentRow() const {
    const int at = rowOf(focusWidget());
    return at >= 0 ? at : int(rows_.size()) - 1;
}

void FilterBar::addCondition(int after) {
    if (after < 0) after = currentRow();
    FilterCondition copy = after >= 0 && after < rows_.size() ? conditionAt(after) : freshCondition();
    copy.enabled = true;
    const int at = after + 1;
    rows_.insert(at, makeRow(copy));
    rowsLayout_->insertWidget(at, rows_[at].widget);
    updateApplied();
    focusValue(at);
}

void FilterBar::removeCondition(int at) {
    if (at < 0 || at >= rows_.size()) return;
    const bool wasApplied = applied_.active().contains(conditionAt(at));
    if (rows_.size() == 1) {
        setCondition(rows_[0], freshCondition());
    } else {
        rows_[at].widget->deleteLater();
        rows_.removeAt(at);
    }
    updateApplied();
    focusValue(qMin(at, int(rows_.size()) - 1));
    // Removing an applied filter takes it off the grid too.
    if (wasApplied) {
        TableFilter left;
        left.matchAll = applied_.matchAll;
        for (const FilterCondition& c : applied_.conditions)
            if (filter().conditions.contains(c)) left.conditions.append(c);
        emitApply(left);
    }
}

void FilterBar::toggleCondition(int at) {
    if (at >= 0 && at < rows_.size()) rows_[at].enabled->toggle();
}

void FilterBar::applyRow(int at) {
    if (at < 0 || at >= rows_.size()) return;
    // Apply means this one: it's checked, and the others step aside.
    for (int i = 0; i < rows_.size(); ++i) {
        QSignalBlocker block(rows_[i].enabled);
        rows_[i].enabled->setChecked(i == at);
    }
    TableFilter one;
    one.conditions.append(conditionAt(at));
    emitApply(one);
}

// Filter settings: the defaults a new filter and a new table start with.
void FilterBar::showSettingsMenu(QWidget* anchor) {
    auto* menu = new QMenu(anchor);
    menu->setObjectName(QStringLiteral("FilterSettingsMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    FilterOptions& o = FilterOptions::instance();
    const auto group = [menu](const QString& title, const QStringList& items, int current, std::function<void(int)> pick) {
        QMenu* sub = menu->addMenu(title);
        auto* exclusive = new QActionGroup(sub);
        for (int i = 0; i < items.size(); ++i) {
            QAction* a = sub->addAction(items[i]);
            a->setCheckable(true);
            a->setChecked(i == current);
            exclusive->addAction(a);
            QObject::connect(a, &QAction::triggered, sub, [pick, i] { pick(i); });
        }
    };
    group(tr("Default Filter Column Sort"), {tr("By Ordinal Position"), tr("By Name")}, o.sortColumnsByName() ? 1 : 0,
          [](int i) { FilterOptions::instance().setSortColumnsByName(i == 1); });
    group(tr("Default Filter Column"), {tr("Primary Key"), tr("Any Column"), tr("Raw SQL")}, int(o.defaultColumn()),
          [](int i) { FilterOptions::instance().setDefaultColumn(FilterOptions::Column(i)); });
    group(tr("Default Filter Operator"), {QStringLiteral("="), tr("Contains")}, o.defaultOp() == rowan::FilterOp::Contains ? 1 : 0,
          [](int i) { FilterOptions::instance().setDefaultOp(i == 1 ? rowan::FilterOp::Contains : rowan::FilterOp::Equal); });
    group(tr("Default Filter State"), {tr("Remember per Table"), tr("Always Show"), tr("Always Hide")}, int(o.visibility()),
          [](int i) { FilterOptions::instance().setVisibility(FilterOptions::Visibility(i)); });
    group(tr("Default Table Sort"), {tr("Primary Key, Ascending"), tr("Primary Key, Descending"), tr("Do not sort")},
          int(GridOptions::instance().defaultOrder()), [](int i) { GridOptions::instance().setDefaultOrder(GridOptions::DefaultOrder(i)); });
    menu->popup(anchor->mapToGlobal(QPoint(0, -menu->sizeHint().height())));
}

rowan::FilterCondition FilterBar::focusedCondition() const {
    QWidget* focus = QApplication::focusWidget();
    for (int i = 0; i < rows_.size(); ++i)
        if (focus && rows_[i].widget && rows_[i].widget->isAncestorOf(focus)) return conditionAt(i);
    return rows_.isEmpty() ? rowan::FilterCondition{} : conditionAt(0);
}

void FilterBar::applyAllWithOr() {
    join_->setCurrentIndex(1);
    applyChecked();
}

void FilterBar::applyAll() {
    join_->setCurrentIndex(0);
    applyChecked();
}

void FilterBar::applyChecked() {
    TableFilter all = filter();
    all.conditions.erase(std::remove_if(all.conditions.begin(), all.conditions.end(),
                                        [](const FilterCondition& c) { return !c.enabled; }),
                         all.conditions.end());
    emitApply(all);
}

void FilterBar::applyCondition(const FilterCondition& condition) {
    TableFilter one;
    one.conditions.append(condition);
    setFilter(one, {});
    emitApply(one);
}

void FilterBar::clear() { setFilter({}, applied_); }

void FilterBar::emitApply(const TableFilter& filter) {
    applied_ = filter;
    updateApplied();
    emit applyRequested(filter);
}

// A hairline under the bar, between it and the grid's headers.
void FilterBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(QRect(0, height() - metric::hairline, width(), metric::hairline), uikit::color(uikit::Token::Separator));
}

void FilterBar::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        // The first Esc clears the value being typed, the next hides the bar.
        if (auto* field = qobject_cast<QLineEdit*>(QApplication::focusWidget()); field && isAncestorOf(field) && !field->text().isEmpty()) {
            field->clear();
            return;
        }
        emit closeRequested();
        return;
    }
    QWidget::keyPressEvent(event);
}

void FilterBar::focusValue(int at) {
    if (at < 0 || at >= rows_.size()) return;
    const Row& row = rows_[at];
    if (row.value->isVisible() || !isVisible()) {
        row.value->setFocus();
        row.value->selectAll();
    } else {
        row.op->setFocus();
    }
}

void FilterBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    reflowFooter();
}

// Everything out, then fold from the left (SQL, then Export, then Clear) until it fits.
void FilterBar::reflowFooter() {
    for (QPushButton* b : std::as_const(foldable_)) b->show();
    footerMore_->hide();
    // Its preferred width: the Match switch has no minimum, so it would squeeze before anything folded.
    const auto fits = [this] { return footer_->layout()->sizeHint().width() <= footer_->width(); };
    for (QPushButton* b : std::as_const(foldable_)) {
        if (fits()) break;
        b->hide();
        footerMore_->show();
    }
}
