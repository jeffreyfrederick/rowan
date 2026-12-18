#include "ActionRegistry.h"

#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSettings>
#include <QTextEdit>
#include <QTimer>
#include <QWidget>

#include "uikit/Style.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

const char* const kIdProperty = "actionId";
const char* const kBaseTip = "keymap_baseTip";
const char* const kBasePlaceholder = "keymap_basePlaceholder";

// The keymap's change signal, shared by every window.
class KeymapNotifier : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
signals:
    void changed();
};

KeymapNotifier& notifier() {
    static KeymapNotifier instance;
    return instance;
}

QObject* notifierObject() { return &notifier(); }

std::function<bool(const QKeyEvent*)>& altGrProbe() {
    static std::function<bool(const QKeyEvent*)> probe;
    return probe;
}

// Everywhere in the app, two things about keys:
//  - AltGr arrives as Ctrl+Alt. On layouts where it types a character ({ [ @ on a
//    German keyboard), the character wins over any Ctrl+Alt shortcut in a text field.
//    On layouts without AltGr, Ctrl+Alt keys are shortcuts everywhere.
//  - A window's shortcuts reach past a popover or menu open over it: the popover
//    closes and the shortcut runs, as on the Mac.
//  - Tooltips and placeholders that name a shortcut show the one it has now.
class KeyGuard : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::ShortcutOverride) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (takesText(watched) && ActionRegistry::typesAltGrCharacter(key)) {
                event->accept();
                return true;
            }
            return false;
        }
        if (event->type() == QEvent::KeyPress) return passToWindow(watched, static_cast<QKeyEvent*>(event));
        if (event->type() == QEvent::ToolTip || event->type() == QEvent::Show) {
            auto* widget = qobject_cast<QWidget*>(watched);
            if (!widget) return false;
            const ActionRegistry* registry = widget->window() ? widget->window()->findChild<ActionRegistry*>() : nullptr;
            if (!registry) return false;
            if (event->type() == QEvent::ToolTip) refreshTip(widget, *registry);
            else if (auto* edit = qobject_cast<QLineEdit*>(widget)) refreshPlaceholder(edit, *registry);
        }
        return false;
    }

private:
    // A key pressed in a popup menu, or a popover built on one, that is one of its
    // window's shortcuts. Popups keep shortcuts from their window, so close it and run it there.
    static bool passToWindow(QObject* watched, QKeyEvent* key) {
        auto* widget = qobject_cast<QWidget*>(watched);
        auto* menu = widget ? qobject_cast<QMenu*>(widget->window()) : nullptr;
        if (!menu || !menu->isVisible() || !menu->parentWidget()) return false;
        if (takesText(watched) && ActionRegistry::typesAltGrCharacter(key)) return false;
        const QKeySequence pressed = ActionRegistry::normalized(QKeySequence(key->keyCombination()));
        if (!ActionRegistry::reservedFor(pressed).isEmpty()) return false;
        ActionRegistry* registry = menu->parentWidget()->window()->findChild<ActionRegistry*>();
        if (!registry || !registry->hasKey(pressed)) return false;
        // Every menu in the chain, as Esc would close them one by one.
        for (QWidget* popup = QApplication::activePopupWidget(); popup; popup = QApplication::activePopupWidget()) {
            popup->close();
            if (QApplication::activePopupWidget() == popup) break;
        }
        QTimer::singleShot(0, registry, [registry, pressed] { registry->runKey(pressed); });
        key->accept();
        return true;
    }
    static bool takesText(QObject* watched) {
        if (auto* line = qobject_cast<QLineEdit*>(watched)) return !line->isReadOnly();
        if (auto* plain = qobject_cast<QPlainTextEdit*>(watched)) return !plain->isReadOnly();
        if (auto* rich = qobject_cast<QTextEdit*>(watched)) return !rich->isReadOnly();
        if (auto* spin = qobject_cast<QAbstractSpinBox*>(watched)) return !spin->isReadOnly();
        return false;
    }
    // The text as the code last set it is kept, so a key changed twice still reads
    // from the original; text the code sets again since becomes the new original.
    static QString rewrite(QObject* owner, const char* baseProperty, const QString& current, const ActionRegistry& registry) {
        const QString shownProperty = QString::fromLatin1(baseProperty) + QStringLiteral("_shown");
        QString base = owner->property(baseProperty).toString();
        if (base.isEmpty() || current != owner->property(shownProperty.toLatin1().constData()).toString()) base = current;
        if (!base.contains(u'(')) return current;
        const QString now = registry.withCurrentKeys(base);
        owner->setProperty(baseProperty, base);
        owner->setProperty(shownProperty.toLatin1().constData(), now);
        return now;
    }
    static void refreshTip(QWidget* widget, const ActionRegistry& registry) {
        const QString now = rewrite(widget, kBaseTip, widget->toolTip(), registry);
        if (now != widget->toolTip()) widget->setToolTip(now);
    }
    static void refreshPlaceholder(QLineEdit* edit, const ActionRegistry& registry) {
        const QString now = rewrite(edit, kBasePlaceholder, edit->placeholderText(), registry);
        if (now != edit->placeholderText()) edit->setPlaceholderText(now);
    }
};

// A saved list of keys. "" is Not Set: none at all, not one empty key.
QList<QKeySequence> parseKeys(const QString& text) {
    QList<QKeySequence> keys = QKeySequence::listFromString(text, QKeySequence::PortableText);
    keys.removeIf([](const QKeySequence& key) { return key.isEmpty(); });
    return keys;
}

void installKeyGuard() {
    static bool installed = false;
    if (installed || !qApp) return;
    installed = true;
    qApp->installEventFilter(new KeyGuard(qApp));
}

}  // namespace

ActionRegistry::ActionRegistry(QWidget* window) : QObject(window), window_(window) {
    installKeyGuard();
    connect(&notifier(), &KeymapNotifier::changed, this, &ActionRegistry::applyKeymap);
}

QObject* ActionRegistry::keymapNotifier() { return notifierObject(); }

bool ActionRegistry::typesAltGrCharacter(const QKeyEvent* key) {
    const Qt::KeyboardModifiers mods = key->modifiers() & (Qt::ControlModifier | Qt::AltModifier);
    const QString text = key->text();
    if (mods != (Qt::ControlModifier | Qt::AltModifier) || text.size() != 1 || !text[0].isPrint()) return false;
    if (altGrProbe()) return altGrProbe()(key);
#ifdef Q_OS_WIN
    // Keyboard layouts are per thread; this is the one typing into the UI.
    return layoutTypesWithAltGr(quintptr(GetKeyboardLayout(0)), key->nativeVirtualKey(), text[0],
                                key->modifiers() & Qt::ShiftModifier);
#else
    return true;
#endif
}

bool ActionRegistry::hasKey(const QKeySequence& key) const {
    const QKeySequence wanted = normalized(key);
    for (QAction* action : order_) {
        const Entry& entry = entries_[action->property(kIdProperty).toString()];
        if (entry.spec.scoped || entry.spec.passive) continue;
        for (const QKeySequence& k : action->shortcuts())
            if (normalized(k) == wanted) return true;
    }
    return false;
}

void ActionRegistry::runKey(const QKeySequence& key) {
    const QKeySequence wanted = normalized(key);
    for (QAction* action : std::as_const(order_))
        for (const QKeySequence& k : action->shortcuts())
            if (normalized(k) == wanted) return dispatch(k);
}

void ActionRegistry::setAltGrProbe(std::function<bool(const QKeyEvent*)> probe) { altGrProbe() = std::move(probe); }

bool ActionRegistry::layoutTypesWithAltGr(quintptr layout, quint32 virtualKey, QChar ch, bool shift) {
#ifdef Q_OS_WIN
    const HKL hkl = reinterpret_cast<HKL>(layout);
    if (virtualKey) {
        BYTE state[256] = {};
        state[VK_CONTROL] = state[VK_LCONTROL] = 0x80;
        state[VK_MENU] = state[VK_RMENU] = 0x80;
        if (shift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
        wchar_t out[8] = {};
        const UINT scan = MapVirtualKeyExW(virtualKey, MAPVK_VK_TO_VSC, hkl);
        // Flag 4 leaves the layout's dead-key state alone.
        const int n = ToUnicodeEx(virtualKey, scan, state, out, 8, 4, hkl);
        return n > 0 && QChar(out[0]).isPrint();
    }
    // No virtual key (a key made up in code): ask where the layout puts the character.
    const SHORT where = VkKeyScanExW(wchar_t(ch.unicode()), hkl);
    if (where == -1) return false;
    const int needs = (where >> 8) & 0xFF;
    return (needs & 6) == 6;  // Ctrl and Alt both: AltGr
#else
    Q_UNUSED(layout);
    Q_UNUSED(virtualKey);
    Q_UNUSED(ch);
    Q_UNUSED(shift);
    return true;
#endif
}

QKeySequence ActionRegistry::normalized(const QKeySequence& key) {
    if (key.isEmpty()) return key;
    const QKeyCombination combo = key[0];
    if (combo.key() == Qt::Key_Enter) return QKeySequence(QKeyCombination(combo.keyboardModifiers() & ~Qt::KeypadModifier, Qt::Key_Return));
    return QKeySequence(QKeyCombination(combo.keyboardModifiers() & ~Qt::KeypadModifier, combo.key()));
}

void ActionRegistry::setKeys(const QString& id, const QList<QKeySequence>& keys) {
    QSettings().setValue(keymapKey(id), QKeySequence::listToString(keys, QKeySequence::PortableText));
    emit notifier().changed();
}

void ActionRegistry::resetKeys(const QString& id) {
    QSettings().remove(keymapKey(id));
    emit notifier().changed();
}

void ActionRegistry::restoreDefaults() {
    QSettings().remove(QStringLiteral("keymap"));
    emit notifier().changed();
}

bool ActionRegistry::isCustomized(const QString& id) { return QSettings().contains(keymapKey(id)); }

QList<QKeySequence> ActionRegistry::currentKeys(const QString& id, const QList<QKeySequence>& defaults) {
    const QSettings settings;
    if (!settings.contains(keymapKey(id))) return defaults;
    return parseKeys(settings.value(keymapKey(id)).toString());
}

QList<std::pair<QString, QKeySequence>> ActionRegistry::editorKeys() {
    return {{tr("Run All Queries"), QKeySequence(Qt::Key_F5)},
            {tr("Show Suggestions"), QKeySequence(QStringLiteral("Ctrl+Space"))},
            {tr("Indent Lines"), QKeySequence(Qt::Key_Tab)},
            {tr("Outdent Lines"), QKeySequence(Qt::SHIFT | Qt::Key_Tab)}};
}

// The keys every text field and grid answers on Windows. An action given one of these
// would take it from them: Ctrl+C on Backup and copy stops working in the editor.
QList<std::pair<QString, QKeySequence>> ActionRegistry::standardEditKeys() {
    return {{tr("Copy"), QKeySequence(QStringLiteral("Ctrl+C"))},          {tr("Cut"), QKeySequence(QStringLiteral("Ctrl+X"))},
            {tr("Paste"), QKeySequence(QStringLiteral("Ctrl+V"))},         {tr("Undo"), QKeySequence(QStringLiteral("Ctrl+Z"))},
            {tr("Redo"), QKeySequence(QStringLiteral("Ctrl+Y"))},          {tr("Redo"), QKeySequence(QStringLiteral("Ctrl+Shift+Z"))},
            {tr("Select All"), QKeySequence(QStringLiteral("Ctrl+A"))},    {tr("Copy"), QKeySequence(QStringLiteral("Ctrl+Ins"))},
            {tr("Paste"), QKeySequence(QStringLiteral("Shift+Ins"))},      {tr("Cut"), QKeySequence(QStringLiteral("Shift+Del"))},
            {tr("Delete Word"), QKeySequence(QStringLiteral("Ctrl+Backspace"))},
            {tr("Delete Word"), QKeySequence(QStringLiteral("Ctrl+Del"))},
            {tr("Previous Word"), QKeySequence(QStringLiteral("Ctrl+Left"))}, {tr("Next Word"), QKeySequence(QStringLiteral("Ctrl+Right"))},
            {tr("Start of Text"), QKeySequence(QStringLiteral("Ctrl+Home"))}, {tr("End of Text"), QKeySequence(QStringLiteral("Ctrl+End"))}};
}

// What a key does in text already, if it's one an action shouldn't have: a standard
// edit key, or a key with no Ctrl or Alt, which types (function keys aside).
QString ActionRegistry::reservedFor(const QKeySequence& key) {
    const QKeySequence wanted = normalized(key);
    if (wanted.isEmpty()) return {};
    for (const auto& [name, k] : standardEditKeys())
        if (normalized(k) == wanted) return name;
    const QKeyCombination combo = wanted[0];
    const bool modified = combo.keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const bool function = combo.key() >= Qt::Key_F1 && combo.key() <= Qt::Key_F35;
    if (modified || function) return {};
    // A character types; Esc, Enter, the arrows and the like move or edit instead.
    return combo.key() < Qt::Key_Escape ? tr("Typing") : tr("Editing");
}

QStringList ActionRegistry::clashes(const QString& id, const QKeySequence& key) const {
    const QKeySequence wanted = normalized(key);
    const Context context = contextOf(id);
    QStringList out;
    // An action keeps its own defaults (the grid's Copy, Delete for rows); anything else
    // can't take a key text fields need.
    bool isDefault = false;
    for (const QKeySequence& k : defaultKeys(id)) isDefault = isDefault || normalized(k) == wanted;
    if (const QString reserved = reservedFor(wanted); !reserved.isEmpty() && !isDefault)
        out.append(QStringLiteral("edit:") + reserved);
    for (QAction* action : order_) {
        const Entry& other = entries_[action->property(kIdProperty).toString()];
        if (other.spec.id == id || !overlap(context, other.spec.context)) continue;
        for (const QKeySequence& k : action->shortcuts())
            if (normalized(k) == wanted) out.append(other.spec.id);
    }
    // The editor's own keys, wherever an editor can have the focus.
    if (overlap(context, Context::Editor))
        for (const auto& [name, k] : editorKeys())
            if (normalized(k) == wanted) out.append(QStringLiteral("editor:") + name);
    out.removeDuplicates();
    return out;
}

// "Commit (Ctrl+S)": the action whose title the text starts with, and whose default
// is that key, gets its key now; "Not Set" drops the parentheses.
QString ActionRegistry::withCurrentKeys(const QString& text) const {
    static const QRegularExpression tail(QStringLiteral(R"(^(.*?)\s*\(([^()]+)\)$)"));
    const QRegularExpressionMatch m = tail.match(text);
    if (!m.hasMatch()) return text;
    const QString label = m.captured(1);
    const QKeySequence named = normalized(QKeySequence(m.captured(2), QKeySequence::PortableText));
    if (named.isEmpty()) return text;
    const Entry* found = nullptr;
    int candidates = 0;
    for (const Entry& entry : entries_) {
        bool hasKey = false;
        for (const QKeySequence& k : entry.spec.keys) hasKey = hasKey || normalized(k) == named;
        if (!hasKey) continue;
        ++candidates;
        const QString title = QString(entry.spec.title).remove(QChar(0x2026));
        if (!found || label.startsWith(title, Qt::CaseInsensitive)) found = &entry;
        if (label.startsWith(title, Qt::CaseInsensitive)) break;
    }
    if (!found) return text;
    const QList<QKeySequence> now = found->action->shortcuts();
    if (now.isEmpty()) return label;
    if (normalized(now.first()) == named) return text;
    return QStringLiteral("%1 (%2)").arg(label, uikit::keyText(now.first()));
}

QAction* ActionRegistry::add(const Spec& spec) {
    Q_ASSERT(!entries_.contains(spec.id));
    auto* action = new QAction(spec.title, window_);
    action->setProperty(kIdProperty, spec.id);
    action->setProperty("area", spec.area);
    // Shown in menus; the window's dispatchers are what answer the keys.
    action->setShortcuts(spec.keys);
    action->setShortcutContext(Qt::WidgetShortcut);
    if (spec.run) connect(action, &QAction::triggered, this, [run = spec.run] { run(); });
    entries_.insert(spec.id, {spec, action});
    order_.append(action);
    return action;
}

QAction* ActionRegistry::action(const QString& id) const {
    const auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : it->action;
}

ActionRegistry::Context ActionRegistry::contextOf(const QString& id) const {
    return entries_.value(id).spec.context;
}

QList<QKeySequence> ActionRegistry::defaultKeys(const QString& id) const { return entries_.value(id).spec.keys; }

void ActionRegistry::attach(Context context, QWidget* widget) {
    attached_.removeIf([](const auto& entry) { return entry.second.isNull(); });
    attached_.append({context, widget});
    rebuildDispatchers();
}

QString ActionRegistry::keymapKey(const QString& id) { return QStringLiteral("keymap/") + id; }

void ActionRegistry::applyKeymap() {
    QSettings settings;
    for (Entry& entry : entries_) {
        const QString key = keymapKey(entry.spec.id);
        if (settings.contains(key))
            entry.action->setShortcuts(parseKeys(settings.value(key).toString()));
        else
            entry.action->setShortcuts(entry.spec.keys);
    }
    rebuildDispatchers();
}

int ActionRegistry::specificity(Context context) {
    switch (context) {
    case Context::Window: return 0;
    case Context::TableTab:
    case Context::QueryTab: return 1;
    case Context::Grid:
    case Context::Editor:
    case Context::Sidebar: return 2;
    case Context::Filters: return 3;  // inside the grid page
    }
    return 0;
}

// Whether both could be live at once. A table tab's grid is inside the table tab;
// the sidebar sits beside whichever tab is current.
bool ActionRegistry::overlap(Context a, Context b) {
    if (a == b || a == Context::Window || b == Context::Window) return true;
    const auto pair = [a, b](Context x, Context y) { return (a == x && b == y) || (a == y && b == x); };
    return pair(Context::TableTab, Context::Grid) || pair(Context::TableTab, Context::Sidebar) ||
           pair(Context::Filters, Context::TableTab) || pair(Context::Filters, Context::Grid) ||
           pair(Context::QueryTab, Context::Editor) || pair(Context::QueryTab, Context::Sidebar);
}

QStringList ActionRegistry::conflicts() const {
    QStringList out;
    for (int i = 0; i < order_.size(); ++i) {
        const Entry& a = entries_[order_[i]->property(kIdProperty).toString()];
        for (int j = i + 1; j < order_.size(); ++j) {
            const Entry& b = entries_[order_[j]->property(kIdProperty).toString()];
            if (!overlap(a.spec.context, b.spec.context)) continue;
            // The dispatcher takes the more specific of two live actions (the filter
            // bar's over the table's, a grid's over the window's), so only two
            // equally specific ones can clash.
            if (specificity(a.spec.context) != specificity(b.spec.context)) continue;
            for (const QKeySequence& key : a.action->shortcuts())
                if (b.action->shortcuts().contains(key))
                    out.append(QStringLiteral("%1 and %2 share %3")
                                   .arg(a.spec.id, b.spec.id, key.toString(QKeySequence::PortableText)));
        }
    }
    return out;
}

void ActionRegistry::rebuildDispatchers() {
    qDeleteAll(dispatchers_);
    dispatchers_.clear();
    for (const QPointer<QAction>& copy : std::as_const(scopedCopies_)) delete copy.data();
    scopedCopies_.clear();

    QList<QKeySequence> keys;
    for (QAction* action : std::as_const(order_)) {
        const Entry& entry = entries_[action->property(kIdProperty).toString()];
        if (entry.spec.scoped || entry.spec.passive) continue;
        for (const QKeySequence& key : action->shortcuts())
            if (!key.isEmpty() && !keys.contains(key)) keys.append(key);
    }
    for (const QKeySequence& key : keys) {
        auto* dispatcher = new QAction(window_);
        dispatcher->setShortcut(key);
        dispatcher->setShortcutContext(Qt::WindowShortcut);
        window_->addAction(dispatcher);
        connect(dispatcher, &QAction::triggered, this, [this, key] { dispatch(key); });
        dispatchers_.append(dispatcher);
    }

    for (const auto& [context, widget] : std::as_const(attached_)) {
        if (!widget) continue;
        for (QAction* action : std::as_const(order_)) {
            const Entry& entry = entries_[action->property(kIdProperty).toString()];
            if (!entry.spec.scoped || entry.spec.passive || entry.spec.context != context || action->shortcuts().isEmpty())
                continue;
            auto* copy = new QAction(widget);
            copy->setShortcuts(action->shortcuts());
            copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            widget->addAction(copy);
            connect(copy, &QAction::triggered, action, [action] {
                if (action->isEnabled()) action->trigger();
            });
            scopedCopies_.append(copy);
        }
    }
}

void ActionRegistry::dispatch(const QKeySequence& key) {
    QAction* best = nullptr;
    int bestRank = -1;
    for (QAction* action : std::as_const(order_)) {
        const Entry& entry = entries_[action->property(kIdProperty).toString()];
        if (entry.spec.scoped || entry.spec.passive || !action->isEnabled() || !action->shortcuts().contains(key))
            continue;
        const Context context = entry.spec.context;
        if (context != Context::Window && !(probe_ && probe_(context))) continue;
        if (specificity(context) > bestRank) {
            best = action;
            bestRank = specificity(context);
        }
    }
    if (best) best->trigger();
}

#include "ActionRegistry.moc"
