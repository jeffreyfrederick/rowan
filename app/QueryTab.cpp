#include "QueryTab.h"
#include "Counted.h"

#include <QSettings>
#include <QDir>
#include <QCryptographicHash>
#include <QDateTime>
#include <QApplication>
#include <QFileDialog>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QKeyEvent>
#include <QGuiApplication>
#include <QClipboard>
#include <QEvent>
#include <QItemSelectionModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableView>
#include <QTextCursor>
#include <QVBoxLayout>

#include "AppendedResults.h"
#include "Completer.h"
#include "FindBar.h"
#include "HostKeyPrompt.h"
#include "PinnedColumns.h"
#include "SafetyOptions.h"
#include "Durations.h"
#include "ErrorBanner.h"
#include "GridClipboard.h"
#include "uikit/SegmentedControl.h"
#include "ActionRegistry.h"
#include "ResultChart.h"
#include "ResultSearch.h"
#include "Jobs.h"
#include "GeneralOptions.h"
#include "GridDelegate.h"
#include "ResultModel.h"
#include "SqlEditor.h"
#include "uikit/GridHeader.h"
#include "uikit/EdgeFade.h"
#include "uikit/EmptyState.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

using rowan::QueryResult;
using rowan::Session;
using rowan::SqlStatement;
using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;
namespace sqlscript = rowan::sqlscript;

namespace {

constexpr int kMaxFitWidth = 420;
constexpr int kFitSampleRows = 200;
constexpr int kEditorStretch = 2;
constexpr int kResultStretch = 3;
// More statements than this run into one appended tab.
constexpr int kMaxResultTabs = 100;

// A tab's text with its & kept: one alone would mark a mnemonic and vanish.
QString tabTitle(QString text) { return text.replace(u'&', QStringLiteral("&&")); }

QString rowsText(qint64 rows, bool more) {
    const QString number = QLocale().toString(rows) + (more ? QStringLiteral("+") : QString());
    return rows == 1 ? QObject::tr("1 row") : QObject::tr("%1 rows").arg(number);
}

QString limitText(int limit) { return QObject::tr("Limited to %1 rows").arg(QLocale().toString(limit)); }

}  // namespace

QueryTab::QueryTab(Session::DriverFactory factory, rowan::ConnectParams params, rowan::LocalStore* store,
                   const rowan::TabRecord& record, QWidget* parent)
    : QWidget(parent),
      factory_(std::move(factory)),
      params_(std::move(params)),
      store_(store),
      record_(record),
      editor_(new SqlEditor(this)),
      banner_(new ErrorBanner(this)),
      blank_(new QWidget(this)),
      resultTabs_(new QTabBar(this)),
      resultStack_(new QStackedWidget(this)),
      appended_(new AppendedResults(this)),
      table_(new QTableView(this)),
      resultMessage_(new uikit::EmptyState(QStringLiteral("play"), tr("Run a query to see results"), this)),
      footer_(new QWidget(this)),
      footerText_(new QLabel(footer_)),
      loadMore_(new QPushButton(tr("Load More"), footer_)),
      changeLimit_(new QPushButton(tr("Change Limit"), footer_)),
      noRows_(new uikit::EmptyState(QStringLiteral("inbox"), tr("No rows returned"), table_->viewport())) {
    noRows_->hide();
    table_->viewport()->installEventFilter(this);

    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &QueryTab::refreshTabIcons);
    resultTabs_->setObjectName(QStringLiteral("ResultTabs"));
    resultTabs_->setDrawBase(false);
    resultTabs_->setExpanding(false);
    resultTabs_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(resultTabs_, &QWidget::customContextMenuRequested, this, &QueryTab::showResultMenu);
    resultTabs_->hide();

    table_->setItemDelegate(new GridDelegate(table_));
    table_->setHorizontalHeader(new uikit::GridHeader(table_));
    uikit::EdgeFade::install(table_, Token::BgWindow, Qt::Horizontal);
    pins_ = new PinnedColumns(table_);
    // Middle-click opens Quick Look here too, in the scrolling part and the pinned one.
    for (QTableView* view : {table_, pins_->view()}) {
        if (auto* each = qobject_cast<GridDelegate*>(view->itemDelegate()))
            connect(each, &GridDelegate::quickLookRequested, this, [this](const QModelIndex& index) {
                if (index.isValid()) emit quickLookRequested(table_, index);
            });
        GridDelegate::scrollSidewaysOnShift(view->viewport(), table_->horizontalScrollBar());
    }
    pins_->view()->installEventFilter(this);  // the grid's keys work in pinned columns too
    const auto refit = [this] {
        if (table_->model()) fitColumns();
        table_->viewport()->update();
    };
    connect(&GridOptions::instance(), &GridOptions::changed, this, refit);
    connect(&uikit::Theme::instance(), &uikit::Theme::metricsChanged, this, refit);
    gridclipboard::installCopy(table_);
    table_->setFrameShape(QFrame::NoFrame);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    // Results from one table with its key edit like the table's grid; others say why not.
    table_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                            QAbstractItemView::AnyKeyPressed);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QWidget::customContextMenuRequested, this, &QueryTab::showTableMenu);
    table_->installEventFilter(this);
    connect(table_, &QAbstractItemView::doubleClicked, this, [this](const QModelIndex& index) {
        ResultModel* model = currentModel();
        if (!model || (model->flags(index) & Qt::ItemIsEditable) || model->isDeleted(index.row())) return;
        if (!model->isEditable()) emit readOnlyNotice(model->readOnlyReason());
        else emit readOnlyNotice(tr("%1 is worked out by the query, so it can't be edited.").arg(model->columns().value(index.column()).name));
    });
    table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    uikit::styleGrid(table_);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setFont(uikit::font(FontRole::Ui));
    table_->horizontalHeader()->setResizeContentsPrecision(kFitSampleRows);
    resultStack_->addWidget(resultMessage_);
    resultStack_->addWidget(table_);
    resultStack_->addWidget(blank_);
    resultStack_->addWidget(appended_);
    chart_ = new ResultChart(this);
    resultStack_->addWidget(chart_);
    // The Message view: read-only text, and Export… to a .txt file.
    messagePage_ = new QWidget(this);
    messages_ = new QPlainTextEdit(messagePage_);
    messages_->setObjectName(QStringLiteral("ResultMessages"));
    messages_->setReadOnly(true);
    messages_->setFrameShape(QFrame::NoFrame);
    messages_->setFont(uikit::font(FontRole::Code));
    messages_->document()->setDocumentMargin(metric::s12);  // in from the edges, like the result rows
    connect(&uikit::Theme::instance(), &uikit::Theme::metricsChanged, messages_,
            [this] { messages_->setFont(uikit::font(FontRole::Code)); });
    auto* exportMessages = new QPushButton(tr("Export…"), messagePage_);
    exportMessages->setObjectName(QStringLiteral("ExportMessages"));
    connect(exportMessages, &QPushButton::clicked, this, [this] {
        const int index = currentResult();
        if (index < 0) return;
        const QString path = messageChooser()(resultLabel(index) + QStringLiteral(".txt"));
        if (path.isEmpty()) return;
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(messagesText(index).toUtf8());
            if (!file.commit()) showBanner(tr("Couldn't save the messages: %1").arg(file.errorString()));
        } else {
            showBanner(tr("Couldn't save the messages: %1").arg(file.errorString()));
        }
    });
    auto* messageLayout = new QVBoxLayout(messagePage_);
    messageLayout->setContentsMargins(0, 0, 0, metric::s8);
    messageLayout->setSpacing(metric::s8);
    messageLayout->addWidget(messages_, 1);
    auto* messageButtons = new QHBoxLayout;
    messageButtons->setContentsMargins(metric::s12, 0, metric::s12, 0);
    messageButtons->addStretch();
    messageButtons->addWidget(exportMessages);
    messageLayout->addLayout(messageButtons);
    resultStack_->addWidget(messagePage_);
    connect(chart_, &ResultChart::addToBoardRequested, this, [this](const rowan::chart::Spec& spec) {
        const int index = resultForTab(resultTabs_->currentIndex());
        if (index < 0 || index >= results_.size()) return;
        const QString label = !results_[index].label.isEmpty() ? results_[index].label : this->record().title;
        emit addToMetricsBoard(label, results_[index].sql, spec);
    });
    connect(chart_, &ResultChart::specChanged, this, [this](const rowan::chart::Spec& spec) {
        const int index = resultForTab(resultTabs_->currentIndex());
        if (index < 0 || index >= results_.size()) return;
        results_[index].chart = spec;
        results_[index].chartSet = true;
    });

    footerText_->setProperty("role", "secondary");
    auto* footerLayout = new QHBoxLayout(footer_);
    footerLayout->setContentsMargins(metric::s12, 0, metric::s12, 0);
    footerLayout->addWidget(footerText_);
    footerLayout->addStretch();
    footerLayout->addWidget(loadMore_);
    footerLayout->addWidget(changeLimit_);
    changeLimit_->setObjectName(QStringLiteral("ChangeLimit"));
    changeLimit_->hide();
    connect(changeLimit_, &QPushButton::clicked, this, [this] { emit rowLimitRequested(changeLimit_); });
    footer_->hide();

    auto* lower = new QWidget(this);
    lower_ = lower;
    auto* lowerLayout = new QVBoxLayout(lower);
    lowerLayout->setContentsMargins(0, 0, 0, 0);
    lowerLayout->setSpacing(0);
    // The tabs first: an error belongs to the statement whose tab is selected. Data or
    // Chart sits at their right on the result bar.
    viewSwitch_ = new uikit::SegmentedControl({tr("Data"), tr("Message"), tr("Chart")}, this);
    viewSwitch_->setObjectName(QStringLiteral("ResultView"));
    viewSwitch_->setAccessibleName(tr("Result view"));
    viewSwitch_->hide();
    connect(viewSwitch_, &uikit::SegmentedControl::activated, this, &QueryTab::setView);
    resultBar_ = new QWidget(this);
    auto* resultBarLayout = new QHBoxLayout(resultBar_);
    resultBarLayout->setContentsMargins(0, 0, metric::s8, 0);
    resultBarLayout->setSpacing(metric::s8);
    resultBarLayout->addWidget(resultTabs_, 1);
    auto* searchButton = new uikit::IconButton(QStringLiteral("search"), tr("Search Results (Ctrl+F)"), resultBar_);
    searchButton->setObjectName(QStringLiteral("ResultSearchButton"));
    searchButton_ = searchButton;
    connect(searchButton, &uikit::IconButton::clicked, this, &QueryTab::openResultSearch);
    resultBarLayout->addWidget(searchButton);
    resultBarLayout->addWidget(viewSwitch_);
    resultBar_->hide();
    lowerLayout->addWidget(resultBar_);
    lowerLayout->addWidget(banner_);
    search_ = new ResultSearch(lower);
    connect(search_, &ResultSearch::message, this, [this](const QString& text) { emit readOnlyNotice(text); });
    lowerLayout->addWidget(search_);
    lowerLayout->addWidget(resultStack_, 1);
    lowerLayout->addWidget(footer_);

    // Find sits over the editor it searches.
    auto* upper = new QWidget(this);
    auto* upperLayout = new QVBoxLayout(upper);
    upperLayout->setContentsMargins(0, 0, 0, 0);
    upperLayout->setSpacing(0);
    findBar_ = new FindBar(editor_, upper);
    upperLayout->addWidget(findBar_);
    upperLayout->addWidget(editor_, 1);
    connect(editor_, &SqlEditor::findRequested, findBar_, [this](const QString& text) { findBar_->openFind(text); });

    auto* split = new QSplitter(Qt::Vertical, this);
    split->addWidget(upper);
    split->addWidget(lower);
    split->setStretchFactor(0, kEditorStretch);
    split->setStretchFactor(1, kResultStretch);
    split->setChildrenCollapsible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(split);
    lower_->setVisible(EditorOptions::instance().resultsShown());
    connect(&EditorOptions::instance(), &EditorOptions::changed, this,
            [this] { lower_->setVisible(EditorOptions::instance().resultsShown()); });

    editor_->setPlainText(record_.sql);
    QTextCursor restored = editor_->textCursor();
    restored.setPosition(qBound(0, record_.cursor, int(record_.sql.size())));
    editor_->setTextCursor(restored);

    connect(editor_, &SqlEditor::foldsChanged, this, &QueryTab::saveFolds);
    connect(editor_, &QPlainTextEdit::textChanged, this, [this] {
        emit contentChanged();
        const bool edited = isEdited();
        if (edited != wasEdited_) {
            wasEdited_ = edited;
            emit editedChanged();
        }
    });
    connect(editor_, &QPlainTextEdit::cursorPositionChanged, this, &QueryTab::contentChanged);
    connect(editor_, &SqlEditor::runRequested, this, &QueryTab::run);
    connect(editor_, &SqlEditor::runAllRequested, this, &QueryTab::runAll);
    connect(resultTabs_, &QTabBar::currentChanged, this, &QueryTab::showResult);
    connect(loadMore_, &QPushButton::clicked, this, [this] {
        const int index = currentResult();
        if (index < 0 || !session_ || running_ || results_[index].runId != runId_) return;
        loadMore_->setEnabled(false);
        // In the Chart view the button charts every row: pages keep coming until the end or the cap.
        chartingAll_ = showsChart() ? results_[index].id : 0;
        session_->loadMore(runId_, results_[index].runIndex, results_[index].cursor);
    });
}

namespace {
// Where a .sql file's folds are kept: by its path, hashed so it makes one key.
QString foldsKey(const QString& file) {
    const QByteArray path = QDir::cleanPath(file).toLower().toUtf8();
    return QStringLiteral("editor/folds/") + QString::fromLatin1(QCryptographicHash::hash(path, QCryptographicHash::Md5).toHex());
}
}  // namespace

// Folds made in a file's tab are kept for that file.
void QueryTab::saveFolds() {
    if (restoringFolds_ || record_.file.isEmpty()) return;
    QVariantList lines;
    for (int line : editor_->foldedLines()) lines.append(line);
    if (lines.isEmpty()) QSettings().remove(foldsKey(record_.file));
    else QSettings().setValue(foldsKey(record_.file), lines);
}

rowan::TabRecord QueryTab::snapshot() const {
    rowan::TabRecord out = record_;
    out.sql = editor_->toPlainText();
    out.cursor = editor_->textCursor().position();
    return out;
}

QString QueryTab::autosaveStamp() const {
    const rowan::TabRecord& r = record_;
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9")
        .arg(editor_->document()->revision())
        .arg(editor_->textCursor().position())
        .arg(r.sortOrder)
        .arg(r.pane)
        .arg(r.savedQueryId)
        .arg(int(r.hasCustomTitle))
        .arg(r.connection, r.file, r.title);
}

void QueryTab::linkTo(const QString& file, const QString& savedSql) {
    record_.file = file;
    // A file's folds come back with it, once per file.
    if (!file.isEmpty() && file != foldsFile_) {
        foldsFile_ = file;
        QList<int> lines;
        for (const QVariant& v : QSettings().value(foldsKey(file)).toList()) lines.append(v.toInt());
        if (!lines.isEmpty()) {
            restoringFolds_ = true;
            editor_->setFoldedLines(lines);
            restoringFolds_ = false;
        }
    }
    record_.savedQueryId = 0;
    savedSql_ = savedSql;
    wasEdited_ = isEdited();
    emit editedChanged();
}

void QueryTab::setAutosaves(bool autosaves) {
    if (autosaves == autosaves_) return;
    autosaves_ = autosaves;
    wasEdited_ = isEdited();
    emit editedChanged();
}

// Asked on every key: texts of different lengths differ without copying a long one.
bool QueryTab::differsFromFile() const {
    if (record_.file.isEmpty()) return false;
    if (editor_->document()->characterCount() - 1 != savedSql_.size()) return true;
    return editor_->toPlainText() != savedSql_;
}

bool QueryTab::isEdited() const { return !autosaves_ && differsFromFile(); }

// Scripts and results belong to the old database; the text carries over.
void QueryTab::setConnection(const rowan::ConnectParams& params) {
    params_ = params;
    delete session_;
    session_ = nullptr;
    sessionReady_ = false;
    setRunning(false);
    clearResults();
    showBanner({});
    resultMessage_->setIcon(QStringLiteral("play"));  // nothing is running: not clearResults' hourglass
    resultMessage_->setText(tr("Run a query to see results"));
    emit statusChanged();
}

QString QueryTab::bannerText() const { return banner_->title(); }

void QueryTab::run() {
    if (running_ || exporting_) return;
    if (completer_) completer_->close();  // the run is what was wanted, not a suggestion
    QTextCursor cursor = editor_->textCursor();
    if (cursor.hasSelection()) {
        const QString text = cursor.selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        QList<SqlStatement> statements = sqlscript::split(text);
        for (SqlStatement& statement : statements) statement.offset += cursor.selectionStart();
        start(statements);
        return;
    }
    const QString script = editor_->toPlainText();
    const QList<SqlStatement> all = sqlscript::split(script);
    if (all.isEmpty()) return;
    start({all[sqlscript::indexAt(script, all, cursor.position())]});
}

void QueryTab::runAll() {
    if (running_ || exporting_) return;
    if (completer_) completer_->close();
    start(sqlscript::split(editor_->toPlainText()));
}

void QueryTab::stop() {
    if (running_ && session_) session_->cancel();
}

// Each statement's placeholders; a ? counts on from the statement before, so the
// third ? in a run is ?3 whichever statement it's in.
QList<QList<rowan::queryparams::Placeholder>> QueryTab::placeholdersOf(const QList<SqlStatement>& statements) const {
    const EditorOptions& options = EditorOptions::instance();
    QList<QList<rowan::queryparams::Placeholder>> out;
    int questions = 0;
    for (const SqlStatement& statement : statements) {
        QList<rowan::queryparams::Placeholder> found =
            rowan::queryparams::find(statement.text, options.paramFormat(), options.paramsInStrings());
        if (options.paramFormat() == rowan::queryparams::Format::Question) {
            for (auto& p : found) p.name = QStringLiteral("?%1").arg(questions + p.name.mid(1).toInt());
            questions += int(found.size());
        }
        out.append(found);
    }
    return out;
}

// Query parameters ask for their values first; then the
// connection's protection asks about writes, then an UPDATE or DELETE without
// WHERE asks too, since it changes every row.
void QueryTab::start(const QList<SqlStatement>& statements) {
    if (statements.isEmpty()) return;
    bindParams_ = false;
    paramValues_.clear();
    if (EditorOptions::instance().queryParams() && askValues_) {
        QStringList names;
        for (const auto& found : placeholdersOf(statements))
            for (const QString& name : rowan::queryparams::names(found))
                if (!names.contains(name)) names.append(name);
        if (!names.isEmpty()) {
            QPointer<QueryTab> self(this);
            askValues_(connectionId(), names, [self, statements](const QHash<QString, QString>& values) {
                if (!self || self->running_) return;
                self->paramValues_ = values;
                self->bindParams_ = true;
                self->guardThenRun(statements);
            });
            return;
        }
    }
    guardThenRun(statements);
}

// Safe Mode sees every statement: Alert Mode 1 asks about SELECTs too.
void QueryTab::guardThenRun(const QList<SqlStatement>& statements) {
    QStringList texts;
    for (const SqlStatement& statement : statements) texts.append(statement.text);
    if (guard_ && !texts.isEmpty()) {
        QPointer<QueryTab> self(this);
        guard_(texts, [self, statements] {
            if (self) self->checkUnfiltered(statements);
        });
        return;
    }
    checkUnfiltered(statements);
}

void QueryTab::checkUnfiltered(const QList<SqlStatement>& statements) {
    QStringList hits;
    if (SafetyOptions::instance().confirmUnfiltered() && confirm_)
        for (const SqlStatement& statement : statements) {
            const QString hit = sqlscript::unfilteredWrite(statement.text);
            if (!hit.isEmpty() && !hits.contains(hit)) hits.append(hit);
        }
    if (hits.isEmpty()) {
        begin(statements);
        return;
    }
    QStringList tables;
    for (const QString& hit : std::as_const(hits)) tables.append(hit.section(QLatin1Char(' '), -1));
    const bool updates = hits.size() == 1 && hits[0].startsWith(QLatin1String("UPDATE"));
    const bool deletes = hits.size() == 1 && !updates;
    const QString title = updates ? tr("Update every row?") : deletes ? tr("Delete every row?") : tr("Change every row?");
    const QString text = tr("This will change every row in %1. Add a WHERE to change only some.")
                             .arg(QLocale().createSeparatedList(tables));
    QPointer<QueryTab> self(this);
    confirm_(title, text, {tr("Run Anyway"), tr("Cancel")}, [self, statements](int choice) {
        if (self && choice == 0) self->begin(statements);
    }, 0);
}

void QueryTab::begin(const QList<SqlStatement>& statements) {
    // Names come from the text as it is now; the limit goes onto SELECTs that lack one.
    const QString text = editor_->toPlainText();
    const int limit = EditorOptions::instance().rowLimit(connectionId());
    pending_.clear();
    pendingLabels_.clear();
    pendingCharts_.clear();
    pendingBound_.clear();
    pendingLimits_.clear();
    QList<SqlStatement> limited;
    for (SqlStatement statement : statements) {
        pendingLabels_.append(sqlscript::statementLabel(text, statement.offset));
        pendingCharts_.append(rowan::chart::fromComment(text, statement.offset));
        const QString capped = sqlscript::withRowLimit(statement.text, limit);
        pendingLimits_.append(capped != statement.text ? limit : 0);
        statement.text = capped;
        limited.append(statement);
    }
    // Placeholders become $1, $2, ... with their values bound beside them.
    const auto found = bindParams_ ? placeholdersOf(limited) : QList<QList<rowan::queryparams::Placeholder>>();
    for (int i = 0; i < limited.size(); ++i) {
        SqlStatement statement = limited[i];
        rowan::queryparams::Bound bound;
        if (i < found.size() && !found[i].isEmpty()) {
            bound = rowan::queryparams::bind(statement.text, found[i], paramValues_);
            if (!bound.error.isEmpty()) {
                bindParams_ = false;
                pending_.clear();
                pendingBound_.clear();
                pendingLabels_.clear();
                pendingCharts_.clear();
                pendingLimits_.clear();
                showBanner(bound.error);
                return;
            }
            statement.written = statement.text;
            statement.text = bound.sql;
            statement.params = bound.params;
        }
        pendingBound_.append(bound);
        pending_.append(statement);
    }
    bindParams_ = false;
    appendMode_ = !EditorOptions::instance().splitResults() || statements.size() > kMaxResultTabs;
    clearResults();
    editor_->clearError();
    showBanner({});
    lastError_.clear();
    runText_ = editor_->toPlainText();
    setRunning(true);
    ensureSession();
    if (sessionReady_) execute();
}

void QueryTab::ensureSession() {
    if (session_) return;
    session_ = new Session(factory_, this);
    connect(session_, &Session::opened, this, [this](const rowan::ServerInfo& info) {
        backendPid_ = info.backendPid;
        sessionReady_ = true;
        if (running_) execute();
    });
    connect(session_, &Session::openFailed, this, [this](const QString& error) {
        showBanner(error.section(QLatin1Char('\n'), 0, 0));
        if (hostkey::hasDetails(error)) banner_->setToolTip(error);  // the library's words, on hover
        setRunning(false);
        session_->deleteLater();
        session_ = nullptr;
    });
    // No answer for the query timeout: maybe slow, maybe gone. Reconnecting drops
    // this tab's connection; the query isn't sent again, since it may be a write.
    connect(session_, &Session::queryStalled, this, [this, session = session_](int seconds) {
        if (!confirm_) return;
        const QString waited = seconds < 120 ? tr("%1 seconds").arg(seconds) : tr("%1 minutes").arg(seconds / 60);
        confirm_(tr("The server is taking too long to respond"),
                 tr("The server hasn't answered in %1. The connection may be gone, or the query is just slow.").arg(waited),
                 {tr("Wait"), tr("Reconnect")}, [this, session](int choice) {
            if (choice != 1 || session_ != session || !running_) return;
            session_->cancel();
            session_->deleteLater();
            session_ = nullptr;
            sessionReady_ = false;
            setRunning(false);
            showBanner(tr("Reconnected. The query may or may not have run; check before running it again."));
        }, -1);
    });
    // Gone under the tab: the next run opens a fresh one.
    connect(session_, &Session::connectionLost, this, [this, session = session_] {
        if (session_ == session && !running_) dropSession();
    });
    connect(session_, &Session::statementFinished, this, &QueryTab::onStatement);
    connect(session_, &Session::moreLoaded, this, &QueryTab::onMore);
    connect(session_, &Session::runFinished, this, &QueryTab::onRunFinished);
    connect(session_, &Session::searchPathReady, this, [this](const QStringList& path) {
        if (completer_) completer_->setSearchPath(path);
    });
    connect(session_, &Session::exportProgress, this, &QueryTab::exportProgress);
    connect(session_, &Session::exported, this, [this](const rowan::ExportResult& result) {
        exporting_ = false;
        // The cursor was read on, so what's left of it can't be loaded into view.
        if (exportIndex_ >= 0 && exportIndex_ < results_.size() && !results_[exportIndex_].cursor.isEmpty()) {
            results_[exportIndex_].hasMore = false;
            results_[exportIndex_].cursor.clear();
            showResult(int(tabResults_.indexOf(exportIndex_)));
        }
        exportIndex_ = -1;
        loadMore_->setEnabled(true);
        emit exportFinished(result);
    });
    session_->open(params_);
}

void QueryTab::dropSession() {
    if (!session_ || running_ || exporting_) return;  // an export waits for its answer from it
    // The results' cursors went with the connection: there's no more to load.
    for (Result& result : results_) result.hasMore = false;
    loadMore_->hide();
    session_->deleteLater();
    session_ = nullptr;
    sessionReady_ = false;
}

void QueryTab::execute() {
    session_->runScript(++runId_, pending_, EditorOptions::instance().returnOnError());
}

// A new run replaces every result but the pinned ones. Their cursors close with
// the new run, so what they loaded is what they keep.
void QueryTab::clearResults() {
    table_->setModel(nullptr);
    noRows_->hide();
    QList<Result> kept;
    for (Result& result : results_) {
        if (result.pinned) {
            result.hasMore = false;
            result.cursor.clear();
            kept.append(result);
        } else {
            delete result.model;
        }
    }
    results_ = kept;
    appended_->clear();
    rebuildTabs();
    footer_->hide();
    resultMessage_->setIcon(QStringLiteral("hourglass"));  // waiting, not the Run button's play
    resultMessage_->setText(tr("Running…"));
    resultStack_->setCurrentWidget(resultMessage_);
}

void QueryTab::onStatement(const QueryResult& result) {
    if (result.runId != runId_) return;
    logStatement(result);
    // The server points into the statement as sent; back to where that is as written.
    int errorOffset = result.errorOffset;
    if (errorOffset >= 0 && result.index >= 0 && result.index < pendingBound_.size() &&
        !pendingBound_[result.index].spans.isEmpty()) {
        const int start = pending_[result.index].offset;
        errorOffset = start + pendingBound_[result.index].toOriginal(errorOffset - start);
    }

    Result entry;
    entry.id = nextResultId_++;
    entry.runId = result.runId;
    entry.runIndex = result.index;
    entry.label = pendingLabels_.value(result.index);
    // -- barchart x: month, y: revenue above it: the chart, straight away.
    if (const auto spec = pendingCharts_.value(result.index)) {
        entry.chart = *spec;
        entry.chartSet = true;
        entry.showChart = true;
    }
    entry.sql = result.sql;
    entry.ranAt = QDateTime::currentDateTime();
    entry.elapsedMs = result.elapsedMs;
    entry.notices = result.notices;
    // RAISE NOTICE also goes to Notifications: one entry per statement.
    if (!result.notices.isEmpty()) {
        const QString where = params_.profile.database.isEmpty() ? params_.profile.name
                                                                  : tr("%1 · %2").arg(params_.profile.name, params_.profile.database);
        Job* job = JobCenter::instance().start(Job::Kind::Notice, result.notices.first().section(u'\n', 0, 0), where, window());
        job->finish(Job::State::Done, result.notices.size() == 1 ? result.notices.first() : result.notices.join(u'\n'));
    }
    if (!result.error.isEmpty()) {
        lastError_ = result.error;
        // The server's own message, without libpq's "ERROR:" and the lines after it.
        QString message = result.errorMessage;
        if (message.isEmpty()) {
            message = result.error.section(QLatin1Char('\n'), 0, 0).trimmed();
            for (const char* prefix : {"ERROR:", "FATAL:"})
                if (message.startsWith(QLatin1String(prefix))) message = message.mid(int(qstrlen(prefix))).trimmed();
        }
        QString title = message;
        if (errorOffset >= 0) {
            editor_->markError(errorOffset);
            title = tr("Line %1: %2").arg(editor_->errorLine()).arg(message);
            // The cursor goes where the server pointed, unless the text changed meanwhile.
            if (editor_->toPlainText() == runText_) {
                QTextCursor at = editor_->textCursor();
                at.setPosition(qBound(0, errorOffset, int(runText_.size())));
                editor_->setTextCursor(at);
                editor_->ensureCursorVisible();
            }
        }
        entry.failed = true;
        entry.errorTitle = title;
        entry.errorDetail = result.errorDetail;
        entry.errorHint = result.errorHint;
        // The server stopped it at the timeout from Settings: say where that lives.
        if (result.errorCode == QLatin1String("57014") && result.errorMessage.contains(QLatin1String("statement timeout")))
            entry.errorHint = tr("Statements stop after %1 seconds. Change this in Settings, under Security.")
                                  .arg(SafetyOptions::instance().statementTimeout());
        // :id with query params off goes to the server as written, which can't read it:
        // say what it looks like and where to turn them on. Only when the server points
        // at it (or just past it, for a ? at the end), so an ordinary typo elsewhere in
        // a statement that has one isn't blamed on it.
        const EditorOptions& editing = EditorOptions::instance();
        if (result.errorCode == QLatin1String("42601") && !editing.queryParams() && errorOffset >= 0 &&
            result.index >= 0 && result.index < pending_.size()) {
            const QString& sql = pending_[result.index].text;
            const int at = errorOffset - pending_[result.index].offset;
            for (const auto& found : rowan::queryparams::find(sql, editing.paramFormat(), editing.paramsInStrings())) {
                if (at < found.start || at > found.start + found.length) continue;
                entry.errorHint = tr("%1 looks like a query parameter, but query params are off. Turn them on from the run "
                                     "bar's settings, under Query Params Options.")
                                      .arg(sql.mid(found.start, found.length));
                break;
            }
        }
        entry.errorCode = result.errorCode;
    } else {
        entry.model = new ResultModel(this);
        entry.model->setResult(result.columns, result.rows);
        if (staged_ && !result.source.name.isEmpty())
            entry.model->setSource(staged_, result.source, result.sourceColumns, result.sourceIndex);
        else
            entry.model->setReadOnlyReason(result.readOnly.isEmpty() ? tr("These rows can't be edited.") : result.readOnly);
        connect(entry.model, &ResultModel::changesChanged, this, &QueryTab::stagedChanged);
        entry.cursor = result.cursor;
        entry.commandTag = result.commandTag;
        entry.hasMore = result.hasMore;
        entry.truncated = result.truncated;
        entry.limit = pendingLimits_.value(result.index);
        noteLimit(entry);
    }
    results_.append(entry);
    addResultTab(int(results_.size()) - 1);
}

// The LIMIT the run added ends the result at that many rows. A page as long as the
// rest would still offer Load More, for nothing; instead the bar says where it stopped.
void QueryTab::noteLimit(Result& entry) {
    if (entry.limit <= 0 || !entry.model || entry.model->rowCount() < entry.limit) return;
    entry.limited = true;
    entry.hasMore = false;
}

QString QueryTab::footerText() const { return footer_->isVisibleTo(this) ? footerText_->text() : QString(); }

QString QueryTab::resultOutcome(int index) const {
    const Result& result = results_[index];
    if (result.failed) return result.errorTitle;
    if (result.model->columnCount() > 0) return rowsText(result.model->rowCount(), result.hasMore);
    return result.commandTag.isEmpty() ? tr("Done") : result.commandTag;
}

// Each statement's tab: its -- name:, or Query N. What it did is in the tip.
QString QueryTab::resultLabel(int index) const {
    const Result& result = results_[index];
    return result.label.isEmpty() ? tr("Query %1").arg(result.runIndex + 1) : result.label;
}

int QueryTab::resultForTab(int tab) const { return tabResults_.value(tab, -2); }

// Pinned results first, then this run's: a tab each, or one tab for them all.
void QueryTab::rebuildTabs() {
    const int current = resultForTab(resultTabs_->currentIndex());
    resultTabs_->blockSignals(true);
    while (resultTabs_->count()) resultTabs_->removeTab(0);
    tabResults_.clear();
    bool appendedTab = false;
    for (int i = 0; i < results_.size(); ++i) {
        const bool thisRun = results_[i].runId == runId_ && !results_[i].pinned;
        if (thisRun && appendMode_) {
            if (!appendedTab) {
                tabResults_.append(-1);
                resultTabs_->addTab(tr("Results"));
                appendedTab = true;
            }
            continue;
        }
        tabResults_.append(i);
        // A pinned result from an earlier run says when it ran, so it can't pass for
        // this run's result of the same name.
        const bool earlier = results_[i].pinned && results_[i].runId != runId_;
        const QString time = QLocale().toString(results_[i].ranAt.time(), QLocale::ShortFormat);
        const int tab = resultTabs_->addTab(tabTitle(earlier ? tr("%1 · %2").arg(resultLabel(i), time) : resultLabel(i)));
        resultTabs_->setTabToolTip(tab, earlier ? tr("Pinned from the run at %1: %2").arg(time, resultOutcome(i)) : resultOutcome(i));
        auto* pin = new uikit::IconButton(QStringLiteral("pin"), results_[i].pinned ? tr("Unpin") : tr("Pin This Result"), resultTabs_);
        pin->setObjectName(QStringLiteral("PinResult"));
        pin->setProperty("noShortcut", true);  // no default key
        pin->setCompact(metric::s16 + metric::s4, metric::iconSmall - 2);
        pin->setCheckable(true);
        pin->setChecked(results_[i].pinned);
        connect(pin, &QAbstractButton::toggled, this, [this, id = results_[i].id](bool on) {
            for (int t = 0; t < tabResults_.size(); ++t) {
                const int r = tabResults_[t];
                if (r >= 0 && results_[r].id == id) {
                    setPinned(t, on);
                    return;
                }
            }
        });
        resultTabs_->setTabButton(tab, QTabBar::RightSide, pin);
    }
    int select = int(tabResults_.indexOf(current));
    if (select < 0) select = resultTabs_->count() - 1;
    if (select >= 0) resultTabs_->setCurrentIndex(select);
    resultTabs_->blockSignals(false);
    resultTabs_->setVisible(resultTabs_->count() > 0);
    resultBar_->setVisible(resultTabs_->count() > 0);
    refreshTabIcons();
}

namespace {

// The statement as the user wrote it, without the LIMIT the row limit added.
QString asWritten(const QString& sql, int limit) {
    const QString added = QStringLiteral("\nLIMIT %1").arg(limit);
    return limit > 0 && sql.endsWith(added) ? sql.chopped(added.size()) : sql;
}

}  // namespace

void QueryTab::addResultTab(int index) {
    const Result& result = results_[index];
    if (appendMode_) {
        appended_->addBlock(resultLabel(index), asWritten(result.sql, result.limit),result.failed ? QString() : resultOutcome(index),
                            result.failed ? nullptr : result.model, result.failed ? result.errorTitle : QString());
        const bool firstOfRun = index == 0 || results_[index - 1].runId != runId_ || results_[index - 1].pinned;
        if (firstOfRun) {
            rebuildTabs();
            resultTabs_->setCurrentIndex(int(tabResults_.indexOf(-1)));
            showResult(resultTabs_->currentIndex());
        }
        refreshTabIcons();  // a later failure marks the tab too
        emit statusChanged();
        return;
    }
    resultTabs_->blockSignals(true);
    tabResults_.append(index);
    const int tab = resultTabs_->addTab(tabTitle(resultLabel(index)));
    resultTabs_->setTabToolTip(tab, resultOutcome(index));
    resultTabs_->blockSignals(false);
    // The pin and the icons: rebuilt the same way for every tab.
    rebuildTabs();
    // The first of the run shows; a failure is brought forward, it's what needs fixing.
    const bool firstOfRun = index == 0 || results_[index - 1].runId != runId_ || results_[index - 1].pinned;
    if (firstOfRun || result.failed) {
        const int t = int(tabResults_.indexOf(index));
        resultTabs_->blockSignals(true);
        resultTabs_->setCurrentIndex(t);
        resultTabs_->blockSignals(false);
        showResult(t);
    }
}

bool QueryTab::isPinned(int tab) const {
    const int r = resultForTab(tab);
    return r >= 0 && results_[r].pinned;
}

void QueryTab::setPinned(int tab, bool pinned) {
    const int r = resultForTab(tab);
    if (r < 0 || results_[r].pinned == pinned) return;
    results_[r].pinned = pinned;
    // Unpinned, a result from an earlier run has nothing left holding it.
    if (!pinned && results_[r].runId != runId_) {
        closeResultTab(tab);
        return;
    }
    if (QWidget* button = resultTabs_->tabButton(tab, QTabBar::RightSide)) {
        button->setToolTip(pinned ? tr("Unpin") : tr("Pin This Result"));
        if (auto* pin = qobject_cast<QAbstractButton*>(button)) {
            pin->blockSignals(true);
            pin->setChecked(pinned);
            pin->blockSignals(false);
        }
    }
}

void QueryTab::closeResultTab(int tab) {
    const int r = resultForTab(tab);
    if (r < 0 || (results_[r].pinned && results_[r].runId == runId_)) return;
    if (results_[r].runId == runId_ && !results_[r].pinned) return;  // this run's go with the next run
    if (table_->model() == results_[r].model) table_->setModel(nullptr);
    delete results_[r].model;
    results_.removeAt(r);
    rebuildTabs();
    showResult(resultTabs_->currentIndex());
}

void QueryTab::showResultMenu(const QPoint& pos) {
    const int tab = resultTabs_->tabAt(pos);
    const int r = resultForTab(tab);
    if (r < 0) return;
    QMenu menu(this);
    const bool pinned = results_[r].pinned;
    menu.addAction(pinned ? tr("Unpin") : tr("Pin This Result"), this, [this, tab, pinned] { setPinned(tab, !pinned); });
    if (results_[r].runId != runId_) menu.addAction(tr("Close"), this, [this, tab] { closeResultTab(tab); });
    menu.exec(resultTabs_->mapToGlobal(pos));
}

void QueryTab::setResultsShown(bool shown) { EditorOptions::instance().setResultsShown(shown); }

bool QueryTab::resultsShown() const { return lower_ && !lower_->isHidden(); }

void QueryTab::refreshTabIcons() {
    const QIcon alert = uikit::icons::icon(QStringLiteral("circle-alert"), uikit::color(Token::Danger), metric::iconSmall);
    for (int t = 0; t < resultTabs_->count(); ++t) {
        const int r = resultForTab(t);
        bool failed = r >= 0 && results_[r].failed;
        if (r == -1)  // the appended tab: marked when anything in it failed
            for (const Result& result : results_)
                failed |= result.runId == runId_ && !result.pinned && result.failed;
        resultTabs_->setTabIcon(t, failed ? alert : QIcon());
    }
}

void QueryTab::attachCompletion(CompletionSource* source) {
    if (completer_ || !source) return;
    completion_ = source;
    completer_ = new Completer(editor_, source);
}

void QueryTab::logStatement(const QueryResult& result) {
    if (completion_ && result.error.isEmpty()) completion_->noteStatement(result.sql);
    rowan::HistoryEntry entry;
    entry.connection = connectionId();
    entry.database = params_.profile.database;
    // History keeps the statement as written, so running it again follows the limit set then.
    entry.sql = asWritten(result.sql, pendingLimits_.value(result.index));
    entry.ranAt = QDateTime::currentMSecsSinceEpoch() - result.elapsedMs;
    entry.elapsedMs = result.elapsedMs;
    entry.rows = result.columns.isEmpty() ? -1 : result.rows.size();
    entry.error = result.error;
    store_->addHistory(entry);
}

void QueryTab::onMore(const QueryResult& result) {
    if (result.runId != runId_) return;
    int index = -1;
    for (int i = 0; i < results_.size(); ++i)
        if (results_[i].runId == runId_ && results_[i].runIndex == result.index) index = i;
    if (index < 0) return;
    Result& entry = results_[index];
    loadMore_->setEnabled(true);
    if (!result.error.isEmpty()) {
        entry.hasMore = false;
        showBanner(result.error.section(QLatin1Char('\n'), 0, 0));
    } else {
        entry.model->appendRows(result.rows);
        entry.hasMore = result.hasMore;
        entry.cursor = result.cursor;
        entry.elapsedMs = result.elapsedMs;
        noteLimit(entry);
        // Chart All Rows: the next page, until there are none or the cap is reached.
        if (chartingAll_ == entry.id && entry.hasMore && entry.model->rowCount() < kChartRowCap && session_) {
            loadMore_->setEnabled(false);
            footerText_->setText(tr("Loading rows to chart… %1").arg(QLocale().toString(entry.model->rowCount())));
            session_->loadMore(runId_, entry.runIndex, entry.cursor);
            const int tab = int(tabResults_.indexOf(index));
            if (tab >= 0 && tab == resultTabs_->currentIndex() && showsChart())
                chart_->setResult(entry.model->columns(), entry.model->rows());
            return;
        }
        if (chartingAll_ == entry.id) chartingAll_ = 0;
    }
    const int tab = int(tabResults_.indexOf(index));
    if (tab >= 0) resultTabs_->setTabToolTip(tab, resultOutcome(index));
    showResult(tab);
}

void QueryTab::onRunFinished(int runId) {
    if (runId != runId_) return;
    // A failure may be the connection gone: the ping finds out, and a lost one is let go.
    if (!lastError_.isEmpty() && session_) session_->ping();
    finished_ = QDateTime::currentDateTime();
    // A failure says so in the banner; an empty state under it would be a second, vaguer message.
    if (results_.isEmpty()) resultStack_->setCurrentWidget(blank_);
    setRunning(false);
    emit statusChanged();
    emit currentRowChanged();
}

std::optional<QueryTab::RunSummary> QueryTab::runSummary() const {
    if (!finished_.isValid() || running_) return std::nullopt;
    RunSummary out;
    out.finished = finished_;
    const int index = currentResult();
    if (index < 0) return std::nullopt;
    const Result& result = results_[index];
    out.sql = asWritten(result.sql, result.limit);
    out.limit = result.limit;
    out.elapsedMs = result.elapsedMs;
    out.failed = result.failed;
    out.outcome = result.failed                   ? result.errorTitle
                  : result.model->columnCount() > 0 ? rowsText(result.model->rowCount(), result.hasMore)
                  : result.commandTag.isEmpty() ? tr("Done")
                                                : result.commandTag;
    return out;
}

void QueryTab::showResult(int tab) {
    if (resultForTab(tab) == -1) {  // this run, all in one
        searchButton_->hide();
        search_->closeSearch();
        banner_->clear();
        footer_->hide();
        resultStack_->setCurrentWidget(appended_);
        emit statusChanged();
        emit currentRowChanged();
        return;
    }
    const int index = resultForTab(tab);
    if (index < 0 || index >= results_.size()) return;
    const Result& result = results_[index];
    viewSwitch_->setVisible(true);
    // Search is for a grid of rows: other views and results put it away.
    const bool searchable = !result.failed && result.model && result.model->columnCount() > 0 && !result.showMessage && !result.showChart;
    searchButton_->setVisible(searchable);
    if (!searchable) search_->closeSearch();
    viewSwitch_->setCurrentIndex(result.showMessage ? 1 : result.showChart ? 2 : 0);
    if (result.showMessage) {
        if (result.failed) banner_->showError(result.errorTitle, result.errorDetail, result.errorHint, result.errorCode);
        else banner_->clear();
        messages_->setPlainText(messagesText(index));
        resultStack_->setCurrentWidget(messagePage_);
        footer_->hide();
        emit statusChanged();
        emit currentRowChanged();
        return;
    }
    if (result.failed) {
        banner_->showError(result.errorTitle, result.errorDetail, result.errorHint, result.errorCode);
        resultStack_->setCurrentWidget(blank_);  // the banner says it all
        footer_->hide();
        emit statusChanged();
        emit currentRowChanged();
        return;
    }
    banner_->clear();
    const bool grid = result.model->columnCount() > 0;
    const bool fresh = table_->model() != result.model;
    if (grid && result.showChart) {
        // The chart draws what's loaded; its spec stays with the result.
        if (!results_[index].chartSet) {
            results_[index].chart = rowan::chart::guess(result.model->columns());
            results_[index].chartSet = true;
        }
        chart_->setSpec(results_[index].chart);
        chart_->setResult(result.model->columns(), result.model->rows());
        resultStack_->setCurrentWidget(chart_);
        // Only what's loaded is drawn; Chart All Rows loads the rest, up to the cap.
        const bool capped = result.model->rowCount() >= kChartRowCap;
        footer_->setVisible(result.hasMore || result.truncated || result.limited);
        loadMore_->setVisible(result.hasMore && !capped);
        loadMore_->setText(tr("Chart All Rows"));
        changeLimit_->setVisible(result.limited);
        footerText_->setText(result.limited ? limitText(result.limit)
                             : capped ? counted(result.model->rowCount(), tr("Charting the first row. Group or filter in the query to chart them all."),
                                                tr("Charting the first %1 rows. Group or filter in the query to chart them all."))
                                      : counted(result.model->rowCount(), tr("Charting the first row."), tr("Charting the first %1 rows.")));
        emit statusChanged();
        emit currentRowChanged();
        return;
    }
    if (grid) {
        table_->setModel(result.model);
        search_->attach(table_, result.model);
        if (fresh) {
            pins_->modelChanged();  // a new result starts with nothing pinned
            fitColumns();
            connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, &QueryTab::currentRowChanged);
            GridDelegate::followCurrentRow(table_);
        }
        resultStack_->setCurrentWidget(table_);
        noRows_->setGeometry(table_->viewport()->rect());
        noRows_->setVisible(result.model->rowCount() == 0);
    } else {
        resultMessage_->setIcon(QStringLiteral("circle-check"));
        resultMessage_->setText(result.commandTag.isEmpty() ? tr("Done") : result.commandTag);
        resultStack_->setCurrentWidget(resultMessage_);
    }
    footer_->setVisible(result.hasMore || result.truncated || result.limited);
    loadMore_->setVisible(result.hasMore);
    loadMore_->setText(tr("Load More"));
    changeLimit_->setVisible(result.limited);
    footerText_->setText(result.truncated ? tr("Showing the first %1 rows of this statement.")
                                                .arg(QLocale().toString(rowan::pageSize()))
                         : result.limited ? limitText(result.limit)
                                          : rowsText(result.model->rowCount(), true));
    emit statusChanged();
    emit currentRowChanged();
}

// The result shown; in the appended tab, its last statement.
int QueryTab::currentResult() const {
    if (results_.isEmpty()) return -1;
    const int r = resultForTab(resultTabs_->currentIndex());
    if (r >= 0) return r;
    if (r == -1)
        for (int i = int(results_.size()) - 1; i >= 0; --i)
            if (results_[i].runId == runId_ && !results_[i].pinned) return i;
    return int(results_.size()) - 1;
}

QTableView* QueryTab::visibleTable() const {
    return resultStack_->currentWidget() == table_ && table_->model() ? table_ : nullptr;
}

bool QueryTab::canExport() const {
    if (resultForTab(resultTabs_->currentIndex()) == -1) return false;  // many results, none to pick
    const int index = currentResult();
    return index >= 0 && results_[index].model && results_[index].model->columnCount() > 0 && !running_ && !exporting_ &&
           session_;
}

void QueryTab::exportResult(const QString& path, rowan::ExportRequest::Format format) {
    if (!canExport()) return;
    const int index = currentResult();
    const Result& result = results_[index];
    rowan::ExportRequest request;
    request.path = path;
    request.format = format;
    request.csv = GeneralOptions::instance().csv();
    request.columns = result.model->columns();
    request.rows = result.model->rows();
    request.cursor = result.hasMore ? result.cursor : QString();
    exporting_ = true;
    exportIndex_ = index;
    loadMore_->setEnabled(false);
    session_->exportRows(request);
}

void QueryTab::exportResultAt(int index, rowan::ExportRequest request) {
    if (exporting_ || !session_ || index < 0 || index >= results_.size() || results_[index].failed || !results_[index].model) return;
    const Result& result = results_[index];
    request.columns = result.model->columns();
    request.rows = result.model->rows();
    request.cursor = result.hasMore ? result.cursor : QString();
    exporting_ = true;
    exportIndex_ = index;
    loadMore_->setEnabled(false);
    session_->exportRows(request);
}

QList<QueryTab::Exportable> QueryTab::exportableResults() const {
    QList<Exportable> out;
    for (int tab = 0; tab < resultTabs_->count(); ++tab) {
        const int index = resultForTab(tab);
        if (index < 0 || index >= results_.size()) continue;
        const Result& r = results_[index];
        if (r.failed || !r.model || r.model->columnCount() == 0) continue;
        out.append({index, resultLabel(index), r.model->columns(), r.model->source().name.isEmpty() ? QString()
                                                                         : r.model->source().schema + u'.' + r.model->source().name});
    }
    return out;
}

void QueryTab::cancelExport() {
    if (exporting_ && session_) session_->cancelExport();
}

QString QueryTab::statusText() const {
    if (results_.isEmpty()) return {};
    if (resultForTab(resultTabs_->currentIndex()) == -1) {  // the appended tab: how many, how long
        int count = 0, failed = 0, ms = 0;
        for (const Result& result : results_)
            if (result.runId == runId_ && !result.pinned) {
                ++count;
                failed += result.failed ? 1 : 0;
                ms += result.elapsedMs;
            }
        QStringList parts{count == 1 ? tr("1 statement") : tr("%1 statements").arg(count)};
        if (failed) parts.append(tr("%n failed", nullptr, failed));
        parts.append(durationText(ms));
        return parts.join(QStringLiteral(" · "));
    }
    const Result& result = results_[currentResult()];
    QStringList parts;
    if (result.failed) {
        parts.append(tr("Failed"));
    } else if (result.model->columnCount() > 0) {
        parts.append(rowsText(result.model->rowCount(), result.hasMore));
        const int columns = result.model->columnCount();
        parts.append(columns == 1 ? tr("1 column") : tr("%1 columns").arg(columns));
    } else if (!result.commandTag.isEmpty()) {
        parts.append(result.commandTag);
    }
    parts.append(durationText(result.elapsedMs));
    return parts.join(QStringLiteral(" · "));
}

void QueryTab::fitColumns() {
    table_->resizeColumnsToContents();
    QHeaderView* header = table_->horizontalHeader();
    auto* grid = qobject_cast<uikit::GridHeader*>(header);
    for (int i = 0; i < header->count(); ++i) {
        // Room for the whole label beside a sort chevron, so sorting never squeezes it.
        if (grid && header->sectionSize(i) < grid->labelWidth(i)) header->resizeSection(i, grid->labelWidth(i));
        if (header->sectionSize(i) > kMaxFitWidth) header->resizeSection(i, kMaxFitWidth);
    }
}

void QueryTab::showBanner(const QString& text) {
    if (text.isEmpty()) banner_->clear();
    else banner_->showError(text);
}

void QueryTab::setRunning(bool running) {
    if (running_ == running) return;
    running_ = running;
    emit runningChanged(running);
}

bool QueryTab::eventFilter(QObject* watched, QEvent* event) {
    if (watched == table_->viewport() && event->type() == QEvent::Resize) noRows_->setGeometry(table_->viewport()->rect());
    // Delete on an editable result deletes its rows; it's the result's key, not a window's.
    if ((watched == table_ || (pins_ && watched == pins_->view())) &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        auto* grid = static_cast<QTableView*>(watched);
        ResultModel* model = currentModel();
        if (key->key() == Qt::Key_Delete && key->modifiers() == Qt::NoModifier && model && model->isEditable()) {
            event->accept();
            if (event->type() == QEvent::KeyPress) deleteSelectedRows();
            return true;
        }
        // The grid's keys, as the table's grid has them (Edit Cell, First Row, Last Row,
        // Deselect All Rows), from the keymap. Mid-edit, keys go to the cell's editor instead.
        {
            const QKeySequence pressed = ActionRegistry::normalized(QKeySequence(key->keyCombination()));
            const auto is = [&](const char* id, const QList<QKeySequence>& defaults) {
                for (const QKeySequence& k : ActionRegistry::currentKeys(QString::fromLatin1(id), defaults))
                    if (ActionRegistry::normalized(k) == pressed) return true;
                return false;
            };
            const bool press = event->type() == QEvent::KeyPress;
            const QModelIndex current = table_->currentIndex();
            if (is("grid.editCell", {QKeySequence(Qt::Key_Return)}) && current.isValid() && model &&
                (model->flags(current) & Qt::ItemIsEditable)) {
                event->accept();
                if (press) grid->edit(current);
                return true;
            }
            // Tab steps along the row, then out of the grid.
            if (GridDelegate::tabAlongRow(grid, key)) {
                event->accept();
                return true;
            }
            // Quick Look, as in the table's grid (Ctrl+Enter by default).
            if (is("grid.quickLook", {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)}) &&
                current.isValid()) {
                event->accept();
                if (press) emit quickLookRequested(table_, current);
                return true;
            }
            const bool first = is("grid.firstRow", {QKeySequence(Qt::CTRL | Qt::Key_Up)});
            if ((first || is("grid.lastRow", {QKeySequence(Qt::CTRL | Qt::Key_Down)})) && model && model->rowCount() > 0) {
                event->accept();
                if (press) {
                    const QModelIndex to = model->index(first ? 0 : model->rowCount() - 1, current.isValid() ? current.column() : 0);
                    // Ctrl is still down, which would keep the old selection: the new row is the selection.
                    table_->selectionModel()->setCurrentIndex(to, QItemSelectionModel::ClearAndSelect);
                    table_->scrollTo(to);
                }
                return true;
            }
            if (is("grid.deselect", {QKeySequence(Qt::Key_Escape)}) && table_->selectionModel() && table_->selectionModel()->hasSelection() &&
                !search_->isOpen()) {
                event->accept();
                if (press) table_->clearSelection();
                return true;
            }
        }
        // Ctrl+F searches the result; the editor's Ctrl+F is Find.
        if (key->key() == Qt::Key_F && key->modifiers() == Qt::ControlModifier && searchButton_->isVisible()) {
            event->accept();
            if (event->type() == QEvent::KeyPress) openResultSearch();
            return true;
        }
        // Ctrl+D duplicates, as in the table's grid.
        if (key->key() == Qt::Key_D && key->modifiers() == Qt::ControlModifier && model && model->isEditable()) {
            event->accept();
            if (event->type() == QEvent::KeyPress) duplicateSelectedRows();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

ResultModel* QueryTab::currentModel() const { return qobject_cast<ResultModel*>(table_->model()); }

void QueryTab::stagedChangedElsewhere() {
    for (const Result& result : std::as_const(results_))
        if (result.model) result.model->stagedChangedElsewhere();
}

void QueryTab::applyCommitted(const QList<ResultModel::Committed>& committed) {
    for (const Result& result : std::as_const(results_))
        if (result.model) result.model->applyCommitted(committed);
    showResult(resultTabs_->currentIndex());  // counts and the empty state follow
}

namespace {

QList<int> selectedRows(const QTableView* table) {
    QList<int> rows;
    for (const QModelIndex& index : table->selectionModel()->selectedIndexes())
        if (!rows.contains(index.row())) rows.append(index.row());
    if (rows.isEmpty() && table->currentIndex().isValid()) rows.append(table->currentIndex().row());
    return rows;
}

}  // namespace

void QueryTab::duplicateSelectedRows() {
    ResultModel* model = currentModel();
    if (!model) return;
    if (const QString why = model->duplicateBlocker(); !why.isEmpty()) {
        emit readOnlyNotice(why);
        return;
    }
    const QList<int> rows = selectedRows(table_);
    model->duplicateRows(rows);
    // The copies are on top, selected, so they can be edited straight away.
    table_->clearSelection();
    for (int i = 0; i < rows.size(); ++i) table_->selectRow(i);
    if (!rows.isEmpty()) table_->setCurrentIndex(model->index(0, table_->currentIndex().isValid() ? table_->currentIndex().column() : 0));
}

void QueryTab::deleteSelectedRows() {
    ResultModel* model = currentModel();
    if (!model) return;
    if (!model->isEditable()) {
        emit readOnlyNotice(model->readOnlyReason());
        return;
    }
    model->deleteRows(selectedRows(table_));
}

// Copy and Copy As as in the grid; Set Value and Delete when the rows can be edited.
void QueryTab::showTableMenu(const QPoint& pos) {
    ResultModel* model = currentModel();
    if (!model) return;
    const QModelIndex at = table_->indexAt(pos);
    // A right-click on a cell outside the selection picks that cell alone.
    if (at.isValid() && !table_->selectionModel()->isSelected(at))
        table_->selectionModel()->setCurrentIndex(at, QItemSelectionModel::ClearAndSelect);
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("ResultMenu"));
    if (at.isValid()) {
        menu.addAction(tr("Quick Look Editor"), this, [this, at = QPersistentModelIndex(at)] {
            if (at.isValid()) emit quickLookRequested(table_, at);
        })->setShortcuts(ActionRegistry::currentKeys(QStringLiteral("grid.quickLook"),
                                                      {QKeySequence(Qt::CTRL | Qt::Key_Return)}));
        menu.addSeparator();
    }
    menu.addAction(tr("Copy Rows"), this, [this] {
        const QString text = gridclipboard::rowsText(table_, gridclipboard::Format::Text);
        if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
    })->setShortcut(QKeySequence::Copy);
    menu.addAction(tr("Copy Selected Cells"), this, [this] {
        const QString text = gridclipboard::selectionText(table_);
        if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    QMenu* as = menu.addMenu(tr("Copy Rows As"));
    const QString target = model->isEditable() ? rowan::sqlscript::quoteIdent(model->source().schema) + u'.' +
                                                     rowan::sqlscript::quoteIdent(model->source().name)
                                               : QStringLiteral("\"result\"");
    for (const auto& [format, title] : gridclipboard::formats())
        as->addAction(title, this, [this, format, target] {
            QGuiApplication::clipboard()->setText(gridclipboard::rowsText(table_, format, target));
        });
    QMenu* cellsAs = menu.addMenu(tr("Copy Selected Cells As"));
    for (const auto& [format, title] : gridclipboard::formats())
        cellsAs->addAction(title, this, [this, format, target] {
            QGuiApplication::clipboard()->setText(gridclipboard::cellsText(table_, format, target));
        });
    // Every loaded value of the column clicked, a line each; NULL is an empty line.
    if (at.isValid())
        menu.addAction(tr("Copy All Column Values"), this, [model, column = at.column()] {
            QStringList values;
            for (const rowan::Row& row : model->rows()) values.append(row.value(column));
            QGuiApplication::clipboard()->setText(values.join(u'\n'));
        });
    menu.addSeparator();
    // Export Result…: the export wizard on the results, as File > Export opens it.
    if (auto* registry = window()->findChild<ActionRegistry*>(); registry && registry->action(QStringLiteral("file.export")))
        menu.addAction(tr("Export Result…"), this, [registry] { registry->action(QStringLiteral("file.export"))->trigger(); });
    menu.addSeparator();
    const QList<int> rows = selectedRows(table_);
    QModelIndexList cells = table_->selectionModel()->selectedIndexes();
    if (cells.isEmpty() && table_->currentIndex().isValid()) cells.append(table_->currentIndex());
    if (!model->isEditable()) {
        QAction* why = menu.addAction(tr("Read-only"));
        why->setEnabled(false);
        why->setToolTip(model->readOnlyReason());
        menu.setToolTipsVisible(true);
    } else {
        QMenu* set = menu.addMenu(tr("Set Value"));
        const auto setAll = [model, cells](const QString& value) {
            QList<std::pair<QModelIndex, QString>> values;
            for (const QModelIndex& cell : cells) values.append({cell, value});
            model->setValues(values);
        };
        set->addAction(tr("NULL"), this, [setAll] { setAll(QString()); });
        // Empty only where '' is a value, as in the table's grid.
        bool textual = true;
        for (const QModelIndex& cell : cells) textual = textual && gridclipboard::takesEmptyText(model->columns().value(cell.column()));
        if (textual) set->addAction(tr("Empty"), this, [setAll] { setAll(QStringLiteral("")); });
        set->addAction(tr("DEFAULT"), this, [setAll] { setAll(rowan::sqlvalue::defaultValue()); });
        set->addAction(tr("NOW()"), this, [setAll] { setAll(rowan::sqlvalue::now()); });
        QAction* duplicate = menu.addAction(tr("Duplicate"), this,
                                            &QueryTab::duplicateSelectedRows);
        duplicate->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
        if (const QString why = model->duplicateBlocker(); !why.isEmpty()) {
            duplicate->setEnabled(false);
            duplicate->setToolTip(why);
            menu.setToolTipsVisible(true);
        }
        bool anyDeleted = false, anyLive = false;
        for (int row : rows) (model->isDeleted(row) ? anyDeleted : anyLive) = true;
        if (anyLive)
            menu.addAction(tr("Delete"), this, &QueryTab::deleteSelectedRows)
                ->setShortcut(QKeySequence(Qt::Key_Delete));
        if (anyDeleted)
            menu.addAction(rows.size() > 1 ? tr("Restore Rows") : tr("Restore Row"), this, [model, rows] { model->restoreRows(rows); });
    }
    menu.exec(table_->viewport()->mapToGlobal(pos));
}

void QueryTab::openResultSearch() {
    if (!searchButton_->isVisible() || !currentModel()) return;
    search_->attach(table_, currentModel());
    search_->open();
}

bool QueryTab::showsChart() const { return resultStack_->currentWidget() == chart_; }
bool QueryTab::showsMessages() const { return resultStack_->currentWidget() == messagePage_; }

void QueryTab::setChartShown(bool shown) { setView(shown ? 2 : 0); }

// Data, Message or Chart for the result shown. A failed statement has no chart.
void QueryTab::setView(int view) {
    const int index = resultForTab(resultTabs_->currentIndex());
    if (index < 0 || index >= results_.size()) return;
    Result& result = results_[index];
    if (view == 2 && (result.failed || !result.model || result.model->columnCount() == 0)) {
        viewSwitch_->setCurrentIndex(result.showMessage ? 1 : 0);
        return;
    }
    result.showMessage = view == 1;
    result.showChart = view == 2;
    showResult(resultTabs_->currentIndex());
}

// Worded as "Query 1 OK: UPDATE 3", the time, then what the server said.
QString QueryTab::messagesText(int index) const {
    const Result& result = results_[index];
    QStringList lines;
    if (result.failed) {
        lines.append(tr("%1 ERROR: %2").arg(resultLabel(index), result.errorTitle));
        if (!result.errorDetail.isEmpty()) lines.append(tr("DETAIL:  %1").arg(result.errorDetail));
        if (!result.errorHint.isEmpty()) lines.append(tr("HINT:  %1").arg(result.errorHint));
    } else {
        lines.append(tr("%1 OK: %2").arg(resultLabel(index), resultOutcome(index)));
    }
    lines.append(tr("Execution time: %1").arg(durationText(result.elapsedMs)));
    if (!result.notices.isEmpty()) {
        lines.append(QString());
        lines += result.notices;
    }
    return lines.join(u'\n') + u'\n';
}

std::function<QString(const QString&)>& QueryTab::messageChooser() {
    static std::function<QString(const QString&)> chooser = [](const QString& suggested) {
        return QFileDialog::getSaveFileName(QApplication::activeWindow(), QObject::tr("Export Messages"), suggested,
                                            QObject::tr("Text (*.txt)"));
    };
    return chooser;
}

std::function<QString(const QString&)>& QueryTab::imageChooser() {
    static std::function<QString(const QString&)> chooser = [](const QString& suggested) {
        return QFileDialog::getSaveFileName(QApplication::activeWindow(), QObject::tr("Export Chart"), suggested,
                                            QObject::tr("PNG Image (*.png)"));
    };
    return chooser;
}
