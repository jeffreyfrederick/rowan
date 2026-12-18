#include "uikit/Breadcrumb.h"

#include <QMouseEvent>
#include <QPainter>

#include "uikit/Theme.h"

namespace uikit {
namespace {

const QString kSeparator = QStringLiteral("›");
const QString kEllipsis = QStringLiteral("…");
constexpr int kSegmentPad = 6;   // room for the hover pill around a link
constexpr int kSeparatorGap = 2;  // between a segment's pad and the separator

}  // namespace

Breadcrumb::Breadcrumb(QWidget* parent) : QWidget(parent) {
    setFont(uikit::font(FontRole::UiMedium));
    setMouseTracking(true);
    setMinimumWidth(0);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
}

void Breadcrumb::setParts(const QStringList& parts, const QList<bool>& links) {
    parts_ = parts;
    links_ = links;
    hovered_ = pressed_ = -1;
    unsetCursor();
    relayout();
}

void Breadcrumb::setAvailableWidth(int width) {
    if (width == available_) return;
    available_ = width;
    relayout();
}

void Breadcrumb::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    relayout();
}

// Lays the segments out left to right. When the path is too long, the middle
// segments fold to "…" first, then the first, and the last elides in place.
void Breadcrumb::relayout() {
    const QFontMetrics fm(font());
    const int room = available_ >= 0 ? qMin(available_, width()) : width();
    const int separator = fm.horizontalAdvance(kSeparator) + 2 * kSeparatorGap;
    const auto total = [&](const QStringList& texts) {
        int sum = 0;
        for (const QString& text : texts) sum += fm.horizontalAdvance(text) + 2 * kSegmentPad;
        return sum + separator * int(qMax<qsizetype>(0, texts.size() - 1));
    };

    shown_ = parts_;
    for (int i = 1; i + 1 < shown_.size() && total(shown_) > room; ++i) shown_[i] = kEllipsis;
    if (shown_.size() > 1 && total(shown_) > room) shown_[0] = kEllipsis;
    if (!shown_.isEmpty() && total(shown_) > room) {
        const int rest = total(shown_) - fm.horizontalAdvance(shown_.last());
        shown_.last() = fm.elidedText(parts_.last(), Qt::ElideMiddle, qMax(0, room - rest));
    }

    rects_.clear();
    int x = 0;
    for (int i = 0; i < shown_.size(); ++i) {
        const int w = fm.horizontalAdvance(shown_[i]) + 2 * kSegmentPad;
        rects_.append(QRect(x, 0, w, height()));
        x += w + separator;
    }
    setToolTip(shown_ == parts_ ? QString() : parts_.join(QStringLiteral(" › ")));
    update();
}

QRect Breadcrumb::segmentRect(int index) const { return rects_.value(index); }

int Breadcrumb::fullWidth() const {
    const QFontMetrics fm(font());
    int sum = 0;
    for (const QString& text : parts_) sum += fm.horizontalAdvance(text) + 2 * kSegmentPad;
    return sum + (fm.horizontalAdvance(kSeparator) + 2 * kSeparatorGap) * int(qMax<qsizetype>(0, parts_.size() - 1));
}

int Breadcrumb::linkAt(const QPoint& pos) const {
    for (int i = 0; i < rects_.size(); ++i)
        if (links_.value(i) && rects_[i].contains(pos)) return i;
    return -1;
}

void Breadcrumb::setHovered(int index) {
    if (index == hovered_) return;
    hovered_ = index;
    if (index >= 0) setCursor(Qt::PointingHandCursor);
    else unsetCursor();
    update();
}

void Breadcrumb::mouseMoveEvent(QMouseEvent* event) { setHovered(linkAt(event->position().toPoint())); }

void Breadcrumb::leaveEvent(QEvent*) { setHovered(-1); }

void Breadcrumb::mousePressEvent(QMouseEvent* event) {
    pressed_ = event->button() == Qt::LeftButton ? linkAt(event->position().toPoint()) : -1;
    if (pressed_ < 0) event->ignore();
    update();
}

// Fires on release over the same link, like a button.
void Breadcrumb::mouseReleaseEvent(QMouseEvent* event) {
    const int pressed = pressed_;
    pressed_ = -1;
    update();
    if (pressed >= 0 && linkAt(event->position().toPoint()) == pressed) emit clicked(pressed);
}

void Breadcrumb::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(font());
    const QFontMetrics fm(font());
    const int pillHeight = fm.height() + metric::s4;
    for (int i = 0; i < shown_.size(); ++i) {
        const QRect r = rects_[i];
        const bool link = links_.value(i);
        if (link && (i == hovered_ || i == pressed_)) {
            QRect pill(r.left(), (height() - pillHeight) / 2, r.width(), pillHeight);
            p.setPen(Qt::NoPen);
            p.setBrush(color(i == pressed_ ? Token::PressTint : Token::HoverTint));
            p.drawRoundedRect(pill, metric::radiusControl, metric::radiusControl);
        }
        // Where you are reads strongest; the way back reads quieter until hovered.
        const bool current = i == shown_.size() - 1;
        p.setPen(color(current || i == hovered_ ? Token::TextPrimary : Token::TextSecondary));
        p.drawText(r, Qt::AlignCenter | Qt::TextSingleLine, shown_[i]);
        if (!current) {
            const QRect sep(r.right() + 1, 0, fm.horizontalAdvance(kSeparator) + 2 * kSeparatorGap, height());
            p.setPen(color(Token::TextTertiary));
            p.drawText(sep, Qt::AlignCenter, kSeparator);
        }
    }
}

}  // namespace uikit
