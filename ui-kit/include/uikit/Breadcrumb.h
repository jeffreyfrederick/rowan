#pragma once

#include <QList>
#include <QRect>
#include <QStringList>
#include <QWidget>

namespace uikit {

// A path of segments. Linked ones take a click; the rest of the strip stays a
// window drag surface (see TitleBar::isCaption).
class Breadcrumb : public QWidget {
    Q_OBJECT
public:
    explicit Breadcrumb(QWidget* parent = nullptr);

    // links[i] marks segment i clickable; missing entries mean not.
    void setParts(const QStringList& parts, const QList<bool>& links = {});
    QStringList parts() const { return parts_; }
    void setAvailableWidth(int width);  // a long path gives way, never what sits beside it
    int fullWidth() const;              // the whole path, nothing folded
    int linkAt(const QPoint& pos) const;  // -1 when not over a link
    QRect segmentRect(int index) const;   // for tests and accessibility

signals:
    void clicked(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void relayout();
    void setHovered(int index);

    QStringList parts_;
    QList<bool> links_;
    QStringList shown_;  // after eliding
    QList<QRect> rects_;
    int available_ = -1;
    int hovered_ = -1;
    int pressed_ = -1;
};

}  // namespace uikit
