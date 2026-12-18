#pragma once

#include <functional>

#include <QApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QWidget>

// A form in a popup menu, like a table's settings in the diagram: Tab and Shift+Tab go
// round its controls, and a click on a label or between them stays in it. The menu
// would take Tab for moving between its items, and a click as choosing one, closing.
namespace menuform {

class Keys : public QObject {
public:
    explicit Keys(QWidget* form) : QObject(form), form_(form) {}

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() != QEvent::KeyPress) return false;
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() != Qt::Key_Tab && key->key() != Qt::Key_Backtab) return false;
        if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) return false;
        // The form's controls that take Tab, in focus order, as they are now.
        QList<QWidget*> chain;
        constexpr int kMaxSteps = 1000;  // the window's whole chain, at most
        int steps = 0;
        for (QWidget* w = form_->nextInFocusChain(); w && w != form_ && steps < kMaxSteps; w = w->nextInFocusChain(), ++steps)
            if (form_->isAncestorOf(w) && (w->focusPolicy() & Qt::TabFocus) && w->isEnabled() && w->isVisibleTo(form_) &&
                !chain.contains(w))
                chain.append(w);
        if (chain.isEmpty()) return true;
        const QWidget* now = QApplication::focusWidget();
        qsizetype at = -1;
        for (qsizetype i = 0; i < chain.size(); ++i)
            if (chain[i] == now || chain[i]->isAncestorOf(now)) at = i;
        const bool back = key->key() == Qt::Key_Backtab;
        QWidget* next = at < 0 ? chain.first() : chain[(at + (back ? -1 : 1) + chain.size()) % chain.size()];
        next->setFocus(back ? Qt::BacktabFocusReason : Qt::TabFocusReason);
        if (auto* edit = qobject_cast<QLineEdit*>(next)) edit->selectAll();
        return true;
    }

private:
    QWidget* form_;
};

// Call once the form's controls are made.
inline void keepIn(QWidget* form) {
    form->setAttribute(Qt::WA_NoMousePropagation);
    auto* keys = new Keys(form);
    for (QWidget* w : form->findChildren<QWidget*>()) w->installEventFilter(keys);
}

// Esc anywhere in the form, or on the menu around it: escaped runs before the menu
// closes, so what closing would apply can be left undone, as Cancel does.
class Escape : public QObject {
public:
    Escape(QWidget* form, std::function<void()> escaped) : QObject(form), escaped_(std::move(escaped)) {}

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape && escaped_)
            escaped_();
        return false;  // the menu still closes
    }

private:
    std::function<void()> escaped_;
};

inline void onEscape(QWidget* form, std::function<void()> escaped) {
    auto* escape = new Escape(form, std::move(escaped));
    form->installEventFilter(escape);
    for (QWidget* w : form->findChildren<QWidget*>()) w->installEventFilter(escape);
    if (QWidget* menu = form->parentWidget()) menu->installEventFilter(escape);
}

}  // namespace menuform
