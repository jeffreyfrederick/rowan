#pragma once

#include <QColor>
#include <QWidget>

#include "uikit/Theme.h"

namespace uikit {
class Spinner;
}

// The toolbar's center: which connection and database this workspace is on, what
// it's doing, and how the link is secured. Tinted by the connection's color.
// Clicking it, or Space or Enter with focus, opens the connection's menu.
class StatusPill : public QWidget {
    Q_OBJECT
public:
    enum class State { Idle, Good, Warning, Bad };

    explicit StatusPill(QWidget* parent = nullptr);

    void setConnection(const QString& name, const QString& database, const QString& tag);
    void setDetail(const QString& detail);  // what's open, like a table
    void setBadge(const QString& badge);    // "Read-only"
    // Quiet when all is well: Good shows nothing on the right, unless noted (a passing
    // "Committed" or "Exported"), which shows quietly until the next state.
    void setState(const QString& text, State state, bool noted = false);
    void setBusy(bool busy);
    // The lock: its icon, color and what it says, which its tooltip and the
    // accessible description both carry.
    void setSecurity(const QString& icon, uikit::Token token, const QString& toolTip);

    QString title() const;  // the left part, as one line
    // What fits now: the name, then the database and detail while they fit whole.
    QStringList shownParts() const;
    QString stateText() const { return stateText_; }
    QString shownState() const;  // as drawn, elided when there's no room
    State state() const { return state_; }
    bool isNoted() const { return noted_; }
    bool isBusy() const { return busy_; }
    QString securityIcon() const { return securityIcon_; }
    QString securityTip() const { return securityTip_; }
    QString tag() const { return tag_; }
    QString badge() const { return badge_; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    bool event(QEvent* event) override;

private:
    void updateDescription();
    QStringList shownParts(int available) const;
    QRect stateRect() const;
    int stateWidth() const;
    int leftStart() const;
    void place();

    QString name_;
    QString database_;
    QString tag_;
    QString detail_;
    QString badge_;
    QString stateText_;
    State state_ = State::Idle;
    bool busy_ = false;
    bool noted_ = false;
    bool hovered_ = false;
    QString securityIcon_;
    uikit::Token securityToken_ = uikit::Token::TextSecondary;
    QString securityTip_;
    uikit::Spinner* spinner_;
};
