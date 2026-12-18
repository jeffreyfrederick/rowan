#pragma once

#include <QWidget>

#include "uikit/Theme.h"

class QLabel;

namespace uikit {

// Slim footer: live info on the left, state text and a dot on the right.
class StatusBar : public QWidget {
    Q_OBJECT
public:
    enum class State { Idle, Good, Warning, Bad };

    explicit StatusBar(QWidget* parent = nullptr);

    // Leads the bar in semibold, e.g. the connection name.
    void setTitle(const QString& text);
    void setInfo(const QString& text);
    void setState(const QString& text, State state);
    // A small icon before the state text, e.g. the connection's lock. Empty hides it.
    void setStateIcon(const QString& icon, Token token = Token::TextSecondary, const QString& toolTip = {});
    QLabel* stateIcon() const { return stateIcon_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void paintStateIcon();

    QLabel* title_;
    QLabel* info_;
    QLabel* stateIcon_;
    QString iconName_;
    Token iconToken_ = Token::TextSecondary;
    QLabel* stateText_;
    QWidget* dot_;
    State state_ = State::Idle;
};

}  // namespace uikit
