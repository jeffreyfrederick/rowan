#pragma once

#include <QList>
#include <QString>
#include <QWidget>

namespace uikit {

// Buttons that share one rounded body, split by hairlines: Discard | Preview | Commit.
// Each segment is text or an icon; a segment can be the primary one (accent fill)
// or a toggle that stays lit while checked. Each segment is a Tab stop; Space or
// Enter presses the one with focus.
class JoinedButtons : public QWidget {
    Q_OBJECT
public:
    struct Segment {
        QString text;      // shown when there's no icon
        QString icon;      // Lucide name, or empty
        QString toolTip;
        bool primary = false;
        bool checkable = false;
    };

    explicit JoinedButtons(const QList<Segment>& segments, QWidget* parent = nullptr);

    int count() const { return int(segments_.size()); }
    bool isChecked(int index) const;
    void setChecked(int index, bool checked);
    void setToolTipAt(int index, const QString& tip);
    QRect segmentRect(int index) const;
    // Presses the segment as a click would.
    void click(int index);
    // The segment that has the keyboard's focus while the control does.
    int focusedSegment() const { return focused_; }

    QSize sizeHint() const override;

signals:
    void clicked(int index);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    bool focusNextPrevChild(bool next) override;

private:
    int segmentWidth(int index) const;
    int indexAt(const QPoint& pos) const;

    QList<Segment> segments_;
    QList<bool> checked_;
    int hovered_ = -1;
    int pressed_ = -1;
    int focused_ = 0;
};

}  // namespace uikit
