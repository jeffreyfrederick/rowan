#pragma once

#include <QAbstractButton>
#include <QString>

class QVariantAnimation;

namespace uikit {

// Outline toolbar button; hover and press are eased color changes.
class IconButton : public QAbstractButton {
    Q_OBJECT
public:
    explicit IconButton(const QString& iconName, const QString& tip, QWidget* parent = nullptr);

    QSize sizeHint() const override;
    // For small inline buttons, like a tab's close control.
    void setCompact(int size, int glyph);
    // Swaps the glyph and its tip, for a button that turns into Stop and back.
    void setIcon(const QString& iconName, const QString& tip);

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    // The ring shows for focus that came by keyboard, as on macOS, not focus that
    // landed here because something else went away.
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    void fadeTo(qreal value);

    QString iconName_;
    QVariantAnimation* fade_;
    qreal hover_ = 0;
    int glyph_;
};

// Thin vertical divider between toolbar groups.
class ToolSeparator : public QWidget {
    Q_OBJECT
public:
    explicit ToolSeparator(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
};

}  // namespace uikit
