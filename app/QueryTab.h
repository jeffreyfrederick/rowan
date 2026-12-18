#pragma once

#include <QDateTime>
#include <QWidget>

#include <functional>

#include <optional>

#include "LocalStore.h"
#include "ChartSpec.h"
#include "QueryParams.h"
#include "ResultModel.h"
#include "Session.h"

class QFrame;
class QLabel;
class QPlainTextEdit;
class ResultSearch;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QTableView;
class ResultModel;
class AppendedResults;
class FindBar;
class Completer;
class PinnedColumns;
class ErrorBanner;
class CompletionSource;
class SqlEditor;

namespace uikit {
class EmptyState;
}

// One editor and its results, on a connection of its own so an open cursor or a
// user's transaction can't touch table browsing.
namespace uikit {
class SegmentedControl;
}
class ResultChart;

class QueryTab : public QWidget {
    Q_OBJECT
public:
    QueryTab(rowan::Session::DriverFactory factory, rowan::ConnectParams params, rowan::LocalStore* store,
             const rowan::TabRecord& record, QWidget* parent = nullptr);
    uikit::EmptyState* resultMessage() const { return resultMessage_; }  // "Running…" and the like, over the results

    // Asks a question in a sheet; choice is the button's index, or -1 when dismissed.
    // destructive: the index of the button that destroys something, or -1.
    using Confirm = std::function<void(const QString& title, const QString& text, const QStringList& buttons,
                                       std::function<void(int choice)>, int destructive)>;
    void setConfirm(Confirm confirm) { confirm_ = std::move(confirm); }
    // Hears the statements of a run that change anything, before they go; it calls
    // proceed to let them, or drops it to stop. Unset, everything runs.
    using Guard = std::function<void(const QStringList& writes, std::function<void()> proceed)>;
    void setGuard(Guard guard) { guard_ = std::move(guard); }
    // Asks for query parameters' values; done runs on Apply, and Cancel drops it.
    using AskValues = std::function<void(const QString& connection, const QStringList& names,
                                         std::function<void(const QHash<QString, QString>& values)> done)>;
    void setAskValues(AskValues ask) { askValues_ = std::move(ask); }
    // The workspace's staged changes: results from one table with its key edit into them.
    void setStaged(rowan::PendingChanges* staged) { staged_ = staged; }
    void stagedChangedElsewhere();  // undo, redo or discard: results repaint
    void applyCommitted(const QList<ResultModel::Committed>& committed);
    ResultModel* currentModel() const;
    // Data or Chart, for the result showing.
    bool showsChart() const;
    ResultChart* chart() const { return chart_; }
    uikit::SegmentedControl* viewSwitch() const { return viewSwitch_; }
    // Where Export saves the chart; tests put their own in.
    static std::function<QString(const QString& suggested)>& imageChooser();
    // Where Export… in the Message view saves; tests put their own in.
    static std::function<QString(const QString&)>& messageChooser();
    QPlainTextEdit* messageView() const { return messages_; }
    // Search and Replace in the result shown (Ctrl+F on it, or the result bar's search).
    ResultSearch* resultSearch() const { return search_; }
    void openResultSearch();
    bool showsMessages() const;
    void deleteSelectedRows();
    void duplicateSelectedRows();
    void showTableMenu(const QPoint& pos);

    rowan::TabRecord& record() { return record_; }
    const rowan::TabRecord& record() const { return record_; }
    rowan::TabRecord snapshot() const;  // the record with the editor's current text
    // Changed since the last autosave took it; one that hasn't isn't copied again.
    bool changedSinceAutosave() const { return autosaveStamp() != autosaved_; }
    void markAutosaved() { autosaved_ = autosaveStamp(); }
    // Linked to a .sql file, a saved query's or one opened; empty file makes it scratch.
    void linkTo(const QString& file, const QString& savedSql);
    // A file that's written back as it's edited (a saved query, with Auto Save
    // Queries on) never shows as edited.
    void setAutosaves(bool autosaves);
    bool autosaves() const { return autosaves_; }
    bool isEdited() const;          // unsaved edits the user has to save
    bool differsFromFile() const;   // the text isn't what the file holds
    const QString& savedSql() const { return savedSql_; }
    void setConnection(const rowan::ConnectParams& params);
    // Settings saved for its connection, used the next time it connects; nothing is dropped now.
    void updateParams(const rowan::ConnectParams& params) { params_ = params; }
    const rowan::ConnectParams& params() const { return params_; }
    // The connection's id, for its settings; the record's key also names the database.
    QString connectionId() const { return params_.profile.id.isEmpty() ? params_.profile.name : params_.profile.id; }
    // Lets the connection go, results kept; the next run opens a new one. Not while running.
    void dropSession();
    bool hasSession() const { return session_ != nullptr; }

    SqlEditor* editor() const { return editor_; }
    FindBar* findBar() const { return findBar_; }
    QTableView* table() const { return table_; }
    QPushButton* loadMoreButton() const { return loadMore_; }
    QPushButton* changeLimitButton() const { return changeLimit_; }
    QString footerText() const;  // what the bar under the rows says, empty while it's hidden
    QString bannerText() const;
    ErrorBanner* banner() const { return banner_; }
    QTabBar* resultTabs() const { return resultTabs_; }
    AppendedResults* appendedResults() const { return appended_; }
    bool isAppended() const { return appendMode_; }  // this run's results in one tab

    // A pinned result stays through later runs until it's unpinned or closed.
    bool isPinned(int tab) const;
    void setPinned(int tab, bool pinned);
    void closeResultTab(int tab);  // only a pinned one; the rest go with the next run
    // The results pane under the editor (Ctrl+`).
    void setResultsShown(bool shown);
    bool resultsShown() const;

    // The last run, for the inspector when no row is picked: the statement shown,
    // what it did, how long it took. Empty before anything has run.
    struct RunSummary {
        QString sql;      // as written, without the LIMIT the row limit added
        int limit = 0;    // that added LIMIT, 0 for none
        QString outcome;  // "12 rows", "UPDATE 3", or the error
        bool failed = false;
        int elapsedMs = 0;
        QDateTime finished;
    };
    std::optional<RunSummary> runSummary() const;
    int resultCount() const { return int(results_.size()); }
    bool isRunning() const { return running_; }
    void saveFolds();
    int backendPid() const { return backendPid_; }  // its connection's server process, 0 before it's open

    void run();     // selection, or the statement at the cursor
    void runAll();
    void stop();

    // The shown result, loaded rows and then the rest of its cursor. Reading the
    // cursor to the end uses it up, so Load More goes away afterwards.
    bool canExport() const;
    bool isExporting() const { return exporting_; }
    void exportResult(const QString& path, rowan::ExportRequest::Format format);
    void cancelExport();
    // The export wizard's: result index's rows, every one, with request's options
    // (its path, format, CSV style and columns); the rows and cursor come from here.
    void exportResultAt(int index, rowan::ExportRequest request);
    struct Exportable {
        int index = -1;
        QString label;
        QList<rowan::ColumnInfo> columns;
        QString source;  // schema.table the rows came from, or empty
    };
    // This run's results with rows, and pinned ones, in tab order; and the one in front.
    QList<Exportable> exportableResults() const;
    int currentResultIndex() const { return currentResult(); }
    QTableView* visibleTable() const;  // the grid, when a result with columns is showing

    // Autocomplete from the connection's schema cache. Statements that run feed its ranking.
    void attachCompletion(CompletionSource* source);
    Completer* completer() const { return completer_; }

signals:
    void runningChanged(bool running);
    void statusChanged();
    void contentChanged();
    void editedChanged();
    void currentRowChanged();
    void exportProgress(qint64 rows);
    void exportFinished(const rowan::ExportResult& result);
    void stagedChanged();                       // a result's edit went into the staged changes
    void readOnlyNotice(const QString& reason);  // an edit was tried where it can't be made
    // The Chart tab's Add to Metrics Board: the statement, its name, and the chart.
    void addToMetricsBoard(const QString& label, const QString& sql, const rowan::chart::Spec& spec);
    void quickLookRequested(QTableView* table, const QModelIndex& index);  // a result's cell, larger
    void rowLimitRequested(QWidget* anchor);  // Change Limit, under a result the row limit cut short

public:
    QString statusText() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool restoringFolds_ = false;
    QString foldsFile_;  // the file whose folds were put back
    struct Result {
        ResultModel* model = nullptr;
        quint64 id = 0;     // stays the same while tabs come and go
        int runId = 0;
        int runIndex = 0;   // the statement's place in its run
        QString label;      // from a -- name: comment, or empty for "Query N"
        bool pinned = false;
        QString cursor;
        QString commandTag;
        bool hasMore = false;
        bool truncated = false;
        int limit = 0;         // the row limit added to the statement, 0 for none
        bool limited = false;  // it returned that many rows, so there may have been more
        int elapsedMs = 0;
        QDateTime ranAt;  // shown on the tab once it's pinned past its run
        QString sql;
        // A statement that failed has a tab of its own, with the error instead of rows.
        bool failed = false;
        QString errorTitle;
        QString errorDetail;
        QString errorHint;
        QString errorCode;
        // The Chart view: shown or not, and what it draws once set (by a comment or a pick).
        bool showChart = false;
        bool showMessage = false;  // the Message view: what the server said
        QStringList notices;
        bool chartSet = false;
        rowan::chart::Spec chart;
    };

    void start(const QList<rowan::SqlStatement>& statements);
    void logStatement(const rowan::QueryResult& result);
    void ensureSession();
    void execute();
    void onStatement(const rowan::QueryResult& result);
    void onMore(const rowan::QueryResult& result);
    void onRunFinished(int runId);
    void showResult(int index);
    void noteLimit(Result& entry);  // a result that reached the row limit: no Load More, and it says so
    // The Message view: the outcome, the time, any error and the server's notices.
    QString messagesText(int index) const;
    void setView(int view);  // 0 Data, 1 Message, 2 Chart
    void showBanner(const QString& text);
    void setRunning(bool running);
    void clearResults();
    void fitColumns();
    int currentResult() const;
    void addResultTab(int index);
    QString resultLabel(int index) const;
    QString resultOutcome(int index) const;
    void refreshTabIcons();
    void rebuildTabs();
    int resultForTab(int tab) const;  // -1 for the appended tab
    void showResultMenu(const QPoint& pos);

    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    rowan::LocalStore* store_;
    rowan::TabRecord record_;
    QString savedSql_;
    QString autosaveStamp() const;  // the record and the text's revision, but not the text
    QString autosaved_;
    bool wasEdited_ = false;
    bool autosaves_ = false;
    rowan::Session* session_ = nullptr;
    bool sessionReady_ = false;

    QList<rowan::SqlStatement> pending_;
    QStringList pendingLabels_;
    QList<std::optional<rowan::chart::Spec>> pendingCharts_;  // a -- barchart comment above each statement
    QList<int> pendingLimits_;  // the row limit added to each statement, 0 where none was
    class ResultChart* chart_ = nullptr;
    // Chart All Rows: the result loading every page for its chart, by id; 0 when none.
    quint64 chartingAll_ = 0;
    static constexpr int kChartRowCap = 100000;  // more than a chart can show; group in the query instead
    uikit::SegmentedControl* viewSwitch_ = nullptr;
    QWidget* resultBar_ = nullptr;
    void setChartShown(bool shown);
    bool appendMode_ = false;
    QList<int> tabResults_;  // each tab's result, or -1 for the appended one
    quint64 nextResultId_ = 1;
    QList<Result> results_;
    QString lastError_;
    QString runText_;         // the editor's text when the run started
    QDateTime finished_;
    int runId_ = 0;
    bool running_ = false;

    SqlEditor* editor_;
    FindBar* findBar_ = nullptr;
    ErrorBanner* banner_;
    QWidget* blank_;  // the results area after a failure: the banner says it all
    QTabBar* resultTabs_;
    QWidget* messagePage_ = nullptr;
    ResultSearch* search_ = nullptr;
    QWidget* searchButton_ = nullptr;
    QPlainTextEdit* messages_ = nullptr;
    QStackedWidget* resultStack_;
    AppendedResults* appended_;
    QWidget* lower_ = nullptr;
    QTableView* table_;
    uikit::EmptyState* resultMessage_;
    QWidget* footer_;
    QLabel* footerText_;
    QPushButton* loadMore_;
    QPushButton* changeLimit_;
    uikit::EmptyState* noRows_;
    Completer* completer_ = nullptr;
    PinnedColumns* pins_ = nullptr;
    Confirm confirm_;
    AskValues askValues_;
    rowan::PendingChanges* staged_ = nullptr;
    // The values given for this run, and each pending statement's binding.
    QHash<QString, QString> paramValues_;
    bool bindParams_ = false;
    QList<rowan::queryparams::Bound> pendingBound_;
    QList<QList<rowan::queryparams::Placeholder>> placeholdersOf(const QList<rowan::SqlStatement>& statements) const;
    void guardThenRun(const QList<rowan::SqlStatement>& statements);
    Guard guard_;
    void checkUnfiltered(const QList<rowan::SqlStatement>& statements);
    void begin(const QList<rowan::SqlStatement>& statements);
    CompletionSource* completion_ = nullptr;
    bool exporting_ = false;
    int exportIndex_ = -1;
    int backendPid_ = 0;
};
