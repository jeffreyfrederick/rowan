#include "uikit/Spinner.h"

#include <QPainter>
#include <QTimer>

#include <cmath>

#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr qreal kTurnSeconds = 0.9;     // one full turn of the arc's head
constexpr qreal kSwirlSeconds = 1.6;    // one grow-and-shrink of its length
constexpr qreal kMinSpan = 40;          // degrees
constexpr qreal kMaxSpan = 250;
constexpr qreal kStroke = 1.75;         // matches the 1.5 px icon strokes at 16 px, a touch heavier to read in motion
constexpr int kFrameMs = 16;            // about 60 fps
constexpr qreal kFullTurn = 360;
constexpr qreal kPi = 3.14159265358979323846;

}  // namespace

Spinner::Spinner(QWidget* parent) : QWidget(parent), frame_(new QTimer(this)) {
    setObjectName(QStringLiteral("Spinner"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedSize(sizeHint());
    frame_->setInterval(kFrameMs);
    frame_->setTimerType(Qt::PreciseTimer);
    connect(frame_, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    clock_.start();
}

QSize Spinner::sizeHint() const { return {metric::toolButton, metric::toolButton}; }

bool Spinner::isSpinning() const { return frame_->isActive(); }

qreal Spinner::elapsedSeconds() const { return clock_.nsecsElapsed() / 1e9; }

// The head turns steadily; the length eases between short and long, so the arc
// seems to chase itself, like the spinners on macOS and iOS.
qreal Spinner::headAngle() const { return std::fmod(elapsedSeconds() / kTurnSeconds, 1.0) * kFullTurn; }

qreal Spinner::arcSpan() const {
    const qreal phase = std::fmod(elapsedSeconds() / kSwirlSeconds, 1.0);
    const qreal ease = 0.5 - 0.5 * std::cos(phase * 2 * kPi);
    return kMinSpan + (kMaxSpan - kMinSpan) * ease;
}

void Spinner::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal size = metric::icon - kStroke;
    const QRectF ring(QPointF(width() - size, height() - size) / 2, QSizeF(size, size));
    // A faint track, so the arc reads as going around something.
    p.setPen(QPen(color(Token::Separator), kStroke));
    p.drawEllipse(ring);
    QPen arc(color(Token::TextSecondary), kStroke);
    arc.setCapStyle(Qt::RoundCap);
    p.setPen(arc);
    // Qt counts angles counterclockwise in 1/16ths; negative spins it clockwise.
    p.drawArc(ring, int(-headAngle() * 16), int(arcSpan() * 16));
}

void Spinner::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    clock_.restart();
    frame_->start();
}

void Spinner::hideEvent(QHideEvent* event) {
    frame_->stop();
    QWidget::hideEvent(event);
}

}  // namespace uikit
