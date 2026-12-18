#include "uikit/Switch.h"

#include <QPainter>
#include <QVariantAnimation>

#include "uikit/Style.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr int kTrackW = 36;
constexpr int kTrackH = 20;
constexpr int kKnobInset = 2;
constexpr qreal kDisabledOpacity = 0.4;

QColor blend(const QColor& from, const QColor& to, qreal t) {
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * t,
                            from.greenF() + (to.greenF() - from.greenF()) * t,
                            from.blueF() + (to.blueF() - from.blueF()) * t,
                            from.alphaF() + (to.alphaF() - from.alphaF()) * t);
}

}  // namespace

Switch::Switch(QWidget* parent) : QAbstractButton(parent), slide_(new QVariantAnimation(this)) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFixedSize(sizeHint());
    slide_->setDuration(metric::motionHover);
    slide_->setEasingCurve(QEasingCurve::OutCubic);
    connect(slide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        position_ = value.toReal();
        update();
    });
}

QSize Switch::sizeHint() const {
    return {kTrackW + 2 * metric::focusInset, kTrackH + 2 * metric::focusInset};
}

void Switch::animate() {
    slide_->stop();
    slide_->setStartValue(position_);
    slide_->setEndValue(isChecked() ? 1.0 : 0.0);
    slide_->start();
}

void Switch::checkStateSet() { animate(); }

void Switch::nextCheckState() {
    QAbstractButton::nextCheckState();
    animate();
}

void Switch::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setOpacity(isEnabled() ? 1.0 : kDisabledOpacity);

    const QRectF track(metric::focusInset, metric::focusInset, kTrackW, kTrackH);
    const qreal radius = track.height() / 2;
    if (hasKeyboardFocus(this)) {
        QColor ring = color(Token::Accent);
        ring.setAlphaF(metric::focusRingOpacity);
        p.setPen(QPen(ring, metric::focusRingWidth));
        p.setBrush(Qt::NoBrush);
        const qreal out = metric::focusRingOffset + metric::focusRingWidth / 2.0;
        p.drawRoundedRect(track.adjusted(-out, -out, out, out), radius + out, radius + out);
    }

    p.setPen(Qt::NoPen);
    p.setBrush(blend(color(Token::SwitchOff), color(Token::Accent), position_));
    p.drawRoundedRect(track, radius, radius);

    const qreal knob = kTrackH - 2 * kKnobInset;
    const qreal travel = kTrackW - knob - 2 * kKnobInset;
    p.setBrush(color(Token::OnAccent));
    p.drawEllipse(QRectF(track.left() + kKnobInset + position_ * travel, track.top() + kKnobInset,
                         knob, knob));
}

}  // namespace uikit
