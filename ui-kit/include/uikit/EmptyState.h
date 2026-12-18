#pragma once

#include <QWidget>

class QLabel;

namespace uikit {

// One icon and one line of guidance, centered.
class EmptyState : public QWidget {
    Q_OBJECT
public:
    EmptyState(const QString& iconName, const QString& text, QWidget* parent = nullptr);

    void setIcon(const QString& iconName);
    void setText(const QString& text);
    QString iconName() const { return iconName_; }

protected:
    void changeEvent(QEvent* event) override;

private:
    void refreshIcon();

    QString iconName_;
    QLabel* icon_;
    QLabel* text_;
};

}  // namespace uikit
