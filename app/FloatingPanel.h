#pragma once

#include <QElapsedTimer>
#include <QPointer>
#include <QWidget>

class QVariantAnimation;

// The floating 560 px card Open Anything and the database list share: it sits a
// little above center, under the title bar, fades in, and closes on Esc, a click
// outside or a switch to another window. Subclasses lay out into card().
class FloatingPanel : public QWidget {
    Q_OBJECT
public:
    explicit FloatingPanel(QWidget* host);

    QWidget* card() const { return card_; }
    // Where a click on the card's rows and gaps puts focus, so the click stays in
    // the panel instead of reaching the window behind and closing it.
    void setFocusTarget(QWidget* target);
    bool isOpen() const { return open_; }
    // True once after a mouse press outside closed it, so the button that was
    // pressed toggles it shut instead of opening it again on release.
    bool takeClosedByPress();

signals:
    void closed();

protected:
    // Shows it and remembers where focus was, to give it back on close.
    void showPanel();
    void hidePanel();
    // Fits the card to its content again.
    void place();
    virtual int cardHeight() const;
    QRect cardRect() const;

    bool eventFilter(QObject* watched, QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    QWidget* card_;
    QVariantAnimation* fade_;
    QPointer<QWidget> returnFocus_;
    bool open_ = false;
    QElapsedTimer closedByPress_;
};
