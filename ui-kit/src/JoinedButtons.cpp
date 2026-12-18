#include "uikit/JoinedButtons.h"

#include <QEvent>
#include <QFontMetrics>
#include <QFocusEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include "uikit/Icons.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

namespace uikit {

JoinedButtons::JoinedButtons(const QList<Segment>& segments, QWidget* parent)
    : QWidget(parent), segments_(segments), checked_(segments.size(), false) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFont(uikit::font(FontRole::UiMedium));
    setFixedHeight(metric::controlHeight);
    setFixedWidth(sizeHint().width());
    QStringList names;
    for (const Segment& s : segments_) names.append(s.toolTip.isEmpty() ? s.text : s.toolTip);
    setAccessibleName(names.join(QStringLiteral(", ")));
}

int JoinedButtons::segmentWidth(int index) const {
    const Segment& s = segments_[index];
    if (!s.icon.isEmpty()) return metric::toolButton;
    return QFontMetrics(font()).horizontalAdvance(s.text) + 2 * metric::s12;
}

QSize JoinedButtons::sizeHint() const {
    int w = 0;
    for (int i = 0; i < segments_.size(); ++i) w += segmentWidth(i);
    return {w, metric::controlHeight};
}

QRect JoinedButtons::segmentRect(int index) const {
    int x = 0;
    for (int i = 0; i < index; ++i) x += segmentWidth(i);
    return {x, 0, segmentWidth(index), height()};
}

int JoinedButtons::indexAt(const QPoint& pos) const {
    for (int i = 0; i < segments_.size(); ++i)
        if (segmentRect(i).contains(pos)) return i;
    return -1;
}

bool JoinedButtons::isChecked(int index) const { return checked_.value(index); }

void JoinedButtons::setChecked(int index, bool checked) {
    if (index < 0 || index >= checked_.size() || checked_[index] == checked) return;
    checked_[index] = checked;
    update();
}

void JoinedButtons::setToolTipAt(int index, const QString& tip) {
    if (index >= 0 && index < segments_.size()) segments_[index].toolTip = tip;
}

void JoinedButtons::click(int index) {
    if (index < 0 || index >= segments_.size()) return;
    if (segments_[index].checkable) setChecked(index, !checked_[index]);
    emit clicked(index);
}

bool JoinedButtons::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const int index = indexAt(help->pos());
        if (index >= 0 && !segments_[index].toolTip.isEmpty())
            QToolTip::showText(help->globalPos(), segments_[index].toolTip, this, segmentRect(index));
        else
            QToolTip::hideText();
        return true;
    }
    return QWidget::event(event);
}

void JoinedButtons::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath outline;
    outline.addRoundedRect(body, metric::radiusControl, metric::radiusControl);
    p.setClipPath(outline);

    for (int i = 0; i < segments_.size(); ++i) {
        const Segment& s = segments_[i];
        const QRect r = segmentRect(i);
        QColor fill = s.primary ? color(Token::Accent) : color(Token::ControlFill);
        if (!s.primary && (checked_[i] || i == pressed_)) fill = color(Token::ControlFillHover);
        p.fillRect(r, fill);
        if (i == hovered_ || i == pressed_) p.fillRect(r, color(i == pressed_ ? Token::PressTint : Token::HoverTint));

        const QColor ink = s.primary ? color(Token::OnAccent)
                         : checked_[i] ? color(Token::Accent)
                                       : color(i == hovered_ ? Token::TextPrimary : Token::TextSecondary);
        if (!s.icon.isEmpty()) {
            const QPixmap glyph = icons::pixmap(s.icon, metric::icon, ink, devicePixelRatioF());
            const QSize size = glyph.deviceIndependentSize().toSize();
            p.drawPixmap(r.x() + (r.width() - size.width()) / 2, (height() - size.height()) / 2, glyph);
        } else {
            p.setPen(ink);
            p.setFont(font());
            p.drawText(r, Qt::AlignCenter, s.text);
        }
        if (i > 0) p.fillRect(QRect(r.x(), 0, metric::hairline, height()), color(Token::ControlBorder));
    }
    p.setClipping(false);
    p.setPen(QPen(color(Token::ControlBorder), metric::hairline));
    p.setBrush(Qt::NoBrush);
    p.drawPath(outline);

    // The keyboard's segment wears the ring, inside the body since the toolbar packs
    // controls tight; on the accent fill it's drawn in the text color to show.
    if (hasKeyboardFocus(this) && focused_ >= 0 && focused_ < segments_.size()) {
        const qreal in = metric::focusRingWidth / 2.0;
        const QRectF ring = QRectF(segmentRect(focused_)).adjusted(in, in, -in, -in);
        p.setPen(QPen(color(segments_[focused_].primary ? Token::OnAccent : Token::Accent), metric::focusRingWidth));
        p.drawRoundedRect(ring, metric::radiusControl - in, metric::radiusControl - in);
    }
}

void JoinedButtons::mouseMoveEvent(QMouseEvent* event) {
    const int index = indexAt(event->position().toPoint());
    if (index == hovered_) return;
    hovered_ = index;
    update();
}

void JoinedButtons::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    pressed_ = indexAt(event->position().toPoint());
    update();
}

void JoinedButtons::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const int index = indexAt(event->position().toPoint());
    const int pressed = std::exchange(pressed_, -1);
    update();
    if (index >= 0 && index == pressed) click(index);
}

void JoinedButtons::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}

void JoinedButtons::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        click(focused_);
        return;
    case Qt::Key_Left:
    case Qt::Key_Right: {
        const int to = focused_ + (event->key() == Qt::Key_Right ? 1 : -1);
        if (to >= 0 && to < segments_.size()) {
            focused_ = to;
            update();
        }
        return;
    }
    default:
        QWidget::keyPressEvent(event);
    }
}

// Tab in lands on the first segment, Shift+Tab on the last.
void JoinedButtons::focusInEvent(QFocusEvent* event) {
    if (event->reason() == Qt::TabFocusReason) focused_ = 0;
    else if (event->reason() == Qt::BacktabFocusReason) focused_ = int(segments_.size()) - 1;
    QWidget::focusInEvent(event);
    update();
}

void JoinedButtons::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

// Tab steps through the segments before moving on.
bool JoinedButtons::focusNextPrevChild(bool next) {
    const int to = focused_ + (next ? 1 : -1);
    if (hasFocus() && to >= 0 && to < segments_.size()) {
        focused_ = to;
        update();
        return true;
    }
    return QWidget::focusNextPrevChild(next);
}

}  // namespace uikit
