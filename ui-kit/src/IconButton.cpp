#include "uikit/IconButton.h"

#include <QFocusEvent>
#include <QPainter>
#include <QVariantAnimation>

#include "uikit/Icons.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

QColor mix(const QColor& from, const QColor& to, qreal t) {
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * t,
                            from.greenF() + (to.greenF() - from.greenF()) * t,
                            from.blueF() + (to.blueF() - from.blueF()) * t,
                            from.alphaF() + (to.alphaF() - from.alphaF()) * t);
}

}  // namespace

IconButton::IconButton(const QString& iconName, const QString& tip, QWidget* parent)
    : QAbstractButton(parent), iconName_(iconName), fade_(new QVariantAnimation(this)), glyph_(metric::icon) {
    setToolTip(tip);
    setAccessibleName(tip);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFixedSize(sizeHint());
    fade_->setDuration(metric::motionHover);
    fade_->setEasingCurve(QEasingCurve::OutCubic);
    connect(fade_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        hover_ = value.toReal();
        update();
    });
}

QSize IconButton::sizeHint() const { return {metric::toolButton, metric::toolButton}; }

void IconButton::setCompact(int size, int glyph) {
    glyph_ = glyph;
    setFixedSize(size, size);
}

void IconButton::setIcon(const QString& iconName, const QString& tip) {
    iconName_ = iconName;
    setToolTip(tip);
    setAccessibleName(tip);
    update();
}

void IconButton::fadeTo(qreal value) {
    fade_->stop();
    fade_->setStartValue(hover_);
    fade_->setEndValue(value);
    fade_->start();
}

void IconButton::enterEvent(QEnterEvent*) { fadeTo(1); }
void IconButton::leaveEvent(QEvent*) { fadeTo(0); }

void IconButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    QColor fill = isDown() ? color(Token::PressTint) : color(Token::HoverTint);
    fill.setAlphaF(fill.alphaF() * (isDown() ? 1.0 : hover_));
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(rect(), metric::radiusControl, metric::radiusControl);

    if (hasKeyboardFocus(this)) {
        QColor ring = color(Token::Accent);
        ring.setAlphaF(metric::focusRingOpacity);
        p.setPen(QPen(ring, metric::focusRingWidth));
        p.setBrush(Qt::NoBrush);
        const qreal in = metric::focusRingWidth / 2.0;
        p.drawRoundedRect(QRectF(rect()).adjusted(in, in, -in, -in), metric::radiusControl,
                          metric::radiusControl);
    }

    // Checked reads as on: the accent, like a toggle that's doing something.
    const QColor tint = !isEnabled()                 ? color(Token::TextDisabled)
                        : isCheckable() && isChecked() ? color(Token::Accent)
                                                       : mix(color(Token::TextSecondary), color(Token::TextPrimary), hover_);
    const QPixmap pm = icons::pixmap(iconName_, glyph_, tint, devicePixelRatioF());
    const int x = (width() - glyph_) / 2;
    const int y = (height() - glyph_) / 2;
    p.drawPixmap(x, y, pm);
}

ToolSeparator::ToolSeparator(QWidget* parent) : QWidget(parent) {
    setFixedSize(metric::hairline + 2 * metric::s8, metric::toolSeparatorHeight);
}

void ToolSeparator::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(metric::s8, 0, metric::hairline, height(), color(Token::Separator));
}

void IconButton::focusInEvent(QFocusEvent* event) {
    QAbstractButton::focusInEvent(event);
    update();
}

void IconButton::focusOutEvent(QFocusEvent* event) {
    QAbstractButton::focusOutEvent(event);
    update();
}

}  // namespace uikit
