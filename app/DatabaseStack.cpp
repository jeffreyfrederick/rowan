#include "DatabaseStack.h"

#include "GeneralOptions.h"

#include <QApplication>
#include <QFontMetrics>
#include <QHash>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kWidth = 168;
constexpr int kNarrowWidth = 48;  // icons only: a 32 px tile with the 8 px margins
constexpr int kHeaderHeight = 26;
constexpr int kRowHeight = 30;
constexpr int kGroupGap = metric::s8;
constexpr int kDotSize = 8;
constexpr int kBadgeSize = 7;  // the lost-connection dot on a database's icon
constexpr int kMarker = 3;  // the current one's bar at the left edge
constexpr int kDropLine = 2;
constexpr qreal kGhostOpacity = 0.85;

}  // namespace

DatabaseStack::DatabaseStack(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("DatabaseStack"));
    names_ = GeneralOptions::instance().stackNames();
    setFixedWidth(stripWidth());
    connect(&GeneralOptions::instance(), &GeneralOptions::changed, this,
            [this] { setShowNames(GeneralOptions::instance().stackNames()); });
    setMouseTracking(true);
    setAccessibleName(tr("Open databases"));
    hide();
}

QSize DatabaseStack::sizeHint() const { return {stripWidth(), 0}; }

int DatabaseStack::stripWidth() const { return names_ ? kWidth : kNarrowWidth; }

void DatabaseStack::setShowNames(bool on) {
    if (on == names_) return;
    names_ = on;
    setFixedWidth(stripWidth());
    layoutEntries();
    update();
}

QString DatabaseStack::title(const Item& item) { return item.database.isEmpty() ? item.connection : item.database; }

void DatabaseStack::setItems(const QList<Item>& items, int current) {
    items_ = items;
    current_ = current;
    hovered_ = -1;
    layoutEntries();
    update();
}

QStringList DatabaseStack::groups() const {
    QStringList out;
    for (const Item& item : items_)
        if (!out.contains(item.group)) out.append(item.group);
    return out;
}

// Headers and rows, top to bottom: each connection, then its databases.
void DatabaseStack::layoutEntries() {
    entries_.clear();
    int y = metric::s4;
    const QStringList order = groups();
    for (int g = 0; g < order.size(); ++g) {
        if (g > 0) y += kGroupGap;
        entries_.append({true, order[g], -1, QRect(metric::s8, y, stripWidth() - 2 * metric::s8, kHeaderHeight)});
        y += kHeaderHeight;
        for (int i = 0; i < items_.size(); ++i) {
            if (items_[i].group != order[g]) continue;
            entries_.append({false, order[g], i, QRect(metric::s8, y, stripWidth() - 2 * metric::s8, kRowHeight)});
            y += kRowHeight + 2;
        }
    }
}

QRect DatabaseStack::tileRect(int index) const {
    for (const Entry& entry : entries_)
        if (!entry.header && entry.item == index) return entry.rect;
    return {};
}

QRect DatabaseStack::headerRect(const QString& group) const {
    for (const Entry& entry : entries_)
        if (entry.header && entry.group == group) return entry.rect;
    return {};
}

int DatabaseStack::entryAt(const QPoint& pos) const {
    for (int i = 0; i < entries_.size(); ++i)
        if (entries_[i].rect.contains(pos)) return i;
    return -1;
}

void DatabaseStack::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), uikit::color(Token::BgSidebar));
    p.fillRect(width() - metric::hairline, 0, metric::hairline, height(), uikit::color(Token::Separator));
    const QFont label = uikit::font(uikit::FontRole::SectionLabel);
    const QFont name = uikit::font(uikit::FontRole::Ui);
    const qreal dpr = devicePixelRatioF();

    const auto drawEntry = [&](const Entry& entry, const QRect& r) {
        if (entry.header) {
            // A connection: its color dot and name in small caps, like a sidebar section.
            const Item& first = items_[[&] {
                for (int i = 0; i < items_.size(); ++i)
                    if (items_[i].group == entry.group) return i;
                return 0;
            }()];
            int x = names_ ? r.left() + metric::s4 : r.center().x() - (first.tag.isValid() ? kDotSize : metric::iconSmall) / 2;
            if (first.tag.isValid()) {
                p.setPen(Qt::NoPen);
                p.setBrush(first.tag);
                p.drawEllipse(QRectF(x, r.center().y() - kDotSize / 2.0 + 1, kDotSize, kDotSize));
                x += kDotSize + metric::s8;
            } else {
                const QPixmap server = uikit::icons::pixmap(QStringLiteral("server"), metric::iconSmall,
                                                            uikit::color(Token::TextTertiary), dpr);
                p.drawPixmap(x, r.center().y() - metric::iconSmall / 2 + 1, server);
                x += metric::iconSmall + metric::s4;
            }
            if (!names_) return;
            p.setFont(label);
            p.setPen(uikit::color(Token::TextSecondary));
            const QFontMetrics fm(label);
            const int w = r.right() - x;
            p.drawText(QRect(x, r.top(), w, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                       fm.elidedText(first.connection.toUpper(), Qt::ElideRight, w));
            return;
        }
        // A database: the cylinder icon and its name, indented under its connection.
        const Item& item = items_[entry.item];
        const bool current = entry.item == current_;
        int x = names_ ? r.left() + metric::s8 : r.center().x() - metric::icon / 2 + 1;
        const QPixmap db = uikit::icons::pixmap(QStringLiteral("database"), metric::icon,
                                                uikit::color(current ? Token::Accent : Token::TextTertiary), dpr);
        p.drawPixmap(x, r.center().y() - metric::icon / 2 + 1, db);
        if (item.lost) {  // a danger dot on the icon's corner, ringed in the strip's color
            const QPointF at(x + metric::icon - kBadgeSize / 2.0, r.center().y() + metric::icon / 2.0 - kBadgeSize / 2.0);
            p.setPen(QPen(uikit::color(current ? Token::AccentSoft : Token::BgSidebar), metric::hairline * 2));
            p.setBrush(uikit::color(Token::Danger));
            p.drawEllipse(at, kBadgeSize / 2.0, kBadgeSize / 2.0);
        }
        if (!names_) return;
        x += metric::icon + metric::s8;
        p.setFont(name);
        p.setPen(uikit::color(current ? Token::TextPrimary : Token::TextSecondary));
        const QFontMetrics fm(name);
        const int w = r.right() - metric::s8 - x;
        p.drawText(QRect(x, r.top(), w, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(title(item), Qt::ElideMiddle, w));
    };

    for (int e = 0; e < entries_.size(); ++e) {
        const Entry& entry = entries_[e];
        if (dragging_ && e == pressed_) continue;  // drawn under the pointer instead
        if (!entry.header) {
            const bool current = entry.item == current_;
            if (current || e == hovered_) {
                p.setPen(Qt::NoPen);
                p.setBrush(uikit::color(current ? Token::AccentSoft : Token::HoverTint));
                p.drawRoundedRect(QRectF(entry.rect), metric::radiusControl, metric::radiusControl);
            }
            if (current) {
                p.setBrush(uikit::color(Token::Accent));
                p.drawRoundedRect(QRectF(0, entry.rect.top() + metric::s8, kMarker, entry.rect.height() - 2 * metric::s8),
                                  kMarker / 2.0, kMarker / 2.0);
            }
        }
        drawEntry(entry, entry.rect);
    }

    if (dragging_ && pressed_ >= 0) {
        int lineY = -1;
        dropOrder(&lineY);
        if (lineY >= 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(uikit::color(Token::Accent));
            p.drawRoundedRect(QRectF(metric::s8, lineY - kDropLine / 2.0, width() - 2 * metric::s8, kDropLine), kDropLine / 2.0, kDropLine / 2.0);
        }
        const Entry& dragged = entries_[pressed_];
        QRect ghost = dragged.rect;
        ghost.moveTop(dragAt_.y() - (pressAt_.y() - dragged.rect.top()));
        p.setOpacity(kGhostOpacity);
        p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
        p.setBrush(uikit::color(Token::BgElevated));
        p.drawRoundedRect(QRectF(ghost), metric::radiusControl, metric::radiusControl);
        drawEntry(dragged, ghost);
        p.setOpacity(1.0);
    }
}

// A row lands among its connection's rows; a header among the other connections.
QList<int> DatabaseStack::dropOrder(int* lineY) const {
    const Entry& dragged = entries_[pressed_];
    const int y = dragAt_.y();
    QStringList groupOrder = groups();
    QHash<QString, QList<int>> members;
    for (int i = 0; i < items_.size(); ++i) members[items_[i].group].append(i);

    if (dragged.header) {
        groupOrder.removeAll(dragged.group);
        int at = 0;
        int line = -1;
        for (const QString& group : std::as_const(groupOrder)) {
            const QRect header = headerRect(group);
            if (y > header.center().y()) {
                ++at;
                line = -1;
            } else if (line < 0) {
                line = header.top() - kGroupGap / 2;
            }
        }
        if (line < 0 && !groupOrder.isEmpty()) line = tileRect(members[groupOrder.last()].last()).bottom() + kGroupGap / 2;
        groupOrder.insert(at, dragged.group);
        if (lineY) *lineY = line;
    } else {
        QList<int>& rows = members[dragged.group];
        rows.removeAll(dragged.item);
        int at = 0;
        int line = -1;
        for (int row : std::as_const(rows)) {
            const QRect r = tileRect(row);
            if (y > r.center().y()) ++at;
            else if (line < 0) line = r.top() - 1;
        }
        if (line < 0) line = rows.isEmpty() ? tileRect(dragged.item).bottom() : tileRect(rows.last()).bottom() + 1;
        rows.insert(at, dragged.item);
        if (lineY) *lineY = line;
    }
    QList<int> order;
    for (const QString& group : std::as_const(groupOrder)) order += members[group];
    return order;
}

bool DatabaseStack::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const int e = entryAt(help->pos());
        if (e >= 0 && !entries_[e].header) {
            const Item& item = items_[entries_[e].item];
            const QString tip = item.lost ? tr("%1 on %2. Not connected.") : tr("%1 on %2");
            QToolTip::showText(help->globalPos(), tip.arg(title(item), item.connection), this, entries_[e].rect);
        } else if (e >= 0) {
            QString connection;
            for (const Item& item : std::as_const(items_))
                if (item.group == entries_[e].group) connection = item.connection;
            QToolTip::showText(help->globalPos(), names_ ? tr("Connection. Drag to reorder.") : tr("%1. Drag to reorder.").arg(connection),
                               this, entries_[e].rect);
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QWidget::event(event);
}

void DatabaseStack::mousePressEvent(QMouseEvent* event) {
    const int e = entryAt(event->position().toPoint());
    if (e < 0) return;
    if (event->button() == Qt::RightButton && !entries_[e].header) {
        emit menuRequested(entries_[e].item, event->globalPosition().toPoint());
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    pressed_ = e;
    pressAt_ = event->position().toPoint();
    dragging_ = false;
}

void DatabaseStack::mouseMoveEvent(QMouseEvent* event) {
    const QPoint pos = event->position().toPoint();
    if (pressed_ >= 0 && (event->buttons() & Qt::LeftButton)) {
        if (!dragging_ && (pos - pressAt_).manhattanLength() >= QApplication::startDragDistance()) dragging_ = true;
        if (dragging_) {
            dragAt_ = pos;
            update();
            return;
        }
    }
    const int e = entryAt(pos);
    if (e == hovered_) return;
    hovered_ = e;
    update();
}

void DatabaseStack::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || pressed_ < 0) return;
    const int pressed = std::exchange(pressed_, -1);
    if (dragging_) {
        dragging_ = false;
        pressed_ = pressed;
        const QList<int> order = dropOrder(nullptr);
        pressed_ = -1;
        update();
        bool same = true;
        for (int i = 0; i < order.size(); ++i) same = same && order[i] == i;
        if (!same) emit reordered(order);
        return;
    }
    if (!entries_[pressed].header && entryAt(event->position().toPoint()) == pressed) emit activated(entries_[pressed].item);
}

void DatabaseStack::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}
