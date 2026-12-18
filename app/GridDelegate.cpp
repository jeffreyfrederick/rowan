#include "GridDelegate.h"

#include <QCursor>

#include "uikit/Icons.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QHelpEvent>
#include <QItemSelectionModel>
#include <QLocale>
#include <QTimeZone>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QWheelEvent>
#include <QTableView>
#include <QToolTip>

#include <optional>

#include "ResultModel.h"
#include "TableGridModel.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr qreal kRowTintAlpha = 0.12;     // an inserted, edited or deleted row, faintly
constexpr qreal kEditedCellAlpha = 0.18;  // the edited cell itself, a step stronger
constexpr int kStateBar = 2;              // the row's state at its left edge, so it doesn't rest on hue alone
constexpr int kFailedBar = 3;        // marks the failed row at its left edge
constexpr int kCheckboxSlop = 4;     // a click just outside the box still counts
constexpr qreal kDeletedOpacity = 0.45;
constexpr int kIconGap = uikit::metric::s8;  // a cell's icon to its text, as list rows space them
constexpr qreal kCurrentRowTint = 0.4;  // of the selection color, so the selected cell still stands out
const QString kFullTimestampsKey = QStringLiteral("grid/fullTimestamps");
const QString kPinKeyKey = QStringLiteral("grid/pinPrimaryKey");
const QString kRowsPerPageKey = QStringLiteral("grid/rowsPerPage");
const QString kTimeZoneKey = QStringLiteral("grid/timeZone");
const QString kThousandsKey = QStringLiteral("grid/thousandsSeparators");
const QString kBooleanTextKey = QStringLiteral("grid/booleansAsText");
const QString kTruncateKey = QStringLiteral("grid/truncateAt");
constexpr int kSecondsPerHour = 3600;
constexpr int kSecondsPerMinute = 60;

// Whether some cell in the row is edited: the model says, or its cells are asked.
bool rowEdited(const QModelIndex& index) {
    if (const QVariant said = index.data(TableGridModel::RowEditedRole); said.isValid()) return said.toBool();
    const QAbstractItemModel* model = index.model();
    for (int c = 0; c < model->columnCount(index.parent()); ++c)
        if (model->index(index.row(), c, index.parent()).data(TableGridModel::EditStateRole).toInt() == TableGridModel::EditedCell)
            return true;
    return false;
}

bool firstShown(const QStyleOptionViewItem& opt, const QModelIndex& index) {
    const auto* view = qobject_cast<const QTableView*>(opt.widget);
    return !view || view->horizontalHeader()->visualIndex(index.column()) == 0;
}

// Postgres writes offsets as -06, +05:30 or +05:30:15.
int offsetSeconds(const QString& text) {
    const int sign = text.startsWith(u'-') ? -1 : 1;
    const QStringList parts = text.mid(1).split(u':');
    int seconds = parts.value(0).toInt() * kSecondsPerHour + parts.value(1).toInt() * kSecondsPerMinute +
                  parts.value(2).toInt();
    return sign * seconds;
}

QString offsetText(int seconds) {
    const QChar sign = seconds < 0 ? u'-' : u'+';
    seconds = qAbs(seconds);
    QString text = sign + QStringLiteral("%1").arg(seconds / kSecondsPerHour, 2, 10, QChar(u'0'));
    const int minutes = (seconds % kSecondsPerHour) / kSecondsPerMinute;
    if (minutes) text += QStringLiteral(":%1").arg(minutes, 2, 10, QChar(u'0'));
    return text;
}

// 1234567.89 reads as 1,234,567.89 in this computer's convention. Anything else
// (NaN, exponents) stays as it came.
QString grouped(const QString& text) {
    static const QRegularExpression plain(QStringLiteral(R"(^(-?)(\d+)(\.\d+)?$)"));
    const QRegularExpressionMatch match = plain.match(text);
    if (!match.hasMatch()) return text;
    const QLocale locale;
    const QString digits = match.captured(2);
    QString out;
    for (int i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += locale.groupSeparator();
        out += digits[i];
    }
    QString fraction = match.captured(3);
    if (!fraction.isEmpty()) fraction.replace(0, 1, locale.decimalPoint());
    return match.captured(1) + out + fraction;
}

bool isEditableBoolean(const QModelIndex& index) {
    return index.data(TableGridModel::BooleanRole).toBool() && (index.flags() & Qt::ItemIsEditable);
}

// The toggle applies to the whole selection when the cell is part of it.
QModelIndexList toggleTargets(const QStyleOptionViewItem& option, const QModelIndex& index) {
    const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
    if (!view || !view->selectionModel() || !view->selectionModel()->isSelected(index)) return {index};
    return view->selectionModel()->selectedIndexes();
}

}  // namespace

GridOptions::GridOptions() {
    QSettings settings;
    fullTimestamps_ = settings.value(kFullTimestampsKey, false).toBool();
    pinPrimaryKey_ = settings.value(kPinKeyKey, true).toBool();
    const int rows = settings.value(kRowsPerPageKey, rowan::kPageSize).toInt();
    rowsPerPage_ = pageSizes().contains(rows) ? rows : rowan::kPageSize;
    rowan::setPageSize(rowsPerPage_);
    timeZone_ = settings.value(kTimeZoneKey).toInt() == int(TimeZone::Local) ? TimeZone::Local : TimeZone::Server;
    thousands_ = settings.value(kThousandsKey, false).toBool();
    booleansAsText_ = settings.value(kBooleanTextKey, false).toBool();
    const int cut = settings.value(kTruncateKey, 0).toInt();
    truncateAt_ = truncateLengths().contains(cut) ? cut : 0;
    const int threshold = settings.value(QStringLiteral("grid/countThreshold"), countThreshold_).toInt();
    countThreshold_ = countThresholds().contains(threshold) ? threshold : countThreshold_;
    fuzzyFields_ = settings.value(QStringLiteral("grid/fuzzyFieldSearch"), true).toBool();
    prettyJson_ = settings.value(QStringLiteral("grid/autoPrettyJson"), true).toBool();
    wkt_ = settings.value(QStringLiteral("grid/geometryAsWkt"), true).toBool();
    defaultOrder_ = DefaultOrder(qBound(0, settings.value(QStringLiteral("grid/defaultOrder"), 0).toInt(), int(DefaultOrder::None)));
}

void GridOptions::setRowsPerPage(int rows) {
    if (!pageSizes().contains(rows) || rows == rowsPerPage_) return;
    rowsPerPage_ = rows;
    rowan::setPageSize(rows);
    QSettings().setValue(kRowsPerPageKey, rows);
    emit changed();
}

void GridOptions::setTimeZone(TimeZone zone) {
    if (zone == timeZone_) return;
    timeZone_ = zone;
    QSettings().setValue(kTimeZoneKey, int(zone));
    emit changed();
}

void GridOptions::setThousandsSeparators(bool on) {
    if (on == thousands_) return;
    thousands_ = on;
    QSettings().setValue(kThousandsKey, on);
    emit changed();
}

void GridOptions::setBooleansAsText(bool text) {
    if (text == booleansAsText_) return;
    booleansAsText_ = text;
    QSettings().setValue(kBooleanTextKey, text);
    emit changed();
}

void GridOptions::setDefaultOrder(DefaultOrder order) {
    if (order == defaultOrder_) return;
    defaultOrder_ = order;
    QSettings().setValue(QStringLiteral("grid/defaultOrder"), int(order));
    emit changed();
}

void GridOptions::setFuzzyFieldSearch(bool on) {
    if (on == fuzzyFields_) return;
    fuzzyFields_ = on;
    QSettings().setValue(QStringLiteral("grid/fuzzyFieldSearch"), on);
    emit changed();
}

void GridOptions::setAutoPrettyJson(bool on) {
    if (on == prettyJson_) return;
    prettyJson_ = on;
    QSettings().setValue(QStringLiteral("grid/autoPrettyJson"), on);
    emit changed();
}

void GridOptions::setGeometryAsWkt(bool on) {
    if (on == wkt_) return;
    wkt_ = on;
    QSettings().setValue(QStringLiteral("grid/geometryAsWkt"), on);
    emit changed();
}

void GridOptions::setCountThreshold(int rows) {
    if (!countThresholds().contains(rows) || rows == countThreshold_) return;
    countThreshold_ = rows;
    QSettings().setValue(QStringLiteral("grid/countThreshold"), rows);
    emit changed();
}

void GridOptions::setTruncateAt(int characters) {
    if (!truncateLengths().contains(characters) || characters == truncateAt_) return;
    truncateAt_ = characters;
    QSettings().setValue(kTruncateKey, characters);
    emit changed();
}

void GridOptions::setPinPrimaryKey(bool pin) {
    if (pin == pinPrimaryKey_) return;
    pinPrimaryKey_ = pin;
    QSettings().setValue(kPinKeyKey, pin);
    emit changed();
}

GridOptions& GridOptions::instance() {
    static GridOptions options;
    return options;
}

void GridOptions::setFullTimestamps(bool full) {
    if (full == fullTimestamps_) return;
    fullTimestamps_ = full;
    QSettings().setValue(kFullTimestampsKey, full);
    emit changed();
}

QString GridDelegate::shownText(const QModelIndex& index) {
    const GridOptions& options = GridOptions::instance();
    QString text = index.data(Qt::DisplayRole).toString();
    if (index.data(TableGridModel::NullRole).toBool()) return text;
    if (index.data(TableGridModel::BooleanRole).toBool()) {
        if (!options.booleansAsText()) return text;
        return text == u"t" ? QStringLiteral("true") : text == u"f" ? QStringLiteral("false") : text;
    }
    if (index.data(TableGridModel::TimestampRole).toBool()) {
        // 2026-11-01 21:07:19.077821-06 reads as 2026-11-01 21:07:19. BC dates and infinity stay as they are.
        static const QRegularExpression stamp(
            QStringLiteral(R"(^(\d{4,}-\d\d-\d\d \d\d:\d\d:\d\d)(\.\d+)?([+-]\d\d(:\d\d){0,2})?$)"));
        const QRegularExpressionMatch match = stamp.match(text);
        if (!match.hasMatch()) return text;
        QString when = match.captured(1);
        QString offset = match.captured(3);
        if (options.timeZone() == GridOptions::TimeZone::Local && !offset.isEmpty()) {
            // Only timestamptz carries an offset; a plain timestamp has no zone to convert from.
            const QString format = QStringLiteral("yyyy-MM-dd HH:mm:ss");
            QDateTime at = QDateTime::fromString(when, format);
            at.setTimeZone(QTimeZone::fromSecondsAheadOfUtc(offsetSeconds(offset)));
            if (at.isValid()) {
                const QDateTime local = at.toLocalTime();
                when = local.toString(format);
                offset = offsetText(local.offsetFromUtc());
            }
        }
        return options.fullTimestamps() ? when + match.captured(2) + offset : when;
    }
    if (options.thousandsSeparators() && index.data(TableGridModel::NumericRole).toBool()) return grouped(text);
    const int cut = options.truncateAt();
    if (cut > 0 && text.size() > cut) {
        text.truncate(cut);
        text += QChar(0x2026);  // …
    }
    return text;
}

GridDelegate::GridDelegate(QObject* parent) : QStyledItemDelegate(parent) {
    if (auto* view = qobject_cast<QAbstractItemView*>(parent)) {
        viewport_ = view->viewport();
        viewport_->installEventFilter(this);
    }
}

namespace {

constexpr char kReleasedEditor[] = "rowanReleasedEditor";

// Tab or Shift+Tab with no other modifier; forward is false for Shift+Tab.
bool plainTab(const QKeyEvent* key, bool* forward) {
    if (key->key() != Qt::Key_Tab && key->key() != Qt::Key_Backtab) return false;
    if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) return false;  // Ctrl+Tab switches tabs
    *forward = key->key() == Qt::Key_Tab && !(key->modifiers() & Qt::ShiftModifier);
    return true;
}

// The grid itself, given it or its pinned columns.
QTableView* gridOf(QTableView* view) {
    if (view->objectName() == QLatin1String("PinnedColumns"))
        if (auto* grid = qobject_cast<QTableView*>(view->parentWidget())) return grid;
    return view;
}

// Which of the two views shows a column: the pinned one for a pinned column.
QTableView* viewFor(QTableView* view, int column) {
    QTableView* grid = gridOf(view);
    auto* pinned = grid->findChild<QTableView*>(QStringLiteral("PinnedColumns"), Qt::FindDirectChildrenOnly);
    return pinned && !pinned->isHidden() && !pinned->isColumnHidden(column) ? pinned : grid;
}

// The cell beside from in its row, in the order the columns show; it becomes current
// and its view takes focus. Invalid, and nothing moves, at the row's end.
QModelIndex stepAlongRow(QTableView* view, const QModelIndex& from, bool forward) {
    QTableView* grid = gridOf(view);
    const QHeaderView* header = grid->horizontalHeader();
    if (!from.isValid() || !grid->selectionModel()) return {};
    const int step = forward ? 1 : -1;
    for (int visual = header->visualIndex(from.column()) + step; visual >= 0 && visual < header->count(); visual += step) {
        const int column = header->logicalIndex(visual);
        if (header->isSectionHidden(column)) continue;
        const QModelIndex to = from.sibling(from.row(), column);
        QItemSelectionModel::SelectionFlags flags = QItemSelectionModel::ClearAndSelect;
        if (grid->selectionBehavior() == QAbstractItemView::SelectRows) flags |= QItemSelectionModel::Rows;
        // Explicit flags: the Shift of Shift+Tab mustn't stretch the selection.
        grid->selectionModel()->setCurrentIndex(to, flags);
        viewFor(view, column)->setFocus(Qt::TabFocusReason);
        return to;
    }
    return {};
}

// Focus to the window's next (or previous) stop outside the grid, as Tab gives it
// from any single control.
void leaveGrid(QTableView* grid, bool forward) {
    QWidget* window = grid->window();
    QWidget* w = grid;
    constexpr int kMaxSteps = 10000;  // the chain is a ring; no window has this many widgets
    for (int i = 0; i < kMaxSteps; ++i) {
        w = forward ? w->nextInFocusChain() : w->previousInFocusChain();
        if (!w || w == grid) return;
        if (grid->isAncestorOf(w) || w->window() != window) continue;
        if ((w->focusPolicy() & Qt::TabFocus) && !w->focusProxy() && w->isVisibleTo(window) && w->isEnabled()) {
            w->setFocus(forward ? Qt::TabFocusReason : Qt::BacktabFocusReason);
            return;
        }
    }
}

}  // namespace

// Before the view moves the selection: was the cell under the press already the picked one?
// The rule: the first click on a checkbox selects its cell; only a click on the
// selected cell ticks it.
bool GridDelegate::eventFilter(QObject* watched, QEvent* event) {
    if (viewport_ && watched == viewport_) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* view = qobject_cast<QAbstractItemView*>(parent());
            const auto* mouse = static_cast<QMouseEvent*>(event);
            const QModelIndex at = view ? view->indexAt(mouse->position().toPoint()) : QModelIndex();
            const bool picked = at.isValid() && at == view->currentIndex() && view->selectionModel() &&
                                view->selectionModel()->isSelected(at);
            armed_ = picked ? QPersistentModelIndex(at) : QPersistentModelIndex();
        }
        return false;  // the viewport isn't an editor; the base filter is for those
    }
    // An editor the view has let go of commits nothing more; see destroyEditor.
    if (watched->property(kReleasedEditor).toBool()) return false;
    // Tab mid-edit saves the cell and edits the next one along the row; at the row's
    // end it just saves. Qt's own step would wrap to another row, and from the pinned
    // columns it would skip the rest of the row.
    if (event->type() == QEvent::KeyPress) {
        auto* editor = qobject_cast<QWidget*>(watched);
        const auto* key = static_cast<QKeyEvent*>(event);
        QWidget* viewport = editor ? editor->parentWidget() : nullptr;
        auto* view = viewport ? qobject_cast<QTableView*>(viewport->parentWidget()) : nullptr;
        bool forward = true;
        if (view && plainTab(key, &forward)) {
            const QModelIndex at = view->currentIndex();
            emit commitData(editor);
            emit closeEditor(editor, QAbstractItemDelegate::NoHint);
            const QModelIndex to = stepAlongRow(view, at, forward);
            if (to.isValid() && (to.flags() & Qt::ItemIsEditable) && !to.data(TableGridModel::BooleanRole).toBool())
                viewFor(view, to.column())->edit(to);
            return true;
        }
    }
    return QStyledItemDelegate::eventFilter(watched, event);
}

// A commit that resets the model (a structure edit restages its draft) closes the
// editor mid-commit, and the view then puts this filter back on it. Marked here, its
// focus-out before deletion is ignored instead of committing to a view it isn't in.
void GridDelegate::destroyEditor(QWidget* editor, const QModelIndex& index) const {
    editor->setProperty(kReleasedEditor, true);
    QStyledItemDelegate::destroyEditor(editor, index);
}

bool GridDelegate::tabAlongRow(QTableView* view, const QKeyEvent* key) {
    bool forward = true;
    if (key->type() != QEvent::KeyPress || !plainTab(key, &forward)) return false;
    const QModelIndex current = view->currentIndex();
    if (!current.isValid() || !stepAlongRow(view, current, forward).isValid()) leaveGrid(gridOf(view), forward);
    return true;
}

namespace {

// A read-only list that picks whole rows shows no current cell, so stepping along its
// row would only hold Tab back for a few presses.
bool rowsOnly(const QTableView* view) {
    if (view->selectionBehavior() != QAbstractItemView::SelectRows) return false;
    const QModelIndex current = view->currentIndex();
    if (!current.isValid()) return true;
    const QAbstractItemModel* model = view->model();
    for (int column = 0; column < model->columnCount(current.parent()); ++column)
        if (model->flags(current.siblingAtColumn(column)) & Qt::ItemIsEditable) return false;
    return true;
}

class RowTab : public QObject {
public:
    explicit RowTab(QTableView* view) : QObject(view), view_(view) { view->installEventFilter(this); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched != view_ || event->type() != QEvent::KeyPress) return false;
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() != Qt::Key_Tab && key->key() != Qt::Key_Backtab) return false;
        if (rowsOnly(view_)) {
            bool forward = true;
            if (!plainTab(key, &forward)) return false;
            leaveGrid(view_, forward);
            return true;
        }
        return GridDelegate::tabAlongRow(view_, key);
    }

private:
    QTableView* view_;
};

}  // namespace

void GridDelegate::installRowTab(QTableView* view) { new RowTab(view); }

namespace {

// Shift turns the wheel sideways, as Windows apps and browsers do.
class SidewaysWheel : public QObject {
public:
    SidewaysWheel(QWidget* viewport, QScrollBar* horizontal) : QObject(viewport), bar_(horizontal) {
        viewport->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() != QEvent::Wheel || !bar_) return false;
        const auto* wheel = static_cast<QWheelEvent*>(event);
        if (!(wheel->modifiers() & Qt::ShiftModifier) || wheel->angleDelta().x() != 0 || wheel->angleDelta().y() == 0) return false;
        // The bar reads a vertical turn on a horizontal slider as sideways; without
        // Shift, it moves by steps rather than pages.
        QWheelEvent sideways(wheel->position(), wheel->globalPosition(), wheel->pixelDelta(), wheel->angleDelta(), wheel->buttons(),
                             wheel->modifiers() & ~Qt::ShiftModifier, wheel->phase(), wheel->inverted(), wheel->source());
        QCoreApplication::sendEvent(bar_, &sideways);
        return true;
    }

private:
    QPointer<QScrollBar> bar_;
};

}  // namespace

void GridDelegate::scrollSidewaysOnShift(QWidget* viewport, QScrollBar* horizontal) {
    if (viewport && horizontal) new SidewaysWheel(viewport, horizontal);
}

// A huge cell's tooltip stays a tooltip: the first lines, then an ellipsis.
QString GridDelegate::cappedTip(const QString& text) {
    constexpr int kTipChars = 1000;
    constexpr int kTipLines = 20;
    QString out = text.left(kTipChars);
    bool cut = out.size() < text.size();
    int lines = 0;
    for (qsizetype i = 0; i < out.size(); ++i)
        if (out[i] == u'\n' && ++lines == kTipLines) {
            out.truncate(i);
            cut = true;
            break;
        }
    return cut ? out + QChar(0x2026) : out;
}

// The editor's text starts where the cell's did, so nothing moves when editing starts:
// the cell's padding, less the editor's border and QLineEdit's own margin.
void GridDelegate::updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    QStyledItemDelegate::updateEditorGeometry(editor, option, index);
    if (auto* line = qobject_cast<QLineEdit*>(editor)) {
        constexpr int kLineEditMargin = 2;  // QLineEdit's fixed horizontal margin inside its frame
        const int inset = qMax(0, uikit::Theme::instance().gridPadding() - metric::hairline - kLineEditMargin);
        line->setTextMargins(inset, 0, inset, 0);
        line->setAlignment(Qt::Alignment(index.data(Qt::TextAlignmentRole).toInt()) & (Qt::AlignLeft | Qt::AlignRight | Qt::AlignHCenter));
        line->setGeometry(option.rect);
    }
}

// Call once per selection model: a view swapping models gets a new one each time.
void GridDelegate::followCurrentRow(QAbstractItemView* view) {
    if (!view->selectionModel()) return;
    connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, view->viewport(),
            [viewport = view->viewport()] { viewport->update(); });
}

// A shortened timestamp shows its full value on hover, unless the cell has a tooltip of its own.
bool GridDelegate::helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                             const QModelIndex& index) {
    if (event->type() == QEvent::ToolTip && index.data(Qt::ToolTipRole).toString().isEmpty() &&
        !index.data(TableGridModel::BooleanRole).toBool()) {
        const QString full = index.data(Qt::DisplayRole).toString();
        if (shownText(index) != full) {
            QToolTip::showText(event->globalPos(), cappedTip(full), view);
            return true;
        }
    }
    if (event->type() == QEvent::ToolTip) {
        const QString own = index.data(Qt::ToolTipRole).toString();
        if (!own.isEmpty()) {
            QToolTip::showText(event->globalPos(), cappedTip(own), view);
            return true;
        }
    }
    return QStyledItemDelegate::helpEvent(event, view, option, index);
}

QRect GridDelegate::checkboxRect(const QStyleOptionViewItem& option) {
    const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
    const int size = style->pixelMetric(QStyle::PM_IndicatorWidth, &option, option.widget);
    QRect box(0, 0, size, size);
    box.moveCenter(option.rect.center());
    return box;
}

QRect GridDelegate::arrowRect(const QStyleOptionViewItem& option) {
    const int size = metric::iconSmall;
    QRect box(0, 0, size, size);
    box.moveCenter(QPoint(option.rect.right() - metric::s4 - size / 2, option.rect.center().y()));
    return box;
}

namespace {
bool hasArrow(const QModelIndex& index) {
    return index.data(TableGridModel::ForeignKeyRole).toBool() && !index.data(TableGridModel::NullRole).toBool() &&
           !index.data(TableGridModel::DefaultRole).toBool() && index.data(Qt::DisplayRole).isValid();
}
}  // namespace

QString GridDelegate::trailingIcon(const QStyleOptionViewItem&, const QModelIndex& index) const {
    return hasArrow(index) ? QStringLiteral("arrow-right") : QString();
}

bool GridDelegate::editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                               const QModelIndex& index) {
    if (event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && (mouse->modifiers() & Qt::AltModifier)) {
            emit setValueRequested(index);
            return true;
        }
        if (mouse->button() == Qt::MiddleButton) {
            emit quickLookRequested(index);
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonRelease && hasArrow(index)) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && !(mouse->modifiers() & Qt::AltModifier) &&
            arrowRect(option).adjusted(-metric::s4, -metric::s4, metric::s4, metric::s4).contains(mouse->position().toPoint())) {
            emit foreignKeyClicked(index);
            return true;
        }
    }
    // The table's grid and an editable query result toggle booleans the same way.
    auto* grid = qobject_cast<TableGridModel*>(model);
    auto* result = qobject_cast<ResultModel*>(model);
    if ((!grid && !result) || !isEditableBoolean(index)) return QStyledItemDelegate::editorEvent(event, model, option, index);
    const auto toggle = [grid, result](const QModelIndexList& targets) {
        if (grid) grid->toggleBooleans(targets);
        else result->toggleBooleans(targets);
    };

    switch (event->type()) {
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick: {
        if (GridOptions::instance().booleansAsText()) return false;
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const QRect hit = checkboxRect(option).adjusted(-kCheckboxSlop, -kCheckboxSlop, kCheckboxSlop, kCheckboxSlop);
        if (mouse->button() != Qt::LeftButton || !hit.contains(mouse->position().toPoint())) return false;
        // The first click picks the cell; one on the picked cell ticks it. A double click
        // is two clicks, and its first release already did what it does.
        if (event->type() == QEvent::MouseButtonRelease && viewport_ && armed_ != index) return false;
        if (event->type() == QEvent::MouseButtonRelease) toggle({index});
        armed_ = QPersistentModelIndex();
        return true;
    }
    case QEvent::KeyPress: {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) return false;
        if (key->key() == Qt::Key_Space) {
            toggle(toggleTargets(option, index));
            return true;
        }
        // Typing t or f (or y, n, 1, 0) sets the value outright.
        const QString text = key->text().toLower();
        static const QString onKeys = QStringLiteral("ty1");
        static const QString offKeys = QStringLiteral("fn0");
        if (text.size() != 1 || !(onKeys.contains(text) || offKeys.contains(text))) return false;
        const QString value = onKeys.contains(text) ? QStringLiteral("t") : QStringLiteral("f");
        QList<std::pair<QModelIndex, QString>> values;
        for (const QModelIndex& target : toggleTargets(option, index))
            if (isEditableBoolean(target)) values.append({target, value});
        if (grid) grid->setValues(values);
        else result->setValues(values);
        return true;
    }
    default:
        return false;
    }
}

QSize GridDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
    int width = option.fontMetrics.horizontalAdvance(shownText(index));
    if (index.data(Qt::DecorationRole).isValid()) width += qMax(0, option.decorationSize.width()) + kIconGap;
    // A little slack past the padding, so rounding never clips a fitted column's last glyph.
    constexpr int kFitSlack = 2;
    return {width + 2 * uikit::Theme::instance().gridPadding() + kFitSlack, uikit::rowGrid()};
}

QWidget* GridDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const {
    if (index.data(TableGridModel::BooleanRole).toBool()) return nullptr;  // a checkbox, not a text field
    auto* editor = new QLineEdit(parent);
    editor->setObjectName(QStringLiteral("CellEditor"));
    editor->setFont(uikit::font(FontRole::Data));
    return editor;
}

QRect GridDelegate::paintNullPill(QPainter* p, const QRect& cell, Qt::Alignment align) {
    const QFont font = uikit::font(FontRole::DataItalic);
    const QString label = QStringLiteral("NULL");
    const int w = QFontMetrics(font).horizontalAdvance(label) + 2 * metric::s4;
    const int x = (align & Qt::AlignRight)     ? cell.right() - w + 1
                  : (align & Qt::AlignHCenter) ? cell.center().x() - w / 2
                                               : cell.left();
    // As tall as the label's line, so it holds its text at any density or size.
    const int h = qMin(cell.height(), QFontMetrics(font).height());
    const QRect pill(x, cell.top() + (cell.height() - h) / 2, w, h);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(Qt::NoPen);
    p->setBrush(uikit::color(Token::HoverTint));
    p->drawRoundedRect(pill, metric::radiusSmall, metric::radiusSmall);
    p->setFont(font);
    p->setPen(uikit::color(Token::TextTertiary));
    p->drawText(pill, Qt::AlignCenter, label);
    p->restore();
    return pill;
}

// "required" is a note, not an error, until a commit fails for want of it.
Token GridDelegate::placeholderColor(const QModelIndex& index) {
    if (!index.data(TableGridModel::RequiredRole).toBool()) return Token::TextTertiary;
    return index.data(TableGridModel::FailedRole).toBool() ? Token::DangerText : Token::TextSecondary;
}

void GridDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    const QString text = shownText(index);
    opt.text.clear();
    // The icon is drawn below with the text, so the two keep a set gap; the style would
    // center it in the cell's left part, against the label.
    const QIcon icon = (opt.features & QStyleOptionViewItem::HasDecoration) ? opt.icon : QIcon();
    const QSize iconSize = opt.decorationSize;
    opt.icon = QIcon();
    opt.features &= ~QStyleOptionViewItem::HasDecoration;
    const QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, p, opt.widget);

    // The whole current row, faintly, so it's clear which row the inspector shows.
    const auto* view = qobject_cast<const QAbstractItemView*>(opt.widget);
    if (view && view->currentIndex().isValid() && view->currentIndex().row() == index.row() &&
        !(opt.state & QStyle::State_Selected)) {
        QColor tint = uikit::color(Token::AccentSoft);
        tint.setAlphaF(tint.alphaF() * kCurrentRowTint);
        p->fillRect(opt.rect, tint);
    }

    // Staged edits: a faint tint across the row and a bar at its left edge, in the
    // state's color; the edited cell a step stronger, outlined, within its own width.
    const QVariant tracked = index.data(TableGridModel::EditStateRole);  // invalid where nothing can be edited
    const int state = tracked.toInt();
    using Tint = uikit::Theme::EditTint;
    std::optional<Tint> row;
    if (state == TableGridModel::InsertedRow) row = Tint::Inserted;
    else if (state == TableGridModel::DeletedRow) row = Tint::Deleted;
    else if (state == TableGridModel::EditedCell || (tracked.isValid() && rowEdited(index))) row = Tint::Edited;
    if (row) {
        const QColor color = uikit::Theme::instance().editColor(*row);
        const bool cell = state == TableGridModel::EditedCell;
        QColor tint = color;
        tint.setAlphaF(cell ? kEditedCellAlpha : kRowTintAlpha);
        p->fillRect(opt.rect, tint);
        if (cell) {
            p->save();
            p->setPen(QPen(color, metric::hairline));
            p->setBrush(Qt::NoBrush);
            p->drawRect(QRectF(opt.rect).adjusted(0.5, 0.5, -0.5, -0.5));
            p->restore();
        }
        if (firstShown(opt, index)) p->fillRect(QRect(opt.rect.left(), opt.rect.top(), kStateBar, opt.rect.height()), color);
    }

    // The row that stopped the last commit, outlined so it can't be missed.
    if (index.data(TableGridModel::FailedRole).toBool()) {
        const QColor danger = uikit::color(Token::Danger);
        QColor tint = danger;
        tint.setAlphaF(kRowTintAlpha);
        if (state != TableGridModel::DeletedRow) p->fillRect(opt.rect, tint);
        const QRect r = opt.rect;
        p->fillRect(QRect(r.left(), r.top(), r.width(), metric::hairline), danger);
        p->fillRect(QRect(r.left(), r.bottom() - metric::hairline + 1, r.width(), metric::hairline), danger);
        if (firstShown(opt, index)) p->fillRect(QRect(r.left(), r.top(), kFailedBar, r.height()), danger);
    }

    const QVariant displayed = index.data(Qt::DisplayRole);
    if (!displayed.isValid()) return;  // page still loading

    p->save();
    const int pad = uikit::Theme::instance().gridPadding();
    QRect cell = opt.rect.adjusted(pad, 0, -pad, 0);
    // A cell with an icon (the Structure view's key, an overview's kind) keeps its text clear of it.
    if (!icon.isNull()) {
        const QRect place(cell.left(), cell.top() + (cell.height() - iconSize.height()) / 2, iconSize.width(), iconSize.height());
        icon.paint(p, place, Qt::AlignCenter, (opt.state & QStyle::State_Enabled) ? QIcon::Normal : QIcon::Disabled);
        cell.setLeft(place.right() + 1 + kIconGap);
    }
    // A foreign key's arrow takes the right edge; the value keeps the rest.
    if (const QString trailing = trailingIcon(opt, index); !trailing.isEmpty()) {
        const QRect arrow = arrowRect(opt);
        const auto* hovered = qobject_cast<const QAbstractItemView*>(opt.widget);
        const bool over = hovered && arrow.adjusted(-metric::s4, -metric::s4, metric::s4, metric::s4)
                                         .contains(hovered->viewport()->mapFromGlobal(QCursor::pos()));
        p->drawPixmap(arrow.topLeft(), uikit::icons::pixmap(trailing, arrow.width(),
                                                            uikit::color(over ? Token::Accent : Token::TextTertiary),
                                                            p->device()->devicePixelRatioF()));
        cell.setRight(arrow.left() - metric::s4);
    }
    const Qt::Alignment align = Qt::Alignment(index.data(Qt::TextAlignmentRole).toInt());

    // A new row's unset cell says what the server will put there: generated, the
    // default, NULL, or that it needs a value.
    const bool unset = index.data(TableGridModel::DefaultRole).toBool();
    const QString placeholder = unset ? index.data(TableGridModel::PlaceholderRole).toString() : QString();
    if (unset && !placeholder.isNull()) {
        p->setFont(uikit::font(FontRole::DataItalic));
        p->setPen(uikit::color(placeholderColor(index)));
        p->drawText(cell, int(align) | Qt::TextSingleLine,
                    QFontMetrics(p->font()).elidedText(placeholder, Qt::ElideRight, cell.width()));
    } else if (unset || index.data(TableGridModel::NullRole).toBool()) {
        paintNullPill(p, cell, align);
    } else if (index.data(TableGridModel::BooleanRole).toBool() && !GridOptions::instance().booleansAsText()) {
        QStyleOption box;
        if (opt.widget) box.initFrom(opt.widget);
        box.rect = checkboxRect(opt);
        box.state = QStyle::State_Enabled | (text == u"t" ? QStyle::State_On : QStyle::State_Off);
        if (state == TableGridModel::DeletedRow) p->setOpacity(kDeletedOpacity);
        style->drawPrimitive(QStyle::PE_IndicatorCheckBox, &box, p, opt.widget);
    } else {
        if (state == TableGridModel::DeletedRow) {
            QFont struck = p->font();
            struck.setStrikeOut(true);
            p->setFont(struck);
        }
        // A staged DEFAULT or now() reads as SQL, not as a value.
        const bool keyword = index.data(TableGridModel::KeywordRole).toBool();
        if (keyword) p->setFont(uikit::font(FontRole::DataItalic));
        p->setPen(uikit::color(keyword ? Token::TextSecondary : Token::TextPrimary));
        p->drawText(cell, int(align) | Qt::TextSingleLine,
                    QFontMetrics(p->font()).elidedText(text, Qt::ElideRight, cell.width()));
    }
    p->restore();
}
