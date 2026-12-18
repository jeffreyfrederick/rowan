#include "uikit/Motion.h"

#include <QGraphicsOpacityEffect>
#include <QPointer>
#include <QVariantAnimation>
#include <QWidget>

#include "uikit/Theme.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace uikit {

namespace {

int override_ = -1;

constexpr int kPopMs = 180;
constexpr int kPopTravel = 4;  // px the card travels while it fades
const char* const kPopName = "uikitPop";
const char* const kSlideName = "uikitSlide";
// The popover's resting place, kept on the widget so a pop that interrupts another
// starts from where it belongs rather than from mid-flight.
const char* const kRestProperty = "uikitPopRest";
const char* const kSlideAtProperty = "uikitSlideAt";
const char* const kSlideOpenProperty = "uikitSlideOpen";

QVariantAnimation* running(const QWidget* w, const char* name) {
    return w->findChild<QVariantAnimation*>(QLatin1String(name), Qt::FindDirectChildrenOnly);
}

void stop(QWidget* w, const char* name) {
    if (auto* old = running(w, name)) {
        old->stop();
        delete old;
    }
}

void pop(QWidget* w, bool in) {
    stop(w, kPopName);
    if (in) w->setProperty(kRestProperty, w->pos());
    const QPoint rest = w->property(kRestProperty).isValid() ? w->property(kRestProperty).toPoint() : w->pos();
    // On the way out it lets clicks through to what's behind.
    w->setAttribute(Qt::WA_TransparentForMouseEvents, !in);
    if (!motionEnabled()) {
        w->setGraphicsEffect(nullptr);
        w->move(rest);
        if (!in) {
            w->hide();
            w->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        }
        return;
    }
    auto* effect = qobject_cast<QGraphicsOpacityEffect*>(w->graphicsEffect());
    if (!effect) {
        effect = new QGraphicsOpacityEffect(w);
        effect->setOpacity(in ? 0.0 : 1.0);
        w->setGraphicsEffect(effect);
    }
    auto* anim = new QVariantAnimation(w);
    anim->setObjectName(QLatin1String(kPopName));
    anim->setDuration(kPopMs);
    anim->setEasingCurve(in ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    anim->setStartValue(effect->opacity());
    anim->setEndValue(in ? 1.0 : 0.0);
    QPointer<QWidget> guard(w);
    // It comes down from its anchor as it fades in, and goes back up as it fades out.
    const auto place = [guard, rest](qreal t) {
        if (auto* e = qobject_cast<QGraphicsOpacityEffect*>(guard->graphicsEffect())) e->setOpacity(t);
        guard->move(rest - QPoint(0, qRound((1.0 - t) * kPopTravel)));
    };
    QObject::connect(anim, &QVariantAnimation::valueChanged, w, [guard, place](const QVariant& v) {
        if (guard) place(v.toReal());
    });
    QObject::connect(anim, &QVariantAnimation::finished, w, [guard, rest, in] {
        if (!guard) return;
        guard->setGraphicsEffect(nullptr);
        guard->move(rest);
        if (!in) {
            guard->hide();
            guard->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        }
    });
    place(effect->opacity());
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

}  // namespace

bool motionEnabled() {
    if (override_ >= 0) return override_ != 0;
#ifdef Q_OS_WIN
    BOOL on = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) return on != FALSE;
#endif
    return true;
}

void setMotionOverride(int enabled) { override_ = enabled < 0 ? -1 : (enabled ? 1 : 0); }

int motionMs(int ms) { return motionEnabled() ? ms : 0; }

void popIn(QWidget* popover) { pop(popover, true); }

void popOut(QWidget* popover) { pop(popover, false); }

bool isPopping(const QWidget* popover) { return running(popover, kPopName) != nullptr; }

void slidePanel(QWidget* panel, bool open, int full, const std::function<void(int)>& apply,
                const std::function<void()>& done) {
    const bool moving = running(panel, kSlideName) != nullptr;
    const int from = moving ? panel->property(kSlideAtProperty).toInt() : (panel->isHidden() ? 0 : full);
    stop(panel, kSlideName);
    panel->setProperty(kSlideOpenProperty, open);
    const int to = open ? full : 0;
    QPointer<QWidget> guard(panel);
    const auto finish = [guard, open, to, apply, done] {
        if (!guard) return;
        apply(to);
        if (!open) guard->hide();
        guard->setProperty(kSlideOpenProperty, QVariant());
        if (done) done();
    };
    if (!motionEnabled() || from == to) {
        if (open) panel->show();
        finish();
        return;
    }
    if (open) panel->show();
    auto* anim = new QVariantAnimation(panel);
    anim->setObjectName(QLatin1String(kSlideName));
    anim->setDuration(metric::motionPanel);
    anim->setEasingCurve(open ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    anim->setStartValue(from);
    anim->setEndValue(to);
    QObject::connect(anim, &QVariantAnimation::valueChanged, panel, [guard, apply](const QVariant& v) {
        if (!guard) return;
        guard->setProperty(kSlideAtProperty, v.toInt());
        apply(v.toInt());
    });
    QObject::connect(anim, &QVariantAnimation::finished, panel, finish);
    panel->setProperty(kSlideAtProperty, from);
    apply(from);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

bool isSliding(const QWidget* panel) { return running(panel, kSlideName) != nullptr; }

bool isSlidingOpen(const QWidget* panel) {
    const QVariant open = panel->property(kSlideOpenProperty);
    return open.isValid() ? open.toBool() : !panel->isHidden();
}

}  // namespace uikit
