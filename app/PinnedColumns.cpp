#include "PinnedColumns.h"

#include <algorithm>

#include <QAbstractItemModel>
#include <QEvent>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QTableView>

#include "GridDelegate.h"
#include "uikit/GridHeader.h"
#include "uikit/EdgeFade.h"
#include "uikit/Theme.h"

using uikit::Token;

// The most of the grid's width pinned columns may take; past it, too little
// would be left to scroll through.
constexpr double kMaxPinnedShare = 2.0 / 3.0;
namespace metric = uikit::metric;

namespace {

// Of the theme's shadow: a lift, not a smudge. Light starts a little past it (about
// 20% black at the edge) so it reads on white; dark needs all of it to show at all.
constexpr qreal kShadowLight = 1.1;
constexpr qreal kShadowDark = 1.0;
// Light mode's shadow fades on a curve, quickly near the edge and then a long soft
// tail, like a blurred shadow; this many steps make the curve smooth.
constexpr int kSoftShadowSteps = 12;

// How far the shadow falls, by theme.
int shadowWidth() {
    return uikit::Theme::instance().isDark() ? metric::pinShadow : metric::pinShadowLight;
}

// The pinned area's edge while rows slide under it: a hairline, then a soft
// shadow falling onto the moving part, the way spreadsheets show a frozen pane.
class PinShadow : public QWidget {
public:
    explicit PinShadow(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, qOverload<>(&QWidget::update));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(QRect(0, 0, metric::hairline, height()), uikit::color(Token::Separator));
        const bool dark = uikit::Theme::instance().isDark();
        QColor shade = uikit::color(Token::Shadow);
        const qreal strength = shade.alphaF() * (dark ? kShadowDark : kShadowLight);
        QLinearGradient shadow(metric::hairline, 0, width(), 0);
        if (dark) {
            shade.setAlphaF(strength);
            shadow.setColorAt(0, shade);
            shade.setAlpha(0);
            shadow.setColorAt(1, shade);
        } else {
            for (int i = 0; i <= kSoftShadowSteps; ++i) {
                const qreal t = qreal(i) / kSoftShadowSteps;
                shade.setAlphaF(strength * (1 - t) * (1 - t));
                shadow.setColorAt(t, shade);
            }
        }
        p.fillRect(QRect(metric::hairline, 0, width() - metric::hairline, height()), shadow);
    }
};

}  // namespace

PinnedColumns::PinnedColumns(QTableView* table)
    : QObject(table), table_(table), frozen_(new QTableView(table)), edge_(new PinShadow(table)) {
    // Looks and behaves like the grid it sits on.
    frozen_->setObjectName(QStringLiteral("PinnedColumns"));
    frozen_->setAccessibleName(QObject::tr("Pinned columns"));
    frozen_->setItemDelegate(new GridDelegate(frozen_));
    uikit::styleGrid(frozen_);
    frozen_->setFrameShape(QFrame::NoFrame);
    frozen_->setShowGrid(table->showGrid());
    frozen_->setWordWrap(false);
    frozen_->setEditTriggers(table->editTriggers());
    frozen_->setSelectionBehavior(table->selectionBehavior());
    frozen_->setSelectionMode(table->selectionMode());
    frozen_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    frozen_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    frozen_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    frozen_->verticalHeader()->hide();
    frozen_->setHorizontalHeader(new uikit::GridHeader(frozen_));
    frozen_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    QHeaderView* header = frozen_->horizontalHeader();
    header->setDefaultAlignment(table->horizontalHeader()->defaultAlignment());
    header->setFont(table->horizontalHeader()->font());
    header->setMinimumSectionSize(table->horizontalHeader()->minimumSectionSize());
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionsClickable(true);
    header->setSortIndicatorShown(true);
    header->setSortIndicator(-1, Qt::AscendingOrder);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    table->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    frozen_->setContextMenuPolicy(Qt::CustomContextMenu);
    frozen_->hide();
    edge_->hide();

    // Rows scroll together. The grid leads: while the pinned view catches up (its
    // range can lag a reload), what it settles on mustn't pull the grid back.
    QScrollBar* lead = table->verticalScrollBar();
    QScrollBar* follower = frozen_->verticalScrollBar();
    connect(lead, &QScrollBar::valueChanged, this, [this, follower](int value) {
        followingRows_ = true;
        follower->setValue(value);
        followingRows_ = false;
    });
    connect(follower, &QScrollBar::rangeChanged, this, [this, lead, follower] {
        followingRows_ = true;
        follower->setValue(lead->value());
        followingRows_ = false;
    });
    connect(follower, &QScrollBar::valueChanged, this, [this, lead](int value) {
        if (!followingRows_) lead->setValue(value);  // a scroll that began in the pinned view
    });
    connect(table->horizontalScrollBar(), &QScrollBar::valueChanged, this, &PinnedColumns::place);

    // Widths stay the same in both, whichever header is dragged.
    connect(table->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int column, int, int size) {
        if (syncing_ || !isPinned(column)) return;
        syncing_ = true;
        frozen_->setColumnWidth(column, size);
        syncing_ = false;
        place();
    });
    connect(header, &QHeaderView::sectionResized, this, [this](int column, int, int size) {
        if (syncing_ || !isPinned(column)) return;
        syncing_ = true;
        table_->setColumnWidth(column, size);
        syncing_ = false;
        place();
    });

    // Sorting from either header sorts the grid; the arrow shows in both.
    connect(header, &QHeaderView::sectionClicked, this, &PinnedColumns::sortFromPinned);
    connect(table->horizontalHeader(), &QHeaderView::sortIndicatorChanged, header, &QHeaderView::setSortIndicator);

    connect(header, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        showHeaderMenu(frozen_->horizontalHeader(), pos);
    });
    connect(table->horizontalHeader(), &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        showHeaderMenu(table_->horizontalHeader(), pos);
    });
    // A right-click on a pinned cell is a right-click on the grid there.
    connect(frozen_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        emit table_->customContextMenuRequested(table_->viewport()->mapFromGlobal(frozen_->viewport()->mapToGlobal(pos)));
    });

    connect(&GridOptions::instance(), &GridOptions::changed, frozen_->viewport(), qOverload<>(&QWidget::update));
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &PinnedColumns::place);  // the shadow's width follows the theme
    table->installEventFilter(this);
    table->viewport()->installEventFilter(this);
    frozen_->installEventFilter(this);
    modelChanged();
}

void PinnedColumns::modelChanged() {
    if (model_) disconnect(model_, nullptr, this, nullptr);
    model_ = table_->model();
    pinned_.clear();
    frozen_->setModel(model_);
    if (model_) {
        frozen_->setSelectionModel(table_->selectionModel());
        GridDelegate::followCurrentRow(frozen_);
        connect(model_, &QAbstractItemModel::modelReset, this, &PinnedColumns::sync);
        connect(model_, &QAbstractItemModel::layoutChanged, this, &PinnedColumns::sync);
        connect(model_, &QAbstractItemModel::columnsInserted, this, &PinnedColumns::sync);
        connect(model_, &QAbstractItemModel::columnsRemoved, this, &PinnedColumns::sync);
        // Keyboard moves between the two views as if they were one.
        connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& current) {
            if (!current.isValid() || pinned_.isEmpty()) return;
            if (isPinned(current.column())) {
                if (table_->hasFocus()) frozen_->setFocus();  // e.g. Home from the scrolled part
                return;
            }
            // An unpinned cell slid under the pinned area: scroll it back out.
            const int under = width() - table_->visualRect(current).left();
            if (under > 0) table_->horizontalScrollBar()->setValue(table_->horizontalScrollBar()->value() - under);
        });
    }
    sync();
}

void PinnedColumns::setPinned(const QList<int>& columns) {
    QList<int> valid;
    const int count = model_ ? model_->columnCount() : 0;
    for (int column : columns)
        if (column >= 0 && column < count && !valid.contains(column)) valid.append(column);
    if (valid == pinned_) return;
    pinned_ = valid;
    sync();
    emit pinnedChanged();
}

void PinnedColumns::pin(int column) {
    if (isPinned(column)) return;
    setPinned(pinned_ + QList<int>{column});
}

void PinnedColumns::unpin(int column) {
    QList<int> rest = pinned_;
    rest.removeAll(column);
    setPinned(rest);
}

int PinnedColumns::pinnedWidth() const {
    int sum = 0;
    for (int column : pinned_) sum += table_->columnWidth(column);
    return sum;
}

bool PinnedColumns::paused() const {
    return !pinned_.isEmpty() && pinnedWidth() > table_->viewport()->width() * kMaxPinnedShare;
}

int PinnedColumns::width() const {
    if (pinned_.isEmpty() || frozen_->isHidden()) return 0;
    return pinnedWidth();
}

QModelIndex PinnedColumns::indexAt(const QPoint& viewportPos) const {
    if (!frozen_->isHidden() && viewportPos.x() < width()) return frozen_->indexAt(viewportPos);
    return table_->indexAt(viewportPos);
}

// Pinned columns lead, in pin order; the pinned view shows only them.
void PinnedColumns::sync() {
    if (!model_) {
        frozen_->hide();
        edge_->hide();
        return;
    }
    const int count = model_->columnCount();
    pinned_.erase(std::remove_if(pinned_.begin(), pinned_.end(), [count](int c) { return c >= count; }), pinned_.end());
    syncing_ = true;
    QHeaderView* main = table_->horizontalHeader();
    QHeaderView* side = frozen_->horizontalHeader();
    // Pinned columns lead; every other column sits where the table has it, so
    // an unpinned column goes back home rather than staying up front.
    QList<int> order = pinned_;
    for (int c = 0; c < count; ++c)
        if (!isPinned(c)) order.append(c);
    for (int i = 0; i < order.size(); ++i) {
        main->moveSection(main->visualIndex(order[i]), i);
        side->moveSection(side->visualIndex(order[i]), i);
    }
    for (int c = 0; c < count; ++c) {
        frozen_->setColumnHidden(c, !isPinned(c));
        if (isPinned(c)) frozen_->setColumnWidth(c, table_->columnWidth(c));
    }
    side->setSortIndicator(main->sortIndicatorSection(), main->sortIndicatorOrder());
    for (QHeaderView* header : {main, side})
        if (auto* grid = qobject_cast<uikit::GridHeader*>(header)) grid->setPinnedSections(pinned_);
    syncing_ = false;
    place();
}

void PinnedColumns::place() {
    // Pins that would crowd out the rest pause: the columns stay first but scroll along.
    const bool show = !pinned_.isEmpty() && !paused();
    if (show != !frozen_->isHidden()) {
        frozen_->setVisible(show);
        if (show) frozen_->raise();
    }
    const int w = width();
    QWidget* viewport = table_->viewport();
    QHeaderView* header = table_->horizontalHeader();
    if (w > 0) {
        // Not isVisible(): a grid shown again gets its resize before it counts as visible,
        // and a pinned view placed then would sit a header lower, its own header over row one.
        const int top = !header->isHidden() ? header->y() : viewport->y();
        // A header of its own only beside the grid's, never over its first row.
        if (frozen_->horizontalHeader()->isHidden() != header->isHidden()) frozen_->horizontalHeader()->setHidden(header->isHidden());
        frozen_->setGeometry(viewport->x(), top, w, viewport->y() + viewport->height() - top);
        frozen_->verticalScrollBar()->setValue(table_->verticalScrollBar()->value());
    }
    // The shadow only once rows slide under the pinned area.
    const bool scrolled = w > 0 && table_->horizontalScrollBar()->value() > table_->horizontalScrollBar()->minimum();
    edge_->setVisible(scrolled);
    if (scrolled) {
        edge_->setGeometry(frozen_->geometry().right() + 1, frozen_->y(), metric::hairline + shadowWidth(), frozen_->height());
        edge_->raise();
    }
    // Pinned columns mark the left edge with their shadow; a fade there too would double it.
    for (QWidget* surface : {viewport, header->viewport()})
        for (auto* fade : surface->findChildren<uikit::EdgeFade*>(Qt::FindDirectChildrenOnly)) fade->setCovered(w > 0 ? uikit::EdgeFade::Left : uikit::EdgeFade::Edges());
}

// Clearable sorting, the same three-step cycle the grid's own header has:
// descending, ascending, none.
void PinnedColumns::sortFromPinned(int column) {
    QHeaderView* main = table_->horizontalHeader();
    if (main->sortIndicatorSection() != column) main->setSortIndicator(column, Qt::DescendingOrder);
    else if (main->sortIndicatorOrder() == Qt::DescendingOrder) main->setSortIndicator(column, Qt::AscendingOrder);
    else if (main->isSortIndicatorClearable()) main->setSortIndicator(-1, Qt::AscendingOrder);
    else main->setSortIndicator(column, Qt::AscendingOrder);
}

void PinnedColumns::showHeaderMenu(QWidget* header, const QPoint& pos) {
    auto* view = qobject_cast<QHeaderView*>(header);
    const int column = view ? view->logicalIndexAt(pos) : -1;
    if (column < 0) return;
    QMenu menu(table_);
    if (isPinned(column)) menu.addAction(QObject::tr("Unpin Column"), this, [this, column] { unpin(column); });
    else menu.addAction(QObject::tr("Pin Column"), this, [this, column] { pin(column); });
    if (pinned_.size() > 1) menu.addAction(QObject::tr("Unpin All"), this, [this] { setPinned({}); });
    if (headerExtra_) headerExtra_(&menu, column);
    menu.exec(header->mapToGlobal(pos));
}

bool PinnedColumns::eventFilter(QObject* watched, QEvent* event) {
    if ((watched == table_ || watched == table_->viewport()) && event->type() == QEvent::Resize) place();
    // Arrow keys cross between the two views as if they were one grid.
    if (event->type() == QEvent::KeyPress && !pinned_.isEmpty()) {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool plain = !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier));
        QHeaderView* header = table_->horizontalHeader();
        const QModelIndex current = table_->currentIndex();
        if (plain && current.isValid() && watched == frozen_ && key->key() == Qt::Key_Right &&
            current.column() == pinned_.last()) {
            const int next = header->logicalIndex(int(pinned_.size()));
            if (next >= 0) {
                table_->setFocus();
                table_->setCurrentIndex(current.sibling(current.row(), next));
                return true;
            }
        }
        if (plain && current.isValid() && watched == table_ && key->key() == Qt::Key_Left &&
            header->visualIndex(current.column()) == int(pinned_.size())) {
            frozen_->setFocus();
            frozen_->setCurrentIndex(current.sibling(current.row(), pinned_.last()));
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}
