#pragma once

#include <QStringList>
#include <QWidget>

class QVariantAnimation;

namespace uikit {

// Data | Structure | Query switcher. The selection pill slides between segments.
class SegmentedControl : public QWidget {
    Q_OBJECT
public:
    explicit SegmentedControl(const QStringList& items, QWidget* parent = nullptr);

    int currentIndex() const { return current_; }
    QString currentText() const { return items_.value(current_); }
    QStringList items() const { return items_; }
    void setCurrentIndex(int index);
    // New segments; the first is picked.
    void setItems(const QStringList& items);
    // Each segment as wide as its own label, not all as wide as the widest.
    void setFitToLabels(bool fit);
    // Room either side of each label; less when the bar it sits in is narrow.
    void setLabelPadding(int padding);
    int labelPadding() const { return padding_; }

    QSize sizeHint() const override;

signals:
    void currentChanged(int index);
    void activated(int index);  // clicked, even when already current

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    // The ring shows for focus that came by keyboard, as on macOS, not focus that
    // landed here because something else went away.
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    qreal segmentWidth() const;
    QList<qreal> edges() const;          // each segment's left, then the last one's right
    QRectF segmentRect(qreal at) const;  // at may fall between two, while the pill slides
    bool fit_ = false;
    int padding_ = 12;
    int indexAt(const QPoint& pos) const;

    QStringList items_;
    QVariantAnimation* slide_;
    int current_ = 0;
    int hovered_ = -1;
    qreal pillX_ = 0;
};

}  // namespace uikit
