#include "CustomizeToolbar.h"

#include <QApplication>
#include <QCursor>
#include <QDrag>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QToolTip>
#include <QVBoxLayout>

#include "ToolbarLayout.h"
#include "uikit/FramelessWindow.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kTileMinWidth = 52;  // an icon with a short label under it
constexpr int kTileMaxWidth = 160;  // "Discard / Preview / Commit" whole
constexpr int kTileHeight = 52;
constexpr int kSheetWidth = 1040;  // the default bar's items in one row
constexpr qreal kDimmed = 0.35;   // a palette tile already in the bar
constexpr int kDropLine = 2;

QString source(const QMimeData* data) { return QString::fromUtf8(data->data(QString::fromLatin1(ToolbarTiles::mimeType()))); }

bool dropHandled = false;  // a tile drag just ended on tiles that took it

}  // namespace

ToolbarTiles::ToolbarTiles(Role role, QWidget* parent) : QWidget(parent), role_(role) {
    setObjectName(role == Role::Bar ? QStringLiteral("ToolbarTilesBar") : QStringLiteral("ToolbarTilesPalette"));
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setAccessibleName(role == Role::Bar ? tr("Toolbar items") : tr("Items you can add"));
}

const char* ToolbarTiles::mimeType() { return "application/x-rowan-toolbar-item"; }

// "bar:3:reload", "palette:-1:user" or "defaults:-1:".
QMimeData* ToolbarTiles::mime(const QString& from, int index, const QString& id) {
    auto* data = new QMimeData;
    data->setData(QString::fromLatin1(mimeType()), QStringLiteral("%1:%2:%3").arg(from).arg(index).arg(id).toUtf8());
    return data;
}

void ToolbarTiles::setItems(const QStringList& items) {
    items_ = items;
    if (selected_ >= items_.size()) selected_ = -1;
    updateGeometry();
    update();
}

void ToolbarTiles::setInBar(const QStringList& inBar) {
    inBar_ = inBar;
    update();
}

void ToolbarTiles::select(int index) {
    selected_ = index;
    update();
}

bool ToolbarTiles::available(int index) const {
    if (role_ == Role::Bar) return true;
    const ToolbarLayout::Item item = ToolbarLayout::item(items_.value(index));
    return item.repeats || !inBar_.contains(item.id);
}

QList<QRect> ToolbarTiles::layoutTiles(int width) const {
    const QFontMetrics fm(uikit::font(FontRole::Status));
    QList<QRect> out;
    int x = metric::s8, y = metric::s8;
    for (const QString& id : items_) {
        const int w = qBound(kTileMinWidth, fm.horizontalAdvance(ToolbarLayout::item(id).title) + metric::s12, kTileMaxWidth);
        if (x + w > width - metric::s8 && x > metric::s8) {
            x = metric::s8;
            y += kTileHeight;
        }
        out.append(QRect(x, y, w, kTileHeight));
        x += w;
    }
    return out;
}

QRect ToolbarTiles::tileRect(int index) const { return layoutTiles(width()).value(index); }

int ToolbarTiles::heightForWidth(int width) const {
    const QList<QRect> tiles = layoutTiles(width);
    return (tiles.isEmpty() ? kTileHeight + metric::s8 : tiles.last().bottom() + 1) + metric::s8;
}

QSize ToolbarTiles::sizeHint() const { return {kSheetWidth - 2 * metric::s24, heightForWidth(kSheetWidth - 2 * metric::s24)}; }

int ToolbarTiles::indexAt(const QPoint& pos) const {
    for (int i = 0; i < items_.size(); ++i)
        if (tileRect(i).contains(pos)) return i;
    return -1;
}

int ToolbarTiles::insertionAt(const QPoint& pos) const {
    for (int i = 0; i < items_.size(); ++i) {
        const QRect r = tileRect(i);
        if (pos.y() < r.bottom() && pos.x() < r.center().x() && pos.y() >= r.top() - metric::s8) return i;
        if (pos.y() < r.top()) return i;
    }
    return int(items_.size());
}

void ToolbarTiles::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (role_ == Role::Bar) {
        // A well, like the toolbar it stands for.
        p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
        p.setBrush(uikit::color(Token::ControlFill));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), metric::radiusPopover, metric::radiusPopover);
    }
    const qreal dpr = devicePixelRatioF();
    const QFont label = uikit::font(FontRole::Status);
    const QFontMetrics fm(label);
    const QList<QRect> tiles = layoutTiles(width());
    for (int i = 0; i < items_.size(); ++i) {
        const ToolbarLayout::Item item = ToolbarLayout::item(items_[i]);
        const QRect r = tiles[i];
        p.setOpacity(available(i) ? 1.0 : kDimmed);
        if (i == selected_ && hasFocus()) {
            p.setPen(Qt::NoPen);
            p.setBrush(uikit::color(Token::AccentSoft));
            p.drawRoundedRect(QRectF(r).adjusted(metric::s4, metric::s4 / 2.0, -metric::s4, -metric::s4 / 2.0),
                              metric::radiusControl, metric::radiusControl);
        }
        const QPixmap icon = uikit::icons::pixmap(item.icon, metric::icon, uikit::color(Token::TextPrimary), dpr);
        p.drawPixmap(r.center().x() - metric::icon / 2, r.top() + metric::s8, icon);
        p.setFont(label);
        p.setPen(uikit::color(Token::TextSecondary));
        const QRect text(r.left() + metric::s4 / 2, r.top() + metric::s8 + metric::icon + metric::s4, r.width() - metric::s4,
                         fm.height());
        p.drawText(text, Qt::AlignHCenter | Qt::AlignTop, fm.elidedText(item.title, Qt::ElideRight, text.width()));
    }
    p.setOpacity(1.0);
    if (dropAt_ >= 0) {
        const QRect last = tileRect(int(items_.size()) - 1);
        const QRect r = dropAt_ < items_.size() ? tileRect(dropAt_)
                        : items_.isEmpty()      ? QRect(metric::s8, metric::s8, 0, kTileHeight)
                                                : QRect(last.right() + 1, last.top(), 0, kTileHeight);
        p.setPen(Qt::NoPen);
        p.setBrush(uikit::color(Token::Accent));
        p.drawRoundedRect(QRectF(r.left() - kDropLine / 2.0, r.top() + metric::s4, kDropLine, r.height() - metric::s8), kDropLine / 2.0, kDropLine / 2.0);
    }
}

void ToolbarTiles::mousePressEvent(QMouseEvent* event) {
    pressed_ = indexAt(event->position().toPoint());
    pressAt_ = event->position().toPoint();
    if (pressed_ >= 0) select(pressed_);
    setFocus(Qt::MouseFocusReason);
}

void ToolbarTiles::mouseMoveEvent(QMouseEvent* event) {
    if (pressed_ < 0 || !(event->buttons() & Qt::LeftButton) || !available(pressed_)) return;
    if ((event->position().toPoint() - pressAt_).manhattanLength() < QApplication::startDragDistance()) return;
    const int index = pressed_;
    const QString id = items_.value(index);
    pressed_ = -1;
    auto* drag = new QDrag(this);
    drag->setMimeData(mime(role_ == Role::Bar ? QStringLiteral("bar") : QStringLiteral("palette"), index, id));
    drag->setPixmap(grab(tileRect(index)));
    drag->setHotSpot(event->position().toPoint() - tileRect(index).topLeft());
    // Dragged out of the bar onto the sheet and let go: removed, as on a Mac. What exec
    // returns differs by platform, so the drop targets say whether they took it, and
    // where the button came up decides the rest.
    dropHandled = false;
    drag->exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction);
    if (role_ == Role::Bar && !dropHandled && releaseRemoves(QCursor::pos()) && items_.value(index) == id) {
        QStringList now = items_;
        now.removeAt(index);
        emit edited(now);
    }
}

// Inside the sheet but off the bar removes; on the bar (its margins too) or off the
// sheet altogether, like over the real toolbar, leaves the bar as it was.
bool ToolbarTiles::releaseRemoves(const QPoint& global) const {
    if (rect().adjusted(-metric::s8, -metric::s8, metric::s8, metric::s8).contains(mapFromGlobal(global))) return false;
    return removeArea_ && removeArea_->rect().contains(removeArea_->mapFromGlobal(global));
}

void ToolbarTiles::mouseDoubleClickEvent(QMouseEvent* event) {
    const int index = indexAt(event->position().toPoint());
    if (role_ == Role::Palette && index >= 0 && available(index)) emit picked(items_[index]);
}

// The tiles' own keys come before any window shortcut on them (Ctrl+arrows page a grid).
bool ToolbarTiles::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const int index = indexAt(help->pos());
        if (index >= 0) QToolTip::showText(help->globalPos(), ToolbarLayout::item(items_[index]).title, this, tileRect(index));
        else QToolTip::hideText();
        return true;
    }
    if (event->type() == QEvent::ShortcutOverride) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Delete || key == Qt::Key_Backspace ||
            key == Qt::Key_Return || key == Qt::Key_Enter) {
            event->accept();
            return true;
        }
    }
    return QWidget::event(event);
}

// The keyboard does it all too: arrows choose, Ctrl+arrows move, Delete removes, and
// Return in the palette adds.
void ToolbarTiles::keyPressEvent(QKeyEvent* event) {
    const int n = int(items_.size());
    const bool move = event->modifiers() & Qt::ControlModifier;
    if ((event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) && n > 0) {
        const int step = event->key() == Qt::Key_Left ? -1 : 1;
        const int from = selected_ < 0 ? 0 : selected_;
        const int to = qBound(0, from + step, n - 1);
        if (move && role_ == Role::Bar && to != from) {
            QStringList now = items_;
            now.move(from, to);
            selected_ = to;
            emit edited(now);
        } else {
            select(to);
        }
        return;
    }
    if (role_ == Role::Bar && (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && selected_ >= 0) {
        QStringList now = items_;
        now.removeAt(selected_);
        selected_ = qMin(selected_, int(now.size()) - 1);
        emit edited(now);
        return;
    }
    if (role_ == Role::Palette && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && selected_ >= 0 &&
        available(selected_)) {
        emit picked(items_[selected_]);
        return;
    }
    QWidget::keyPressEvent(event);
}

void ToolbarTiles::dragEnterEvent(QDragEnterEvent* event) {
    if (!event->mimeData()->hasFormat(QString::fromLatin1(mimeType()))) return;
    event->acceptProposedAction();
}

void ToolbarTiles::dragMoveEvent(QDragMoveEvent* event) {
    if (!event->mimeData()->hasFormat(QString::fromLatin1(mimeType()))) return;
    event->acceptProposedAction();
    if (role_ != Role::Bar) return;
    dropAt_ = source(event->mimeData()).startsWith(u"defaults") ? -1 : insertionAt(event->position().toPoint());
    update();
}

void ToolbarTiles::dragLeaveEvent(QDragLeaveEvent*) {
    dropAt_ = -1;
    update();
}

void ToolbarTiles::dropEvent(QDropEvent* event) {
    const QStringList parts = source(event->mimeData()).split(u':');
    if (parts.size() < 3) return;
    const QString from = parts[0], id = parts[2];
    const int index = parts[1].toInt();
    dropAt_ = -1;
    dropHandled = true;
    update();
    if (role_ == Role::Palette) {
        // A bar tile dropped on the items: taken out of the bar.
        event->setDropAction(Qt::MoveAction);
        event->accept();
        if (from == u"bar") {
            QStringList now = ToolbarLayout::instance().items();
            if (index >= 0 && index < now.size() && now[index] == id) now.removeAt(index);
            ToolbarLayout::instance().setItems(now);
        }
        return;
    }
    event->setDropAction(Qt::MoveAction);
    event->accept();
    if (from == u"defaults") {
        emit edited(ToolbarLayout::defaults());
        return;
    }
    int at = insertionAt(event->position().toPoint());
    QStringList now = items_;
    if (from == u"bar") {
        if (index < 0 || index >= now.size() || now[index] != id) return;
        now.removeAt(index);
        if (at > index) --at;
    } else if (!ToolbarLayout::item(id).repeats && now.contains(id)) {
        return;  // already there
    }
    now.insert(qBound(0, at, int(now.size())), id);
    selected_ = qBound(0, at, int(now.size()) - 1);
    emit edited(now);
}

CustomizeToolbar::CustomizeToolbar(uikit::FramelessWindow* host)
    : SlidePanel(Mode::Sheet, host), bar_(new ToolbarTiles(ToolbarTiles::Role::Bar)), palette_(new ToolbarTiles(ToolbarTiles::Role::Palette)),
      defaultSet_(new QWidget) {
    setObjectName(QStringLiteral("CustomizeToolbar"));
    setSheetWidth(kSheetWidth);
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    auto* title = new QLabel(tr("Customize Toolbar"), content);
    title->setFont(uikit::font(FontRole::Title));
    auto* line = new QLabel(tr("Drag items into the toolbar, or out of it to remove them. Arrows choose, Ctrl+arrows move, "
                               "Delete removes and Return adds."),
                            content);
    line->setProperty("role", "secondary");
    line->setWordWrap(true);
    layout->addWidget(title);
    auto* body = new QWidget;
    auto* bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(layout->spacing());
    layout->addWidget(new uikit::SheetBody(body, content), 1);
    bodyLayout->addWidget(line);
    bodyLayout->addSpacing(metric::s4);
    bar_->setParent(content);
    bar_->setRemoveArea(content);
    bodyLayout->addWidget(bar_);
    auto* itemsLabel = new QLabel(tr("ITEMS"), content);
    itemsLabel->setFont(uikit::font(FontRole::SectionLabel));
    itemsLabel->setProperty("role", "secondary");
    bodyLayout->addSpacing(metric::s8);
    bodyLayout->addWidget(itemsLabel);
    palette_->setParent(content);
    QStringList all;
    for (const ToolbarLayout::Item& item : ToolbarLayout::catalog()) all.append(item.id);
    palette_->setItems(all);
    bodyLayout->addWidget(palette_);

    // The default set, dragged into the bar to put it back.
    auto* defaultsLabel = new QLabel(tr("OR DRAG THE DEFAULT SET INTO THE TOOLBAR"), content);
    defaultsLabel->setFont(uikit::font(FontRole::SectionLabel));
    defaultsLabel->setProperty("role", "secondary");
    bodyLayout->addSpacing(metric::s8);
    bodyLayout->addWidget(defaultsLabel);
    defaultSet_->setParent(content);
    defaultSet_->setObjectName(QStringLiteral("ToolbarDefaultSet"));
    defaultSet_->setCursor(Qt::OpenHandCursor);
    defaultSet_->setToolTip(tr("Drag into the toolbar to put the default items back"));
    auto* defaultsLayout = new QHBoxLayout(defaultSet_);
    defaultsLayout->setContentsMargins(0, 0, 0, 0);
    auto* defaults = new ToolbarTiles(ToolbarTiles::Role::Palette, defaultSet_);
    defaults->setItems(ToolbarLayout::defaults());
    defaults->setAttribute(Qt::WA_TransparentForMouseEvents);  // the set drags whole
    defaults->setFocusPolicy(Qt::NoFocus);
    defaultsLayout->addWidget(defaults);
    defaultSet_->installEventFilter(this);
    bodyLayout->addWidget(defaultSet_);

    auto* restore = new QPushButton(tr("Restore Defaults"), content);
    restore->setObjectName(QStringLiteral("ToolbarRestoreDefaults"));
    connect(restore, &QPushButton::clicked, this, [] { ToolbarLayout::instance().restoreDefaults(); });
    auto* done = new QPushButton(tr("Done"), content);
    done->setObjectName(QStringLiteral("ToolbarDone"));
    done->setProperty("primary", true);
    done->setDefault(true);
    connect(done, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(restore);
    buttons->addStretch();
    buttons->addWidget(done);
    layout->addSpacing(metric::s8);
    layout->addLayout(buttons);
    setContent(content);

    connect(bar_, &ToolbarTiles::edited, this, [](const QStringList& items) { ToolbarLayout::instance().setItems(items); });
    connect(palette_, &ToolbarTiles::picked, this, [](const QString& id) {
        QStringList now = ToolbarLayout::instance().items();
        if (!ToolbarLayout::item(id).repeats && now.contains(id)) return;
        now.append(id);
        ToolbarLayout::instance().setItems(now);
    });
    connect(&ToolbarLayout::instance(), &ToolbarLayout::changed, this, &CustomizeToolbar::refresh);
    refresh();
}

void CustomizeToolbar::present() {
    refresh();
    slideOpen();
    bar_->setFocus();
}

void CustomizeToolbar::refresh() {
    const QStringList items = ToolbarLayout::instance().items();
    bar_->setItems(items);
    palette_->setInBar(items);
}

bool CustomizeToolbar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == defaultSet_) {
        if (event->type() == QEvent::MouseButtonPress) defaultPress_ = static_cast<QMouseEvent*>(event)->position().toPoint();
        if (event->type() == QEvent::MouseMove) {
            auto* move = static_cast<QMouseEvent*>(event);
            if ((move->buttons() & Qt::LeftButton) &&
                (move->position().toPoint() - defaultPress_).manhattanLength() >= QApplication::startDragDistance()) {
                auto* drag = new QDrag(defaultSet_);
                drag->setMimeData(ToolbarTiles::mime(QStringLiteral("defaults"), -1, {}));
                drag->setPixmap(defaultSet_->grab().scaledToWidth(defaultSet_->width() / 2, Qt::SmoothTransformation));
                drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::CopyAction);
                return true;
            }
        }
    }
    return SlidePanel::eventFilter(watched, event);
}
