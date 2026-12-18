#include "FloatingPanel.h"

#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QMouseEvent>
#include <QPainter>
#include <QVariantAnimation>

#include "uikit/FramelessWindow.h"
#include "uikit/Motion.h"
#include "uikit/SlidePanel.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr qreal kTopFraction = 0.16;  // the card sits a little above center, like Spotlight

// Under the host's title bar, whatever its height.
int titleBarBottom(const QWidget* host) {
    auto* window = qobject_cast<const uikit::FramelessWindow*>(host);
    return window ? window->titleBarBottom() : metric::titleBarHeight;
}

}  // namespace

FloatingPanel::FloatingPanel(QWidget* host) : QWidget(host), card_(new QWidget(this)), fade_(new QVariantAnimation(this)) {
    hide();
    fade_->setDuration(metric::motionHover);
    fade_->setEasingCurve(QEasingCurve::OutCubic);
    connect(fade_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        if (auto* effect = qobject_cast<QGraphicsOpacityEffect*>(graphicsEffect())) effect->setOpacity(v.toReal());
    });
    connect(fade_, &QVariantAnimation::finished, this, [this] { setGraphicsEffect(nullptr); });
    host->installEventFilter(this);
    // Clicking the title bar or switching windows dismisses it, as a popover would.
    // Its own menus and pop-ups, and a sheet asking something on its behalf, don't.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (!open_ || (now && isAncestorOf(now)) || QApplication::activePopupWidget()) return;
        if (uikit::SlidePanel::topOpen(window())) return;
        if (QGuiApplication::mouseButtons() != Qt::NoButton) closedByPress_.start();
        hidePanel();
    });
}

void FloatingPanel::setFocusTarget(QWidget* target) {
    card_->setFocusPolicy(target ? Qt::ClickFocus : Qt::NoFocus);
    card_->setFocusProxy(target);
}

bool FloatingPanel::takeClosedByPress() {
    // A click is a press and its release, well inside a second.
    const bool pressed = closedByPress_.isValid() && closedByPress_.elapsed() < 1000;
    closedByPress_.invalidate();
    return pressed;
}

void FloatingPanel::showPanel() {
    if (!open_) returnFocus_ = QApplication::focusWidget();
    open_ = true;
    place();
    show();
    raise();
    fade_->stop();
    if (!uikit::motionEnabled()) {
        setGraphicsEffect(nullptr);
        return;
    }
    auto* effect = new QGraphicsOpacityEffect(this);
    effect->setOpacity(0);
    setGraphicsEffect(effect);
    fade_->setStartValue(0.0);
    fade_->setEndValue(1.0);
    fade_->start();
}

void FloatingPanel::hidePanel() {
    if (!open_) return;
    open_ = false;
    fade_->stop();
    setGraphicsEffect(nullptr);
    hide();
    if (returnFocus_ && returnFocus_->isVisible()) returnFocus_->setFocus();
    returnFocus_ = nullptr;
    emit closed();
}

int FloatingPanel::cardHeight() const { return card_->sizeHint().height(); }

QRect FloatingPanel::cardRect() const {
    const QWidget* host = parentWidget();
    const int bar = titleBarBottom(host);
    const int width = qMin(metric::paletteWidth, host->width() - 2 * metric::s24);
    const int height = cardHeight();
    const int top = qMax(metric::s12, int(host->height() * kTopFraction) - bar);
    return {(host->width() - width) / 2, top, width, height};
}

// Covers everything below the title bar, which stays live as it does for sheets.
void FloatingPanel::place() {
    const QRect host = parentWidget()->rect();
    setGeometry(host.adjusted(0, titleBarBottom(parentWidget()), 0, 0));
    card_->setGeometry(cardRect());
    update();
}

bool FloatingPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize && open_) place();
    return QWidget::eventFilter(watched, event);
}

void FloatingPanel::mousePressEvent(QMouseEvent* event) {
    if (!cardRect().contains(event->position().toPoint())) hidePanel();
}

void FloatingPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(cardRect()).adjusted(0.5, 0.5, -0.5, -0.5);
    uikit::paintSoftShadow(&p, body, metric::radiusPopover);
    p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
    p.setBrush(uikit::color(Token::BgElevated));
    p.drawRoundedRect(body, metric::radiusPopover, metric::radiusPopover);
}
