#pragma once

#include <QJsonObject>
#include <QList>

#include <functional>

#include "Session.h"
#include "Workspace.h"
#include "uikit/FramelessWindow.h"

class DatabaseStack;
class FilterBar;
class SortSheet;
class ForeignKeySheet;
class QuickLook;
class QStackedWidget;

// A window of workspaces: one connection and database each, one in front. The
// database stack down the left edge switches between them once there are two.
// Most accessors speak for the workspace in front.
class MainWindow : public uikit::FramelessWindow {
    Q_OBJECT
public:
    using Mode = Workspace::Mode;
    static constexpr Mode ModeData = Workspace::ModeData;
    static constexpr Mode ModeStructure = Workspace::ModeStructure;
    static constexpr Mode ModeQuery = Workspace::ModeQuery;

    MainWindow(rowan::Session::DriverFactory factory, rowan::ConnectParams params, QWidget* parent = nullptr);

    // Opens another workspace in this window and brings it to the front.
    Workspace* addWorkspace(const rowan::ConnectParams& params);
    Workspace* current() const { return current_; }
    QList<Workspace*> workspaces() const { return workspaces_; }
    void setCurrent(Workspace* workspace);
    void step(int delta);
    // Asks the workspace first; the window closes with its last one. closed runs once
    // it has gone, last saying whether it was the window's last.
    void closeWorkspace(Workspace* workspace, std::function<void(bool last)> closed = {});
    // Each in turn, stopping at the first that says no; keep comes back to the front.
    void closeWorkspaces(const QList<Workspace*>& doomed, Workspace* keep = nullptr);
    // Every workspace's questions, in turn; done(true) when the window may go. Nothing
    // closes here: approveClose then close does that, as quitting does for every window.
    void requestClose(std::function<void(bool)> done);
    void approveClose() { closeApproved_ = true; }
    // A close agreed to and then called off: the questions come again next time.
    void cancelClose();
    // As saveGeometry left it, then kept on a screen that's there now.
    // exact: the window's own rect from its session, when there is one; it wins over the saved frame.
    void restoreSavedGeometry(const QByteArray& geometry, const QRect& exact = {});
    // The same connection and database, in a window of its own.
    void moveToNewWindow(Workspace* workspace);
    void showWorkspaces();
    // The workspace open on that connection and database, in any window, brought to the
    // front; null when there's none. One per database: two would share its editor tabs.
    static Workspace* focusOpen(const rowan::ConnectParams& params);
    QJsonObject sessionState() const;
    DatabaseStack* databaseStack() const { return stack_; }

    // The workspace in front, for callers that think in one connection.
    SettingsSurface* settings() const { return current_->settings(); }
    QTableView* grid() const { return current_->grid(); }
    TableGridModel* model() const { return current_->model(); }
    QueryView* queryView() const { return current_->queryView(); }
    StructureView* structureView() const { return current_->structureView(); }
    Inspector* inspector() const { return current_->inspector(); }
    CommandPalette* palette() const { return current_->palette(); }
    CompletionSource* completion() const { return current_->completion(); }
    ActionRegistry* registry() const { return current_->registry(); }
    StatusPill* statusPill() const { return current_->statusPill(); }
    WorkspaceSidebar* workspaceSidebar() const { return current_->workspaceSidebar(); }
    TableBar* tableBar() const { return current_->tableBar(); }
    ConsoleLog* console() const { return current_->console(); }
    uikit::JoinedButtons* commitControl() const { return current_->commitControl(); }
    uikit::JoinedButtons* panelsControl() const { return current_->panelsControl(); }
    FilterBar* filterBar() const { return current_->filterBar(); }
    SortSheet* sortSheet() const { return current_->sortSheet(); }
    QuickLook* quickLook() const { return current_->quickLookPanel(); }
    ForeignKeySheet* foreignKeySheet() const { return current_->foreignKeySheet(); }
    QWidget* filterRow() const { return current_->filterRow(); }
    QStandardItemModel* itemsModel() const { return current_->itemsModel(); }
    QStandardItemModel* historyModel() const { return current_->historyModel(); }
    uikit::EmptyState* emptyGrid() const { return current_->emptyGrid(); }
    PinnedColumns* pinned() const { return current_->pinned(); }
    TagStrip* tagStrip() const { return current_->tagStrip(); }
    uikit::Spinner* exportSpinner() const { return current_->exportSpinner(); }
    QLabel* readOnlyNotice() const { return current_->readOnlyNotice(); }
    rowan::PendingChanges& pending() { return current_->pending(); }
    CodePreview* codePreview() const { return current_->codePreview(); }
    Mode mode() const { return current_->mode(); }
    void refreshSchema() { current_->refreshSchema(); }
    void openReview() { current_->openReview(); }
    void commitNow() { current_->commitNow(); }
    void discardChanges() { current_->discardChanges(); }
    void undoChange() { current_->undoChange(); }
    void redoChange() { current_->redoChange(); }
    void pasteCells() { current_->pasteCells(); }
    void showFailedRow() { current_->showFailedRow(); }
    void addRow() { current_->addRow(); }
    void deleteSelectedRows() { current_->deleteSelectedRows(); }
    void showQuery() { current_->showQuery(); }
    void showData() { current_->showData(); }
    void showStructure() { current_->showStructure(); }
    void toggleInspector() { current_->toggleInspector(); }
    void toggleConsole() { current_->toggleConsole(); }
    void toggleLeftSidebar() { current_->toggleLeftSidebar(); }
    void openPalette() { current_->openPalette(); }
    void showFilter() { current_->showFilter(); }
    void reloadWorkspace() { current_->reloadWorkspace(); }
    void reloadTab() { current_->reloadTab(); }
    void reconnect() { current_->reconnect(); }
    void showDatabaseMenu() { current_->showDatabaseMenu(); }
    void exportCurrent() { current_->exportCurrent(); }
    void exportTo(const QString& path) { current_->exportTo(path); }
    bool isExporting() const { return current_->isExporting(); }
    using OpenHow = Workspace::OpenHow;
    void openTable(const rowan::TableRef& table, OpenHow how = OpenHow::Reuse) { current_->openTable(table, how); }
    void openTableFiltered(const rowan::TableRef& table, const rowan::TableFilter& filter, OpenHow how = OpenHow::NewTab) {
        current_->openTableFiltered(table, filter, how);
    }
    void showOverview(const QString& schema = {}) { current_->showOverview(schema); }

signals:
    void closed();
    void quitRequested();  // Ctrl+Q: the app asks every window, then quits
    void sessionChanged();  // moved, resized, or its workspaces or tabs changed: worth saving
    void connectionsRequested(MainWindow* into);  // open a connection as a workspace here
    void connectionFormRequested(MainWindow* into, const QString& profileId);  // New… or Edit…, in the list
    void newWindowRequested();
    // A workspace to carry on in a window of its own.
    void detachRequested(const rowan::ConnectParams& params, const QJsonObject& state);

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void moveEvent(QMoveEvent* event) override;

private:
    void updateStack();
    void finishClose(Workspace* workspace);

    rowan::Session::DriverFactory factory_;
    DatabaseStack* stack_;
    QStackedWidget* pages_;
    QStackedWidget* sidebars_;
    QList<Workspace*> workspaces_;
    Workspace* current_ = nullptr;
    bool closing_ = false;
    bool closeApproved_ = false;
    // Its rect when last neither maximized nor full screen. Qt's own normal geometry is off by
    // the top border this window doesn't have.
    QRect lastNormal_;
    void noteNormal();
    bool stopJobs_ = false;  // Stop and Close was chosen: the jobs stop once the window goes
};
