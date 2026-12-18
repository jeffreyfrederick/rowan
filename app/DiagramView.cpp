#include "DiagramView.h"
#include "MenuForm.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGraphicsSceneMouseEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QMouseEvent>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QStyleOptionGraphicsItem>
#include <QSvgGenerator>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidgetAction>

#include "uikit/ColorSwatches.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/SearchField.h"
#include "uikit/Theme.h"

using rowan::TableRef;
using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;
namespace d = rowan::diagram;

namespace {

constexpr qreal kHeaderHeight = 30;
constexpr qreal kRowHeight = 22;
constexpr qreal kPadding = 10;
constexpr qreal kMinWidth = 170;
constexpr qreal kMaxWidth = 340;
constexpr qreal kRadius = metric::radiusPopover;  // a table card, like a popover
constexpr qreal kEdgeGrab = 7;      // how near an edge a press draws a key instead of moving
constexpr qreal kGap = 48;
constexpr qreal kLayoutWidth = 1600;
constexpr qreal kZoomStep = 1.25;
constexpr qreal kMinZoom = 0.2;
constexpr qreal kMaxZoom = 3.0;
constexpr int kHeaderAlpha = 46;    // a group's color, softly behind the name
constexpr int kExportScale = 2;     // PNGs at twice the size, crisp on any screen
constexpr int kSaveDelayMs = 400;
constexpr qreal kTextSlack = 4;
constexpr int kSchemaChars = 14;  // the schema pop-up's width, whatever names it lists
// Groups in calm colors first; red, which reads as an error, last.
const QStringList kGroupColors{"blue", "purple", "green", "orange", "yellow", "red"};
const QStringList kActions{"NO ACTION", "RESTRICT", "CASCADE", "SET NULL", "SET DEFAULT"};

// The name staged edits know a table by: the server's, or a new table's own.
TableRef stagedRef(const d::Table& t) { return t.loaded.name.isEmpty() ? t.ref : t.loaded; }

QFont nameFont() {
    QFont f = uikit::font(FontRole::UiMedium);
    return f;
}

}  // namespace

// --- TableBox -------------------------------------------------------------

TableBox::TableBox(const d::Table& table, QColor color, DiagramView* view)
    : table_(table), color_(color), view_(view) {
    setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
    setAcceptHoverEvents(true);
    setCursor(Qt::ArrowCursor);
    const QFontMetricsF name(nameFont()), cell(uikit::font(FontRole::Data));
    qreal width = name.horizontalAdvance(table.ref.name) + 2 * kPadding + metric::icon;
    for (const rowan::CatalogColumn& c : table.columns)
        width = std::max(width, cell.horizontalAdvance(c.name) + cell.horizontalAdvance(c.type) + kTextSlack + 3 * kPadding + metric::icon);
    size_ = QSizeF(std::clamp(width, kMinWidth, kMaxWidth), kHeaderHeight + kRowHeight * qreal(std::max<qsizetype>(1, table.columns.size())) + 6);
}

QRectF TableBox::boundingRect() const { return QRectF(QPointF(-2, -2), size_ + QSizeF(4, 4)); }

void TableBox::setColor(QColor color) {
    color_ = color;
    update();
}

void TableBox::setMatched(bool matched, bool current) {
    matched_ = matched;
    current_ = current;
    update();
}

void TableBox::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) {
    p->setRenderHint(QPainter::Antialiasing);
    const QRectF body(QPointF(0, 0), size_);
    if (table_.dropped) p->setOpacity(0.45);  // goes at Commit
    // The box, its border saying what's staged: new in the accent, changed in the warning color.
    QPen border(uikit::color(Token::Separator), 1);
    if (table_.isNew) border = QPen(uikit::color(Token::Accent), 1.5, Qt::DashLine);
    else if (table_.changed) border = QPen(uikit::color(Token::Warning), 1.5);
    if (table_.dropped) border = QPen(uikit::color(Token::Danger), 1.5, Qt::DashLine);
    if (isSelected() || current_) border = QPen(uikit::color(Token::Accent), 2);
    else if (matched_) border = QPen(uikit::color(Token::Accent), 1.5, Qt::DotLine);
    p->setPen(border);
    p->setBrush(uikit::color(Token::BgElevated));
    p->drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
    // The header: the group's color behind the name.
    // Clipped to the box's rounded outline, so only the top corners round.
    QPainterPath outline;
    outline.addRoundedRect(body.adjusted(1, 1, -1, -1), kRadius - 1, kRadius - 1);
    QColor band = color_.isValid() ? color_ : uikit::color(Token::Separator);
    band.setAlpha(color_.isValid() ? kHeaderAlpha : band.alpha());
    p->save();
    p->setClipPath(outline);
    p->fillRect(QRectF(1, 1, size_.width() - 2, kHeaderHeight - 1), band);
    p->restore();
    p->setPen(uikit::color(Token::Separator));
    p->drawLine(QPointF(1, kHeaderHeight), QPointF(size_.width() - 1, kHeaderHeight));
    QFont nf = nameFont();
    nf.setStrikeOut(table_.dropped);
    p->setFont(nf);
    p->setPen(uikit::color(Token::TextPrimary));
    const QRectF title(kPadding, 0, size_.width() - 2 * kPadding, kHeaderHeight);
    p->drawText(title, Qt::AlignVCenter | Qt::AlignLeft,
                QFontMetrics(nf).elidedText(table_.ref.name, Qt::ElideRight, int(title.width())));
    // The columns: the key's marked, the type dimmed on the right.
    const QFont cell = uikit::font(FontRole::Data);
    p->setFont(cell);
    const QFontMetrics fm(cell);
    for (int i = 0; i < table_.columns.size(); ++i) {
        const rowan::CatalogColumn& c = table_.columns[i];
        const QRectF row(0, kHeaderHeight + 3 + i * kRowHeight, size_.width(), kRowHeight);
        qreal x = kPadding;
        if (c.primaryKey)
            p->drawPixmap(QPointF(x, row.center().y() - metric::iconSmall / 2.0),
                          uikit::icons::pixmap(QStringLiteral("key-round"), metric::iconSmall, uikit::color(Token::Warning),
                                               p->device() ? p->device()->devicePixelRatioF() : 1.0));
        x += metric::icon;
        // A little slack past the measured width, so rounding never cuts a short type.
        const qreal typeWidth = std::min<qreal>(fm.horizontalAdvance(c.type) + kTextSlack, size_.width() / 2);
        p->setPen(uikit::color(Token::TextPrimary));
        p->drawText(QRectF(x, row.top(), size_.width() - x - typeWidth - 2 * kPadding, row.height()),
                    Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(c.name, Qt::ElideRight, int(size_.width() - x - typeWidth - 2 * kPadding)));
        p->setPen(uikit::color(Token::TextSecondary));
        p->drawText(QRectF(size_.width() - kPadding - typeWidth, row.top(), typeWidth, row.height()), Qt::AlignVCenter | Qt::AlignRight,
                    fm.elidedText(c.type, Qt::ElideRight, int(typeWidth)));
    }
}

QPointF TableBox::anchor(const QString& column, qreal toward) const {
    int row = 0;
    for (int i = 0; i < table_.columns.size(); ++i)
        if (table_.columns[i].name == column) row = i;
    const qreal y = kHeaderHeight + 3 + row * kRowHeight + kRowHeight / 2;
    const bool right = toward > scenePos().x() + size_.width() / 2;
    return mapToScene(QPointF(right ? size_.width() : 0, y));
}

int TableBox::columnAt(const QPointF& scenePosition) const {
    const QPointF local = mapFromScene(scenePosition);
    const int row = int((local.y() - kHeaderHeight - 3) / kRowHeight);
    return local.y() > kHeaderHeight && row >= 0 && row < table_.columns.size() ? row : -1;
}

bool TableBox::onEdge(const QPointF& local) const {
    const bool side = local.x() < kEdgeGrab || local.x() > size_.width() - kEdgeGrab;
    return side && local.y() > kHeaderHeight;
}

QVariant TableBox::itemChange(GraphicsItemChange change, const QVariant& value) {
    if (change == ItemPositionHasChanged) emit moved();
    return QGraphicsObject::itemChange(change, value);
}

void TableBox::hoverMoveEvent(QGraphicsSceneHoverEvent* event) {
    setCursor(onEdge(event->pos()) ? Qt::CrossCursor : Qt::ArrowCursor);
    QGraphicsObject::hoverMoveEvent(event);
}

void TableBox::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
    unsetCursor();
    QGraphicsObject::hoverLeaveEvent(event);
}

void TableBox::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    pressedAt_ = event->screenPos();
    dragged_ = false;
    linking_ = event->button() == Qt::LeftButton && onEdge(event->pos()) && !table_.dropped;
    if (linking_) {
        view_->startLink(this, event->scenePos());
        event->accept();
        return;
    }
    QGraphicsObject::mousePressEvent(event);
}

void TableBox::mouseMoveEvent(QGraphicsSceneMouseEvent* event) {
    if (linking_) {
        view_->moveLink(event->scenePos());
        return;
    }
    if ((event->screenPos() - pressedAt_).manhattanLength() > QApplication::startDragDistance()) dragged_ = true;
    QGraphicsObject::mouseMoveEvent(event);
}

void TableBox::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
    if (linking_) {
        linking_ = false;
        view_->finishLink(event->scenePos());
        return;
    }
    QGraphicsObject::mouseReleaseEvent(event);
    if (dragged_) view_->boxMoved();
    else if (event->button() == Qt::LeftButton) emit clicked(this);  // a click, not a move: its settings
}

void TableBox::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) {
    view_->showBoxMenu(this, event->scenePos(), event->screenPos());
}

// --- LinkItem -------------------------------------------------------------

LinkItem::LinkItem(const d::Link& link, TableBox* from, TableBox* to, QColor color, DiagramView* view)
    : link_(link), from_(from), to_(to), color_(color), view_(view) {
    setAcceptHoverEvents(true);
    setZValue(-1);  // under the boxes
    route();
}

// From the key's first column to the column it references, a smooth curve between the facing edges.
void LinkItem::route() {
    const QPointF a = from_->anchor(link_.fromColumns.value(0), to_->scenePos().x() + to_->size().width() / 2);
    const QPointF b = to_->anchor(link_.toColumns.value(0), from_->scenePos().x() + from_->size().width() / 2);
    const qreal reach = std::max<qreal>(40, std::abs(b.x() - a.x()) / 2);
    const qreal da = a.x() <= from_->scenePos().x() + 1 ? -reach : reach;
    const qreal db = b.x() <= to_->scenePos().x() + 1 ? -reach : reach;
    QPainterPath path(a);
    if (from_ == to_) path.cubicTo(a + QPointF(da * 2, -30), b + QPointF(db * 2, 30), b);  // a key to its own table
    else path.cubicTo(a + QPointF(da, 0), b + QPointF(db, 0), b);
    setPath(path);
}

void LinkItem::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) {
    p->setRenderHint(QPainter::Antialiasing);
    QColor c = color_.isValid() ? color_ : uikit::color(Token::TextSecondary);
    QPen pen(c, hovered_ ? 2.5 : 1.5);
    if (link_.isNew) pen.setStyle(Qt::DashLine);
    if (link_.dropped) {
        pen.setStyle(Qt::DotLine);
        pen.setColor(uikit::color(Token::Danger));
    }
    p->setPen(pen);
    p->setBrush(Qt::NoBrush);
    p->drawPath(path());
    // A dot where it lands: the referenced column.
    p->setBrush(pen.color());
    p->setPen(Qt::NoPen);
    p->drawEllipse(path().pointAtPercent(1.0), 3.5, 3.5);
}

void LinkItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event) {
    hovered_ = true;
    setToolTip(QStringLiteral("%1 (%2) → %3 (%4)")
                   .arg(link_.from.name, link_.fromColumns.join(QStringLiteral(", ")), link_.to.name,
                        link_.toColumns.join(QStringLiteral(", "))));
    update();
    QGraphicsPathItem::hoverEnterEvent(event);
}

void LinkItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
    hovered_ = false;
    update();
    QGraphicsPathItem::hoverLeaveEvent(event);
}

void LinkItem::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) { view_->showLinkMenu(this, event->screenPos()); }

QPainterPath LinkItem::shape() const {
    // The line itself, a little wider, so it's easy to point at.
    QPainterPathStroker stroker;
    stroker.setWidth(10);
    return stroker.createStroke(path());
}

// --- DiagramView ----------------------------------------------------------

namespace {

// Drags on empty canvas scroll it; Ctrl+wheel zooms.
class Canvas : public QGraphicsView {
public:
    Canvas(QGraphicsScene* scene, DiagramView* view) : QGraphicsView(scene), view_(view) {
        setDragMode(ScrollHandDrag);
        setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        setTransformationAnchor(AnchorUnderMouse);
        setFrameShape(QFrame::NoFrame);
        setObjectName(QStringLiteral("DiagramCanvas"));
        setAlignment(Qt::AlignLeft | Qt::AlignTop);  // a small diagram starts at the top left, not adrift in the middle
    }

protected:
    void wheelEvent(QWheelEvent* event) override {
        if (event->modifiers() & Qt::ControlModifier) {
            view_->zoomBy(event->angleDelta().y() > 0 ? kZoomStep : 1 / kZoomStep);
            return;
        }
        QGraphicsView::wheelEvent(event);
    }
    void drawBackground(QPainter* p, const QRectF& rect) override {
        p->fillRect(rect, uikit::color(Token::BgWindow));
    }
    // Middle-button drag pans, over a table or not, as in Figma.
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::MiddleButton) return QGraphicsView::mousePressEvent(event);
        panning_ = true;
        panFrom_ = event->position().toPoint();
        idleCursor_ = viewport()->cursor();
        viewport()->setCursor(Qt::ClosedHandCursor);
        event->accept();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!panning_) return QGraphicsView::mouseMoveEvent(event);
        const QPoint now = event->position().toPoint();
        const QPoint delta = now - panFrom_;
        panFrom_ = now;
        // Free in every direction: the scene grows first to take in wherever the view goes.
        // Then the scroll bars move by the pointer's own pixels, so nothing is rounded away
        // and what was grabbed stays under the pointer (recentering lost a pixel a step).
        const qreal scale = transform().m11();
        const QRectF seen = mapToScene(viewport()->rect()).boundingRect();
        const QRectF next = seen.translated(-QPointF(delta) / scale);
        if (!sceneRect().contains(next)) setSceneRect(sceneRect().united(next));
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!panning_ || event->button() != Qt::MiddleButton) return QGraphicsView::mouseReleaseEvent(event);
        panning_ = false;
        viewport()->setCursor(idleCursor_);  // the hand drag mode's own, not none
        event->accept();
    }

private:
    DiagramView* view_;
    bool panning_ = false;
    QPoint panFrom_;
    QCursor idleCursor_;
};

}  // namespace

DiagramView::DiagramView(QWidget* parent) : QWidget(parent), scene_(new QGraphicsScene(this)), saveTimer_(new QTimer(this)) {
    setObjectName(QStringLiteral("DiagramView"));
    canvas_ = new Canvas(scene_, this);
    canvas_->setContextMenuPolicy(Qt::CustomContextMenu);
    schemaBox_ = new QComboBox(this);
    schemaBox_->setObjectName(QStringLiteral("DiagramSchema"));
    schemaBox_->setAccessibleName(tr("Schema"));
    // One width, set here: sized to its longest name, it took the toolbar's room when the
    // names came before it first showed and not when they came after, as on a restore.
    schemaBox_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    schemaBox_->setMinimumContentsLength(kSchemaChars);
    const auto button = [this](const char* icon, const QString& tip, const char* name) {
        auto* b = new uikit::IconButton(QLatin1String(icon), tip, this);
        b->setObjectName(QLatin1String(name));
        b->setProperty("noShortcut", true);
        return b;
    };
    auto* zoomOut = button("zoom-out", tr("Zoom Out"), "DiagramZoomOut");
    auto* zoomIn = button("zoom-in", tr("Zoom In"), "DiagramZoomIn");
    auto* zoomFit = button("scan", tr("Zoom to Fit"), "DiagramZoomFit");
    // The zoom as a percentage between − and +; clicking it goes back to 100%, as in Figma.
    zoomLevel_ = new QPushButton(this);
    zoomLevel_->setObjectName(QStringLiteral("DiagramResetZoom"));
    zoomLevel_->setFlat(true);
    zoomLevel_->setFont(uikit::font(FontRole::Status));
    zoomLevel_->setToolTip(tr("Reset Zoom to 100%"));
    zoomLevel_->setAccessibleName(tr("Zoom"));
    zoomLevel_->setFixedWidth(QFontMetrics(zoomLevel_->font()).horizontalAdvance(QStringLiteral("300%")) + 2 * metric::s8);
    QWidget* reset = zoomLevel_;
    auto* sort = button("arrow-down-wide-narrow", tr("Sort"), "DiagramSort");
    auto* rearrange = button("layout-grid", tr("Rearrange"), "DiagramRearrange");
    auto* add = button("plus", tr("Add Table"), "DiagramAddTable");
    auto* undo = button("undo-2", tr("Undo (Ctrl+Z)"), "DiagramUndo");
    auto* redo = button("redo-2", tr("Redo (Ctrl+Shift+Z)"), "DiagramRedo");
    auto* exporter = button("download", tr("Export"), "DiagramExport");
    auto* workspace = button("database", tr("Workspace"), "DiagramWorkspace");
    search_ = new uikit::SearchField(this);
    search_->setObjectName(QStringLiteral("DiagramSearch"));
    search_->setPlaceholderText(tr("Search tables (Ctrl+F)"));
    search_->installEventFilter(this);
    count_ = new QLabel(this);
    count_->setProperty("role", "secondary");
    count_->setFont(uikit::font(FontRole::Status));
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(metric::s8, metric::s4, metric::s8, metric::s4);
    bar->setSpacing(metric::s4);
    bar->addWidget(schemaBox_);
    bar->addSpacing(metric::s8);
    for (QWidget* w : {static_cast<QWidget*>(zoomOut), reset, static_cast<QWidget*>(zoomIn), static_cast<QWidget*>(zoomFit)})
        bar->addWidget(w);
    bar->addSpacing(metric::s8);
    for (QWidget* w : {static_cast<QWidget*>(sort), static_cast<QWidget*>(rearrange), static_cast<QWidget*>(add)}) bar->addWidget(w);
    bar->addSpacing(metric::s8);
    for (QWidget* w : {static_cast<QWidget*>(undo), static_cast<QWidget*>(redo), static_cast<QWidget*>(exporter)}) bar->addWidget(w);
    bar->addStretch();
    bar->addWidget(count_);
    bar->addWidget(workspace);
    bar->addWidget(search_);
    // Overflow, as a macOS toolbar does: buttons that don't fit wait in a menu here.
    auto* more = button("ellipsis", tr("More"), "DiagramMore");
    bar->addWidget(more);
    more_ = more;
    spare_ = {workspace, exporter, redo, undo, rearrange, sort};
    connect(more, &uikit::IconButton::clicked, this, [this, more] {
        QMenu menu(this);
        for (QWidget* w : std::as_const(spare_))
            if (auto* b = qobject_cast<QAbstractButton*>(w); b && b->isHidden())
                menu.addAction(b->toolTip(), b, &QAbstractButton::click);
        menu.exec(more->mapToGlobal(QPoint(0, more->height())));
    });
    toolbar_ = bar;
    // Narrower than the whole bar is fine: it sheds items to fit, so the bar mustn't hold
    // the view (or its split pane) at its full width.
    setMinimumWidth(metric::s4);
    // The field narrows before anything else goes; past that, fitToolbar() sheds items.
    search_->setMinimumWidth(metric::searchWidth / 2);
    search_->setMaximumWidth(metric::searchWidth);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(bar);
    layout->addWidget(canvas_, 1);

    saveTimer_->setSingleShot(true);
    saveTimer_->setInterval(kSaveDelayMs);
    connect(saveTimer_, &QTimer::timeout, this, &DiagramView::saveLayout);
    connect(schemaBox_, &QComboBox::activated, this, [this] { emit schemaChosen(schemaBox_->currentText()); });
    connect(zoomOut, &uikit::IconButton::clicked, this, [this] { zoomBy(1 / kZoomStep); });
    connect(zoomIn, &uikit::IconButton::clicked, this, [this] { zoomBy(kZoomStep); });
    connect(zoomFit, &uikit::IconButton::clicked, this, &DiagramView::zoomToFit);
    connect(zoomLevel_, &QPushButton::clicked, this, &DiagramView::resetZoom);
    showZoom();
    connect(sort, &uikit::IconButton::clicked, this, &DiagramView::showSortMenu);
    connect(rearrange, &uikit::IconButton::clicked, this, [this] { arrange(d::Order::Groups); });
    connect(add, &uikit::IconButton::clicked, this, [this] { emit addTableRequested(schema_); });
    connect(undo, &uikit::IconButton::clicked, this, &DiagramView::undoRequested);
    connect(redo, &uikit::IconButton::clicked, this, &DiagramView::redoRequested);
    connect(exporter, &uikit::IconButton::clicked, this, &DiagramView::showExportMenu);
    connect(workspace, &uikit::IconButton::clicked, this, &DiagramView::backRequested);
    connect(search_, &QLineEdit::textChanged, this, &DiagramView::searchChanged);
    connect(canvas_, &QWidget::customContextMenuRequested, this, &DiagramView::showCanvasMenu);
    auto* find = new QShortcut(QKeySequence::Find, this, this, &DiagramView::focusSearch);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &DiagramView::rebuild);
}

void DiagramView::setModel(const d::Model& model, const QString& schema, const QStringList& schemas, const QString& layoutKey) {
    filling_ = true;
    schemaBox_->clear();
    schemaBox_->addItems(schemas);
    schemaBox_->setCurrentText(schema);
    filling_ = false;
    if (layoutKey != layoutKey_) {  // another schema or database: its own layout and colors
        layoutKey_ = layoutKey;
        positions_.clear();
        colors_.clear();
        const QJsonObject saved = QJsonDocument::fromJson(QSettings().value(layoutKey_).toByteArray()).object();
        const QJsonObject at = saved.value("positions").toObject();
        for (auto it = at.begin(); it != at.end(); ++it) {
            const QJsonArray xy = it.value().toArray();
            positions_.insert(it.key(), QPointF(xy.at(0).toDouble(), xy.at(1).toDouble()));
        }
        const QJsonObject colors = saved.value("colors").toObject();
        for (auto it = colors.begin(); it != colors.end(); ++it) colors_.insert(it.key(), it.value().toString());
    }
    model_ = model;
    schema_ = schema;
    rebuild();
}

QColor DiagramView::groupColor(int group) const {
    if (group < 0) return {};
    return uikit::Theme::instance().tagColor(kGroupColors.value(group % kGroupColors.size()));
}

// Boxes where they were left; new ones laid out after the rest.
void DiagramView::rebuild() {
    for (TableBox* box : std::as_const(boxes_))
        if (box) positions_.insert(box->key(), box->pos());
    scene_->clear();
    boxes_.clear();
    links_.clear();
    const QHash<QString, int> groups = d::groups(model_);
    QList<d::Box> unplaced;
    QSet<QString> unplacedKeys;
    for (const d::Table& table : std::as_const(model_.tables)) {
        const QString key = d::keyOf(table.ref);
        QColor color = colors_.contains(key) ? uikit::Theme::instance().tagColor(colors_.value(key)) : groupColor(groups.value(key, -1));
        auto* box = new TableBox(table, color, this);
        scene_->addItem(box);
        boxes_.insert(key, box);
        // A renamed table keeps the place it had under its old name.
        const QString was = table.loaded.name.isEmpty() ? key : d::keyOf(table.loaded);
        if (positions_.contains(key)) box->setPos(positions_.value(key));
        else if (positions_.contains(was)) box->setPos(positions_.value(was));
        else {
            unplaced.append({key, box->size(), table.ref.name, int(table.columns.size())});
            unplacedKeys.insert(key);
        }
        connect(box, &TableBox::moved, this, [this, box] {
            for (LinkItem* link : std::as_const(links_)) link->route();
            Q_UNUSED(box);
        });
        connect(box, &TableBox::clicked, this, &DiagramView::showSettings);
    }
    if (!unplaced.isEmpty()) {
        // Below what's placed already, so nothing lands on anything.
        qreal top = 0;
        for (TableBox* box : std::as_const(boxes_))
            if (!unplacedKeys.contains(box->key())) top = std::max(top, box->pos().y() + box->size().height() + kGap);
        const QHash<QString, QPointF> at = d::layout(unplaced, groups, d::Order::Groups, kLayoutWidth, kGap);
        for (const d::Box& b : std::as_const(unplaced)) boxes_.value(b.key)->setPos(at.value(b.key) + QPointF(0, top));
    }
    for (const d::Link& link : std::as_const(model_.links)) {
        TableBox* from = boxes_.value(d::keyOf(link.from));
        TableBox* to = boxes_.value(d::keyOf(link.to));
        if (!from || !to) continue;
        auto* item = new LinkItem(link, from, to, from->color(), this);
        scene_->addItem(item);
        links_.append(item);
    }
    scene_->setSceneRect(scene_->itemsBoundingRect().adjusted(-kGap, -kGap, kGap * 4, kGap * 4));
    searchChanged(search_->text());
    saveTimer_->start();
}

TableBox* DiagramView::box(const QString& name) const { return boxes_.value(schema_ + u'.' + name); }

void DiagramView::boxMoved() { saveTimer_->start(); }

void DiagramView::saveLayout() {
    if (layoutKey_.isEmpty()) return;
    QJsonObject at;
    for (TableBox* box : std::as_const(boxes_)) at.insert(box->key(), QJsonArray{box->pos().x(), box->pos().y()});
    QJsonObject colors;
    for (auto it = colors_.cbegin(); it != colors_.cend(); ++it) colors.insert(it.key(), it.value());
    QSettings().setValue(layoutKey_, QJsonDocument(QJsonObject{{"positions", at}, {"colors", colors}}).toJson(QJsonDocument::Compact));
}

void DiagramView::arrange(d::Order order) {
    QList<d::Box> boxes;
    for (TableBox* box : std::as_const(boxes_))
        boxes.append({box->key(), box->size(), box->table().ref.name, int(box->table().columns.size())});
    const QHash<QString, QPointF> at = d::layout(boxes, d::groups(model_), order, kLayoutWidth, kGap);
    for (TableBox* box : std::as_const(boxes_)) box->setPos(at.value(box->key()));
    followScene();
    scene_->setSceneRect(scene_->itemsBoundingRect().adjusted(-kGap, -kGap, kGap * 4, kGap * 4));
    canvas_->ensureVisible(QRectF(scene_->itemsBoundingRect().topLeft(), QSizeF(1, 1)), int(kGap), int(kGap));
    saveLayout();
}

void DiagramView::zoomBy(qreal factor) {
    const qreal next = std::clamp(zoom() * factor, kMinZoom, kMaxZoom);
    followScene();
    canvas_->setTransform(QTransform::fromScale(next, next));
    showZoom();
}

// Every table in view, centered. Never past 100%: a small schema stays at its own size.
// The canvas shows exactly the window's worth around them, so no scroll bar comes up.
void DiagramView::zoomToFit() {
    const QRectF items = scene_->itemsBoundingRect();
    const QSize view = canvas_->maximumViewportSize();  // as it is once no scroll bar shows
    if (items.isEmpty() || view.isEmpty()) return;
    const QRectF target = items.adjusted(-kGap, -kGap, kGap, kGap);
    const qreal fit = std::min(view.width() / target.width(), view.height() / target.height());
    const qreal next = std::clamp(fit, kMinZoom, 1.0);
    canvas_->setTransform(QTransform::fromScale(next, next));
    // A pixel short of the viewport, so rounding can't bring a scroll bar back.
    QRectF shown(QPointF(), QSizeF(view.width() - 1, view.height() - 1) / next);
    shown.moveCenter(target.center());
    canvas_->setSceneRect(shown);
    fitted_ = true;
    canvas_->centerOn(target.center());
    showZoom();
}

// After a fit the canvas shows only the window's worth; zoomed or rearranged, it
// follows the whole scene again.
void DiagramView::followScene() {
    if (!fitted_) return;
    fitted_ = false;
    canvas_->setSceneRect(QRectF());
}

void DiagramView::resetZoom() {
    followScene();
    canvas_->setTransform(QTransform());
    showZoom();
}

void DiagramView::showZoom() { zoomLevel_->setText(QStringLiteral("%1%").arg(qRound(zoom() * 100))); }

QString DiagramView::zoomText() const { return zoomLevel_->text(); }

qreal DiagramView::zoom() const { return canvas_->transform().m11(); }

void DiagramView::showSortMenu() {
    QMenu menu(this);
    menu.addAction(tr("Name"), this, [this] { arrange(d::Order::Name); });
    menu.addAction(tr("Column Count"), this, [this] { arrange(d::Order::ColumnCount); });
    menu.exec(QCursor::pos());
}

// Narrow, as in a split pane, the bar sheds what it can spare rather than pile its
// buttons on top of each other: the match count first, then the search field, which
// Ctrl+F brings back, then buttons into the overflow menu.
void DiagramView::fitToolbar() {
    if (!toolbar_) return;
    const bool searching = search_->hasFocus() || !search_->text().isEmpty();
    const auto fits = [this] {
        toolbar_->invalidate();
        // Buttons keep their size; only the search field gives, down to its minimum.
        int need = toolbar_->sizeHint().width();
        if (!search_->isHidden()) need -= search_->sizeHint().width() - search_->minimumWidth();
        return need <= width();
    };
    count_->setVisible(true);
    search_->setVisible(true);
    for (QWidget* w : std::as_const(spare_)) w->setVisible(true);
    more_->setVisible(false);
    if (fits()) return;
    count_->setVisible(false);
    if (fits()) return;
    if (!searching) search_->setVisible(false);
    if (fits()) return;
    more_->setVisible(true);
    for (QWidget* w : std::as_const(spare_)) {
        w->setVisible(false);
        if (fits()) return;
    }
}

void DiagramView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    fitToolbar();
    // Fitted, it stays fitted as the window or the console changes its room.
    if (fitted_) QTimer::singleShot(0, this, [this] {
        if (fitted_) zoomToFit();
    });
}

// --- Search -----------------------------------------------------------------

void DiagramView::focusSearch() {
    search_->show();  // a narrow pane may have tucked it away
    search_->setFocus();
    search_->selectAll();
}

void DiagramView::searchChanged(const QString& text) {
    matches_.clear();
    for (const d::Table& t : std::as_const(model_.tables))
        if (!text.isEmpty() && t.ref.name.contains(text, Qt::CaseInsensitive)) matches_.append(d::keyOf(t.ref));
    std::sort(matches_.begin(), matches_.end());
    currentMatch_ = matches_.isEmpty() ? -1 : 0;
    for (TableBox* box : std::as_const(boxes_))
        box->setMatched(matches_.contains(box->key()), currentMatch_ >= 0 && matches_.value(currentMatch_) == box->key());
    count_->setText(text.isEmpty() ? QString() : matches_.isEmpty() ? tr("No tables") : tr("%1 of %2").arg(currentMatch_ + 1).arg(matches_.size()));
}

void DiagramView::findNext(int step) {
    if (matches_.isEmpty()) return;
    currentMatch_ = (currentMatch_ + step + int(matches_.size())) % int(matches_.size());
    for (TableBox* box : std::as_const(boxes_))
        box->setMatched(matches_.contains(box->key()), matches_.value(currentMatch_) == box->key());
    count_->setText(tr("%1 of %2").arg(currentMatch_ + 1).arg(matches_.size()));
    if (TableBox* box = boxes_.value(matches_.value(currentMatch_))) canvas_->ensureVisible(box);
}

void DiagramView::reveal(const QString& key) {
    TableBox* box = boxes_.value(key);
    if (!box) return;
    scene_->clearSelection();
    box->setSelected(true);
    canvas_->centerOn(box);
}

// In the search field: up and down through the matches, Return to the one picked.
bool DiagramView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == search_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            findNext(key == Qt::Key_Down ? 1 : -1);
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (currentMatch_ >= 0) reveal(matches_.value(currentMatch_));
            return true;
        }
        if (key == Qt::Key_Escape) {
            search_->clear();
            canvas_->setFocus();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// --- Menus ------------------------------------------------------------------

void DiagramView::showCanvasMenu(const QPoint& pos) {
    if (canvas_->itemAt(pos)) return;  // a box or a line has its own
    QMenu menu(this);
    menu.addAction(tr("Add Table"), this, [this] { emit addTableRequested(schema_); });
    menu.exec(canvas_->viewport()->mapToGlobal(pos));
}

void DiagramView::showBoxMenu(TableBox* box, const QPointF& scenePos, const QPoint& screenPos) {
    QMenu menu(this);
    const int column = box->columnAt(scenePos);
    QAction* copy = menu.addAction(tr("Copy Column Name"), this, [box, column] {
        QGuiApplication::clipboard()->setText(box->table().columns.value(column).name);
    });
    copy->setEnabled(column >= 0);
    menu.addAction(box->table().dropped ? tr("Don't Delete Table") : tr("Delete Table"), this,
                   [this, ref = stagedRef(box->table())] { emit dropRequested(ref); });
    menu.exec(screenPos);
}

void DiagramView::showLinkMenu(LinkItem* link, const QPoint& screenPos) {
    QMenu menu(this);
    // The line's ends as staged edits know them, the server's names.
    TableRef from = link->link().from, to = link->link().to;
    for (TableBox* box : std::as_const(boxes_)) {
        if (box->table().ref == from) from = stagedRef(box->table());
        if (box->table().ref == to) to = stagedRef(box->table());
    }
    menu.addAction(tr("Delete"), this, [this, from, to] { emit foreignKeyDropRequested(from, to); });
    menu.exec(screenPos);
}

void DiagramView::showExportMenu() {
    QMenu menu(this);
    menu.addAction(tr("Export as PNG…"), this, [this] {
        const QString path = fileChooser()(schema_ + QStringLiteral(" diagram.png"), tr("PNG image (*.png)"));
        if (!path.isEmpty()) exportTo(path);
    });
    menu.addAction(tr("Export as SVG…"), this, [this] {
        const QString path = fileChooser()(schema_ + QStringLiteral(" diagram.svg"), tr("SVG image (*.svg)"));
        if (!path.isEmpty()) exportTo(path);
    });
    menu.exec(QCursor::pos());
}

std::function<QString(const QString&, const QString&)>& DiagramView::fileChooser() {
    static std::function<QString(const QString&, const QString&)> chooser = [](const QString& suggested, const QString& filter) {
        return QFileDialog::getSaveFileName(QApplication::activeWindow(), QObject::tr("Export Diagram"), suggested, filter);
    };
    return chooser;
}

// The whole diagram, not just what's in view, on the window's background.
bool DiagramView::exportTo(const QString& path) {
    scene_->clearSelection();
    const QRectF area = scene_->itemsBoundingRect().adjusted(-kGap, -kGap, kGap, kGap);
    if (path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
        QSvgGenerator svg;
        svg.setFileName(path);
        svg.setSize(area.size().toSize());
        svg.setViewBox(QRectF(QPointF(0, 0), area.size()));
        svg.setTitle(schema_);
        QPainter p(&svg);
        p.fillRect(QRectF(QPointF(0, 0), area.size()), uikit::color(Token::BgWindow));
        scene_->render(&p, QRectF(QPointF(0, 0), area.size()), area);
        return p.end();
    }
    QImage image((area.size() * kExportScale).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(uikit::color(Token::BgWindow));
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    scene_->render(&p, QRectF(QPointF(0, 0), area.size() * kExportScale), area);
    p.end();
    return image.save(path);
}

// --- A table's settings ----------------------------------------------------

// A table's popover: name, color, its structure and indexes, delete; closing applies the name.
void DiagramView::showSettings(TableBox* box) {
    if (settings_) settings_->close();
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("DiagramSettings"));
    auto* form = new QWidget(menu);
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(metric::popoverPadding, metric::popoverPadding, metric::popoverPadding, metric::popoverPadding);
    layout->setSpacing(metric::s8);
    auto* name = new QLineEdit(box->table().ref.name, form);
    name->setObjectName(QStringLiteral("DiagramTableName"));
    name->setAccessibleName(tr("Name"));
    auto* swatches = new uikit::ColorSwatches(form);
    swatches->setObjectName(QStringLiteral("DiagramTableColor"));
    QList<uikit::ColorSwatches::Choice> choices{{QColor(), tr("Group")}};
    for (const QString& tag : uikit::Theme::tagNames()) choices.append({uikit::Theme::instance().tagColor(tag), tag});
    swatches->setChoices(choices);
    swatches->setCurrentIndex(int(uikit::Theme::tagNames().indexOf(colors_.value(box->key()))) + 1);
    auto* structure = new QPushButton(tr("Structure"), form);
    structure->setObjectName(QStringLiteral("DiagramStructure"));
    auto* index = new QPushButton(tr("Index"), form);
    index->setObjectName(QStringLiteral("DiagramIndex"));
    auto* drop = new QPushButton(box->table().dropped ? tr("Don't Delete Table") : tr("Delete Table"), form);
    drop->setObjectName(QStringLiteral("DiagramDelete"));
    auto* ok = new QPushButton(tr("OK"), form);
    ok->setProperty("primary", true);
    auto* rows = new QFormLayout;
    rows->addRow(tr("Name"), name);
    rows->addRow(tr("Color"), swatches);
    auto* pages = new QHBoxLayout;
    pages->addWidget(structure);
    pages->addWidget(index);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(drop);
    buttons->addStretch();
    buttons->addWidget(ok);
    layout->addLayout(rows);
    layout->addLayout(pages);
    layout->addLayout(buttons);
    menuform::keepIn(form);  // Tab and clicks stay in the form, not the menu around it
    auto* action = new QWidgetAction(menu);
    action->setDefaultWidget(form);
    menu->addAction(action);
    const TableRef ref = stagedRef(box->table());
    const QString shown = box->table().ref.name;
    const QString key = box->key();
    connect(swatches, &uikit::ColorSwatches::currentChanged, this, [this, key, swatches] {
        const QString tag = uikit::Theme::tagNames().value(swatches->currentIndex() - 1);
        if (tag.isEmpty()) colors_.remove(key);
        else colors_.insert(key, tag);
        if (TableBox* b = boxes_.value(key))
            b->setColor(tag.isEmpty() ? groupColor(d::groups(model_).value(key, -1)) : uikit::Theme::instance().tagColor(tag));
        for (LinkItem* link : std::as_const(links_)) link->update();
        saveLayout();
    });
    connect(structure, &QPushButton::clicked, this, [this, menu, ref] {
        menu->close();
        emit structureRequested(ref);
    });
    connect(index, &QPushButton::clicked, this, [this, menu, ref] {
        menu->close();
        emit indexRequested(ref);
    });
    connect(drop, &QPushButton::clicked, this, [this, menu, ref] {
        menu->close();
        emit dropRequested(ref);
    });
    connect(ok, &QPushButton::clicked, menu, &QMenu::close);
    connect(name, &QLineEdit::returnPressed, menu, &QMenu::close);
    menuform::onEscape(form, [name, shown] { name->setText(shown); });  // Esc keeps the old name
    connect(menu, &QMenu::aboutToHide, this, [this, name, ref, shown] {
        const QString chosen = name->text().trimmed();
        if (!chosen.isEmpty() && chosen != shown) emit renameRequested(ref, chosen);
    });
    settings_ = menu;
    menu->popup(canvas_->viewport()->mapToGlobal(canvas_->mapFromScene(box->mapToScene(QPointF(box->size().width() + 8, 0)))));
    name->setFocus();
    name->selectAll();
}

// --- Drawing a foreign key ---------------------------------------------------

void DiagramView::startLink(TableBox* from, const QPointF& scenePos) {
    drawingFrom_ = from;
    drawing_ = scene_->addPath(QPainterPath(scenePos), QPen(uikit::color(Token::Accent), 2, Qt::DashLine));
    drawing_->setZValue(10);
    drawing_->setData(0, scenePos);
}

void DiagramView::moveLink(const QPointF& scenePos) {
    if (!drawing_) return;
    QPainterPath path(drawing_->data(0).toPointF());
    path.lineTo(scenePos);
    drawing_->setPath(path);
}

// Let go on a table: the key's form; anywhere else, nothing.
void DiagramView::finishLink(const QPointF& scenePos) {
    if (drawing_) {
        scene_->removeItem(drawing_);
        delete drawing_;
        drawing_ = nullptr;
    }
    TableBox* to = nullptr;
    for (QGraphicsItem* item : scene_->items(scenePos))
        if (auto* box = dynamic_cast<TableBox*>(item); box && box != drawingFrom_) to = box;
    TableBox* from = std::exchange(drawingFrom_, nullptr);
    if (from && to && !to->table().dropped) askForeignKey(from, to);
}

// A foreign key's popover: Columns, Referenced Columns, On Update, On Delete. Closing it
// adds the key when both sides have the same number of columns.
void DiagramView::askForeignKey(TableBox* from, TableBox* to) {
    if (keyForm_) keyForm_->close();
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("DiagramForeignKey"));
    auto* form = new QWidget(menu);
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(metric::popoverPadding, metric::popoverPadding, metric::popoverPadding, metric::popoverPadding);
    layout->setSpacing(metric::s8);
    auto* title = new QLabel(tr("%1 → %2").arg(from->table().ref.name, to->table().ref.name), form);
    title->setFont(uikit::font(FontRole::UiMedium));
    QStringList fromColumns, toColumns;
    for (const rowan::CatalogColumn& c : from->table().columns) fromColumns.append(c.name);
    QString toKey;
    for (const rowan::CatalogColumn& c : to->table().columns) {
        toColumns.append(c.name);
        if (c.primaryKey && toKey.isEmpty()) toKey = c.name;
    }
    if (toKey.isEmpty()) toKey = toColumns.value(0);
    // A guess, as most keys are named: orders.customer_id → customers.id.
    QString guess;
    QString single = to->table().ref.name;
    if (single.endsWith(u's')) single.chop(1);
    for (const QString& c : fromColumns)
        if (c.compare(single + u'_' + toKey, Qt::CaseInsensitive) == 0 || c.compare(to->table().ref.name + u'_' + toKey, Qt::CaseInsensitive) == 0)
            guess = c;
    auto* columns = new QComboBox(form);
    columns->setObjectName(QStringLiteral("ForeignKeyColumns"));
    columns->addItems(fromColumns);
    if (!guess.isEmpty()) columns->setCurrentText(guess);
    auto* referenced = new QComboBox(form);
    referenced->setObjectName(QStringLiteral("ForeignKeyReferenced"));
    referenced->addItems(toColumns);
    referenced->setCurrentText(toKey);
    auto* onUpdate = new QComboBox(form);
    onUpdate->setObjectName(QStringLiteral("ForeignKeyOnUpdate"));
    onUpdate->addItems(kActions);
    auto* onDelete = new QComboBox(form);
    onDelete->setObjectName(QStringLiteral("ForeignKeyOnDelete"));
    onDelete->addItems(kActions);
    auto* ok = new QPushButton(tr("OK"), form);
    ok->setProperty("primary", true);
    auto* cancel = new QPushButton(tr("Cancel"), form);
    auto* rows = new QFormLayout;
    rows->addRow(tr("Columns"), columns);
    rows->addRow(tr("Referenced Columns"), referenced);
    rows->addRow(tr("On Update"), onUpdate);
    rows->addRow(tr("On Delete"), onDelete);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    layout->addWidget(title);
    layout->addLayout(rows);
    layout->addLayout(buttons);
    menuform::keepIn(form);  // Tab and clicks stay in the form, not the menu around it
    auto* action = new QWidgetAction(menu);
    action->setDefaultWidget(form);
    menu->addAction(action);
    auto cancelled = std::make_shared<bool>(false);
    connect(cancel, &QPushButton::clicked, menu, [menu, cancelled] {
        *cancelled = true;
        menu->close();
    });
    connect(ok, &QPushButton::clicked, menu, &QMenu::close);
    menuform::onEscape(form, [cancelled] { *cancelled = true; });  // Esc is Cancel, not OK
    connect(menu, &QMenu::aboutToHide, this, [this, cancelled, columns, referenced, onUpdate, onDelete,
                                              fromRef = stagedRef(from->table()), toRef = to->table().ref] {
        if (*cancelled || columns->currentText().isEmpty() || referenced->currentText().isEmpty()) return;
        emit foreignKeyRequested(fromRef, {columns->currentText()}, toRef, {referenced->currentText()},
                                 onUpdate->currentText(), onDelete->currentText());
    });
    keyForm_ = menu;
    // Beside the table it points at, where the drag was let go.
    menu->popup(canvas_->viewport()->mapToGlobal(canvas_->mapFromScene(to->mapToScene(QPointF(to->size().width() + 8, 0)))));
    columns->setFocus(Qt::PopupFocusReason);  // in the form, so Tab and the arrow keys work from the start
}
