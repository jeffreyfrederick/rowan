#include "uikit/SegmentedControl.h"

#include <QAccessible>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QFocusEvent>
#include <QPainter>
#include <QVariantAnimation>

#include "uikit/Style.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr int kTrackInset = 2;

}  // namespace

SegmentedControl::SegmentedControl(const QStringList& items, QWidget* parent)
    : QWidget(parent), items_(items), slide_(new QVariantAnimation(this)) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFont(uikit::font(FontRole::UiMedium));
    setFixedHeight(metric::controlHeight);
    slide_->setDuration(metric::motionHover);
    slide_->setEasingCurve(QEasingCurve::OutCubic);
    connect(slide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        pillX_ = value.toReal();
        update();
    });
}

void SegmentedControl::setItems(const QStringList& items) {
    if (items == items_) return;
    items_ = items;
    current_ = 0;
    updateGeometry();
    update();
}

void SegmentedControl::setLabelPadding(int padding) {
    if (padding == padding_) return;
    padding_ = padding;
    updateGeometry();
    update();
}

void SegmentedControl::setFitToLabels(bool fit) {
    fit_ = fit;
    updateGeometry();
    update();
}

QList<qreal> SegmentedControl::edges() const {
    QList<qreal> out{qreal(kTrackInset)};
    if (items_.isEmpty()) return out;
    const qreal inner = width() - 2 * kTrackInset;
    if (!fit_) {
        for (int i = 1; i <= items_.size(); ++i) out.append(kTrackInset + i * inner / items_.size());
        return out;
    }
    // Natural widths, stretched or shrunk together to the width there is.
    const QFontMetrics fm(font());
    QList<qreal> natural;
    qreal total = 0;
    for (const QString& item : items_) {
        natural.append(fm.horizontalAdvance(item) + 2 * padding_);
        total += natural.last();
    }
    const qreal scale = total > 0 ? inner / total : 1;
    for (qreal w : natural) out.append(out.last() + w * scale);
    return out;
}

QRectF SegmentedControl::segmentRect(qreal at) const {
    const QList<qreal> e = edges();
    if (items_.isEmpty()) return {};
    const int low = qBound(0, int(at), int(items_.size()) - 1);
    const int high = qMin(low + 1, int(items_.size()) - 1);
    const qreal t = at - low;
    const qreal left = e[low] + (e[high] - e[low]) * t;
    const qreal right = e[low + 1] + (e[high + 1] - e[low + 1]) * t;
    return {left, qreal(kTrackInset), right - left, qreal(height() - 2 * kTrackInset)};
}

QSize SegmentedControl::sizeHint() const {
    const QFontMetrics fm(font());
    if (fit_) {
        int total = 0;
        for (const QString& item : items_) total += fm.horizontalAdvance(item) + 2 * padding_;
        return {total + 2 * kTrackInset, metric::controlHeight};
    }
    int widest = 0;
    for (const QString& item : items_) widest = qMax(widest, fm.horizontalAdvance(item));
    return {int(items_.size()) * (widest + 2 * metric::s12) + 2 * kTrackInset, metric::controlHeight};
}

qreal SegmentedControl::segmentWidth() const {
    return items_.isEmpty() ? 0 : qreal(width() - 2 * kTrackInset) / items_.size();
}

int SegmentedControl::indexAt(const QPoint& pos) const {
    if (items_.isEmpty()) return -1;
    const QList<qreal> e = edges();
    for (int i = 0; i < items_.size(); ++i)
        if (pos.x() < e[i + 1]) return i;
    return int(items_.size()) - 1;
}

void SegmentedControl::setCurrentIndex(int index) {
    if (index == current_ || index < 0 || index >= items_.size()) return;
    current_ = index;
    slide_->stop();
    slide_->setStartValue(pillX_);
    slide_->setEndValue(qreal(index));
    slide_->start();
    QAccessibleValueChangeEvent changed(this, items_[index]);
    QAccessible::updateAccessibility(&changed);
    emit currentChanged(index);
}

void SegmentedControl::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color(Token::HoverTint));
    p.drawRoundedRect(rect(), metric::radiusControl, metric::radiusControl);

    // In light mode the chosen segment is a white pill with a hairline, as on macOS, so it
    // still shows on a white card; dark keeps its lighter fill.
    const int innerRadius = metric::radiusControl - kTrackInset;
    const bool dark = Theme::instance().isDark();
    p.setPen(dark ? QPen(Qt::NoPen) : QPen(color(Token::Separator), metric::hairline));
    p.setBrush(color(dark ? Token::ControlFillHover : Token::ControlFill));
    p.drawRoundedRect(QRectF(segmentRect(pillX_)).adjusted(0.5, 0.5, -0.5, -0.5), innerRadius, innerRadius);
    p.setPen(Qt::NoPen);

    if (hasKeyboardFocus(this)) {
        QColor ring = color(Token::Accent);
        ring.setAlphaF(metric::focusRingOpacity);
        p.setPen(QPen(ring, metric::focusRingWidth));
        p.setBrush(Qt::NoBrush);
        const qreal in = metric::focusRingWidth / 2.0;
        p.drawRoundedRect(QRectF(rect()).adjusted(in, in, -in, -in), metric::radiusControl,
                          metric::radiusControl);
    }

    p.setFont(font());
    for (int i = 0; i < items_.size(); ++i) {
        p.setPen(color(i == current_ || i == hovered_ ? Token::TextPrimary : Token::TextSecondary));
        const QRectF r = segmentRect(i);
        p.drawText(QRectF(r.left(), 0, r.width(), height()), Qt::AlignCenter, items_[i]);
    }
}

void SegmentedControl::mouseMoveEvent(QMouseEvent* event) {
    const int index = indexAt(event->position().toPoint());
    if (index == hovered_) return;
    hovered_ = index;
    update();
}

void SegmentedControl::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const int index = indexAt(event->position().toPoint());
    setCurrentIndex(index);
    if (index >= 0 && index < items_.size()) emit activated(index);
}

void SegmentedControl::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}

void SegmentedControl::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Left) setCurrentIndex(current_ - 1);
    else if (event->key() == Qt::Key_Right) setCurrentIndex(current_ + 1);
    else QWidget::keyPressEvent(event);
}

void SegmentedControl::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    update();
}

void SegmentedControl::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

}  // namespace uikit
