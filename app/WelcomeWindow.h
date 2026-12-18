#pragma once

#include <functional>
#include <optional>

#include <QSet>

#include "ConnectionFile.h"
#include "ProfileStore.h"
#include "Session.h"
#include "uikit/FramelessWindow.h"

class ConfirmSheet;
class ConnectionSheet;
class PromptSheet;
class QLabel;
class QMenu;
class QTimer;
class QStandardItem;
class QStandardItemModel;

namespace uikit {
class SearchField;
class SidebarTree;
class EmptyState;
}

// The launch window: Rowan and what to start with on the left,
// every saved connection on the right in its groups, with its tag and color.
class WelcomeWindow : public uikit::FramelessWindow {
    Q_OBJECT
public:
    enum class Sort { Recent, Name, Tag };

    explicit WelcomeWindow(rowan::Session::DriverFactory factory, QWidget* parent = nullptr);

    ConnectionSheet* sheet() const { return sheet_; }
    uikit::SidebarTree* list() const { return list_; }
    uikit::SearchField* search() const { return search_; }
    PromptSheet* prompt() const { return prompt_; }
    ConfirmSheet* confirm() const { return confirm_; }
    rowan::ProfileStore& store() { return store_; }
    void reload();
    // The connection form: a new connection (empty id), or that one's to edit.
    void openForm(const QString& profileId);
    Sort sort() const { return sort_; }
    void setSort(Sort sort);

    // A saved connection with its passwords from the keychain.
    static void loadSecrets(const rowan::ConnectionProfile& profile,
                            std::function<void(rowan::ConnectParams, QString error)> done);
    // Everything a connection needs before it opens: the keychain, a prompt on host
    // when it asks each time, a password command. done gets nothing when cancelled.
    static void prepare(const rowan::ConnectionProfile& profile, uikit::FramelessWindow* host,
                        std::function<void(std::optional<rowan::ConnectParams>, QString error)> done);
    // prepare's second half, for secrets already in hand (the form's).
    static void askThenResolve(rowan::ConnectParams params, const QString& error, uikit::FramelessWindow* host,
                               std::function<void(std::optional<rowan::ConnectParams>, QString error)> done);

    void openProfile(const rowan::ConnectionProfile& profile, bool newWindow = false);
    void importUrl(const QString& url);
    void askImportUrl();
    static QString clipboardUrl();
    void importFile(const QString& path);
    void exportConnections(const QList<rowan::ConnectionProfile>& profiles, const QString& path);
    void moveToGroup(const QString& profileId, const QString& group);
    void duplicate(const rowan::ConnectionProfile& profile);
    void remove(const rowan::ConnectionProfile& profile);
    void removeGroup(const QString& group);
    void newGroup(const QString& parent = {});
    void showError(const QString& title, const QString& text) { showMessage(title, text); }
    // A line under the list that goes by itself, for what's done and needs no answer.
    void showNotice(const QString& text, const QString& detail = {});
    QLabel* notice() const { return notice_; }
    static QString freeName(const QString& name, const QSet<QString>& taken);

signals:
    void connectRequested(const rowan::ConnectParams& params);
    void profileSaved(const rowan::ConnectParams& params);  // from the form: open workspaces take it
    void newWindowRequested(const rowan::ConnectParams& params);  // Open in New Window, not a tab here
    void quitRequested();  // Ctrl+Q here: the app asks its windows, then quits
    void dismissRequested();  // Esc: put away, when it was opened over a window

protected:
    void keyPressEvent(QKeyEvent* event) override;

public:
    void openSqlFile();

private:
    bool listEvent(QEvent* event);
    void saveAndConnect(rowan::ConnectParams params);
    void save(rowan::ConnectParams params, bool connectAfter);
    void showContextMenu(const QPoint& pos);
    void showNewMenu(QWidget* anchor);
    void addListActions(QMenu* into);
    void copyUrl(const rowan::ConnectionProfile& profile);
    void askExport(const QList<rowan::ConnectionProfile>& profiles, const QString& name);
    QStandardItem* groupItem(const QString& group, QHash<QString, QStandardItem*>& made);
    void showMessage(const QString& title, const QString& text);
    void askFilePassword(const QByteArray& data, const rowan::connectionfile::Contents& locked, const QString& hint);
    void finishImport(const rowan::connectionfile::Contents& contents);

    rowan::ProfileStore store_;
    QLabel* notice_ = nullptr;
    QTimer* noticeTimer_ = nullptr;
    QList<rowan::ConnectionProfile> profiles_;
    QString shownProblems_;  // the unreadable connection files last reported, so it's said once
    rowan::Session::DriverFactory factory_;
    ConnectionSheet* sheet_;
    PromptSheet* prompt_;
    ConfirmSheet* confirm_;
    uikit::SearchField* search_;
    uikit::SidebarTree* list_;
    uikit::EmptyState* empty_;
    QStandardItemModel* model_;
    Sort sort_ = Sort::Recent;
    // Dragging a connection into a group.
    QString dragging_;
    QPoint pressAt_;
};
