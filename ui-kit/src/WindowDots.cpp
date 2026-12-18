#include "uikit/WindowDots.h"

#include <QMouseEvent>
#include <QPainter>

#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr int kDot = 12;
constexpr int kGap = metric::s8;
constexpr int kHitPad = metric::s4;
constexpr qreal kIdleOpacity = 0.9;
constexpr qreal kPressShade = 0.25;
constexpr qreal kGlyphHalf = 2.75;
constexpr qreal kGlyphStroke = 1.25;

}  // namespace

WindowDots::WindowDots(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);  // the ordinary arrow, like Windows' own caption buttons
    setFixedSize(sizeHint());
    setAccessibleName(tr("Window controls"));
}

QSize WindowDots::sizeHint() const {
    return {DotCount * kDot + (DotCount - 1) * kGap, kDot + 2 * kHitPad};
}

QRectF WindowDots::dotRect(int dot) const {
    return {qreal(dot * (kDot + kGap)), qreal(kHitPad), qreal(kDot), qreal(kDot)};
}

QRect WindowDots::hitRect(int dot) const {
    return dotRect(dot).toRect().adjusted(-kGap / 2, -kHitPad, kGap / 2, kHitPad);
}

QRect WindowDots::maximizeRect() const { return hitRect(Maximize); }
QRect WindowDots::closeRect() const { return hitRect(Close); }

WindowDots::Dot WindowDots::dotAt(const QPoint& pos) const {
    for (int dot = 0; dot < DotCount; ++dot)
        if (hitRect(dot).contains(pos)) return Dot(dot);
    return None;
}

void WindowDots::setHovered(Dot dot) {
    if (hovered_ == dot) return;
    hovered_ = dot;
    update();
}

void WindowDots::setMaximizeHovered(bool hovered) {
    if (maximizeHovered_ == hovered) return;
    maximizeHovered_ = hovered;
    update();
}

void WindowDots::setCloseHovered(bool hovered) {
    if (closeHovered_ == hovered) return;
    closeHovered_ = hovered;
    update();
}

void WindowDots::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const Token fill[DotCount] = {Token::DotMinimize, Token::DotMaximize, Token::DotClose};
    const bool glyphs = inside_ || maximizeHovered_ || closeHovered_;

    for (int dot = 0; dot < DotCount; ++dot) {
        const QRectF rect = dotRect(dot);
        const bool hot = hovered_ == dot || (dot == Maximize && maximizeHovered_) || (dot == Close && closeHovered_);
        p.setPen(Qt::NoPen);
        p.setOpacity(hot ? 1.0 : kIdleOpacity);
        p.setBrush(color(fill[dot]));
        p.drawEllipse(rect);
        p.setOpacity(1.0);
        if (pressed_ == dot) {
            QColor shade = color(Token::Scrim);
            shade.setAlphaF(kPressShade);
            p.setBrush(shade);
            p.drawEllipse(rect);
        }
        if (!glyphs) continue;

        // Drawn as strokes so they stay sharp at every DPI.
        const QPointF c = rect.center();
        QPen pen(color(Token::DotGlyph), kGlyphStroke);
        pen.setCapStyle(Qt::RoundCap);
        p.setPen(pen);
        if (dot == Close) {
            p.drawLine(c + QPointF(-kGlyphHalf, -kGlyphHalf), c + QPointF(kGlyphHalf, kGlyphHalf));
            p.drawLine(c + QPointF(-kGlyphHalf, kGlyphHalf), c + QPointF(kGlyphHalf, -kGlyphHalf));
        } else {
            p.drawLine(c + QPointF(-kGlyphHalf, 0), c + QPointF(kGlyphHalf, 0));
            if (dot == Maximize) p.drawLine(c + QPointF(0, -kGlyphHalf), c + QPointF(0, kGlyphHalf));
        }
    }
}

void WindowDots::mouseMoveEvent(QMouseEvent* event) {
    if (!inside_) {
        inside_ = true;
        update();
    }
    setHovered(dotAt(event->position().toPoint()));
}

void WindowDots::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    pressed_ = dotAt(event->position().toPoint());
    update();
}

void WindowDots::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const Dot released = dotAt(event->position().toPoint());
    const Dot pressed = pressed_;
    pressed_ = None;
    update();
    if (released != pressed) return;
    if (released == Minimize) emit minimizeRequested();
    if (released == Maximize) emit maximizeRequested();
    if (released == Close) emit closeRequested();
}

void WindowDots::leaveEvent(QEvent*) {
    inside_ = false;
    pressed_ = None;
    setHovered(None);
    update();
}

}  // namespace uikit
