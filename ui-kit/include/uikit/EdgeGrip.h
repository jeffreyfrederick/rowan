#pragma once

#include <QPointer>
#include <QWidget>

#include <functional>

namespace uikit {

// An invisible strip over the inner edge of a side panel: drag it to make the
// panel wider or narrower, between a minimum and a maximum, as a Finder or Mail
// sidebar resizes. It sits over the hairline, half on each side, so it's easy to hit.
class EdgeGrip : public QWidget {
    Q_OBJECT
public:
    // edge is the side of target that moves: Qt::RightEdge for a left sidebar.
    // apply sets the width; by default it fixes target's width.
    EdgeGrip(QWidget* target, Qt::Edge edge, int minimum, int maximum, std::function<void(int)> apply = {});

    int minimumWidth() const { return minimum_; }
    int maximumWidth() const { return maximum_; }
    // Clamped to the range, then applied, as a drag would.
    void setWidth(int width);
    static constexpr int kThickness = 6;

signals:
    void finished(int width);  // released: the width to keep

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void follow();

    QPointer<QWidget> target_;
    Qt::Edge edge_;
    int minimum_;
    int maximum_;
    std::function<void(int)> apply_;
    int pressX_ = 0;
    int startWidth_ = 0;
    int applied_ = 0;  // the width last set
    bool dragging_ = false;
};

}  // namespace uikit
