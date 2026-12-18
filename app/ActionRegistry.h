#pragma once

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

class QAction;
class QKeyEvent;
class QWidget;

// Every command in a window, in one place: menus, the toolbar, Open Anything and
// the Shortcuts list all read from here, and the keymap can rebind any of them.
//
// One key can mean different things in different places (Ctrl+I adds a row in a
// table and formats in an editor). Each key gets one window shortcut that hands
// the press to whichever action's context is live, so Qt never sees two shortcuts
// for the same key. Scoped actions instead live on the widgets attached to their
// context, for keys like Space that must reach buttons everywhere else.
class ActionRegistry : public QObject {
    Q_OBJECT
public:
    enum class Context { Window, TableTab, QueryTab, Grid, Editor, Sidebar, Filters };

    struct Spec {
        QString id;        // stable, for the keymap: "edit.commit"
        QString title;     // as menus show it: "Commit"
        QString area;      // menu and Shortcuts group: "Edit"
        QList<QKeySequence> keys;
        Context context = Context::Window;
        bool scoped = false;  // only on widgets attached to the context
        bool passive = false; // the widget handles the key itself; shown, never dispatched
        std::function<void()> run;
    };

    explicit ActionRegistry(QWidget* window);

    QAction* add(const Spec& spec);
    QAction* action(const QString& id) const;
    QList<QAction*> actions() const { return order_; }
    Context contextOf(const QString& id) const;
    QList<QKeySequence> defaultKeys(const QString& id) const;

    // The host says which contexts are live right now.
    void setProbe(std::function<bool(Context)> probe) { probe_ = std::move(probe); }
    // Scoped actions of this context also work on this widget and its children.
    void attach(Context context, QWidget* widget);

    // Keys from the keymap, or the defaults. Call after adding everything; every
    // window's registry applies it again whenever the keymap changes.
    void applyKeymap();
    static QString keymapKey(const QString& id);

    // Settings > Keymap. An empty list is Not Set; reset goes back to the default.
    // Saved at once, and every open window takes it.
    static void setKeys(const QString& id, const QList<QKeySequence>& keys);
    static void resetKeys(const QString& id);
    static void restoreDefaults();
    static bool isCustomized(const QString& id);
    // The keys an action has now, for code that handles its own key (the editor's Run).
    static QList<QKeySequence> currentKeys(const QString& id, const QList<QKeySequence>& defaults);
    // Ctrl+Enter and the keypad's Ctrl+Enter are one key to people.
    static QKeySequence normalized(const QKeySequence& key);
    // Fires after any change, for windows and anything showing keys.
    static QObject* keymapNotifier();

    // Whether a window shortcut has this key, and running it as if pressed in the window.
    bool hasKey(const QKeySequence& key) const;
    void runKey(const QKeySequence& key);

    // AltGr arrives as Ctrl+Alt. True when this Ctrl+Alt key types a character on the
    // active keyboard layout ({ or @ on German), so a text field should take it; false
    // on layouts without AltGr, where Ctrl+Alt+C is a shortcut.
    static bool typesAltGrCharacter(const QKeyEvent* key);
    // Tests stand in for the layout: the probe says whether the key types with AltGr.
    static void setAltGrProbe(std::function<bool(const QKeyEvent*)> probe);
    // The layout's own answer: does Ctrl+Alt (plus Shift, when shift) on this key type
    // a character? Uses the virtual key when known, else where the layout puts ch.
    static bool layoutTypesWithAltGr(quintptr layout, quint32 virtualKey, QChar ch, bool shift);

    // Other actions that would answer key where id's does, by title.
    QStringList clashes(const QString& id, const QKeySequence& key) const;
    // Keys the SQL editor takes itself, which no action carries: (name, key).
    static QList<std::pair<QString, QKeySequence>> editorKeys();
    // Copy, Paste, Undo and the like, as every text field and grid has them.
    static QList<std::pair<QString, QKeySequence>> standardEditKeys();
    // What the key already does in text ("Copy"; for a key with no Ctrl or Alt, "Typing"
    // or, for Esc, Enter, arrows and the like, "Editing"); empty when an action may have
    // it. clashes() lists it as "edit:<name>".
    static QString reservedFor(const QKeySequence& key);

    // A tooltip or placeholder that names a shortcut, like "Commit (Ctrl+S)", with the
    // key it has now; text naming no action's key comes back as it was.
    QString withCurrentKeys(const QString& text) const;

    // Pairs of actions that share a key where both could be live at once.
    QStringList conflicts() const;
    static bool overlap(Context a, Context b);

private:
    struct Entry {
        Spec spec;
        QAction* action = nullptr;
    };
    void rebuildDispatchers();
    void dispatch(const QKeySequence& key);
    static int specificity(Context context);

    QWidget* window_;
    std::function<bool(Context)> probe_;
    QHash<QString, Entry> entries_;
    QList<QAction*> order_;
    QList<QAction*> dispatchers_;
    // A split pane's grid goes with its pane, and its copies with it.
    QList<std::pair<Context, QPointer<QWidget>>> attached_;
    QList<QPointer<QAction>> scopedCopies_;
};
