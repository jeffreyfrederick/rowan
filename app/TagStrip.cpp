#include "TagStrip.h"

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kTagHeight = 16;
constexpr int kTagInsetRight = metric::s16;
constexpr int kTagRadius = metric::radiusSmall;
constexpr qreal kLightInk = 0.6;  // fills brighter than this take dark text, like yellow

}  // namespace

TagStrip::TagStrip(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("TagStrip"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFont(uikit::font(uikit::FontRole::SectionLabel));
    hide();
}

void TagStrip::setTag(const QColor& color, const QString& label) {
    color_ = color;
    label_ = label.trimmed();
    setAccessibleName(label_);
    setVisible(hasTag());
    update();
}

int TagStrip::lineHeight() { return metric::tagStrip; }

int TagStrip::fullHeight() const { return label_.isEmpty() ? lineHeight() : lineHeight() + kTagHeight; }

int TagStrip::labelReach() const {
    if (label_.isEmpty()) return 0;
    return QFontMetrics(font()).horizontalAdvance(label_) + 2 * metric::s8 + kTagInsetRight;
}

QRect TagStrip::labelRect() const {
    if (label_.isEmpty()) return {};
    const int w = labelReach() - kTagInsetRight;
    // A line with no color has nothing to hang from, so the tag sits on top.
    const int top = color_.isValid() ? lineHeight() : 0;
    return {width() - kTagInsetRight - w, top, w, kTagHeight};
}

// With no color, the label still shows, quietly.
QColor TagStrip::fill() const { return color_.isValid() ? color_ : uikit::color(Token::ControlFillHover); }

QColor TagStrip::ink() const {
    if (!color_.isValid()) return uikit::color(Token::TextSecondary);
    const qreal luminance = 0.2126 * color_.redF() + 0.7152 * color_.greenF() + 0.0722 * color_.blueF();
    return uikit::color(luminance > kLightInk ? Token::InkOnLight : Token::OnAccent);
}

void TagStrip::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (color_.isValid()) p.fillRect(0, 0, width(), lineHeight(), color_);
    const QRect tag = labelRect();
    if (tag.isEmpty()) return;
    // Square where it meets the line, rounded below.
    p.setPen(Qt::NoPen);
    p.setBrush(fill());
    p.drawRoundedRect(QRectF(tag), kTagRadius, kTagRadius);
    if (color_.isValid()) p.drawRect(QRectF(tag.x(), tag.y(), tag.width(), kTagRadius));
    p.setPen(ink());
    p.setFont(font());
    p.drawText(tag, Qt::AlignCenter, label_);
}
