#pragma once

#include <QColor>
#include <QList>
#include <QWidget>

namespace uikit {

// A row of round color choices, like macOS's accent picker. An invalid color is
// "none" and draws as a ring with a slash. Arrow keys move the choice.
class ColorSwatches : public QWidget {
    Q_OBJECT
public:
    struct Choice {
        QColor color;  // invalid: none
        QString name;  // for tooltips and screen readers
    };

    explicit ColorSwatches(QWidget* parent = nullptr);

    void setChoices(const QList<Choice>& choices);
    int count() const { return int(choices_.size()); }
    int currentIndex() const { return current_; }
    void setCurrentIndex(int index);
    QRect swatchRect(int index) const;
    QSize sizeHint() const override;

signals:
    void currentChanged(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool event(QEvent* event) override;

private:
    int indexAt(const QPoint& pos) const;
    void choose(int index);

    QList<Choice> choices_;
    int current_ = -1;
    int hovered_ = -1;
};

}  // namespace uikit
