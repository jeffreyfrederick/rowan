#pragma once

#include <QHash>
#include <QPointer>

#include "ChartSpec.h"
#include "ResultModel.h"
#include <QWidget>

#include <functional>

#include "LocalStore.h"
#include "QueryLibrary.h"
#include "Session.h"

class QAbstractButton;
class QMenu;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QTableView;
class QStackedWidget;
class QTabBar;
class QTimer;
class CompletionSource;
class QueryTab;

namespace uikit {
class IconButton;
}

// The workspace's tabs. SQL editor tabs live here and autosave, restore and
// reopen; page tabs (a table, a view) are entries the window fills in itself.
// The strip of tabs can move out to sit above the window's whole content.
class QueryView : public QWidget {
    Q_OBJECT
public:
    // Shows a question; choice is a button index, or -1 for dismissed. destructive:
    // the index of the button that destroys something, or -1.
    using Confirm = std::function<void(const QString& title, const QString& text, const QStringList& buttons,
                                       std::function<void(int choice)>, int destructive)>;

    // keepOneTab: closing the last tab opens a blank editor, so there's always
    // somewhere to type. A workspace says no: with nothing open it shows its overview.
    // pane: which split pane this is; its tabs are kept apart from the others'.
    QueryView(rowan::Session::DriverFactory factory, rowan::ConnectParams params, rowan::LocalStore* store,
              QWidget* parent = nullptr, bool keepOneTab = true, int pane = 0);
    int pane() const { return pane_; }
    // A split pane starts with a blank editor but goes when its last tab is closed
    // (emptied), closing the pane instead of opening another.
    void setClosesWhenEmpty(bool closes) { closesWhenEmpty_ = closes; }

    void setConfirm(Confirm confirm);
    using Guard = std::function<void(const QStringList& writes, std::function<void()> proceed)>;
    // Every tab asks it before running statements that change anything.
    void setGuard(Guard guard);
    using AskValues = std::function<void(const QString& connection, const QStringList& names,
                                         std::function<void(const QHash<QString, QString>& values)> done)>;
    void setAskValues(AskValues ask);
    void setStaged(rowan::PendingChanges* staged);
    void stagedChangedElsewhere();
    void applyCommitted(const QList<ResultModel::Committed>& committed);
    void setConnection(const rowan::ConnectParams& params);
    // Reconnect: every idle tab lets its connection go and opens a new one when it next runs.
    void reconnectTabs();
    // The same connection and database, its saved settings changed: tabs use them when they next connect.
    void updateParams(const rowan::ConnectParams& params);
    QString connectionId() const;
    // Editor tabs belong to a database on the connection, so two open on one keep their own.
    QString tabsKey() const;
    // Where tabs saved under the connection alone go: the database last in front, else its default.
    static QString tabsHomeSetting(const QString& connection);

    // Hands the tab strip to the host, which places it; it's no longer in this view.
    QWidget* takeTabStrip();
    // A tab from a pane that's closing: kept here, behind the current one.
    QueryTab* adoptTab(const rowan::TabRecord& record);
    QTabBar* tabBar() const { return tabs_; }
    // Another button in the editor's bar, after the query tools.
    void addControl(QWidget* widget);
    // Keeps this much of the strip's right end clear, for something drawn over it.
    void setStripReserve(int width);

    bool isRestored() const { return restored_; }
    // Tab indexes count every tab in the strip, page tabs too; tabAt is null for those.
    QueryTab* currentTab() const;
    QueryTab* tabAt(int index) const;
    int tabCount() const;
    QList<QueryTab*> queryTabs() const;
    QString tabLabel(int index) const;
    QString statusText() const;

    QueryTab* newTab(const QString& sql = {});
    void closeTab(int index);
    void closeCurrentTab();
    // The last tab closed comes back: an editor from the store, or a page through the reopener.
    void reopenClosedTab();
    // Asked before page tabs close from the strip, its menu or Ctrl+W; proceed(true) closes them.
    using PageGuard = std::function<void(const QStringList& keys, std::function<void(bool ok)> proceed)>;
    void setPageGuard(PageGuard guard) { pageGuard_ = std::move(guard); }
    // Opens a closed page again; false when it can't, and the one closed before is tried.
    using PageReopener = std::function<bool(const QString& key)>;
    void setPageReopener(PageReopener reopener) { pageReopener_ = std::move(reopener); }
    void forgetClosedPages();  // they belonged to a database no longer open
    void selectTab(int index);
    void selectNextTab(int step);

    void beginRename(int index);
    void beginRenameCurrent();
    void renameTab(int index, const QString& name);

    // Page tabs, by a key the host chooses, like "public.orders".
    // select false only adds it, behind the current tab, as restoring many does.
    void openPage(const QString& key, const QString& title, const QString& icon, bool select = true);
    // refill: the last tab closing leaves a blank editor, where the view keeps one.
    void closePage(const QString& key, bool refill = true);
    void renamePage(const QString& key, const QString& title);  // the label only; the key stays
    // The tab showing from now shows to instead, in the same place.
    void replacePage(const QString& from, const QString& to, const QString& title, const QString& icon);
    // The same tab under a new key and title, as for a renamed table; the tab in front stays.
    void rekeyPage(const QString& from, const QString& to, const QString& title);
    // An editor tab by its saved id, for going back to it.
    bool selectEditor(const QString& id);
    QString currentEditorId() const;
    bool hasPage(const QString& key) const;
    // Closed table, view and function tabs Reopen Closed Tab can still bring back, newest last.
    QStringList closedPages() const;
    QString pageAt(int index) const;
    QString currentPage() const;  // empty when an editor tab is current
    QStringList pages() const;
    // Every tab in strip order: a page by its key, an editor tab as "query:" and its id.
    QStringList tabOrder() const;
    // Puts the named tabs in that order, ahead of any not named; the one in front stays.
    void arrangeTabs(const QStringList& order);

    // Ctrl+Shift+S saves the tab's .sql file, asking where when it has none; Save SQL
    // As always asks. Add to Queries asks for a name first, through saveNameRequested.
    void saveCurrent();
    void saveCurrentFileAs();
    void addToQueries(bool selectionOnly);
    void saveCurrentAs(const QString& name, const QString& folder, const QStringList& keywords, bool everyConnection);
    // Files are read off the UI thread, so the tab comes later: opened gets it, or null
    // when its file can't be read.
    using Opened = std::function<void(QueryTab* tab)>;
    void openSaved(const rowan::SavedQuery& query, Opened opened = {});
    void openFileDialog();
    void openFile(const QString& path, bool recent, Opened opened = {});
    // The file picker; tests put their own in so nothing waits on a dialog.
    static std::function<QString(bool save, const QString& suggested)>& fileChooser();
    void refreshAutosaves();  // Auto Save Queries was turned on or off

    void autosaveNow();

    // Tabs moving between panes: dragged from one strip to another pane, or from the
    // tab's menu. An editor tab moves whole, its results and history with it.
    void releaseTab(QueryTab* tab);           // out of this view, still alive, for another to take
    void takeTab(QueryTab* tab, int at = -1);  // one another view released, placed at at (-1: the end)
    void moveTab(int from, int to);            // within the strip
    QObject* tabObject(int index) const;       // an editor tab, or a page's entry
    int indexOfTab(const QObject* tab) const { return indexOf(tab); }
    // A drop on area lands at the end of the strip; the strip itself places it where it's let go.
    void acceptTabDrops(QWidget* area);
    // Other panes to move to: the drag out of the strip and the menu's Move items are on.
    void setPaneNeighbors(bool any);
    bool isDraggingTab() const { return dragging_; }
    // What a drag carries, set as a drag would; tests then send the drop events themselves.
    static void setDraggedTab(QueryView* from, QObject* tab);
    static const char* tabMimeType();

    // The run bar: Run does the default (Run Current or Run All); its arrow has both,
    // the default, Add to Queries and the shortcuts. The row limit and the results
    // settings sit beside it.
    void runDefault();
    void showRunMenu();
    // The row limit menu, under the run bar's chip or above another control that asks for it.
    void showRowLimitMenu(QWidget* anchor = nullptr);
    void showRunSettings();
    uikit::IconButton* runButton() const { return runButton_; }
    uikit::IconButton* runMenuButton() const { return runMenuButton_; }
    QAbstractButton* rowLimitButton() const { return rowLimit_; }
    uikit::IconButton* runSettingsButton() const { return runSettings_; }
    QLabel* vimStatusLabel() const { return vimStatus_; }
    uikit::IconButton* beautifyButton() const { return beautify_; }
    void setCompletionSource(CompletionSource* source);

signals:
    void statusChanged();
    void restored();
    void saveNameRequested(const QString& suggestion);
    void stagedChanged();                        // a result's edit was staged
    void readOnlyNotice(const QString& reason);  // an edit tried where it can't be made
    void historyRequested();
    void shortcutsRequested();  // Change Shortcut Keys… in the run menu
    void editorMenuRequested(QMenu* menu);  // a tab's editor is opening its right-click menu
    void currentRowChanged();  // the current tab's selected row, or its result
    void editorActivated();                   // an editor tab became current
    void pageActivated(const QString& key);   // a page tab became current
    void pageClosed(const QString& key);
    void currentTitleChanged();               // the current tab's name: renamed, saved as
    void emptied();                           // the last tab closed
    void cancelRequested(QueryTab* tab);      // Stop: the workspace opens the process list
    void addToMetricsBoard(const QString& label, const QString& sql, const rowan::chart::Spec& spec);
    void quickLookRequested(QTableView* table, const QModelIndex& index);
    void tabDropped(QueryView* from, QObject* tab, int at);  // a tab dragged here from another pane
    void tabDroppedToSplit(QueryView* from, QObject* tab, Qt::Orientation orientation);  // on an edge: a new pane
    void moveTabRequested(QObject* tab, int step);           // its menu: to the next (1) or previous (-1) pane
    void tabDragStarted(QObject* tab);                       // pulled off the strip

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void updateAutosaves(QueryTab* tab);
    void reloadLinked();
    void replaceText(QueryTab* tab, const QString& text);
    void writeFile(QueryTab* tab, const QString& path, const QString& sql);
    QString pendingAddSql_;  // what Add to Queries saves; null for the whole tab
    void fitStatus();

private:
    QueryTab* addTab(const rowan::TabRecord& record, bool select = true);
    void wireTab(QueryTab* tab);
    void showTab(QueryTab* tab, int index, bool select);
    void startTabDrag(QObject* tab);
    int dropIndex(QWidget* area, const QPoint& pos) const;
    void showDropMark(int at);
    bool handleDrop(QWidget* area, QEvent* event);
    void addCloseButton(int index, QObject* owner);
    void finishClose(QueryTab* tab);
    void closeIndexes(QList<int> indexes);
    void refreshLabel(int index);
    int indexOf(const QObject* tab) const;
    int pageIndex(const QString& key) const;
    QString nextDefaultTitle() const;
    void commitRename(bool accept);
    void showTabMenu(const QPoint& pos);
    void adoptSavedSql(QueryTab* tab);
    void markRead(QueryTab* tab, const QString& file, const QString& text, const rowan::QueryLibrary::FileStamp& stamp);
    void saveLinked(QueryTab* tab, const QString& sql);
    void askChangedOnDisk(QueryTab* tab);
    QHash<QString, QList<Opened>> opening_;  // files being read for a tab, by lowercased path
    void updateControls();
    void updateSaveButton();
    void onCurrentChanged(int index);
    void updateStrip();

    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    rowan::LocalStore* store_;
    Confirm confirm_;
    Guard guard_;
    PageGuard pageGuard_;
    PageReopener pageReopener_;
    // What closed, newest last: a page's key, or empty for an editor tab the store keeps.
    QStringList closedOrder_;
    QList<int> closedAt_;  // where each was in the strip, to go back there
    void rememberClosed(const QString& key, int at);
    void closePages(const QStringList& keys);
    AskValues askValues_;
    rowan::PendingChanges* staged_ = nullptr;
    QWidget* strip_;
    QHBoxLayout* stripLayout_;
    QTabBar* tabs_;
    uikit::IconButton* addButton_;
    QHBoxLayout* toolbar_;
    QWidget* controls_;
    QStackedWidget* stack_;
    uikit::IconButton* runButton_;
    uikit::IconButton* runMenuButton_;  // the arrow beside Run
    QAbstractButton* rowLimit_;
    QLabel* vimStatus_;
    void updateVimStatus();
    uikit::IconButton* runSettings_;
    uikit::IconButton* beautify_;
    void updateRunButton();
    void updateRowLimit();
    uikit::IconButton* stopButton_;
    uikit::IconButton* saveButton_;
    uikit::IconButton* historyButton_;
    QLabel* status_;
    QTimer* autosave_;
    QLineEdit* renameEdit_ = nullptr;
    int renameIndex_ = -1;
    bool restored_ = false;
    bool stripTaken_ = false;
    bool keepOneTab_ = true;
    bool closesWhenEmpty_ = false;
    int pane_ = 0;
    CompletionSource* completion_ = nullptr;
    QList<QPointer<QWidget>> dropAreas_;
    QWidget* dropMark_ = nullptr;   // where a dragged tab will land
    QWidget* splitMark_ = nullptr;  // the half a tab dropped on an edge would take
    QPointer<QObject> pressedTab_;  // the tab under a left press, until it's let go
    bool paneNeighbors_ = false;
    bool dragging_ = false;
};
