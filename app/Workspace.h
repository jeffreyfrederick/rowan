#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QModelIndex>
#include <QPersistentModelIndex>
#include <QSet>
#include <QPointer>
#include <QTemporaryFile>

#include <functional>
#include <memory>
#include <vector>

#include <optional>
#include <utility>

#include "ChangeSet.h"
#include "CommandPalette.h"
#include "GridClipboard.h"
#include "GridDelegate.h"
#include "StructureView.h"
#include "LocalStore.h"
#include "QueryLibrary.h"
#include "ResultModel.h"
#include "Session.h"
#include "uikit/FramelessWindow.h"

class ActionRegistry;
class CommandPalette;
class CompletionSource;
class ConsoleLog;
class Inspector;
class PinnedColumns;
class GridDelegate;
class QAction;
class QMenu;
class ConfirmSheet;
class VariablesSheet;
class QueriesModel;
class QueryEditSheet;
class PromptSheet;
class ItemOverview;
class FilterBar;
class ForeignKeySheet;
class QuickLook;
class SortSheet;
class QLabel;
class CodePreview;
class ProcessList;
class UserManagement;
class DatabaseSearch;
class DiagramView;
class ImportSheet;
class ExportSheet;
class Job;
class NotificationsButton;
class NotificationsPopover;
class MetricsBoard;
class DatabaseSheet;
class QStackedWidget;
class SaveQuerySheet;
class QStandardItem;
class QStandardItemModel;
class QTableView;
class QTimer;
class QueryTab;
class QSplitter;
class QVBoxLayout;
class QueryView;
class SettingsSurface;
class StatusPill;
class TableBar;
class TagStrip;
class TableGridModel;
class WorkspaceSidebar;
class QPoint;
class QUrl;

namespace uikit {
class EmptyState;
class SearchField;
class IconButton;
class JoinedButtons;
class Spinner;
}

// One workspace: a connection and database, its tabs, the sidebars around them
// and its tools in the toolbar. A window holds one or more; it shows one at a time.
class Workspace : public QWidget {
    Q_OBJECT
public:
    enum Mode { ModeData, ModeStructure, ModeQuery };

    Workspace(rowan::Session::DriverFactory factory, rowan::ConnectParams params, uikit::FramelessWindow* host);
    ~Workspace() override;
    // Every workspace open in any window, so a connection's Safe Mode changes in all of them.
    static QList<Workspace*>& openWorkspaces();
    // A connection saved from its form: every workspace open on it takes the new settings.
    static void profileSaved(const rowan::ConnectParams& saved);
    void applyProfile(const rowan::ConnectParams& saved);

    // The workspace's own pane's table view; a split pane's is gridOf(view) and the rest.
    SettingsSurface* settings();  // the window's, every page built
    QTableView* grid() const { return mainSurface()->grid; }
    TableGridModel* model() const { return mainSurface()->model; }
    QueryView* queryView() const { return query_; }

    // Split panes: each its own SQL editor tabs, editors,
    // results and connection. The workspace's own pane keeps its tables too.
    QueryView* splitPane(Qt::Orientation orientation);  // beside (Horizontal) or below the focused pane
    // Its tabs move to the workspace's own pane; a running query asks first, unless forced.
    void closePane(QueryView* pane, bool force = false);
    // A tab from one pane to another, at at in its strip (-1: the end), as a drag or
    // Move to Next/Previous Pane does. A pane left with no tabs closes.
    void moveTabTo(QueryView* from, QObject* tab, QueryView* to, int at = -1);
    void focusPane(int step);                           // Ctrl+Alt+] and [
    QList<QueryView*> splitPanes() const { return panes_; }
    QueryView* activeView() const;
    // Ctrl+T: a SQL editor, or an empty tab, as Settings > General says.
    void newTab();                      // the pane with focus; the workspace's own otherwise
    StructureView* structureView() const { return mainSurface()->structure; }
    Inspector* inspector() const { return inspector_; }
    CommandPalette* palette() const { return palette_; }
    CompletionSource* completion() const { return completion_; }
    ActionRegistry* registry() const { return registry_; }
    QWidget* toolbarItem(const QString& id) const { return toolbarItems_.value(id); }
    const QList<QAction*>& paletteActions() const { return paletteActions_; }
    QWidget* leadingToolbar() const { return leadingGroup_; }
    QWidget* trailingToolbar() const { return trailingGroup_; }
    class CustomizeToolbar* customizeToolbar() const { return customizeToolbar_; }
    StatusPill* statusPill() const { return pill_; }
    uikit::IconButton* safeModeButton() const { return safeModeButton_; }
    rowan::Session* session() const { return session_; }
    ConfirmSheet* confirmSheet() const { return confirm_; }
    VariablesSheet* variablesSheet() const { return variables_; }
    PromptSheet* promptSheet() const { return prompt_; }
    QueryEditSheet* queryEditSheet() const { return queryEdit_; }
    // Picking a shared folder and showing a file in Explorer; tests put their own in.
    static std::function<QString()>& folderChooser();
    static std::function<void(const QString& path)>& revealer();

    // Tables and other objects: staged, then committed with everything else.
    void newTable();
    void newView(bool materialized);
    void newFunction();
    void cloneTable(const rowan::TableRef& table);
    void truncateTable(const rowan::TableRef& table, bool ask = true);
    void dropTable(const rowan::TableRef& table, bool ask = true);
    void dropView(const rowan::TableRef& view, bool ask = true);
    void refreshView(const rowan::TableRef& view);
    void editSource(const rowan::TableRef& object, rowan::SourceKind kind, const QString& arguments);
    void dropProcedure(const rowan::TableRef& procedure, const QString& arguments);
    void dropSequenceOrType(const rowan::TableRef& object, bool type);
    void dropFunction(const rowan::TableRef& function, const QString& arguments);
    void newSchema();
    void renameSchema(const QString& schema);
    void dropSchema(const QString& schema);
    enum class Script { Create, Drop, Truncate, Select, Insert };
    void copyScript(const rowan::TableRef& table, Script script);
    void showAddMenu();
    bool isDraftTable(const rowan::TableRef& table) const;

    // The Items tab's own arrangement: pins and groups, per connection and database.
    struct ItemGroup {
        QString name;
        QStringList items;  // table keys (schema.name) and function keys
    };
    QStringList pinnedItems() const;
    void setPinned(const QString& key, bool pinned);
    QList<ItemGroup> itemGroups() const;
    void setItemGroups(const QList<ItemGroup>& groups);
    void newGroup(const QString& firstItem = {});
    void moveToGroup(const QString& item, const QString& group);  // an empty group takes it out
    void renameGroup(const QString& group);
    void removeGroup(const QString& group);
    void openOverview(const QString& schema, const QString& section);
    ItemOverview* itemOverview() const { return overview_; }
    const QList<rowan::SchemaInfo>& schemas() const { return schemas_; }
    WorkspaceSidebar* workspaceSidebar() const { return sidebarPanel_; }
    TableBar* tableBar() const { return mainSurface()->tableBar; }
    ConsoleLog* console() const { return console_; }
    uikit::JoinedButtons* commitControl() const { return commitControl_; }
    uikit::JoinedButtons* panelsControl() const { return panelsControl_; }
    FilterBar* filterBar() const { return mainSurface()->filterBar; }
    QWidget* filterRow() const { return mainSurface()->filterRow; }
    QStandardItemModel* itemsModel() const { return tree_; }
    QStandardItemModel* historyModel() const { return historyModel_; }
    void refreshSchema();
    uikit::EmptyState* emptyGrid() const { return mainSurface()->emptyGrid; }
    uikit::EmptyState* tableMessage() const { return mainSurface()->message; }  // why a table isn't showing
    PinnedColumns* pinned() const { return mainSurface()->pins; }
    TagStrip* tagStrip() const { return tagStrip_; }
    uikit::Spinner* exportSpinner() const;
    QLabel* readOnlyNotice() const { return mainSurface()->readOnlyNotice; }
    rowan::PendingChanges& pending() { return pending_; }
    CodePreview* codePreview() const { return review_; }
    ProcessList* processList() const { return processList_; }
    UserManagement* userManagement() const { return users_; }
    std::shared_ptr<const rowan::Catalog> catalog() const { return catalog_; }
    void showUserManagement();
    DatabaseSearch* databaseSearch() const { return search_; }
    void showDatabaseSearch();
    // The diagram of a schema, in a tab of its own.
    void showDiagram(const QString& schema = {});
    // The import wizards: a file picked, then its sheet; target preselects a table.
    void showImport(rowan::import::Kind kind, const rowan::TableRef& target = {});
    ImportSheet* importSheet() const { return importSheet_; }
    // The export wizard, these tables and views checked to start.
    void showExportWizard(const QList<rowan::TableRef>& checked);
    ExportSheet* exportSheet() const { return exportSheet_; }
    // The import wizard on a file already chosen: a saved query's, or a history entry's.
    void importFile(rowan::import::Kind kind, const QString& path, const rowan::TableRef& target = {});
    void importSql(const QString& sql);  // through a file of its own in the temp folder
    // Notifications: the toolbar's bell and its list of jobs.
    void showNotifications();
    // The Metrics Board, in a tab of its own.
    void showMetricsBoard();
    MetricsBoard* metricsBoard() const { return metrics_; }
    NotificationsButton* notificationsButton() const { return bell_; }
    NotificationsPopover* notifications() const { return notifications_; }
    DiagramView* diagram() const { return diagram_; }
    // A staged edit to a table's draft: made now when it has one, else once its
    // structure is in. table is the name staged edits know it by.
    void editDraft(const rowan::TableRef& table, std::function<void(rowan::TableDraft&)> edit);
    // Ctrl+. and the editor's Cancel: what's running on the server, select picked.
    void showProcessList(int select = 0);
    DatabaseSheet* databaseSheet() const { return databaseSheet_; }
    Mode mode() const { return mainSurface()->mode; }
    // Preview: the pending SQL, with Commit and Discard.
    void openReview();
    // Ctrl+S: sends the pending changes; the preview opens only if they fail.
    void commitNow();
    void discardChanges();
    void undoChange();
    void redoChange();
    void pasteCells();
    void showFailedRow();
    void addRow();
    void deleteSelectedRows();
    // Goes to an editor tab: the current one, the last used, or a new one.
    void showQuery();
    void showData();
    void showStructure();
    void toggleInspector();
    void toggleConsole();
    void toggleLeftSidebar();
    void openPalette();
    QList<CommandPalette::Item> paletteItems();
    bool paletteLoading() const;
    void refreshPalette();
    void showFilter();
    void reloadWorkspace();
    void reloadTab();
    void reconnect();
    // Lost connection: the plain line, with the library's words behind Details.
    void showConnectionLost(const QString& error, bool detailed);
    void showDatabaseMenu();
    // Asks where to save, then exports the table or the shown result there.
    void exportCurrent();
    // Export Current Page: only the page the grid is showing.
    void exportCurrentPage();
    // No file dialog: for tests and the palette's callers that already chose.
    void exportTo(const QString& path);
    bool isExporting() const;
    // How a table opens: a click reuses a tab nothing has changed
    // in, a double-click keeps the tab, and Open in New Tab always makes one.
    enum class OpenHow { Reuse, Keep, NewTab };
    void openTable(const rowan::TableRef& table, OpenHow how = OpenHow::Reuse);
    // Opens a table filtered, like a foreign key's arrow or a URL with a filter.
    void openTableFiltered(const rowan::TableRef& table, const rowan::TableFilter& filter, OpenHow how = OpenHow::NewTab);
    bool isKept(const QString& key) const { return mainSurface()->kept.contains(key); }
    // Back and forward through the tabs this workspace has shown.
    void goBack();
    void goForward();
    // No table open. With a schema, the sidebar shows it.
    void showOverview(const QString& schema = {});
    static QString pageKey(const rowan::TableRef& table);
    static rowan::TableRef tableOfKey(const QString& key);  // pageKey's table back

    const rowan::ConnectParams& params() const { return params_; }
    QString title() const;
    // Its sidebar, for the window's sidebar to show while it's in front.
    WorkspaceSidebar* sidebarPanel() const { return sidebarPanel_; }
    QMenu* appMenu() const { return appMenu_; }
    // In front or not: its toolbar groups, pill and color strip follow.
    void setActive(bool active);
    bool isActive() const { return active_; }
    // The connection dropped or never came up; the database stack marks it.
    bool isLost() const { return lost_; }
    void placeTagStrip();
    // Asks about staged edits and running queries first; done(true) once it may go.
    void requestClose(std::function<void(bool)> done);
    // The close it agreed to was called off elsewhere: the next one asks again.
    void cancelClose() { closeConfirmed_ = false; }
    // Ctrl+S and the rest that read staged edits: a cell editor still open commits first.
    void commitOpenEditor(bool keep = true);
    // Saves what closing would lose: widths, editor text.
    void flush();
    // Its connection, database and table tabs, to reopen it at the next launch.
    QJsonObject sessionState() const;
    // panes: each split pane's tab order and the tab in front. Tabs that go in a split pane
    // wait until the panes are back, which is after the own pane's editor tabs load.
    void restorePages(const QJsonArray& pages, const QString& current, const QStringList& order = {},
                      const QJsonArray& panes = {});
    // The Queries list's Copy and Insert into SQL Editor, for a saved query by its path.
    void copySaved(const QString& path);
    void insertSaved(const QString& path);

signals:
    void closed();
    void connectionsRequested();  // the connection list, Ctrl+Shift+K
    void disconnectRequested();   // Ctrl+Alt+.: this workspace closes, back to the list if it was the last
    // Connection > New… (empty id) and Edit…: the connection form, in the connection list.
    void connectionFormRequested(const QString& profileId);
    void newWindowRequested();    // Ctrl+N
    void titleChanged();
    void lostChanged();
    void sessionChanged();  // a tab opened, closed or switched: what the next launch reopens
    void databaseRequested(const QString& database);  // open it in a workspace of its own
    void workspaceStep(int step);                     // Ctrl+Shift+] and [
    void quitRequested();                             // Ctrl+Q
    void workspacesRequested();                       // Ctrl+Shift+\

protected:
    QString readOnlyNote() const;

private:
    void buildActions();
    QMenu* buildMenu();
    void buildToolbar();
    // The toolbar's items as Settings' Customize Toolbar lists them, placed again
    // whenever it changes; items left out wait in a hidden holder.
    void applyToolbar();
    // The grid's own keys, from the keymap: Return or Tab edits, Ctrl+Up and Ctrl+Down go
    // to the first and last row, Esc deselects. Answered by the grid, never mid-edit.
    bool gridKey(QTableView* grid, QKeyEvent* key);
    void setStatusColor(const QString& tag);
public:
    void setViewEncoding(const QString& name);  // Connection > View Using Encoding; empty is UTF-8
    int closedTableCount() const;  // table tabs Reopen Closed Tab remembers, for tests
private:
    // Results through the export wizard, one after another on their tab.
    void exportResults(const rowan::exportjob::Plan& plan, const QList<int>& results, const QStringList& files);
    void exportNextResult();
    std::unique_ptr<QTemporaryFile> historyImport_;
    ExportSheet* exportSheetFor();
    struct ResultExport {
        QPointer<QueryTab> tab;
        rowan::exportjob::Plan plan;
        QList<std::pair<int, QString>> queue;  // result index, file
        QMetaObject::Connection link;          // the tab's exportFinished, while this runs
    };
    std::optional<ResultExport> resultExport_;
    QStringList sequenceNames() const;  // schema.name, for a default's Advanced…
    QAction* fullScreenAction_ = nullptr;
    void showCustomizeToolbar();
    QHash<QString, QWidget*> toolbarItems_;
    QWidget* toolbarStash_ = nullptr;
    // Items that didn't fit, shown in the » menu at the toolbar's end.
    void fitToolbar();
    void showToolbarOverflow();
    QList<QPointer<QWidget>> overflowed_;
    uikit::IconButton* overflowButton_ = nullptr;
public:
    uikit::IconButton* toolbarOverflow() const { return overflowButton_; }
private:
    bool statusShown_ = true;
    class CustomizeToolbar* customizeToolbar_ = nullptr;
    void connectSession();
    void showDatabases(const QStringList& names);
    void showSchemas(const QList<rowan::SchemaInfo>& schemas);
    void fillItems();
    void showDescription(const rowan::TableDescription& description);
    void onItemClicked(const QModelIndex& index);
    void onQueryClicked(const QModelIndex& index);
    void loadSavedQueries();
    void showSavedQueries(const rowan::QueryListing& listing);
    void showQueriesMenu(const QPoint& pos);
    void showQueriesSettings(QMenu* menu);
    QString ownQueriesRoot();
    void runSaved(const QString& path);
    void withSavedSql(const QString& path, std::function<void(const QString& sql)> use);
    void newSaved(const QString& root, const QString& folder);
    void editSaved(const QString& path);
    void deleteSaved(const QString& path);
    void newQueryFolder(const QString& root, const QString& parent);
    void renameQueryFolder(const QString& root, const QString& folder);
    void deleteQueryFolder(const QString& root, const QString& folder);
    void addSharedFolder();
    void showItemsMenu(const QPoint& pos);
    void addArrangeActions(QMenu* menu, const QString& key, const QString& group);
    void loadHistory();
    void showHistoryMenu(const QPoint& pos);
    void deleteSidebarRow();
    QList<QueryView*> allViews() const;
    void resultStaged();
    QString historyToSave_;  // a History statement going into Queries; null otherwise
    void openHistory(const QModelIndex& index);
    void showStatusMenu();
    void switchDatabase(const QString& name, bool stopConfirmed = false);
    void activatePage(const QString& key);
    void loadTable(const rowan::TableRef& table);
    void enterQuery();
    void setTableMode(Mode mode);
    void selectInSidebar(const rowan::TableRef& table);
    void updateStatus(int elapsedMs);
    void updateCountButton();
    void describeAgain();
    void updateRowRange();  // the bar's "rows 1,201–1,240", as the grid scrolls
    void updateQueryStatus();
    void updateChanges();
    void updateEditing();
    void updatePanels();
    void updatePill();
    void commitReviewed();
    void sendCommit();
    // asWrite: every statement is asked about, as a kill is, even under Mode 2.
    void guardStatements(const QStringList& statements, std::function<void()> proceed, bool asWrite = false);
    void runDatabaseStatement(const QString& sql, const QString& select);
    void onExecuted(const QString& sql, const QString& error);
    void onCommitted(const rowan::CommitResult& result);
    void showGridMenu(const QPoint& pos);
    void revealFailedRow();
    void confirmUnsaved(std::function<void()> discard, std::function<void()> cancelled = {}, int count = -1);
    void dropPending();
    QList<int> selectedRows() const;
    QString widthsKey() const;
    void loadWidths();
    void saveWidths();
    void applyWidths();
    void fitColumns();
    void fitColumnsFrom(int firstRow, bool widenOnly = false);
    void widenColumnsToPage();
    static int cellPadding();
public:
    void fitColumnsToView();  // header menu: Size All Columns to Fit
private:
    int placeholderWidth(int column) const;
    bool blockIncomplete();
    void makeRoomForDefault();
    void onSectionResized(int section, int oldSize, int newSize);
    void showMessage(const QString& icon, const QString& text);
    void refreshInspector();
    void inspectStructure();
    void inspectLastRun();
    QUrl structureLink(const QString& list, const QString& name, const rowan::TableRef& table = {}) const;
    void followStructureLink(const QUrl& link);
    void updateEmptyGrid();
    void updateExportButton();
    void requestStructure(const rowan::TableRef& table, bool force = false);
    void showExportProgress(qint64 rows);
    void finishExport(const rowan::ExportResult& result);
    void showTransientState(const QString& text, int state);
public:
    // The toolbar's lock: the connection's Safe Mode. Leaving Safe Mode 1 or 2 takes the password.
    void showSafeModeMenu();
    void chooseSafeMode(rowan::SafeMode mode);
    void applySafeMode(rowan::SafeMode mode);
    void updateSafeModeButton();
    void commitGuarded();  // the plan through Safe Mode, then sent
private:
    bool notingNow() const;
    bool liveContext(int context) const;
    // Tab runs through the window as it reads, whatever order the widgets were made in.
    void orderTabChain();
    QTimer* tabChainTimer_ = nullptr;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    uikit::FramelessWindow* host_;
    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    QMenu* appMenu_ = nullptr;
    QWidget* leadingGroup_ = nullptr;   // its buttons on the toolbar's left
    QWidget* trailingGroup_ = nullptr;  // and on its right
    bool active_ = false;
    rowan::Session* session_ = nullptr;
    rowan::ServerInfo server_;
    QHash<QString, qint64> estimates_;  // schema.table -> server's row estimate

    QPointer<QueryTab> lastEditor_;
    bool hasChangesFor(const rowan::TableRef& table) const;
    // Where each table tab was: back to it on return.
    struct ViewState {
        int topRow = 0;
        int currentRow = -1;
        int currentColumn = 0;
        int sortSection = -1;
        Qt::SortOrder sortOrder = Qt::AscendingOrder;
        QList<rowan::SortKey> sorts;  // every sort column, Sort Multiple Columns' too
        int scrollX = 0;
    };

    // One pane's table view: its grid, filter bar, structure, bar, and what it shows.
    // The workspace's own pane has one; Workspace acts on the current one, ts_.
    struct TableSurface {
        QueryView* view = nullptr;          // the pane whose table tabs it shows
        QWidget* box = nullptr;             // a split pane's: its strip, this stack and the bar; the own pane's is null
        rowan::Session* session = nullptr;  // pages, descriptions and structure; the workspace's own for its own pane
        bool ownSession = false;            // a split pane's, opened the first time it shows a table
        bool sessionOpen = false;
        // Widgets
        FilterBar* filterBar = nullptr;
        QWidget* filterRow = nullptr;
        QStackedWidget* stack = nullptr;
        uikit::EmptyState* message = nullptr;
        QWidget* gridPage = nullptr;
        QLabel* readOnlyNotice = nullptr;
        QLabel* failureNotice = nullptr;
        QTableView* grid = nullptr;
        TableGridModel* model = nullptr;
        StructureView* structure = nullptr;
        TableBar* tableBar = nullptr;
        PinnedColumns* pins = nullptr;
        uikit::EmptyState* emptyGrid = nullptr;
        uikit::Spinner* loading = nullptr;      // over the grid while a sort or filter loads
        QString statusTail;                     // the bar's info after the row range
        uikit::EmptyState* emptyTab = nullptr;  // what an empty tab shows
        QTimer* saveWidthsTimer = nullptr;
        // What it shows
        QString currentTable;
        qint64 estimatedRows = -1;
        rowan::TableRef openTable;
        QHash<QString, int> columnWidths;  // what the grid shows now, by column name
        QHash<QString, int> savedWidths;   // the subset the user sized, persisted
        bool applyingWidths = false;
        bool needsFit = false;
        int fittedRows = 0;  // rows there at the last fit, so a page landing widens to just that page
        Mode mode = ModeData;
        QHash<QString, rowan::TableRef> pageTables;  // open table tabs, by page key
        QHash<QString, rowan::TableRef> closedTables;  // closed ones, for Reopen Closed Tab
        QHash<QString, Mode> pageModes;              // Data or Structure, per table tab
        std::optional<Mode> nextMode;                // for a table about to open
        QSet<QString> kept;                          // table tabs a click won't reuse
        QHash<QString, ViewState> viewStates;
        std::optional<ViewState> restoring;          // for the table loading now
        rowan::Session* countSession = nullptr;
        quint64 countToken = 0;
        bool counting = false;
        int pendingScroll = -1;
        std::optional<std::pair<rowan::TableRef, rowan::TableFilter>> pendingFilter;
        bool restoringPins = false;
        rowan::TableRef structureRequested;
        std::optional<std::pair<StructureView::Selected, QString>> pendingPick;  // for a table still loading
        bool draftOpened = false;                    // the open tab is a table not made yet
    };
    // Owned here, so they live as long as the members they replaced did.
    std::vector<std::unique_ptr<TableSurface>> ownedSurfaces_;
    QList<TableSurface*> surfaces_;
    TableSurface* ts_ = nullptr;
    // While one lives, s is the current table view. After, the one with the focus is,
    // since what ran may have moved it; or the one before, when focus is elsewhere.
    struct SurfaceScope {
        Workspace* w;
        TableSurface* was;
        SurfaceScope(Workspace* workspace, TableSurface* s) : w(workspace), was(std::exchange(workspace->ts_, s)) { ++w->scopes_; }
        // Only the outermost follows the focus; an inner one is inside work still meant for was.
        ~SurfaceScope() { w->ts_ = --w->scopes_ ? was : w->focusedSurface(was); }
        SurfaceScope(const SurfaceScope&) = delete;
    };
    // A handler that runs with s current: a signal from one pane's table view acts on that view.
    template <typename R, typename... A>
    auto on(TableSurface* s, R (Workspace::*slot)(A...)) {
        return [this, s, slot](A... args) {
            if (!surfaces_.contains(s)) return;  // its pane closed while this was on its way
            SurfaceScope scope(this, s);
            (this->*slot)(args...);
        };
    }
    template <typename F, typename R, typename C, typename... A>
    auto onCall(TableSurface* s, F f, R (C::*)(A...) const) {
        return [this, s, f](A... args) {
            if (!surfaces_.contains(s)) return;
            SurfaceScope scope(this, s);
            f(args...);
        };
    }
    template <typename F>
    auto on(TableSurface* s, F f) {
        return onCall(s, f, &F::operator());
    }
    void wireSurfaceTop(TableSurface* s);
    void wireSurfaceBar(TableSurface* s);
    void wireSurfaceView(TableSurface* s);
    void wireSurfaceInspect(TableSurface* s);
    void wireSurfacePins(TableSurface* s);
    void wireSurfaceModel(TableSurface* s);
    void wireGridKeys(TableSurface* s);
    void wireGridDelegate(TableSurface* s, GridDelegate* delegate);
    TableSurface* addSurface(QueryView* view);  // a split pane's table view, in a box of its own
    void removeSurface(TableSurface* s);
    void connectSurfaceSession(TableSurface* s);
    void reloadAfterSchema();  // the current table view, after a structure commit
    // Tabs of tables renamed by a commit take the new names, in every pane.
    void followRenamedTables(const QList<std::pair<rowan::TableRef, rowan::TableRef>>& renamed);
    void ensureSurfaceSession();                // the current one's connection, opened when first needed
    TableSurface* mainSurface() const { return surfaces_.front(); }
    TableSurface* surfaceFor(const QueryView* view) const;
    TableSurface* focusedSurface(TableSurface* otherwise) const;  // the one whose pane has the focus
    int scopes_ = 0;                                                // SurfaceScopes alive
public:
    // A split pane's box: its tab strip, its table view's pages and its editors, and the bar.
    QWidget* paneBox(QueryView* view) const;
    // The table view showing in a pane, for tests: its grid and model.
    QTableView* gridOf(QueryView* view) const;
    TableGridModel* modelOf(QueryView* view) const;
    TableBar* tableBarOf(QueryView* view) const;
private:

    void saveViewState();
    // The filter bar per table: its rows, what's applied, whether it's open.
    QString filtersKey() const;
    void saveFilters();
    void applyFilter(const rowan::TableFilter& filter);
    void setFilterNow(const rowan::TableFilter& filter);
    void hideFilters();
    void updateFilterButton();
    // Structure edits: staged as drafts, shown from them.
    void showStructureDraft();
    void showStructureDrafts();  // every pane's
    void stageDraft(const rowan::TableDraft& draft);
    bool structureEditable() const;
    void updateAddButton();
    void editForeignKey(int row);
    ForeignKeySheet* foreignKeySheet_ = nullptr;
public:
    ForeignKeySheet* foreignKeySheet() const { return foreignKeySheet_; }
    rowan::CommitPlan commitPlan() const;  // what Commit would send now
private:
    void runAfterCommit();
    void schemaCommitted();
    rowan::CommitPlan committingPlan_;
    bool committingSchema_ = false;
    QList<rowan::DdlStep> afterCommit_;
    void inspectTableRows();
    void quickLook(const QModelIndex& index);
    void quickLookResult(QTableView* table, const QModelIndex& index);
    void inspectColumns();
    QuickLook* quickLook_ = nullptr;
    QPersistentModelIndex quickLookCell_;
    QPointer<ResultModel> quickLookResult_;  // set when the cell is a query result's
public:
    QuickLook* quickLookPanel() const { return quickLook_; }
private:
    void onDetailEdited(int column, const QString& value);
    QList<int> detailRows_;  // the rows the row detail edits
    QList<int> detailColumns_;  // or the Structure columns its form edits
    QList<int> detailFields_;   // the grid column behind each field; hidden columns have none
    QPointer<ResultModel> detailResult_;  // a result's rows, when it's those it edits
    void inspectResultRows(QTableView* view, ResultModel* result);
    // Rows and cells: copy as, paste rows, duplicate, Set Value.
    void copyAs(gridclipboard::Format format);
    void pasteRows();
    void duplicateRows();
    void showSetValueMenu(const QModelIndex& index, const QPoint& globalPos);
    void addSetValueItems(QMenu* menu, const QModelIndexList& cells);
    void chooseDate(const QModelIndexList& cells, const QPoint& globalPos);
    void loadFileInto(const QModelIndex& cell);
    bool pageOnly_ = false;  // the next export is the shown page
    GridOptions::DefaultOrder defaultOrder_ = GridOptions::instance().defaultOrder();
    // Copy Column Values: every value of one column, read on its own connection.
    void copyColumnValues(int column);
    rowan::Session* copySession_ = nullptr;
public:
    bool isCopyingColumn() const { return copySession_ != nullptr; }
private:
    // Hidden columns, remembered per table like pins.
    QString hiddenKey() const;
    void restoreHidden();
    void saveHidden();
    void showColumnFilter();
    void showSortSheet();
    SortSheet* sortSheet_ = nullptr;
public:
    void setColumnShown(int column, bool shown);
    void showAllColumns();
    bool isColumnShown(int column) const;
    SortSheet* sortSheet() const { return sortSheet_; }
private:
    // Paging and counts in the bottom bar.
    void nextPage();
    void previousPage();
    void showPageSettings();
    void startCount(bool asked);
    void cancelCount();
    QString countKey() const;
    QHash<QString, qint64> counts_;  // exact counts by table and filter
    void followForeignKey(const QModelIndex& index);
    void addQuickFilters(QMenu* menu, const QModelIndex& index);
    void filterWithColumn(int column);
    void updateForeignKeys();
    std::shared_ptr<const rowan::Catalog> catalog_;
    void showFilterSql();
public:
    bool isCounting() const { return ts_->counting; }
    qint64 exactCount() const { return counts_.value(countKey(), -1); }
private:
    void restoreViewState();
    // Tab history: "page:<key>" or "editor:<id>".
    QStringList history_;
    int historyAt_ = -1;
    bool navigating_ = false;
    void remember(const QString& place);
    void goTo(int at);

    ActionRegistry* registry_ = nullptr;
    StatusPill* pill_;
    uikit::IconButton* safeModeButton_ = nullptr;
    WorkspaceSidebar* sidebarPanel_;
    QStandardItemModel* tree_;
    QueriesModel* savedModel_;
    QStandardItemModel* historyModel_;
    QTimer* historyTimer_;
    QList<rowan::SchemaInfo> schemas_;
    QString itemsSchema_;
    QStringList databases_;
    QHash<QString, rowan::SavedQuery> saved_;  // by path
    rowan::QueryListing listing_;
    QueryView* query_;
    QSplitter* panesRoot_ = nullptr;   // the workspace's own pane and any split ones
    QWidget* mainPane_ = nullptr;
    QWidget* mainStrip_ = nullptr;     // the own pane's tab strip: across the top, or over its pane when split
    QVBoxLayout* mainPaneLayout_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;
    QList<QueryView*> panes_;
    QHash<QueryView*, QPair<int, int>> paneOrigin_;  // its orientation, and the pane it was split from
    QPointer<QueryView> activePane_;
    QPointer<QueryView> saveTarget_;   // which pane asked for Save Query
    bool restoringPanes_ = false;
    // The split panes are back from last time, each with its editor tabs.
    bool panesReady_ = false;
    QList<std::function<void()>> whenPanesReady_;
    void checkPanesReady();
    // Split panes' tabs from the session, until their panes are back; saved as they are meanwhile.
    QJsonArray waitingPages_;
    QJsonArray waitingPanes_;
    void restorePanePages();
    void refreshOverview();
    void wirePane(QueryView* view);
    void wireTabMoves(QueryView* view);
    void moveTableTab(QueryView* from, const QString& key, QueryView* to, int at);
    QueryView* addPane(Qt::Orientation orientation, int pane, QueryView* from);
    void placeMainStrip();
    // Only the tab strip at the top right runs under the tag's label, so only it keeps clear.
    QueryView* cornerPane() const;
    void reserveTagRoom();
    void savePanes();
    void restorePanes();
    // Pane sizes: every split's sizes, in the order the splits are walked.
    QList<QSplitter*> paneSplits() const;
    void watchSplit(QSplitter* split);
    void savePaneSizes();
    void restorePaneSizes();
    QString panesKey() const;
    QString paneSizesKey() const;
    Inspector* inspector_;
    ConsoleLog* console_;
    CommandPalette* palette_;
    CompletionSource* completion_;
    TagStrip* tagStrip_ = nullptr;
    bool pinKeySetting_ = true;  // as last applied, to tell its changes from others
    QString pinsKey() const;
    QList<int> keyColumns() const;
    void restorePins();
    void savePins();
    void keySettingChanged();
    QTimer* inspectTimer_ = nullptr;
    uikit::JoinedButtons* commitControl_;
    uikit::JoinedButtons* panelsControl_;
    uikit::IconButton* databaseButton_;
    uikit::IconButton* queryExport_;  // the editor's bar has its own
    uikit::Spinner* querySpinner_;
    rowan::Session* exportSession_ = nullptr;  // a table export reads on its own connection
    QString exportFile_;
    QPointer<QueryTab> exportingTab_;
    QList<QAction*> paletteActions_;
    SettingsSurface* settings_ = nullptr;
    ConfirmSheet* confirm_;
    VariablesSheet* variables_ = nullptr;
    PromptSheet* prompt_;
    ItemOverview* overview_ = nullptr;
    QList<rowan::SchemaInfo> allSchemas_;  // system schemas too; schemas_ is what the options show
    QString itemsKey(const QString& what) const;
    void rememberRecent(const rowan::TableRef& table);
    bool recentWaiting_ = false;  // Recent waits for the pointer to leave the list
    void fitConsole();
    // Split panes each keep their minimum: the window can't shrink past what they need.
    void fitWindowToPanes();
    SettingsSurface* windowSettings(bool pagesLater);
    void prepareSettings();
    QSplitter* consoleSplit_ = nullptr;
    int consoleWanted_ = 0;  // the console height the user picked
    void showItemOverview(const QString& key);
    void loadSchemaItems();
    void stageObject(const rowan::ObjectChange& change);
    void openDraftTable(const rowan::TableRef& table);
    rowan::TableRef scriptFor_;                 // Copy Script As CREATE, waiting for the DDL
    Script scriptKind_ = Script::Create;
    QSet<QString> sourceTabs_;           // views and functions whose source is on its way
    SaveQuerySheet* saveSheet_;
    QueryEditSheet* queryEdit_;
    CodePreview* review_;
    ProcessList* processList_ = nullptr;
    UserManagement* users_ = nullptr;
    DatabaseSearch* search_ = nullptr;
    DiagramView* diagram_ = nullptr;
    ImportSheet* importSheet_ = nullptr;
    ExportSheet* exportSheet_ = nullptr;
    NotificationsButton* bell_ = nullptr;
    NotificationsPopover* notifications_ = nullptr;
    MetricsBoard* metrics_ = nullptr;
    void showMetricsPage();
    // Ctrl+T, when Settings says an empty tab: a blank tab the next table opened replaces.
    void openEmptyTab();
    void showEmptyPage();
    int emptyTabs_ = 0;
    QPointer<Job> exportJob_;  // the quick export's, from a SQL editor or exportTo
    void openExportWizard(const QList<rowan::TableRef>& checked, bool fromTable, int rows);
    QString diagramSchema_;
    void showDiagramPage(const QString& key);
    void refreshDiagram();
    void wireDiagram();
    void addDiagramTable(const QString& schema);
    void toggleDropTable(const rowan::TableRef& table);
    rowan::Session* draftSession_ = nullptr;  // structures for drafts the diagram edits
    QHash<QString, QList<std::function<void(rowan::TableDraft&)>>> draftEdits_;  // waiting for their structure
    QHash<QString, QList<std::function<void(const rowan::TableStructure&)>>> structureWaits_;  // the same, read-only
    void ensureDraftSession();
    void withStructure(const rowan::TableRef& table, std::function<void(const rowan::TableStructure&)> then);
    void refreshPreview();  // the popover and its window, from what's staged now
    QRect previewAnchor() const;
    DatabaseSheet* databaseSheet_;
    QString databaseStatement_;  // the CREATE, ALTER or DROP DATABASE in flight
    QString databaseSelect_;     // the database to pick once the list comes back
    rowan::PendingChanges pending_;
    QHash<QString, rowan::TableInfo::Kind> tableKinds_;
    QString overviewSchema_;  // the schema shown when no table is open
    bool closeConfirmed_ = false;
    bool restoringPages_ = false;  // restorePages: tabs go in without loading
    QString frontTab() const { return frontTabOf(query_); }
    QString frontTabOf(const QueryView* view) const;
    bool openOtherPage(const QString& key, bool select);
    QTimer* runTicker_ = nullptr;   // the pill's seconds while a query runs
    QPointer<QueryTab> timedRun_;
    QElapsedTimer runClock_;
    bool runShown_ = false;        // the pill says Running
    bool reconnecting_ = false;  // Reconnect was asked for: a failure says why
    bool everConnected_ = false;  // opened at least once, so a later failure is a reconnect
    bool showingConnecting_ = false;  // the "Connecting to…" message is up, for opened to replace
    bool lost_ = false;  // the connection is gone or never came up: the pill keeps saying so
    void setLost(bool lost);
    // Questions about this workspace's connection, asked once it's in front, not over another.
    void askInFront(std::function<void()> ask);
    QList<std::function<void()>> askWhenFront_;
    std::function<void()> frontAsk_;  // the one up now, asked again if another workspace comes in front
    // The host key question this workspace waits to ask, until another workspace's answer settles it.
    void followHostKeyAnswer();
    int hostKeyAsk_ = 0;  // which failure's question still stands; 0 when none does
    QString hostKeyError_;
    int hostKeyAsOf_ = -1;
    rowan::TableRef clickedItem_;  // the table the sidebar's last click opened
    QElapsedTimer clickedAt_;
    bool revealFailure_ = false;  // select the failed row once its table loads
    QList<rowan::TableChanges> committing_;  // what the commit in flight sends
    QString transientState_;
};
