#pragma once

#include <functional>

#include <QList>
#include <QPointer>
#include <QString>

#include "uikit/SlidePanel.h"

class QStackedWidget;

class ActionRegistry;
class ConfirmSheet;
class PromptSheet;
class QLabel;
class QLineEdit;
class QComboBox;
class QPushButton;
namespace uikit {
class Switch;
}

// Full-cover Settings that slides up from the bottom edge. Changes apply live, so
// Done and Esc both just close it.

class SettingsSurface : public uikit::SlidePanel {
    Q_OBJECT
public:
    // pagesLater: only the frame now; the pages come with buildNextPage(), one at a
    // time, or all at once with finishPages(), which anything showing them calls first.
    explicit SettingsSurface(uikit::FramelessWindow* host, bool pagesLater = false);
    bool buildNextPage();  // false once every page is built
    void finishPages();
    bool hasAllPages() const { return pendingPages_.isEmpty(); }
    int builtPages() const;
    ActionRegistry* registry() const;
    // The monospace faces for the font pickers, looked up a few at a time: true once
    // all are known. The Fonts page looks up the rest itself when it's built first.
    static bool prepareFonts(int budgetMs);
    static bool fontsPrepared();

    struct Shortcut {
        QString area;
        QString name;
        QString keys;
    };
    QList<Shortcut> shortcuts() const;
    // The Keymap's rows: every action by area, with its keys now and its defaults;
    // the SQL editor's own keys last, with no id since they can't be changed.
    struct KeymapRow {
        QString area;
        QString id;
        QString name;
        QString keys;
        QString defaults;
    };
    QList<KeymapRow> keymapRows() const;
    // The window's actions, for the Keymap.
    void setRegistry(ActionRegistry* registry);
    ConfirmSheet* keymapConfirm() const { return keymapConfirm_; }
    // Version, build date, Qt, the OS and libpq: what a bug report needs.
    static QString buildInfo();
    static QString noticesPath();
    // The categories, in order.
    enum class Category { General, Table, Editor, Fonts, Security, Connections, Keymap, About };
    void openAt(Category category);
    // The folder picker for Connections; tests put their own in so nothing waits on a dialog.
    static std::function<QString(const QString& title, const QString& start)>& folderChooser();

signals:
    // A source was added, renamed, moved or removed: connection lists read again.
    void connectionSourcesChanged();

private slots:
    void refreshKeymap();
    void filterSettings(const QString& text);

private:
    void bindKey(const QString& id, const QKeySequence& key);
    QPointer<ActionRegistry> registry_;
    QList<std::function<QWidget*()>> pendingPages_;
    QLineEdit* search_ = nullptr;
    QLabel* keymapNote_ = nullptr;
    ConfirmSheet* keymapConfirm_ = nullptr;
    std::function<void()> refillKeymap_;
    bool keymapRefillQueued_ = false;
    QWidget* buildGeneralPage();
    QWidget* buildTablePage();
    QWidget* buildEditorPage();
    QWidget* buildFontsPage();
    QWidget* buildSecurityPage();
    QWidget* buildConnectionsPage();
    QWidget* buildKeymapPage();
    QWidget* buildAboutPage();
    QWidget* buildPage(const QString& title, const QString& subtitle);

    QStackedWidget* pages_;
    class QListWidget* categories_ = nullptr;
    // Passcode rows: on asks for a new one twice, off and Change for the current one.
    void turnPasscodeOn();
    void turnPasscodeOff(const QString& note = {});
    void changePasscode(const QString& note = {});
    void askNewPasscode(std::function<void(const QString& passcode)> done, const QString& note = {});
    PromptSheet* passcodePrompt();
    PromptSheet* passcodePrompt_ = nullptr;
    // A keychain failure while turning the passcode on, off or changing it.
    void showPasscodeProblem(const QString& title, const QString& error);
    ConfirmSheet* passcodeNotice_ = nullptr;
public:
    ConfirmSheet* passcodeNotice() const { return passcodeNotice_; }
private:
    uikit::Switch* passcodeSwitch_ = nullptr;
    QPushButton* changePasscode_ = nullptr;
    QComboBox* autoLock_ = nullptr;
    void updatePasscodeRows();
};
