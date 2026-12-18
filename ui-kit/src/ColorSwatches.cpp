#include "uikit/ColorSwatches.h"

#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include "uikit/Style.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr int kSwatch = 16;     // diameter
constexpr int kGap = metric::s12;  // between swatches, room for the rings
constexpr int kRingGap = 2;     // between a chosen swatch and its ring
constexpr qreal kRingWidth = 2;
constexpr qreal kEdgeAlpha = 0.18;  // a thin edge keeps pale swatches visible

}  // namespace

ColorSwatches::ColorSwatches(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ColorSwatches"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

void ColorSwatches::setChoices(const QList<Choice>& choices) {
    choices_ = choices;
    if (current_ >= count()) current_ = -1;
    updateGeometry();
    update();
}

void ColorSwatches::setCurrentIndex(int index) {
    if (index < -1 || index >= count() || index == current_) return;
    current_ = index;
    if (index >= 0) setAccessibleDescription(choices_[index].name);
    update();
}

void ColorSwatches::choose(int index) {
    if (index < 0 || index >= count() || index == current_) return;
    setCurrentIndex(index);
    emit currentChanged(index);
}

QRect ColorSwatches::swatchRect(int index) const {
    const int pad = metric::focusInset + kRingGap;
    return QRect(pad + index * (kSwatch + kGap), (height() - kSwatch) / 2, kSwatch, kSwatch);
}

QSize ColorSwatches::sizeHint() const {
    const int pad = metric::focusInset + kRingGap;
    return {2 * pad + count() * kSwatch + qMax(0, count() - 1) * kGap, metric::controlHeight};
}

int ColorSwatches::indexAt(const QPoint& pos) const {
    for (int i = 0; i < count(); ++i)
        if (swatchRect(i).adjusted(-kGap / 2, -kGap / 2, kGap / 2, kGap / 2).contains(pos)) return i;
    return -1;
}

void ColorSwatches::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool dark = Theme::instance().isDark();
    for (int i = 0; i < count(); ++i) {
        const QRectF r = QRectF(swatchRect(i));
        const QColor c = choices_[i].color;
        if (c.isValid()) {
            p.setPen(QPen(dark ? QColor::fromRgbF(1, 1, 1, kEdgeAlpha) : QColor::fromRgbF(0, 0, 0, kEdgeAlpha), 1));
            p.setBrush(i == hovered_ ? c.lighter(110) : c);
            p.drawEllipse(r.adjusted(0.5, 0.5, -0.5, -0.5));
        } else {
            // None: an empty ring, struck through.
            p.setPen(QPen(color(Token::TextTertiary), 1.5));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(r.adjusted(1, 1, -1, -1));
            p.drawLine(QPointF(r.left() + 3.5, r.bottom() - 3.5), QPointF(r.right() - 3.5, r.top() + 3.5));
        }
        if (i == current_) {
            const QColor ring = c.isValid() ? c : color(Token::TextSecondary);
            p.setPen(QPen(ring, kRingWidth));
            p.setBrush(Qt::NoBrush);
            const qreal out = kRingGap + kRingWidth / 2;
            p.drawEllipse(r.adjusted(-out, -out, out, out));
        }
    }
    if (hasKeyboardFocus(this) && current_ >= 0) {
        QColor focus = color(Token::Accent);
        focus.setAlphaF(metric::focusRingOpacity);
        p.setPen(QPen(focus, metric::focusRingWidth));
        p.setBrush(Qt::NoBrush);
        const qreal out = kRingGap + kRingWidth + metric::focusRingOffset + metric::focusRingWidth / 2.0;
        p.drawEllipse(QRectF(swatchRect(current_)).adjusted(-out, -out, out, out));
    }
}

void ColorSwatches::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) choose(indexAt(event->position().toPoint()));
}

void ColorSwatches::mouseMoveEvent(QMouseEvent* event) {
    const int at = indexAt(event->position().toPoint());
    if (at != hovered_) {
        hovered_ = at;
        update();
    }
}

void ColorSwatches::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}

void ColorSwatches::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Up) choose(qMax(0, current_ - 1));
    else if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Down) choose(qMin(count() - 1, current_ + 1));
    else QWidget::keyPressEvent(event);
}

bool ColorSwatches::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        const int at = indexAt(help->pos());
        if (at >= 0) QToolTip::showText(help->globalPos(), choices_[at].name, this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(event);
}

}  // namespace uikit
