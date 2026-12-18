#pragma once

#include <QColor>
#include <QWidget>

// The connection's color as a line under the title bar, with its label in a tag
// that hangs from the line's right end. Clicks pass through to what's below.
class TagStrip : public QWidget {
    Q_OBJECT
public:
    explicit TagStrip(QWidget* parent = nullptr);

    void setTag(const QColor& color, const QString& label);
    QColor color() const { return color_; }
    QString label() const { return label_; }
    bool hasTag() const { return color_.isValid() || !label_.isEmpty(); }

    // Where the label sits, in this widget; empty without one.
    QRect labelRect() const;
    // How much of the right edge the label takes, inset included; 0 without one.
    int labelReach() const;
    static int lineHeight();
    // The line plus the tag below it, so the host can size this widget.
    int fullHeight() const;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QColor fill() const;
    QColor ink() const;

    QColor color_;
    QString label_;
};
