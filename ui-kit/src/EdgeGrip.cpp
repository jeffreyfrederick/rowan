#include "uikit/EdgeGrip.h"

#include <QEvent>
#include <QMouseEvent>

#include "uikit/SlidePanel.h"

namespace uikit {

EdgeGrip::EdgeGrip(QWidget* target, Qt::Edge edge, int minimum, int maximum, std::function<void(int)> apply)
    : QWidget(target->parentWidget()), target_(target), edge_(edge), minimum_(minimum), maximum_(maximum),
      apply_(apply ? std::move(apply) : [target](int width) { target->setFixedWidth(width); }) {
    setObjectName(QStringLiteral("EdgeGrip"));
    setCursor(Qt::SplitHCursor);
    setAttribute(Qt::WA_NoSystemBackground);
    target->installEventFilter(this);
    follow();
}

void EdgeGrip::setWidth(int width) {
    if (!target_) return;
    applied_ = qBound(minimum_, width, maximum_);
    apply_(applied_);
}

void EdgeGrip::follow() {
    if (!target_ || !parentWidget()) return;
    const QRect at = target_->geometry();
    // A panel sliding shut, or hidden, has nothing to drag.
    const bool live = target_->isVisible() && at.width() >= minimum_;
    setVisible(live);
    if (!live) return;
    const int x = edge_ == Qt::RightEdge ? at.right() + 1 - kThickness / 2 : at.left() - kThickness / 2;
    setGeometry(x, at.top(), kThickness, at.height());
    // Over the panel and its neighbor, but never over a sheet.
    raise();
    for (QObject* sibling : parentWidget()->children())
        if (auto* panel = qobject_cast<SlidePanel*>(sibling); panel && panel->isVisible()) stackUnder(panel);
}

bool EdgeGrip::eventFilter(QObject* watched, QEvent* event) {
    if (watched == target_) {
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide: follow(); break;
        default: break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void EdgeGrip::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !target_) return QWidget::mousePressEvent(event);
    dragging_ = true;
    pressX_ = qRound(event->globalPosition().x());
    startWidth_ = applied_ > 0 ? applied_ : target_->width();
}

void EdgeGrip::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return QWidget::mouseMoveEvent(event);
    const int moved = qRound(event->globalPosition().x()) - pressX_;
    setWidth(startWidth_ + (edge_ == Qt::RightEdge ? moved : -moved));
}

void EdgeGrip::mouseReleaseEvent(QMouseEvent* event) {
    if (!dragging_) return QWidget::mouseReleaseEvent(event);
    dragging_ = false;
    // What was asked for: a panel still easing open reads narrower for a moment.
    if (target_) emit finished(applied_ > 0 ? applied_ : target_->width());
}

}  // namespace uikit
