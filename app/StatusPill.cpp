#include "StatusPill.h"

#include <QEvent>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include "uikit/Icons.h"
#include "uikit/Spinner.h"
#include "uikit/Style.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kPreferredWidth = 440;
constexpr int kMaxWidth = 720;  // a long note widens the pill this far, room allowing
constexpr int kMinWidth = 180;
constexpr int kNameMin = 64;  // what the name keeps beside a long note
constexpr int kDotSize = 8;
constexpr qreal kTintAlpha = 0.16;
const QString kSeparator = QStringLiteral("  ·  ");

}  // namespace

StatusPill::StatusPill(QWidget* parent) : QWidget(parent), spinner_(new uikit::Spinner(this)) {
    setObjectName(QStringLiteral("StatusPill"));
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFixedHeight(metric::controlHeight);
    setFont(uikit::font(uikit::FontRole::Ui));
    setAttribute(Qt::WA_Hover);
    spinner_->hide();
    setAccessibleName(tr("Connection status"));
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, qOverload<>(&QWidget::update));
}

// Wider than usual while a long message shows, so it reads whole where there's room.
QSize StatusPill::sizeHint() const {
    const int wanted = leftStart() + kNameMin + metric::s8 + stateWidth() + metric::s8;
    return {qBound(kPreferredWidth, wanted, kMaxWidth), metric::controlHeight};
}

int StatusPill::leftStart() const {
    return metric::s12 + (uikit::Theme::instance().tagColor(tag_).isValid() ? kDotSize + metric::s8 : 0);
}

// The right side's full width: the spinner, the state text, the badge and the lock.
int StatusPill::stateWidth() const {
    const QFontMetrics fm(font());
    int w = 0;
    if (!securityIcon_.isEmpty()) w += metric::iconSmall + metric::s8;
    const bool showText = !stateText_.isEmpty() && (state_ != State::Good || noted_);
    if (showText) w += fm.horizontalAdvance(stateText_) + metric::s8;
    if (!badge_.isEmpty()) w += fm.horizontalAdvance(badge_) + metric::s12;
    if (busy_) w += metric::icon + metric::s8;
    return w;
}

// The state text as drawn: elided only when even the widened pill is short of room.
QString StatusPill::shownState() const {
    if (stateText_.isEmpty() || (state_ == State::Good && !noted_)) return {};
    const QFontMetrics fm(font());
    int rx = stateRect().x() + (busy_ ? metric::icon + metric::s8 : 0);
    if (!badge_.isEmpty()) rx += fm.horizontalAdvance(badge_) + metric::s8 + metric::s4;
    const int tw = qMax(0, width() - metric::s8 - rx - (securityIcon_.isEmpty() ? 0 : metric::iconSmall + metric::s8));
    return fm.elidedText(stateText_, Qt::ElideRight, tw);
}
QSize StatusPill::minimumSizeHint() const { return {kMinWidth, metric::controlHeight}; }

void StatusPill::setConnection(const QString& name, const QString& database, const QString& tag) {
    name_ = name;
    database_ = database;
    tag_ = tag;
    updateDescription();
    update();
}

// What a screen reader hears: the connection, and its lock's state with the reason.
void StatusPill::updateDescription() {
    setAccessibleDescription(securityTip_.isEmpty() ? title()
                                                    : title() + QStringLiteral(". ") + QString(securityTip_).replace(QLatin1Char('\n'), QStringLiteral(". ")));
}

void StatusPill::setDetail(const QString& detail) {
    detail_ = detail;
    updateDescription();
    update();
}

void StatusPill::setBadge(const QString& badge) {
    badge_ = badge;
    updateGeometry();
    update();
}

void StatusPill::setState(const QString& text, State state, bool noted) {
    noted_ = noted;
    stateText_ = text;
    state_ = state;
    updateGeometry();  // a long note may widen it
    update();
}

void StatusPill::setBusy(bool busy) {
    busy_ = busy;
    spinner_->setVisible(busy);
    updateGeometry();
    place();
    update();
}

void StatusPill::setSecurity(const QString& icon, Token token, const QString& toolTip) {
    securityIcon_ = icon;
    securityToken_ = token;
    securityTip_ = toolTip;
    updateDescription();
    update();
}

QString StatusPill::title() const {
    QStringList parts{name_};
    // A connection named after its database would read "app · app".
    if (!database_.isEmpty() && database_ != name_) parts.append(database_);
    if (!detail_.isEmpty()) parts.append(detail_);
    return parts.join(kSeparator);
}

QStringList StatusPill::shownParts(int available) const {
    QStringList parts{name_};
    if (!database_.isEmpty() && database_ != name_) parts.append(database_);
    if (!detail_.isEmpty()) parts.append(detail_);
    const QFontMetrics fm(font());
    const QFontMetrics strongFm(uikit::font(uikit::FontRole::UiMedium));
    const auto widthOf = [&](const QStringList& p) {
        return strongFm.horizontalAdvance(p.first()) + (p.size() > 1 ? fm.horizontalAdvance(kSeparator + p.mid(1).join(kSeparator)) : 0);
    };
    while (parts.size() > 1 && widthOf(parts) > available) parts.removeLast();
    if (strongFm.horizontalAdvance(parts.first()) > available)
        parts.first() = strongFm.elidedText(parts.first(), Qt::ElideRight, available);
    return parts;
}

QStringList StatusPill::shownParts() const {
    const QRect right = stateRect();
    int x = metric::s12;
    if (uikit::Theme::instance().tagColor(tag_).isValid()) x += kDotSize + metric::s8;
    return shownParts(qMax(0, right.x() - x - metric::s8));
}

// The right side: the spinner, the state text and the lock, right to left.
// A message takes what it needs; the name keeps a little, and the database and
// detail give way first. A passing note may take the name's place for its moment.
QRect StatusPill::stateRect() const {
    const int name = noted_ ? 0 : kNameMin;
    const int w = qMax(0, qMin(stateWidth(), width() - leftStart() - name - 2 * metric::s8));
    return {width() - metric::s8 - w, 0, w, height()};
}

// The spinner's box is a toolbar button's size; its ring is icon-sized in the middle.
void StatusPill::place() {
    const QRect right = stateRect();
    const QSize box = spinner_->size();
    spinner_->move(right.x() - (box.width() - metric::icon) / 2, (height() - box.height()) / 2);
}

void StatusPill::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    place();
}

void StatusPill::paintEvent(QPaintEvent*) {
    place();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor tag = uikit::Theme::instance().tagColor(tag_);
    QColor fill = uikit::color(Token::ControlFill);
    p.setPen(QPen(uikit::color(Token::ControlBorder), metric::hairline));
    p.setBrush(fill);
    const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.drawRoundedRect(body, metric::radiusControl, metric::radiusControl);
    if (tag.isValid()) {
        QColor tint = tag;
        tint.setAlphaF(kTintAlpha);
        p.setPen(Qt::NoPen);
        p.setBrush(tint);
        p.drawRoundedRect(body, metric::radiusControl, metric::radiusControl);
    }
    if (hovered_) {
        p.setPen(Qt::NoPen);
        p.setBrush(uikit::color(Token::HoverTint));
        p.drawRoundedRect(body, metric::radiusControl, metric::radiusControl);
    }
    if (uikit::hasKeyboardFocus(this)) {
        const qreal in = metric::focusRingWidth / 2.0;
        p.setPen(QPen(uikit::color(Token::Accent), metric::focusRingWidth));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(in, in, -in, -in), metric::radiusControl, metric::radiusControl);
    }

    const QRect right = stateRect();
    int x = metric::s12;
    if (tag.isValid()) {
        p.setPen(Qt::NoPen);
        p.setBrush(tag);
        p.drawEllipse(QRectF(x, (height() - kDotSize) / 2.0, kDotSize, kDotSize));
        x += kDotSize + metric::s8;
    }

    // The name in medium weight, the rest secondary. Short of room, the detail goes
    // first, then the database, each whole; only the name itself ever elides.
    const QFontMetrics fm(font());
    const int available = qMax(0, right.x() - x - metric::s8);
    const QStringList shown = shownParts(available);
    const QFont strong = uikit::font(uikit::FontRole::UiMedium);
    const QFontMetrics strongFm(strong);
    const QString name = shown.value(0);
    p.setFont(strong);
    p.setPen(uikit::color(Token::TextPrimary));
    p.drawText(QRect(x, 0, available, height()), Qt::AlignVCenter | Qt::AlignLeft, name);
    const int used = strongFm.horizontalAdvance(name);
    if (shown.size() > 1) {
        p.setFont(font());
        p.setPen(uikit::color(Token::TextSecondary));
        p.drawText(QRect(x + used, 0, available - used, height()), Qt::AlignVCenter | Qt::AlignLeft,
                   kSeparator + shown.mid(1).join(kSeparator));
    }

    int rx = right.x() + (busy_ ? metric::icon + metric::s8 : 0);
    p.setFont(font());
    if (!badge_.isEmpty()) {
        const int bw = fm.horizontalAdvance(badge_) + metric::s8;
        const QRect badge(rx, (height() - fm.height()) / 2 - 1, bw, fm.height() + 2);
        p.setPen(Qt::NoPen);
        p.setBrush(uikit::color(Token::HoverTint));
        p.drawRoundedRect(badge, metric::radiusControl - 2, metric::radiusControl - 2);
        p.setPen(uikit::color(Token::TextSecondary));
        p.drawText(badge, Qt::AlignCenter, badge_);
        rx += bw + metric::s4;
    }
    if (!stateText_.isEmpty() && (state_ != State::Good || noted_)) {
        const Token ink = state_ == State::Bad ? Token::DangerText : state_ == State::Warning ? Token::WarningText
                                                                                         : Token::TextSecondary;
        p.setPen(uikit::color(ink));
        const int tw = qMax(0, width() - metric::s8 - rx - (securityIcon_.isEmpty() ? 0 : metric::iconSmall + metric::s8));
        p.drawText(QRect(rx, 0, tw, height()), Qt::AlignVCenter | Qt::AlignLeft, shownState());
    }
    if (!securityIcon_.isEmpty()) {
        const QPixmap lock = uikit::icons::pixmap(securityIcon_, metric::iconSmall, uikit::color(securityToken_),
                                                  devicePixelRatioF());
        p.drawPixmap(width() - metric::s12 - metric::iconSmall, (height() - metric::iconSmall) / 2, lock);
    }
}

void StatusPill::enterEvent(QEnterEvent*) {
    hovered_ = true;
    update();
}

void StatusPill::leaveEvent(QEvent*) {
    hovered_ = false;
    update();
}

void StatusPill::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint())) emit clicked();
}

void StatusPill::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        emit clicked();
    else
        QWidget::keyPressEvent(event);
}

void StatusPill::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    update();
}

void StatusPill::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

// The lock explains itself; the rest of the pill shows the full line.
bool StatusPill::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const bool overLock = !securityIcon_.isEmpty() && help->pos().x() >= width() - metric::s12 - metric::iconSmall - metric::s4;
        QString tip = overLock ? securityTip_ : title();
        if (!overLock && !stateText_.isEmpty()) tip += QLatin1Char('\n') + stateText_;
        QToolTip::showText(help->globalPos(), tip, this);
        return true;
    }
    return QWidget::event(event);
}
