#pragma once

#include <QWidget>

namespace uikit {

// Green, yellow and red window controls. Glyphs show while the cluster is hovered.
class WindowDots : public QWidget {
    Q_OBJECT
public:
    explicit WindowDots(QWidget* parent = nullptr);

    // In this widget's coordinates, padded so the dot is easy to hit.
    QRect maximizeRect() const;
    QRect closeRect() const;
    // Set by the frame while the OS owns the cursor over the max dot.
    void setMaximizeHovered(bool hovered);
    // Set by the frame while the OS owns the cursor over the close dot: maximized, it
    // reaches the screen corner.
    void setCloseHovered(bool hovered);

    QSize sizeHint() const override;

signals:
    void minimizeRequested();
    void maximizeRequested();
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    enum Dot { None = -1, Minimize, Maximize, Close, DotCount };

    QRectF dotRect(int dot) const;
    QRect hitRect(int dot) const;
    Dot dotAt(const QPoint& pos) const;
    void setHovered(Dot dot);

    Dot hovered_ = None;
    Dot pressed_ = None;
    bool inside_ = false;
    bool maximizeHovered_ = false;
    bool closeHovered_ = false;
};

}  // namespace uikit
