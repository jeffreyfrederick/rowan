#include "Workspace.h"
#include "MainWindow.h"
#include "Counted.h"
#include "MenuForm.h"
#include "ProfileStore.h"
#include "ConnectionTags.h"

#include "FilterOptions.h"

#include "CalendarView.h"
#include "FilterBar.h"
#include "ColumnsModel.h"
#include "ForeignKeySheet.h"
#include "QuickLook.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QDateTime>
#include <QItemSelectionModel>
#include <QScrollBar>
#include <QSet>

#include <tuple>
#include <QSettings>
#include <functional>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QCursor>
#include <QListWidget>
#include <limits>
#include <QProcess>
#include <QPushButton>
#include <QWidgetAction>
#include <QIntValidator>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QSplitter>
#include <QStandardPaths>
#include <QUrl>
#include <QUrlQuery>
#include <QTemporaryFile>
#include <QTimeZone>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QDesktopServices>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include "ActionRegistry.h"
#include "CommandPalette.h"
#include "DatabaseSheet.h"
#include "SqlScript.h"
#include "FindBar.h"
#include "ItemOverview.h"
#include "Completer.h"
#include "Completion.h"
#include "ConsoleLog.h"
#include "Durations.h"
#include "ConnectionSecurity.h"
#include "GridClipboard.h"
#include "GeneralOptions.h"
#include "GridDelegate.h"
#include "ScriptLog.h"
#include "SqlViewer.h"
#include "tools/Encoding.h"
#include "CustomizeToolbar.h"
#include "ToolbarLayout.h"
#include "WelcomeWindow.h"
#include "Inspector.h"
#include "PinnedColumns.h"
#include "SafetyOptions.h"
#include "LocalStore.h"
#include "QueriesModel.h"
#include "ResultChart.h"
#include "QuerySheets.h"
#include "HostKeyPrompt.h"
#include "CodePreview.h"
#include "ProcessList.h"
#include "UserManagement.h"
#include "BackupWindow.h"
#include "ExportSheet.h"
#include "ImportSheet.h"
#include "Jobs.h"
#include "MetricsBoard.h"
#include "Notifications.h"
#include "DatabaseSearch.h"
#include "Diagram.h"
#include "DiagramView.h"
#include "QueryTab.h"
#include "QueryView.h"
#include "SettingsSurface.h"
#include "SqlEditor.h"
#include "StatementLog.h"
#include "StatusPill.h"
#include "StructureView.h"
#include "TableBar.h"
#include "TagStrip.h"
#include "TableGridModel.h"
#include "DateText.h"
#include "WorkspaceSidebar.h"
#include "uikit/GridHeader.h"
#include "uikit/EdgeFade.h"
#include "uikit/EdgeGrip.h"
#include "uikit/WindowDots.h"
#include "uikit/EmptyState.h"
#include "uikit/IconButton.h"
#include "uikit/Motion.h"
#include "uikit/JoinedButtons.h"
#include "uikit/SearchField.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Sidebar.h"
#include "uikit/StatusBar.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"
#include "uikit/Spinner.h"
#include "uikit/TitleBar.h"

using rowan::SchemaInfo;
using rowan::Session;
using rowan::TableInfo;
using rowan::TableRef;
using uikit::EmptyState;
using uikit::FontRole;
using uikit::Theme;
using uikit::TitleBar;
using Context = ActionRegistry::Context;
namespace metric = uikit::metric;
namespace sidebar = uikit::sidebar;
namespace sqlscript = rowan::sqlscript;

namespace {

constexpr int kKindRole = Qt::UserRole + 20;
constexpr int kSchemaRole = Qt::UserRole + 21;
constexpr int kSqlRole = Qt::UserRole + 22;
constexpr int kArgumentsRole = Qt::UserRole + 24;  // a function's argument types
constexpr int kNameRole = Qt::UserRole + 25;       // the bare name; the label may carry its schema
constexpr int kPlaceKindRole = Qt::UserRole + 23;     // a Queries place row: every connection's or shared
constexpr int kSectionKindRole = Qt::UserRole + 26;  // a header that opens an overview: tables, views, functions
constexpr int kQueryTipChars = 600;
constexpr int kHistoryIdRole = Qt::UserRole + 30;  // a History row's entry  // a saved query's tooltip shows its start
constexpr int kGroupRole = Qt::UserRole + 27;      // a group's header, or an item inside one
constexpr int kExtraRole = Qt::UserRole + 28;      // Recent copies, never the one selected
constexpr int kPinnedRole = Qt::UserRole + 29;
constexpr int kRecentShown = 5;
constexpr int kSettingsPrepareMs = 1500;  // after a workspace opens, Settings is built in the gaps
constexpr int kSettingsStepMs = 12;  // each step of that, so a key or a paint never waits long
constexpr int kRecentKept = 20;

const QString kOverviewPrefix = QStringLiteral("overview:");
const QString kDiagramPrefix = QStringLiteral("diagram:");
const QString kMetricsPage = QStringLiteral("metrics:board");
const QString kEmptyPrefix = QStringLiteral("empty:");
const QString kQueryTabPrefix = QStringLiteral("query:");  // a SQL editor tab in front, by its record id
constexpr const char* kChangelogUrl = "https://github.com/jeffreyfrederick/rowan/releases";
constexpr const char* kSupportUrl = "https://github.com/jeffreyfrederick/rowan/issues/new";

QString itemName(const QModelIndex& index) {
    const QString name = index.data(kNameRole).toString();
    return name.isEmpty() ? index.data(Qt::DisplayRole).toString() : name;
}
constexpr int kDefaultColumnWidth = 160;
constexpr int kMinColumnWidth = 56;
constexpr int kMaxFitWidth = 420;   // long text shouldn't take over the grid
constexpr int kFitSampleRows = 200;
constexpr int kSaveWidthsMs = 300;
constexpr int kLoadingDelayMs = 250;  // a load quicker than this shows no spinner, so nothing flickers
constexpr QSize kInitialSize(1180, 740);
constexpr int kConsoleHeight = 160;
constexpr int kContentRoom = 280;  // the grid or editor's share before the console gives way: a bar and several rows
constexpr int kTabShortcuts = 9;  // Ctrl+1 to Ctrl+9

enum Kind { KindDatabase = 1, KindTable, KindSavedQuery, KindHistory, KindFunction, KindColumn, KindProcedure,
            KindSequence, KindType, KindQueryFolder, KindQueryPlace };

// What opens when a sidebar item that isn't a table is clicked.
std::optional<rowan::SourceKind> sourceKindOf(int kind) {
    switch (kind) {
    case KindFunction:
    case KindProcedure: return rowan::SourceKind::Function;
    case KindSequence: return rowan::SourceKind::Sequence;
    case KindType: return rowan::SourceKind::Type;
    default: return std::nullopt;
    }
}


// The commit control's segments, left to right.
enum CommitSegment { SegmentDiscard, SegmentPreview, SegmentCommit };
// The panels control: console log, right sidebar.
enum PanelSegment { SegmentConsole, SegmentInspector };

constexpr int kPaletteHistory = 30;
constexpr int kUsageHistory = 500;
constexpr int kHistoryRows = 300;
constexpr int kHistoryDebounceMs = 200;
constexpr int kTransientStateMs = 4000;
const QString kInspectorKey = QStringLiteral("inspector/visible");
const QString kInspectorWidthKey = QStringLiteral("inspector/width");
constexpr int kInspectorMinWidth = 220;
constexpr int kInspectorMaxWidth = 520;
const QString kConsoleKey = QStringLiteral("console/visible");
const QString kConsoleHeightKey = QStringLiteral("console/height");
const QString kSidebarKey = QStringLiteral("sidebar/visible");
const QString kEmptyValue = QStringLiteral("—");  // the structure lists say the same
const QString kExportDirKey = QStringLiteral("export/dir");
constexpr int kFilterSqlWidth = 520;  // the filter SQL popover's text, before it wraps

// Menu text as the palette shows it: no ellipsis, no mnemonic.
QString actionTitle(const QAction* action) {
    QString text = action->text();
    text.remove(QLatin1Char('&'));
    if (text.endsWith(QStringLiteral("…"))) text.chop(1);
    const QString submenu = action->property("submenu").toString();
    if (!submenu.isEmpty() && !text.isEmpty() && !action->property("titleStands").toBool())
        text = submenu + u' ' + text.at(0).toLower() + text.mid(1);
    return text;
}

QString shortCount(qint64 n) {
    if (n < 0) return {};
    if (n >= 1000000) return QString::number(n / 1000000.0, 'f', 1) + QLatin1Char('M');
    if (n >= 1000) return QString::number(n / 1000.0, 'f', n < 10000 ? 1 : 0) + QLatin1Char('K');
    return QString::number(n);
}

QStandardItem* sectionItem(const QString& label) {
    auto* item = new QStandardItem(label);
    item->setData(true, sidebar::SectionRole);
    item->setFlags(Qt::ItemIsEnabled);
    return item;
}

QString tableIcon(TableInfo::Kind kind) {
    return kind == TableInfo::Kind::Table || kind == TableInfo::Kind::Foreign ? QStringLiteral("table-2")
                                                                              : QStringLiteral("eye");
}

// "a text, b integer DEFAULT 0" → "text, integer": what regprocedure needs.
QString argumentTypes(const QString& declared) {
    QStringList out;
    int depth = 0;
    QString part;
    const auto flush = [&out, &part] {
        QString arg = part.trimmed();
        part.clear();
        if (arg.isEmpty()) return;
        const int def = arg.indexOf(QRegularExpression(QStringLiteral("\\s+(DEFAULT\\b|=)"), QRegularExpression::CaseInsensitiveOption));
        if (def > 0) arg = arg.left(def);
        static const QStringList modes{"IN", "OUT", "INOUT", "VARIADIC"};
        QStringList words = arg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (words.size() > 1 && modes.contains(words.first().toUpper())) {
            if (words.first().toUpper() == u"OUT") return;  // not part of the signature
            words.removeFirst();
        }
        // A name, then the type; a bare type has a single word or a known multi-word type.
        static const QStringList typeStarts{"double", "character", "bit", "timestamp", "time", "interval"};
        if (words.size() > 1 && !typeStarts.contains(words.first().toLower()) && !words.first().contains(QLatin1Char('(')))
            words.removeFirst();
        out.append(words.join(QLatin1Char(' ')));
    };
    for (const QChar ch : declared) {
        if (ch == u'(') ++depth;
        if (ch == u')') --depth;
        if (ch == u',' && depth == 0) flush();
        else part += ch;
    }
    flush();
    return out.join(QStringLiteral(", "));
}

bool isView(TableInfo::Kind kind) {
    return kind == TableInfo::Kind::View || kind == TableInfo::Kind::MaterializedView;
}

bool inside(const QWidget* widget, const QWidget* container) {
    for (; widget; widget = widget->parentWidget())
        if (widget == container) return true;
    return false;
}

}  // namespace

// schema.name, with a dot or backslash in the schema escaped so "a.b"."c" and "a"."b.c"
// stay apart. Schemas without either (nearly all) keep the keys they always had.
int Workspace::closedTableCount() const { return ts_ ? int(ts_->closedTables.size()) : 0; }

QString Workspace::pageKey(const TableRef& table) {
    QString schema = table.schema;
    schema.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    schema.replace(QLatin1Char('.'), QStringLiteral("\\."));
    return schema + QLatin1Char('.') + table.name;
}

TableRef Workspace::tableOfKey(const QString& key) {
    QString schema;
    for (qsizetype i = 0; i < key.size(); ++i) {
        if (key[i] == u'\\' && i + 1 < key.size()) {
            schema += key[++i];
        } else if (key[i] == u'.') {
            return {schema, key.mid(i + 1)};
        } else {
            schema += key[i];
        }
    }
    return {schema, {}};
}

Workspace::Workspace(Session::DriverFactory factory, rowan::ConnectParams params, uikit::FramelessWindow* host)
    : QWidget(host),
      host_(host),
      factory_(std::move(factory)),
      params_(std::move(params)),
      pill_(new StatusPill(this)),
      sidebarPanel_(new WorkspaceSidebar(this)),
      tree_(new QStandardItemModel(this)),
      savedModel_(new QueriesModel(this)),
      historyModel_(new QStandardItemModel(this)),
      historyTimer_(new QTimer(this)) {
    SafetyOptions::instance();  // the statement timeout is in place before anything connects

    // The workspace's own pane's table view, and the rest, made in the order they
    // always were: Qt's focus chain follows the order widgets are made in.
    ownedSurfaces_.push_back(std::make_unique<TableSurface>());
    ts_ = ownedSurfaces_.back().get();
    surfaces_.append(ts_);
    ts_->saveWidthsTimer = new QTimer(this);
    ts_->filterBar = new FilterBar(this);
    ts_->filterRow = ts_->filterBar;
    ts_->stack = new QStackedWidget(this);
    connect(ts_->stack, &QStackedWidget::currentChanged, this, [this] {
        if (inspectTimer_) inspectTimer_->start();
    });
    ts_->message = new EmptyState(QStringLiteral("table-2"), {}, this);
    ts_->gridPage = new QWidget(this);
    ts_->readOnlyNotice = new QLabel(this);
    ts_->failureNotice = new QLabel(this);
    ts_->grid = new QTableView(this);
    ts_->grid->installEventFilter(this);  // Return, Tab, Esc and Ctrl+Up/Down: see gridKey
    ts_->grid->viewport()->installEventFilter(this);  // a double-click below the rows adds one
    ts_->model = new TableGridModel(this);
    query_ = new QueryView(factory_, params_, &rowan::LocalStore::instance(), this, false);
    ts_->view = query_;
    openWorkspaces().append(this);
    wireTabMoves(query_);
    ts_->structure = new StructureView(this);
    inspector_ = new Inspector(this);
    console_ = new ConsoleLog(this);
    ts_->tableBar = new TableBar(this);
    palette_ = nullptr;
    completion_ = new CompletionSource(this);
    ts_->emptyGrid = new EmptyState(QStringLiteral("inbox"), {}, ts_->grid->viewport());
    inspectTimer_ = new QTimer(this);
    commitControl_ = new uikit::JoinedButtons({{tr("Discard"), {}, tr("Discard Changes (Ctrl+Shift+Delete)")},
                                               {tr("Preview"), {}, tr("Preview Changes (Ctrl+Shift+P)")},
                                               {tr("Commit"), {}, tr("Commit (Ctrl+S)"), true}});
    panelsControl_ = new uikit::JoinedButtons({{{}, QStringLiteral("panel-bottom"), tr("Console (Ctrl+Alt+C)"), false, true},
                                               {{}, QStringLiteral("panel-right"), tr("Toggle Row Detail (Space)"), false, true}});
    databaseButton_ = new uikit::IconButton(QStringLiteral("database"), tr("Open a Database (Ctrl+K)"));
    queryExport_ = new uikit::IconButton(QStringLiteral("download"), tr("Export (Ctrl+Shift+E)"));
    querySpinner_ = new uikit::Spinner;
    confirm_ = new ConfirmSheet(host);
    connect(confirm_, &uikit::SlidePanel::openChanged, this, [this](bool open) {
        if (!open) frontAsk_ = nullptr;
    });
    hostkey::onAnswer(this, [this] { followHostKeyAnswer(); });
    prompt_ = new PromptSheet(host);
    saveSheet_ = new SaveQuerySheet(host);
    queryEdit_ = new QueryEditSheet(host);
    review_ = new CodePreview(host);
    databaseSheet_ = new DatabaseSheet(host);

    registry_ = new ActionRegistry(this);
    registry_->setProbe([this](Context context) { return liveContext(int(context)); });
    buildActions();
    buildToolbar();

    // Left sidebar: Items, Queries, History.
    sidebarPanel_->setModel(WorkspaceSidebar::Items, tree_);
    sidebarPanel_->setModel(WorkspaceSidebar::Queries, savedModel_);
    sidebarPanel_->setModel(WorkspaceSidebar::History, historyModel_);
    uikit::SidebarTree* items = sidebarPanel_->view(WorkspaceSidebar::Items);
    connect(items, &QTreeView::clicked, this, &Workspace::onItemClicked);
    items->viewport()->installEventFilter(this);  // a double-click keeps the tab its first click opened
    connect(items, &QTreeView::doubleClicked, this, [this](const QModelIndex& viewIndex) {
        const QModelIndex index = sidebarPanel_->sourceIndex(WorkspaceSidebar::Items, viewIndex);
        if (index.data(kKindRole).toInt() == KindTable)
            openTable({index.data(kSchemaRole).toString(), itemName(index)}, OpenHow::Keep);
    });
    items->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(items, &QWidget::customContextMenuRequested, this, &Workspace::showItemsMenu);
    uikit::SidebarTree* queries = sidebarPanel_->view(WorkspaceSidebar::Queries);
    connect(queries, &QTreeView::doubleClicked, this, &Workspace::onQueryClicked);  // a click selects
    // A query dragged onto a folder moves its file there.
    queries->setDragEnabled(true);
    queries->setAcceptDrops(true);
    queries->setDropIndicatorShown(true);
    queries->setDragDropMode(QAbstractItemView::DragDrop);
    queries->setDefaultDropAction(Qt::MoveAction);
    savedModel_->setOnDrop([](const QStringList& paths, const QString& root, const QString& folder) {
        for (const QString& path : paths) rowan::QueryLibrary::instance().move(path, root, folder);
    });
    sidebarPanel_->setQueriesSettings([this](QMenu* menu) { showQueriesSettings(menu); });
    queries->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(queries, &QWidget::customContextMenuRequested, this, &Workspace::showQueriesMenu);
    uikit::SidebarTree* history = sidebarPanel_->view(WorkspaceSidebar::History);
    connect(history, &QTreeView::doubleClicked, this, &Workspace::openHistory);
    history->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(history, &QWidget::customContextMenuRequested, this, &Workspace::showHistoryMenu);
    connect(sidebarPanel_, &WorkspaceSidebar::schemaChosen, this, [this](const QString& schema) {
        itemsSchema_ = schema;
        fillItems();
        for (const SchemaInfo& s : std::as_const(allSchemas_))
            if (s.name == schema && !s.loaded) loadSchemaItems();  // its items come now
    });
    connect(sidebarPanel_, &WorkspaceSidebar::addRequested, this, &Workspace::showAddMenu);
    connect(sidebarPanel_, &WorkspaceSidebar::itemsOptionsChanged, this, [this] {
        showSchemas(allSchemas_);
        // Turned off: read every schema's items now.
        if (!sidebarPanel_->itemsOptions().lazyLoad)
            for (const SchemaInfo& s : std::as_const(allSchemas_))
                if (!s.loaded) {
                    loadSchemaItems();
                    break;
                }
    });
    connect(sidebarPanel_, &WorkspaceSidebar::newSchemaRequested, this, &Workspace::newSchema);
    connect(sidebarPanel_, &WorkspaceSidebar::renameSchemaRequested, this, &Workspace::renameSchema);
    connect(sidebarPanel_, &WorkspaceSidebar::dropSchemaRequested, this, &Workspace::dropSchema);
    historyTimer_->setSingleShot(true);
    historyTimer_->setInterval(kHistoryDebounceMs);
    connect(historyTimer_, &QTimer::timeout, this, &Workspace::loadHistory);
    connect(sidebarPanel_, &WorkspaceSidebar::searchInDatabaseRequested, this, &Workspace::showDatabaseSearch);
    connect(sidebarPanel_, &WorkspaceSidebar::tabChanged, this, [this](int tab) {
        if (tab == WorkspaceSidebar::History) loadHistory();
    });
    connect(sidebarPanel_, &WorkspaceSidebar::searchChanged, this, [this](int tab, const QString&) {
        if (tab == WorkspaceSidebar::History) historyTimer_->start();
    });

    wireSurfaceTop(ts_);
    ts_->stack->addWidget(query_);
    overview_ = new ItemOverview(this);
    ts_->stack->addWidget(overview_);
    connect(overview_, &ItemOverview::tableChosen, this, [this](const TableRef& table) { openTable(table, OpenHow::NewTab); });
    connect(overview_, &ItemOverview::objectChosen, this,
            [this](const TableRef& object, rowan::SourceKind kind) { editSource(object, kind, {}); });
    connect(overview_, &ItemOverview::functionChosen, this, [this](const TableRef& function, const QString& declared) {
        editSource(function, rowan::SourceKind::Function, argumentTypes(declared));
    });
    wireSurfaceBar(ts_);
    const auto exportOrStop = [this] {
        if (isExporting()) {
            if (exportSession_) exportSession_->cancelExport();
            if (exportingTab_) exportingTab_->cancelExport();
        } else {
            exportCurrent();
        }
    };
    connect(queryExport_, &uikit::IconButton::clicked, this, exportOrStop);
    querySpinner_->setAccessibleName(tr("Exporting"));
    querySpinner_->hide();
    query_->addControl(querySpinner_);
    query_->addControl(queryExport_);

    runTicker_ = new QTimer(this);
    runTicker_->setInterval(1000);
    runTicker_->setTimerType(Qt::PreciseTimer);  // a coarse one can tick just under the second and skip "1 s"
    connect(runTicker_, &QTimer::timeout, this, &Workspace::updateQueryStatus);

    // Tabs: tables open as pages, editors are the query view's own.
    wireSurfaceView(ts_);
    connect(query_, &QueryView::emptied, this, [this] { showOverview(); });
    // New tabs and filter rows join the Tab order where they show, not at its end.
    tabChainTimer_ = new QTimer(this);
    tabChainTimer_->setSingleShot(true);
    connect(tabChainTimer_, &QTimer::timeout, this, &Workspace::orderTabChain);
    connect(query_, &QueryView::pageActivated, tabChainTimer_, qOverload<>(&QTimer::start));
    connect(query_, &QueryView::editorActivated, tabChainTimer_, qOverload<>(&QTimer::start));
    ts_->filterBar->installEventFilter(this);
    tabChainTimer_->start();
    QTimer::singleShot(kSettingsPrepareMs, this, &Workspace::prepareSettings);
    connect(query_, &QueryView::statusChanged, this, &Workspace::updateQueryStatus);
    connect(query_, &QueryView::shortcutsRequested, this, [this] { settings()->openAt(SettingsSurface::Category::Keymap); });
    // A finished run is a new line in History.
    connect(query_, &QueryView::statusChanged, this, [this] {
        if (sidebarPanel_->tab() == WorkspaceSidebar::History) historyTimer_->start();
    });
    query_->setGuard([this](const QStringList& statements, std::function<void()> proceed) {
        guardStatements(statements, std::move(proceed));
    });
    query_->setConfirm([this](const QString& title, const QString& text, const QStringList& buttons,
                              std::function<void(int)> done,
                              int destructive) { confirm_->ask(title, text, buttons, std::move(done), destructive); });
    variables_ = new VariablesSheet(host);
    // Results from one table with its key edit into the same staged changes as the grid.
    query_->setStaged(&pending_);
    connect(query_, &QueryView::stagedChanged, this, &Workspace::resultStaged);
    connect(query_, &QueryView::readOnlyNotice, this,
            [this](const QString& reason) { showTransientState(reason, int(StatusPill::State::Warning)); });
    query_->setAskValues([this](const QString& connection, const QStringList& names,
                                std::function<void(const QHash<QString, QString>&)> done) {
        variables_->present(connection, names, std::move(done));
    });
    connect(query_, &QueryView::saveNameRequested, this, [this](const QString& name) {
        historyToSave_ = QString();
        saveTarget_ = query_;
        saveSheet_->present(name);
    });
    connect(saveSheet_, &SaveQuerySheet::accepted, this,
            [this](const QString& name, const QString& folder, const QStringList& keywords, bool every) {
        // From History: the statement becomes a saved query of its own.
        if (!historyToSave_.isNull()) {
            rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
            const QString place = library.placeFor(every ? QString() : query_->connectionId(), params_.profile.name);
            library.create(place, folder, name, std::exchange(historyToSave_, QString()), keywords, this, {});
            return;
        }
        if (QueryView* view = saveTarget_ ? saveTarget_.data() : query_) view->saveCurrentAs(name, folder, keywords, every);
    });
    connect(saveSheet_, &uikit::SlidePanel::dismissed, this, [this] { historyToSave_ = QString(); });
    connect(query_, &QueryView::editorMenuRequested, this, [this](QMenu* menu) {
        menu->addAction(tr("Add to Queries…"), this, [this] { query_->addToQueries(true); });
        menu->addSeparator();
        menu->addAction(tr("Split Pane Right"), this, [this] { splitPane(Qt::Horizontal); })
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
        menu->addAction(tr("Split Pane Down"), this, [this] { splitPane(Qt::Vertical); });
    });
    // Which pane has focus: what the editor keys act on.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (!now || !inside(now, this)) return;
        QueryView* in = nullptr;
        for (QueryView* pane : panes_)
            if (inside(now, paneBox(pane))) in = pane;
        // The sidebar and the window's bars keep the last pane; a pane or the own one takes over.
        TableSurface* surface = in ? surfaceFor(in) : inside(now, mainPane_) ? mainSurface() : nullptr;
        if (!surface) return;
        activePane_ = in;
        if (surface != ts_) {
            ts_ = surface;
            updatePill();
            updateEditing();
            updateExportButton();
            inspectTimer_->start();
        }
    });
    connect(query_, &QueryView::historyRequested, this, [this] {
        sidebarPanel_->setTab(WorkspaceSidebar::History);
        sidebarPanel_->focusSearch();
    });
    connect(&rowan::QueryLibrary::instance(), &rowan::QueryLibrary::changed, this, &Workspace::loadSavedQueries);

    // Tabs across the top, the page and its bar, the right sidebar beside them,
    // and the console under it all.
    auto* page = new QWidget(this);
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);
    pageLayout->addWidget(ts_->stack, 1);
    pageLayout->addWidget(ts_->tableBar);
    auto* middle = new QWidget(this);
    auto* middleLayout = new QHBoxLayout(middle);
    middleLayout->setContentsMargins(0, 0, 0, 0);
    middleLayout->setSpacing(0);
    mainPane_ = new QWidget(this);
    mainPane_->setObjectName(QStringLiteral("MainPane"));
    mainPaneLayout_ = new QVBoxLayout(mainPane_);
    mainPaneLayout_->setContentsMargins(0, 0, 0, 0);
    mainPaneLayout_->setSpacing(0);
    mainPaneLayout_->addWidget(page, 1);
    panesRoot_ = new QSplitter(Qt::Horizontal, this);
    panesRoot_->setObjectName(QStringLiteral("PaneSplit"));
    panesRoot_->setChildrenCollapsible(false);
    panesRoot_->setHandleWidth(metric::hairline);
    panesRoot_->addWidget(mainPane_);
    watchSplit(panesRoot_);
    middleLayout->addWidget(panesRoot_, 1);
    middleLayout->addWidget(inspector_);
    // The right sidebar resizes by its edge too, and keeps its width.
    auto* inspectorGrip = new uikit::EdgeGrip(inspector_, Qt::LeftEdge, kInspectorMinWidth, kInspectorMaxWidth,
                                              [this](int width) { inspector_->setPanelWidth(width); });
    inspectorGrip->setObjectName(QStringLiteral("InspectorGrip"));
    inspectorGrip->setWidth(QSettings().value(kInspectorWidthKey, metric::inspectorWidth).toInt());
    connect(inspectorGrip, &uikit::EdgeGrip::finished, this,
            [](int width) { QSettings().setValue(kInspectorWidthKey, width); });
    auto* split = new QSplitter(Qt::Vertical, this);
    split->setObjectName(QStringLiteral("ConsoleSplit"));
    split->setChildrenCollapsible(false);
    split->setHandleWidth(metric::hairline);
    split->addWidget(middle);
    split->addWidget(console_);
    split->setStretchFactor(0, 1);
    // The console's height as it was left, for every workspace.
    const int consoleHeight = QSettings().value(kConsoleHeightKey, kConsoleHeight).toInt();
    split->setSizes({kInitialSize.height(), consoleHeight > 0 ? consoleHeight : kConsoleHeight});
    // A short window takes its room from the console first, down to the console's
    // own minimum, so the grid or editor above keeps enough rows to work in. The
    // height the user dragged it to comes back when there's room again.
    consoleSplit_ = split;
    consoleWanted_ = consoleHeight > 0 ? consoleHeight : kConsoleHeight;
    split->installEventFilter(this);
    connect(split, &QSplitter::splitterMoved, this, [this] {
        if (const int height = consoleSplit_->sizes().value(1); height > 0) {
            consoleWanted_ = height;
            QSettings().setValue(kConsoleHeightKey, height);
        }
    });
    auto* body = new QWidget(this);
    auto* bodyLayout = new QVBoxLayout(body);
    bodyLayout_ = bodyLayout;
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    mainStrip_ = query_->takeTabStrip();
    bodyLayout->addWidget(mainStrip_);
    // Split panes from last time, once the own pane's tabs are in.
    connect(query_, &QueryView::restored, this, &Workspace::restorePanes, Qt::SingleShotConnection);
    bodyLayout->addWidget(split, 1);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(body);
    console_->setSource(rowan::StatementLog::sourceFor(query_->connectionId(), params_.profile.database));
    console_->setVisible(QSettings().value(kConsoleKey, false).toBool());
    ts_->tableBar->hide();

    ts_->model->setReadOnly(params_.profile.readOnly());
    // A tagged connection shows its color in a strip under the title bar, its label hung from it.
    tagStrip_ = new TagStrip(host_);
    const auto paintStrip = [this] {
        tagStrip_->setTag(uikit::Theme::instance().tagColor(params_.profile.color), params_.profile.label);
        reserveTagRoom();  // tabs and New Tab stay clear of the label
        if (active_) placeTagStrip();
        else tagStrip_->hide();  // only the workspace in front shows its strip
    };
    paintStrip();
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, tagStrip_, paintStrip);
    inspector_->setShown(QSettings().value(kInspectorKey, false).toBool(), false);
    inspectTimer_->setSingleShot(true);
    inspectTimer_->setInterval(0);  // one refresh for a burst of changes
    connect(inspectTimer_, &QTimer::timeout, this, &Workspace::refreshInspector);
    const auto inspectSoon = [this] { inspectTimer_->start(); };
    connect(query_, &QueryView::currentRowChanged, this, [this] { inspectTimer_->start(); });
    wireSurfaceInspect(ts_);
    connect(inspector_, &Inspector::linkActivated, this, &Workspace::followStructureLink);
    connect(inspector_->detail(), &RowDetail::edited, this, &Workspace::onDetailEdited);
    palette_ = new CommandPalette(host_);
    wireSurfacePins(ts_);
    sortSheet_ = new SortSheet(host_);
    foreignKeySheet_ = new ForeignKeySheet(host_);
    quickLook_ = new QuickLook(host_);
    connect(quickLook_, &QuickLook::saved, this, [this](const QString& value) {
        if (quickLookResult_) {  // a result's cell, staged as typing in it is
            if (quickLookCell_.isValid()) quickLookResult_->setValues({{QModelIndex(quickLookCell_), value}});
            return;
        }
        if (quickLookCell_.isValid() && ts_->model->isEditable()) ts_->model->setExact({{QModelIndex(quickLookCell_), value}});
    });
    query_->setCompletionSource(completion_);
    // Names this connection runs often rank higher in autocomplete.
    rowan::LocalStore::instance().searchHistory(query_->connectionId(), {}, kUsageHistory, this,
        [this](const QList<rowan::HistoryEntry>& entries) {
        QStringList statements;
        for (const rowan::HistoryEntry& entry : entries)
            if (entry.error.isEmpty()) statements.append(entry.sql);
        completion_->setUsage(rowan::completion::countNames(statements));
    });

    wireSurfaceModel(ts_);
    connect(commitControl_, &uikit::JoinedButtons::clicked, this, [this](int segment) {
        if (segment == SegmentDiscard) discardChanges();
        else if (segment == SegmentPreview) openReview();
        else commitNow();
    });
    connect(review_, &CodePreview::commitRequested, this, &Workspace::commitReviewed);
    connect(review_, &CodePreview::discardRequested, this, [this] {
        review_->close();
        discardChanges();
    });
    connect(review_, &CodePreview::windowRequested, this, [this] { review_->openWindow(pending_.changes(), commitPlan()); });
    // Databases: open beside this one or in its place, create, rename, drop.
    connect(databaseSheet_, &DatabaseSheet::openRequested, this, [this](const QString& name, bool here) {
        if (name == params_.profile.database) return;
        if (here) switchDatabase(name);
        else emit databaseRequested(name);
    });
    connect(databaseSheet_, &DatabaseSheet::createRequested, this,
            [this](const QString& name, const QString& encoding, const QString& templateName, const QString& collation) {
        QString sql = QStringLiteral("CREATE DATABASE %1 TEMPLATE %2").arg(sqlscript::quoteIdent(name), sqlscript::quoteIdent(templateName));
        if (!encoding.isEmpty()) sql += QStringLiteral(" ENCODING ") + sqlscript::quoteLiteral(encoding);
        if (!collation.isEmpty())
            sql += QStringLiteral(" LC_COLLATE %1 LC_CTYPE %1").arg(sqlscript::quoteLiteral(collation));
        runDatabaseStatement(sql, name);
    });
    connect(databaseSheet_, &DatabaseSheet::renameRequested, this, [this](const QString& from, const QString& to) {
        runDatabaseStatement(QStringLiteral("ALTER DATABASE %1 RENAME TO %2").arg(sqlscript::quoteIdent(from), sqlscript::quoteIdent(to)), to);
    });
    // Dropping always asks: through Safe Mode when it's on, else for the name, since there's no undo.
    connect(databaseSheet_, &DatabaseSheet::dropRequested, this, [this](const QString& name) {
        const QString drop = QStringLiteral("DROP DATABASE %1").arg(sqlscript::quoteIdent(name));
        if (params_.profile.safeMode != rowan::SafeMode::Silent) {
            guardStatements({drop}, [this, drop] {
                databaseStatement_ = drop;
                session_->execute(databaseStatement_);
            });
            return;
        }
        confirm_->askTyped(tr("Drop %1?").arg(name),
                           tr("This deletes the database and everything in it, and can't be undone.\n\nType %1 to drop it.").arg(name),
                           name, {tr("Cancel"), tr("Drop")}, [this, name](int choice) {
            if (choice != 1) return;
            databaseStatement_ = QStringLiteral("DROP DATABASE %1").arg(sqlscript::quoteIdent(name));
            session_->execute(databaseStatement_);
        }, 1);
    });
    connect(review_, &CodePreview::showRowRequested, this, &Workspace::showFailedRow);

    connect(ts_->model, &TableGridModel::failed, this, [this](const QString& error) {
        pill_->setState(error.section(QLatin1Char('\n'), 0, 0), StatusPill::State::Bad);
    });
    // The sidebar's keys; each grid's come with it, in wireGridKeys.
    registry_->attach(Context::Sidebar, sidebarPanel_->view(WorkspaceSidebar::Items));
    registry_->attach(Context::Sidebar, sidebarPanel_->view(WorkspaceSidebar::Queries));
    registry_->attach(Context::Sidebar, sidebarPanel_->view(WorkspaceSidebar::History));


    updatePanels();
    updateChanges();
    updatePill();
    showMessage(QStringLiteral("table-2"), tr("Choose a table from the sidebar"));
    connectSession();
}

// The grid outlives pending_ (children go after members), so let go first.
// A table view's grid and filter bar, and its stack's own pages.
void Workspace::wireSurfaceTop(TableSurface* s) {
    SurfaceScope building(this, s);  // what runs now acts on s; what's connected runs with s current
    ts_->grid->setModel(ts_->model);
    auto* delegate = new GridDelegate(ts_->grid);
    ts_->grid->setItemDelegate(delegate);
    wireGridDelegate(s, delegate);
    GridDelegate::followCurrentRow(ts_->grid);
    GridDelegate::scrollSidewaysOnShift(ts_->grid->viewport(), ts_->grid->horizontalScrollBar());
    // More columns to the side: a fade says so. Rows need no hint.
    ts_->grid->setHorizontalHeader(new uikit::GridHeader(ts_->grid));
    uikit::EdgeFade::install(ts_->grid, uikit::Token::BgWindow, Qt::Horizontal);
    // A new data font changes how wide values are; columns the user sized stay put.
    connect(&uikit::Theme::instance(), &uikit::Theme::metricsChanged, this, on(s, [this] {
        ts_->needsFit = true;
        fitColumns();
    }));
    connect(&GridOptions::instance(), &GridOptions::changed, this, on(s, [this] {
        if (GridOptions::instance().defaultOrder() != defaultOrder_) {
            defaultOrder_ = GridOptions::instance().defaultOrder();
            if (!ts_->openTable.name.isEmpty() && ts_->model->sorts().isEmpty()) reloadTab();
        }
        ts_->needsFit = true;  // timestamps changed width; columns the user sized stay put
        fitColumns();
        ts_->grid->viewport()->update();
        keySettingChanged();
        // A new page size takes a fresh load; staged edits survive it.
        if (!ts_->openTable.name.isEmpty() && ts_->model->pageSize() != rowan::pageSize()) ts_->model->refresh();
    }));
    ts_->grid->setFrameShape(QFrame::NoFrame);
    ts_->grid->setShowGrid(false);
    ts_->grid->setWordWrap(false);
    // Space belongs to the row detail; Enter, F2 or typing edits.
    ts_->grid->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                           QAbstractItemView::AnyKeyPressed);
    ts_->grid->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ts_->grid, &QWidget::customContextMenuRequested, this, on(s, &Workspace::showGridMenu));
    ts_->model->setPending(&pending_);
    ts_->grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    ts_->grid->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    ts_->grid->verticalHeader()->hide();
    ts_->grid->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    uikit::styleGrid(ts_->grid);
    ts_->grid->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ts_->grid->horizontalHeader()->setDefaultSectionSize(kDefaultColumnWidth);
    ts_->grid->horizontalHeader()->setMinimumSectionSize(kMinColumnWidth);
    ts_->grid->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    ts_->grid->horizontalHeader()->setFont(uikit::font(FontRole::Ui));
    ts_->grid->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    ts_->grid->horizontalHeader()->setSortIndicatorClearable(true);
    ts_->grid->setSortingEnabled(true);

    // The filter bar: above the grid, shown with Ctrl+F or the Filters button.
    ts_->filterRow->hide();
    connect(ts_->filterBar, &FilterBar::applyRequested, this, on(s, &Workspace::applyFilter));
    connect(ts_->filterBar, &FilterBar::closeRequested, this, on(s, &Workspace::hideFilters));
    connect(ts_->filterBar, &FilterBar::sqlRequested, this, on(s, &Workspace::showFilterSql));
    connect(ts_->filterBar, &FilterBar::exportRequested, this, on(s, &Workspace::exportCurrent));

    ts_->stack->addWidget(ts_->message);
    ts_->readOnlyNotice->setProperty("role", "notice");  // a banner across the grid's top, not loose text
    ts_->readOnlyNotice->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s8);
    ts_->readOnlyNotice->setWordWrap(true);  // whole in a narrow pane
    ts_->readOnlyNotice->hide();
    auto* gridLayout = new QVBoxLayout(ts_->gridPage);
    gridLayout->setContentsMargins(0, 0, 0, 0);
    gridLayout->setSpacing(0);
    ts_->failureNotice->setProperty("role", "danger");
    ts_->failureNotice->setContentsMargins(metric::s12, metric::s4, metric::s12, metric::s4);
    ts_->failureNotice->setWordWrap(true);
    ts_->failureNotice->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ts_->failureNotice->hide();
    gridLayout->addWidget(ts_->filterRow);
    gridLayout->addWidget(ts_->readOnlyNotice);
    gridLayout->addWidget(ts_->failureNotice);
    gridLayout->addWidget(ts_->grid, 1);
    ts_->stack->addWidget(ts_->gridPage);
    ts_->stack->addWidget(ts_->structure);
}

// Its bar: Data or Structure, Add Row, paging, the count, Filters, Export.
void Workspace::wireSurfaceBar(TableSurface* s) {
    SurfaceScope building(this, s);  // what runs now acts on s; what's connected runs with s current
    ts_->emptyGrid->hide();

    // The table tab's bar: Data or Structure, Add Row, Filters, Export.
    // Data, then the structure's four pages.
    connect(ts_->tableBar, &TableBar::viewActivated, this, on(s, [this](int index) {
        if (index > 0) ts_->structure->setPage(StructureView::Page(index - 1));
        setTableMode(index > 0 ? ModeStructure : ModeData);
        updateAddButton();
    }));
    connect(ts_->tableBar->addRow(), &uikit::IconButton::clicked, this, on(s, &Workspace::addRow));
    connect(ts_->tableBar->previousPage(), &uikit::IconButton::clicked, this, on(s, &Workspace::previousPage));
    connect(ts_->tableBar->nextPage(), &uikit::IconButton::clicked, this, on(s, &Workspace::nextPage));
    connect(ts_->tableBar->pageSettings(), &uikit::IconButton::clicked, this, on(s, &Workspace::showPageSettings));
    connect(ts_->tableBar->count(), &QPushButton::clicked, this, on(s, [this] {
        if (ts_->counting) {
            cancelCount();
            return;
        }
        // An estimate offers Count from a menu; Count rows counts at once.
        QPushButton* button = ts_->tableBar->count();
        if (!button->text().startsWith(u'~')) {
            startCount(true);
            return;
        }
        auto* menu = new QMenu(button);
        menu->setObjectName(QStringLiteral("CountMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction(tr("Count"), this, [this] { startCount(true); });
        menu->popup(button->mapToGlobal(QPoint(0, -menu->sizeHint().height())));
    }));
    // A page asked for past what's loaded: scroll there once it lands.
    connect(ts_->model, &QAbstractItemModel::rowsInserted, this, on(s, [this] {
        if (ts_->pendingScroll < 0) return;
        if (ts_->pendingScroll < ts_->model->rowCount()) {
            const QModelIndex target = ts_->model->index(ts_->pendingScroll, qMax(0, ts_->grid->currentIndex().column()));
            ts_->pendingScroll = -1;
            ts_->grid->setCurrentIndex(target);
            ts_->grid->scrollTo(target, QAbstractItemView::PositionAtTop);
        } else if (ts_->model->canFetchMore({})) {
            ts_->model->fetchMore({});
        } else {
            ts_->pendingScroll = -1;
        }
    }));
    connect(ts_->tableBar->filters(), &uikit::IconButton::clicked, this, on(s, [this] {
        if (ts_->filterRow->isVisible()) hideFilters();
        else showFilter();
        updateFilterButton();  // a click toggles it; the filter decides
    }));
    connect(ts_->tableBar->exportButton(), &uikit::IconButton::clicked, this, on(s, [this] {
        if (isExporting()) {
            if (exportSession_) exportSession_->cancelExport();
            if (exportingTab_) exportingTab_->cancelExport();
        } else {
            exportCurrent();
        }
    }));
}

// Its pane's tabs: a table tab shows it, an editor tab its pane's editors.
void Workspace::wireSurfaceView(TableSurface* s) {
    SurfaceScope building(this, s);  // what runs now acts on s; what's connected runs with s current
    connect(ts_->view, &QueryView::pageActivated, this, on(s, &Workspace::activatePage));
    connect(ts_->view, &QueryView::pageActivated, this, &Workspace::sessionChanged);
    connect(ts_->view, &QueryView::pageClosed, this, &Workspace::sessionChanged);
    connect(ts_->view, &QueryView::editorActivated, this, on(s, &Workspace::enterQuery));
    connect(ts_->view, &QueryView::currentTitleChanged, this, on(s, [this] {
        if (ts_->mode == ModeQuery && ts_->view == activeView()) updatePill();
    }));
    // A table tab with staged edits asks before it goes, as leaving the workspace does.
    ts_->view->setPageGuard([this, s](const QStringList& keys, std::function<void(bool)> proceed) {
        if (!surfaces_.contains(s)) return;
        commitOpenEditor();
        QList<TableRef> tables;
        int count = 0;
        for (const QString& key : keys) {
            const auto it = s->pageTables.constFind(key);
            if (it == s->pageTables.constEnd()) continue;
            // Still open in another pane: its edits stay staged there.
            const bool shownElsewhere = std::any_of(surfaces_.cbegin(), surfaces_.cend(), [&](const TableSurface* other) {
                return other != s && std::find(other->pageTables.cbegin(), other->pageTables.cend(), *it) != other->pageTables.cend();
            });
            if (shownElsewhere) continue;
            if (const int changes = pending_.changeCount(*it)) {
                tables.append(*it);
                count += changes;
            }
        }
        if (count == 0) {
            proceed(true);
            return;
        }
        confirmUnsaved([this, tables, proceed] {
            for (const TableRef& table : tables) pending_.discard(table);
            for (TableSurface* each : std::as_const(surfaces_)) each->model->stagedChangedElsewhere();
            for (QueryView* view : allViews()) view->stagedChangedElsewhere();
            showStructureDrafts();
            updateChanges();
            proceed(true);
        }, [proceed] { proceed(false); }, count);
    });
    // Ctrl+Shift+T: a closed table, view or function tab, on what it showed.
    ts_->view->setPageReopener([this, s](const QString& key) {
        if (!surfaces_.contains(s) || !s->closedTables.contains(key)) return false;
        SurfaceScope scope(this, s);
        const TableRef table = s->closedTables.take(key);
        openTable(table, OpenHow::NewTab);
        return true;
    });
    connect(ts_->view, &QueryView::pageClosed, this, on(s, [this](const QString& key) {
        const TableRef closed = ts_->pageTables.take(key);
        if (!closed.name.isEmpty()) ts_->closedTables.insert(key, closed);
        // Only as many as Reopen Closed Tab keeps.
        const QStringList kept = ts_->view->closedPages();
        ts_->closedTables.removeIf([&](QHash<QString, TableRef>::iterator it) { return !kept.contains(it.key()); });
        ts_->pageModes.remove(key);
        ts_->kept.remove(key);
        ts_->viewStates.remove(key);
        // Its table was the one loaded and no other table took over: let it go.
        if (closed.name == ts_->currentTable && (ts_->openTable.name.isEmpty() || ts_->openTable == closed) &&
            ts_->view->currentPage().isEmpty()) {
            if (ts_->saveWidthsTimer->isActive()) saveWidths();
            ts_->model->abandon();
            ts_->model->clear();
            ts_->currentTable.clear();
            ts_->openTable = {};
            ts_->filterRow->hide();
        }
    }));
}

// The row detail follows its rows and its structure's picks.
void Workspace::wireSurfaceInspect(TableSurface* s) {
    SurfaceScope building(this, s);  // what runs now acts on s; what's connected runs with s current
    connect(ts_->grid->selectionModel(), &QItemSelectionModel::currentChanged, this, on(s, [this] { inspectTimer_->start(); }));
    connect(ts_->grid->selectionModel(), &QItemSelectionModel::selectionChanged, this, on(s, [this] { inspectTimer_->start(); }));  // more rows picked
    connect(ts_->model, &QAbstractItemModel::dataChanged, this, on(s, [this] { inspectTimer_->start(); }));
    connect(ts_->model, &QAbstractItemModel::modelReset, this, on(s, [this] { inspectTimer_->start(); }));
    connect(ts_->model, &TableGridModel::pageLoaded, this, on(s, [this] { inspectTimer_->start(); }));
    connect(ts_->structure, &StructureView::selectionChanged, this, on(s, [this] { inspectTimer_->start(); }));
    connect(ts_->structure, &StructureView::draftEdited, this, on(s, &Workspace::stageDraft));
    connect(ts_->structure, &StructureView::foreignKeyRequested, this, on(s, &Workspace::editForeignKey));
    connect(ts_->structure, &StructureView::inspectRequested, this, on(s, [this] { toggleInspector(); }));
    // Advanced… > Expression…: the default typed in full, as SQL.
    connect(ts_->structure, &StructureView::defaultExpressionRequested, this, on(s, [this](int row) {
        auto* model = qobject_cast<ColumnsModel*>(ts_->structure->columnsTable()->model());
        if (!model) return;
        const QModelIndex cell = model->index(row, ColumnsModel::Default);
        const QString column = model->index(row, ColumnsModel::Name).data().toString();
        QPointer<ColumnsModel> guard(model);
        prompt_->ask(tr("Default for %1").arg(column), tr("Any SQL expression, like now() + interval '1 day', or a function call."),
                     tr("Expression"), cell.data(Qt::EditRole).toString(), false, tr("Set"),
                     [guard, cell](bool accepted, const QString& text) {
            if (accepted && guard) guard->setData(cell, text.trimmed(), Qt::EditRole);
        }, true);
    }));
}

// Pinned columns, with the header menu's extras.
void Workspace::wireSurfacePins(TableSurface* s) {
    SurfaceScope building(this, s);  // what runs now acts on s; what's connected runs with s current
    ts_->pins = new PinnedColumns(ts_->grid);
    connect(ts_->pins, &PinnedColumns::pinnedChanged, this, on(s, &Workspace::savePins));
    wireGridKeys(s);
    ts_->pins->setHeaderMenuExtra(on(s, [this, s](QMenu* menu, int column) {
        menu->addSeparator();
        // Sorting from the header menu: by this column alone, or added to the others.
        const QString name = ts_->model->columns().value(column).name;
        const QList<rowan::SortKey> sorts = ts_->model->sorts();
        const bool sorted = std::any_of(sorts.cbegin(), sorts.cend(), [&](const rowan::SortKey& k) { return k.column == name; });
        menu->addAction(tr("Sort Ascending"), this, on(s, [this, name] { ts_->model->setSorts({{name, true}}); }));
        menu->addAction(tr("Sort Descending"), this, on(s, [this, name] { ts_->model->setSorts({{name, false}}); }));
        menu->addAction(tr("Remove Sort"), this, on(s, [this, name] {
            QList<rowan::SortKey> kept = ts_->model->sorts();
            kept.removeIf([&](const rowan::SortKey& k) { return k.column == name; });
            ts_->model->setSorts(kept);
        }))->setEnabled(sorted);
        QMenu* multiple = menu->addMenu(tr("Sort Multiple Columns"));
        multiple->setObjectName(QStringLiteral("SortMultipleMenu"));
        for (const auto& [label, ascending] : {std::pair{tr("Ascending"), true}, std::pair{tr("Descending"), false}})
            multiple->addAction(label, this, on(s, [this, name, ascending] {
                QList<rowan::SortKey> next = ts_->model->sorts();
                next.removeIf([&](const rowan::SortKey& k) { return k.column == name; });
                next.append({name, ascending});  // last, so the earlier ones still lead
                ts_->model->setSorts(next);
            }));
        multiple->addSeparator();
        multiple->addAction(tr("Edit…"), this, on(s, &Workspace::showSortSheet));
        menu->addSeparator();
        menu->addAction(tr("Filter With Column"), this, on(s, [this, column] { filterWithColumn(column); }));
        menu->addSeparator();
        menu->addAction(tr("Copy Column Name"), this, on(s, [this, column] {
            QGuiApplication::clipboard()->setText(ts_->model->columns().value(column).name);
        }));
        menu->addAction(tr("Copy All Column Values"), this, on(s, [this, column] { copyColumnValues(column); }))
            ->setEnabled(!isCopyingColumn());
        menu->addSeparator();
        menu->addAction(tr("Size All Columns to Fit"), this, on(s, &Workspace::fitColumnsToView));
        QAction* hide = menu->addAction(tr("Hide This Column"), this, on(s, [this, column] { setColumnShown(column, false); }));
        int shown = 0;
        for (int c = 0; c < ts_->model->columnCount(); ++c) shown += isColumnShown(c) ? 1 : 0;
        hide->setEnabled(shown > 1);  // the last one stays
        QAction* all = menu->addAction(tr("Show All Columns"), this, on(s, &Workspace::showAllColumns));
        all->setEnabled(shown < ts_->model->columnCount());
    }));
}

// A grid delegate's clicks: a foreign key's arrow, middle-click Quick Look, Alt+click Set Value.
void Workspace::wireGridDelegate(TableSurface* s, GridDelegate* delegate) {
    connect(delegate, &GridDelegate::foreignKeyClicked, this, on(s, &Workspace::followForeignKey));
    connect(delegate, &GridDelegate::quickLookRequested, this, on(s, &Workspace::quickLook));
    connect(delegate, &GridDelegate::setValueRequested, this, on(s, [this](const QModelIndex& index) {
        if (!ts_->grid->selectionModel()->isSelected(index)) ts_->grid->setCurrentIndex(index);
        showSetValueMenu(index, QCursor::pos());
    }));
}

// Every grid surface's keys, the own pane's and each split pane's, in both its scrolling
// part and its pinned columns: the registry's grid actions (Delete, copy, paste, Space,
// rebindable in the Keymap), the keys gridKey answers, and the delegate's clicks.
void Workspace::wireGridKeys(TableSurface* s) {
    // The pinned view is the grid's child, so the grid's shortcuts reach it as well;
    // attaching it too would make every key ambiguous there.
    registry_->attach(Context::Grid, s->grid);
    QTableView* pinned = s->pins->view();
    pinned->installEventFilter(this);  // Return, Tab, Esc and Ctrl+Up/Down: see gridKey
    if (auto* delegate = qobject_cast<GridDelegate*>(pinned->itemDelegate())) wireGridDelegate(s, delegate);
    GridDelegate::scrollSidewaysOnShift(pinned->viewport(), s->grid->horizontalScrollBar());
}

// Column widths, and what follows a page landing.
void Workspace::wireSurfaceModel(TableSurface* s) {
    SurfaceScope building(this, s);  // what runs now acts on s; what's connected runs with s current
    ts_->saveWidthsTimer->setSingleShot(true);
    ts_->saveWidthsTimer->setInterval(kSaveWidthsMs);
    connect(ts_->saveWidthsTimer, &QTimer::timeout, this, on(s, &Workspace::saveWidths));
    connect(ts_->grid->horizontalHeader(), &QHeaderView::sectionResized, this, on(s, &Workspace::onSectionResized));
    // Every sort and filter resets the model, and the header forgets its sizes.
    connect(ts_->model, &QAbstractItemModel::modelReset, this, on(s, &Workspace::applyWidths));
    connect(ts_->model, &TableGridModel::pageLoaded, this, on(s, [this] {
        if (ts_->needsFit) fitColumns();
        else widenColumnsToPage();
    }));
    connect(ts_->model, &TableGridModel::pageLoaded, this, on(s, &Workspace::updateStatus));
    connect(ts_->model, &TableGridModel::pageLoaded, this, on(s, &Workspace::revealFailedRow));
    connect(ts_->model, &TableGridModel::pageLoaded, this, on(s, &Workspace::updateEmptyGrid));
    connect(ts_->model, &TableGridModel::pageLoaded, this, on(s, &Workspace::restoreViewState));
    connect(ts_->model, &QAbstractItemModel::modelReset, this, on(s, [this] { ts_->emptyGrid->hide(); }));
    connect(ts_->model, &QAbstractItemModel::rowsInserted, this, on(s, &Workspace::updateEmptyGrid));
    connect(ts_->model, &QAbstractItemModel::rowsRemoved, this, on(s, &Workspace::updateEmptyGrid));
    connect(ts_->model, &TableGridModel::placeRestored, this, on(s, [this](int row) {
        ts_->grid->doItemsLayout();  // the rows just arrived; the scroll range must know them
        ts_->grid->scrollTo(ts_->model->index(row, 0), QAbstractItemView::PositionAtTop);
    }));
    connect(ts_->model, &TableGridModel::changesChanged, this, on(s, &Workspace::updateChanges));
    connect(ts_->grid->verticalScrollBar(), &QScrollBar::valueChanged, this, on(s, [this] { updateRowRange(); }));
    // Taller or shorter, more or fewer rows show.
    connect(ts_->grid->verticalScrollBar(), &QScrollBar::rangeChanged, this, on(s, [this] { updateRowRange(); }));

    // A sort or filter empties the grid until its first page lands: past a moment, a
    // spinner says it's coming rather than leaving it blank.
    ts_->loading = new uikit::Spinner(ts_->grid->viewport());
    ts_->loading->setObjectName(QStringLiteral("GridLoading"));
    ts_->loading->setAccessibleName(tr("Loading rows"));
    ts_->loading->hide();
    connect(ts_->model, &QAbstractItemModel::modelReset, ts_->loading, [s] {
        QTimer::singleShot(kLoadingDelayMs, s->loading, [loading = s->loading, model = QPointer<TableGridModel>(s->model)] {
            if (!model || !model->isLoading()) return;
            QRect box(QPoint(), loading->sizeHint());
            box.moveCenter(loading->parentWidget()->rect().center());
            loading->setGeometry(box);
            loading->show();
            loading->raise();
        });
    });
    connect(ts_->model, &TableGridModel::pageLoaded, ts_->loading, &QWidget::hide);
    connect(ts_->model, &TableGridModel::failed, ts_->loading, &QWidget::hide);
}

QList<Workspace*>& Workspace::openWorkspaces() {
    static QList<Workspace*> open;
    return open;
}

Workspace::~Workspace() {
    openWorkspaces().removeAll(this);
    for (TableSurface* surface : std::as_const(surfaces_)) surface->model->setPending(nullptr);
}

QString Workspace::title() const { return params_.profile.name; }

void Workspace::setLost(bool lost) {
    if (lost_ == lost) return;
    lost_ = lost;
    emit lostChanged();
}

// A workspace behind another would raise its sheet over the one in view; it waits.
void Workspace::askInFront(std::function<void()> ask) {
    if (!active_) {
        askWhenFront_.append(std::move(ask));
        return;
    }
    ask();
    if (confirm_->isOpen()) frontAsk_ = std::move(ask);
}

// Behind another workspace, its host key question waits; an answer about the same
// key, given in front, settles it now: Trust connects, Cancel leaves it refused.
void Workspace::followHostKeyAnswer() {
    if (active_ || !hostKeyAsk_ || !hostkey::follows(hostKeyError_, hostKeyAsOf_)) return;
    hostKeyAsk_ = 0;  // the question waiting in askWhenFront_ won't ask now
    hostkey::askToTrust(confirm_, hostKeyError_, [this] { reconnect(); }, {}, hostKeyAsOf_);
}

void Workspace::setActive(bool active) {
    active_ = active;
    for (QWidget* group : {leadingGroup_, trailingGroup_})
        if (group) group->setVisible(active);
    if (active) {
        host_->titleBar()->setCenterWidget(pill_);
        pill_->setVisible(statusShown_);  // Status can be taken out of the toolbar
        host_->titleBar()->setAppMenu(appMenu_);
        const auto* shared = host_->findChild<SettingsSurface*>(QString(), Qt::FindDirectChildrenOnly);
        host_->titleBar()->setQuiet(shared && shared->isOpen());
        fitToolbar();
        QTimer::singleShot(0, this, &Workspace::fitWindowToPanes);  // once it's laid out in the window
        tagStrip_->setTag(uikit::Theme::instance().tagColor(params_.profile.color), params_.profile.label);
        placeTagStrip();
        if (tabChainTimer_) tabChainTimer_->start();
        // What it had to ask while behind another workspace, now that it's the one showing.
        if (!askWhenFront_.isEmpty())
            QTimer::singleShot(0, this, [this] {
                if (!active_) return;
                const QList<std::function<void()>> asks = std::exchange(askWhenFront_, {});
                for (const auto& ask : asks) askInFront(ask);
            });
    } else {
        pill_->hide();
        tagStrip_->hide();
        if (palette_->isOpen()) palette_->close();
        // Its question is about this workspace, so it doesn't stay over the next one:
        // put away, and asked again once this one is back in front.
        if (confirm_ && confirm_->isOpen()) {
            if (auto again = std::exchange(frontAsk_, nullptr)) askWhenFront_.prepend(std::move(again));
            confirm_->dismiss();
        }
    }
}

QJsonObject Workspace::sessionState() const {
    QJsonArray pages;
    for (const TableSurface* surface : surfaces_) {
        const QueryView* view = surface->view;
        for (const QString& key : view->pages()) {
            if (!surface->pageTables.contains(key)) {
                // The board, a diagram or an overview, by its key; an empty tab holds nothing to keep.
                if (!key.startsWith(kMetricsPage) && !key.startsWith(kDiagramPrefix) && !key.startsWith(kOverviewPrefix)) continue;
                QJsonObject page{{"page", key}};
                if (view != query_) {
                    page["pane"] = view->pane();
                    page["front"] = key == view->currentPage();
                }
                pages.append(page);
                continue;
            }
            const TableRef table = surface->pageTables.value(key);
            // The front tab's sort is live in the model; the others', in their saved state.
            QList<rowan::SortKey> sorts = surface->viewStates.value(key).sorts;
            const bool front = key == view->currentPage();
            if (front && table == surface->openTable) sorts = surface->model->sorts();
            QJsonArray sortJson;
            for (const rowan::SortKey& s : sorts) sortJson.append(QJsonObject{{"column", s.column}, {"ascending", s.ascending}});
            QJsonObject page{{"schema", table.schema},
                             {"name", table.name},
                             {"mode", surface->pageModes.value(key, ModeData) == ModeStructure ? "structure" : "data"},
                             {"sorts", sortJson}};
            if (view != query_) {  // a split pane's, by its number; the own pane's have none
                page["pane"] = view->pane();
                page["front"] = front;
            }
            pages.append(page);
        }
    }
    // Each split pane's order, editor tabs among the rest, and the tab in front.
    QJsonArray panes;
    for (const QueryView* pane : panes_)
        panes.append(QJsonObject{{"pane", pane->pane()},
                                 {"order", QJsonArray::fromStringList(pane->tabOrder())},
                                 {"current", frontTabOf(pane)}});
    // Still waiting on their panes: kept as they came, so a save meanwhile doesn't lose them.
    for (const QJsonValue& page : waitingPages_) pages.append(page);
    if (!waitingPanes_.isEmpty()) panes = waitingPanes_;
    return {{"profile", params_.profile.id},
            {"name", params_.profile.name},
            {"database", params_.profile.database},
            {"pages", pages},
            {"order", QJsonArray::fromStringList(query_->tabOrder())},
            {"panes", panes},
            {"current", frontTab()}};
}

// The tab in front, to come back to: a page's key, or an editor tab's by its id.
QString Workspace::frontTabOf(const QueryView* view) const {
    if (const QString page = view->currentPage(); !page.isEmpty()) return page;
    if (const QueryTab* tab = view->currentTab()) return kQueryTabPrefix + tab->record().id;
    return {};
}

// Back as they were: each kept, in its pane, on Data or Structure, with the one in front last.
void Workspace::restorePages(const QJsonArray& pages, const QString& current, const QStringList& order,
                             const QJsonArray& panes) {
    // A split pane's tabs go in once the panes are back, as the app restores them: the
    // panes come after the own pane's editor tabs, which load after this.
    QJsonArray own;
    for (const QJsonValue& value : pages) {
        if (value.toObject().contains("pane")) waitingPages_.append(value);
        else own.append(value);
    }
    if (!panes.isEmpty()) waitingPanes_ = panes;
    if (!waitingPages_.isEmpty() || !waitingPanes_.isEmpty()) {
        if (panesReady_) restorePanePages();
        else whenPanesReady_.append([this] { restorePanePages(); });
    }
    QList<std::pair<TableSurface*, TableRef>> fronts;
    QList<std::pair<TableSurface*, QString>> otherFronts;
    const auto surfaceOf = [this](const QJsonObject&) { return mainSurface(); };
    for (const QJsonValue& value : own) {
        const QJsonObject page = value.toObject();
        if (const QString key = page["page"].toString(); !key.isEmpty()) {
            SurfaceScope scope(this, surfaceOf(page));
            if (openOtherPage(key, false) && page["front"].toBool()) otherFronts.append({ts_, key});
            continue;
        }
        const TableRef table{page["schema"].toString(), page["name"].toString()};
        if (table.name.isEmpty()) continue;
        SurfaceScope scope(this, surfaceOf(page));
        if (const QJsonArray sorts = page["sorts"].toArray(); !sorts.isEmpty()) {
            ViewState state;
            for (const QJsonValue& s : sorts)
                state.sorts.append({s["column"].toString(), s["ascending"].toBool(true)});
            ts_->viewStates.insert(pageKey(table), state);
        }
        ts_->nextMode = page["mode"].toString() == u"structure" ? ModeStructure : ModeData;
        // Each goes in behind; only the ones in front load, so many tabs don't queue many loads.
        restoringPages_ = true;
        openTable(table, OpenHow::Keep);
        restoringPages_ = false;
        if (page["front"].toBool()) fronts.append({ts_, table});
    }
    for (const auto& [surface, table] : std::as_const(fronts)) {
        SurfaceScope scope(this, surface);
        openTable(table);
    }
    for (const auto& [surface, key] : std::as_const(otherFronts)) {
        SurfaceScope scope(this, surface);
        openOtherPage(key, true);
    }
    SurfaceScope scope(this, mainSurface());
    // Editor tabs come back on their own time: the strip takes its old order once they're in.
    if (!order.isEmpty()) {
        const auto arrange = [this, order] { query_->arrangeTabs(order); };
        if (query_->isRestored()) arrange();
        else connect(query_, &QueryView::restored, this, arrange, Qt::SingleShotConnection);
    }
    if (const auto it = ts_->pageTables.constFind(current); it != ts_->pageTables.constEnd()) {
        openTable(*it);
        return;
    }
    // Whatever the bar shows when the tab left isn't there: that one loads, the rest
    // still wait for a click.
    const auto loadShown = [this] {
        SurfaceScope scope(this, mainSurface());
        const QString shown = ts_->view->currentPage();
        if (const auto it = ts_->pageTables.constFind(shown); it != ts_->pageTables.constEnd()) {
            if (ts_->openTable != *it) openTable(*it);
        } else if (!shown.isEmpty()) {
            openOtherPage(shown, true);  // the bar shows it but nothing drew it yet
        }
    };
    if (openOtherPage(current, true)) return;
    if (current.startsWith(kQueryTabPrefix)) {
        // Editor tabs come back from the local store on their own time; pick it once they're in.
        const QString id = current.mid(kQueryTabPrefix.size());
        const auto pick = [this, id, loadShown] {
            for (QueryTab* tab : query_->queryTabs())
                if (tab->record().id == id) {
                    query_->selectTab(query_->indexOfTab(tab));
                    return;
                }
            loadShown();  // closed elsewhere since
        };
        if (query_->isRestored()) pick();
        else connect(query_, &QueryView::restored, this, pick, Qt::SingleShotConnection);
        return;
    }
    loadShown();
}

void Workspace::flush() {
    for (TableSurface* surface : std::as_const(surfaces_)) {
        SurfaceScope scope(this, surface);
        if (ts_->saveWidthsTimer->isActive()) saveWidths();
    }
    for (QueryView* view : allViews()) view->autosaveNow();
    rowan::LocalStore::instance().flush();
}

// What's live decides which action a shared key reaches.
bool Workspace::liveContext(int context) const {
    const QWidget* focus = QApplication::focusWidget();
    switch (Context(context)) {
    case Context::Window: return true;
    case Context::TableTab: return !ts_->view->currentPage().isEmpty();
    case Context::QueryTab: return activeView()->currentTab() != nullptr;
    case Context::Grid: return inside(focus, ts_->gridPage);
    case Context::Editor: {
        if (!qobject_cast<const SqlEditor*>(focus)) return false;
        if (inside(focus, query_)) return true;
        for (QueryView* pane : panes_)
            if (inside(focus, pane)) return true;
        return false;
    }
    case Context::Sidebar: return inside(focus, sidebarPanel_);
    case Context::Filters: return inside(focus, ts_->filterBar);
    }
    return false;
}

void Workspace::buildActions() {
    const auto add = [this](const QString& id, const QString& title, const QString& area,
                            QList<QKeySequence> keys, std::function<void()> run,
                            Context context = Context::Window) {
        ActionRegistry::Spec spec;
        spec.id = id;
        spec.title = title;
        spec.area = area;
        spec.keys = std::move(keys);
        spec.run = std::move(run);
        spec.context = context;
        return registry_->add(spec);
    };
    const QString general = tr("General"), file = tr("File"), edit = tr("Edit"), view = tr("View"),
                  connection = tr("Connection"), navigate = tr("Navigate"), tools = tr("Tools");
    using K = QKeySequence;

    add(QStringLiteral("app.settings"), tr("Settings…"), general, {K(QStringLiteral("Ctrl+,"))},
        [this] { settings()->slideOpen(); });
    add(QStringLiteral("app.quit"), tr("Quit Rowan"), general, {K(Qt::CTRL | Qt::Key_Q)}, [this] { emit quitRequested(); });
    add(QStringLiteral("file.newWindow"), tr("New Workspace"), tr("File"), {K(Qt::CTRL | Qt::Key_N)},
        [this] { emit newWindowRequested(); });

    add(QStringLiteral("file.export"), tr("Export Tables…"), file, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_E)},
        [this] { exportCurrent(); });
    // File > Import > From CSV…, From JSON… and From SQL Dump….
    for (const auto& [id, title, kind] : {std::tuple{QStringLiteral("file.importCsv"), tr("From CSV…"), rowan::import::Kind::Csv},
                                          std::tuple{QStringLiteral("file.importJson"), tr("From JSON…"), rowan::import::Kind::Json},
                                          std::tuple{QStringLiteral("file.importSql"), tr("From SQL Dump…"), rowan::import::Kind::Sql}})
        add(id, title, file, {}, [this, kind] { showImport(kind); })->setProperty("submenu", tr("Import"));
    // File > Backup… and Restore…, starting on this connection and database.
    add(QStringLiteral("file.backup"), tr("Backup…"), file, {}, [this] {
        BackupWindow::open(BackupWindow::Mode::Backup, factory_, params_.profile.id, params_.profile.database);
    });
    add(QStringLiteral("file.restore"), tr("Restore…"), file, {}, [this] {
        BackupWindow::open(BackupWindow::Mode::Restore, factory_, params_.profile.id, params_.profile.database);
    });
    add(QStringLiteral("file.closeTab"), tr("Close Tab"), file, {K(Qt::CTRL | Qt::Key_W)},
        [this] { activeView()->closeCurrentTab(); });

    add(QStringLiteral("edit.undo"), tr("Undo"), edit, K::keyBindings(K::Undo), [this] { undoChange(); });
    add(QStringLiteral("edit.redo"), tr("Redo"), edit, K::keyBindings(K::Redo), [this] { redoChange(); });
    add(QStringLiteral("edit.commit"), tr("Commit Changes"), edit, {K(Qt::CTRL | Qt::Key_S)}, [this] { commitNow(); });
    add(QStringLiteral("edit.preview"), tr("Preview"), edit, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_P)},
        [this] { openReview(); });
    add(QStringLiteral("edit.discard"), tr("Discard"), edit, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_Delete)},
        [this] { discardChanges(); });
    add(QStringLiteral("edit.addRow"), tr("Add Row"), edit, {K(Qt::CTRL | Qt::Key_I)}, [this] { addRow(); },
        Context::TableTab);
    QAction* format = add(QStringLiteral("edit.formatSql"), tr("Beautify SQL"), edit, {K(Qt::CTRL | Qt::Key_I)}, [this] {
        if (QueryTab* tab = activeView()->currentTab()) tab->editor()->formatSql();
    }, Context::QueryTab);
    add(QStringLiteral("edit.uglifySql"), tr("Uglify SQL"), edit, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_I)}, [this] {
        if (QueryTab* tab = activeView()->currentTab()) tab->editor()->uglifySql();
    }, Context::QueryTab);
    format->setObjectName(QStringLiteral("FormatSql"));
    // The SQL in view: a table's DDL in Structure, the last run's statement in an editor.
    add(QStringLiteral("edit.copySql"), tr("Copy SQL"), edit, {}, [this] {
        if (ts_->mode == ModeStructure) ts_->structure->copyDdl();
        else if (ts_->mode == ModeQuery) inspector_->copyCode();
    });

    add(QStringLiteral("view.leftSidebar"), tr("Toggle Left Sidebar"), view, {K(Qt::CTRL | Qt::Key_0)},
        [this] { toggleLeftSidebar(); });
    add(QStringLiteral("view.customizeToolbar"), tr("Customize Toolbar…"), view, {}, [this] { showCustomizeToolbar(); });
    ActionRegistry::Spec detail;
    detail.id = QStringLiteral("view.rightSidebar");
    detail.title = tr("Toggle Right Sidebar");
    detail.area = view;
    detail.keys = {K(Qt::Key_Space)};
    detail.context = Context::Grid;
    detail.scoped = true;
    detail.run = [this] { toggleInspector(); };
    registry_->add(detail);
    add(QStringLiteral("view.console"), tr("Toggle Console Log"), view, {K(Qt::CTRL | Qt::ALT | Qt::Key_C)},
        [this] { toggleConsole(); });
    add(QStringLiteral("view.data"), tr("Show Table Data"), view, {K(Qt::CTRL | Qt::ALT | Qt::Key_BracketLeft)},
        [this] { showData(); }, Context::TableTab);
    add(QStringLiteral("view.structure"), tr("Show Table Structure"), view, {K(Qt::CTRL | Qt::ALT | Qt::Key_BracketRight)},
        [this] { showStructure(); }, Context::TableTab);
    add(QStringLiteral("view.filter"), tr("Filter Rows"), view, K::keyBindings(K::Find), [this] { showFilter(); },
        Context::TableTab);
    add(QStringLiteral("grid.quickLook"), tr("Quick Look Editor"), view, {K(Qt::CTRL | Qt::Key_Return), K(Qt::CTRL | Qt::Key_Enter)},
        [this] { quickLook(ts_->grid->currentIndex()); }, Context::Grid);
    add(QStringLiteral("edit.duplicateRows"), tr("Duplicate Rows"), edit, {K(Qt::CTRL | Qt::Key_D)},
        [this] { duplicateRows(); }, Context::Grid);
    add(QStringLiteral("edit.setValue"), tr("Set Value…"), edit, {K(Qt::ALT | Qt::Key_Return), K(Qt::ALT | Qt::Key_Enter)},
        [this] {
            const QModelIndex index = ts_->grid->currentIndex();
            if (!index.isValid()) return;
            const QRect cell = ts_->grid->visualRect(index);
            showSetValueMenu(index, ts_->grid->viewport()->mapToGlobal(cell.bottomLeft()));
        },
        Context::Grid);
    add(QStringLiteral("grid.nextPage"), tr("Next Page"), view, {K(Qt::CTRL | Qt::Key_Right)}, [this] { nextPage(); },
        Context::Grid);
    add(QStringLiteral("grid.previousPage"), tr("Previous Page"), view, {K(Qt::CTRL | Qt::Key_Left)},
        [this] { previousPage(); }, Context::Grid);
    add(QStringLiteral("grid.columns"), tr("Columns…"), view, {K(Qt::CTRL | Qt::ALT | Qt::Key_F)},
        [this] { showColumnFilter(); }, Context::TableTab);
    add(QStringLiteral("grid.sortColumns"), tr("Sort Multiple Columns…"), view, {K(Qt::CTRL | Qt::ALT | Qt::Key_S)},
        [this] { showSortSheet(); },
        Context::TableTab);
    add(QStringLiteral("grid.pageSettings"), tr("Limit and Offset…"), view, {K(Qt::CTRL | Qt::Key_G)},
        [this] { showPageSettings(); }, Context::Grid);
    const QString filters = tr("Filters");
    add(QStringLiteral("filter.add"), tr("Add Filter"), filters, {K(Qt::CTRL | Qt::Key_I)},
        [this] { ts_->filterBar->addCondition(); }, Context::Filters);
    add(QStringLiteral("filter.remove"), tr("Remove Filter"), filters, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_I)},
        [this] { ts_->filterBar->removeCondition(ts_->filterBar->currentRow()); }, Context::Filters);
    add(QStringLiteral("filter.toggle"), tr("Check or Uncheck Filter"), filters, {K(Qt::CTRL | Qt::Key_B)},
        [this] { ts_->filterBar->toggleCondition(ts_->filterBar->currentRow()); }, Context::Filters);
    add(QStringLiteral("filter.applyAll"), tr("Apply All Filters"), filters,
        {K(Qt::CTRL | Qt::Key_Return), K(Qt::CTRL | Qt::Key_Enter)}, [this] { ts_->filterBar->applyAll(); }, Context::Filters);

    add(QStringLiteral("conn.openConnection"), tr("Open a Connection…"), connection,
        {K(Qt::CTRL | Qt::SHIFT | Qt::Key_K)}, [this] { emit connectionsRequested(); });
    add(QStringLiteral("conn.openDatabase"), tr("Open a Database…"), connection, {K(Qt::CTRL | Qt::Key_K)},
        [this] { showDatabaseMenu(); });
    ActionRegistry::Spec run;
    run.id = QStringLiteral("conn.runCurrent");
    run.title = tr("Run Current Query");
    run.area = connection;
    run.keys = {K(Qt::CTRL | Qt::Key_Return)};
    run.context = Context::QueryTab;
    run.passive = true;  // the editor takes the key itself
    run.run = [this] {
        showQuery();
        if (QueryTab* tab = activeView()->currentTab()) tab->run();
    };
    registry_->add(run);
    run.id = QStringLiteral("conn.runAll");
    run.title = tr("Run All Queries");
    run.keys = {K(Qt::CTRL | Qt::SHIFT | Qt::Key_Return)};
    run.run = [this] {
        showQuery();
        if (QueryTab* tab = activeView()->currentTab()) tab->runAll();
    };
    registry_->add(run);
    // Ctrl+Enter anywhere no editor or grid takes it: a new SQL editor.
    add(QStringLiteral("nav.newSqlFromEnter"), tr("New SQL Editor (Ctrl+Enter)"), navigate,
        {K(Qt::CTRL | Qt::Key_Return), K(Qt::CTRL | Qt::Key_Enter)}, [this] {
            // Inside an editor tab the key is the tab's own (run, or a grid's Quick Look).
            for (QWidget* w = QApplication::focusWidget(); w; w = w->parentWidget())
                if (qobject_cast<QueryTab*>(w)) return;
            activeView()->newTab();
            if (QueryTab* tab = activeView()->currentTab()) tab->editor()->setFocus();
        });
    // The editor's own: carets, comments, case, size, and find in the query tab.
    const QString editorArea = tr("Editor");
    const auto onEditor = [this](void (SqlEditor::*method)()) {
        return [this, method] {
            if (QueryTab* tab = activeView()->currentTab()) (tab->editor()->*method)();
        };
    };
    add(QStringLiteral("editor.nextOccurrence"), tr("Select Word"), editorArea, {K(Qt::CTRL | Qt::Key_D)},
        onEditor(&SqlEditor::selectNextOccurrence), Context::Editor);
    add(QStringLiteral("editor.allOccurrences"), tr("Select All Words"), editorArea, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_L)},
        onEditor(&SqlEditor::selectAllOccurrences), Context::Editor);
    add(QStringLiteral("editor.caretAbove"), tr("Add Caret Above"), editorArea, {K(Qt::CTRL | Qt::ALT | Qt::Key_Up)},
        onEditor(&SqlEditor::addCaretAbove), Context::Editor);
    add(QStringLiteral("editor.caretBelow"), tr("Add Caret Below"), editorArea, {K(Qt::CTRL | Qt::ALT | Qt::Key_Down)},
        onEditor(&SqlEditor::addCaretBelow), Context::Editor);
    add(QStringLiteral("editor.lineComment"), tr("Toggle Line Comment"), editorArea, {K(Qt::CTRL | Qt::Key_Slash)},
        onEditor(&SqlEditor::toggleLineComment), Context::Editor);
    add(QStringLiteral("editor.blockComment"), tr("Toggle Block Comment"), editorArea, {K(Qt::CTRL | Qt::ALT | Qt::Key_Slash)},
        onEditor(&SqlEditor::toggleBlockComment), Context::Editor);
    add(QStringLiteral("editor.zoomIn"), tr("Increase Font Size"), editorArea,
        {K(Qt::CTRL | Qt::Key_Equal), K(Qt::CTRL | Qt::Key_Plus)}, onEditor(&SqlEditor::zoomIn), Context::Editor);
    add(QStringLiteral("editor.zoomOut"), tr("Decrease Font Size"), editorArea, {K(Qt::CTRL | Qt::Key_Minus)},
        onEditor(&SqlEditor::zoomOut), Context::Editor);
    for (const auto& [id, title, to] : {std::tuple{"editor.upper", QT_TR_NOOP("Make Upper Case"), SqlEditor::Case::Upper},
                                         std::tuple{"editor.lower", QT_TR_NOOP("Make Lower Case"), SqlEditor::Case::Lower},
                                         std::tuple{"editor.capitalize", QT_TR_NOOP("Capitalize"), SqlEditor::Case::Capitalize}})
        add(QString::fromLatin1(id), tr(title), editorArea, {}, [this, to] {  // no default key; rebindable in the Keymap
            if (QueryTab* tab = activeView()->currentTab()) tab->editor()->transformCase(to);
        }, Context::Editor);
    const auto onFind = [this](auto method) {
        return [this, method] {
            if (QueryTab* tab = activeView()->currentTab()) (tab->findBar()->*method)();
        };
    };
    add(QStringLiteral("editor.find"), tr("Find…"), editorArea, {K(Qt::CTRL | Qt::Key_F)}, [this] {
        if (QueryTab* tab = activeView()->currentTab()) tab->findBar()->openFind();
    }, Context::QueryTab);
    add(QStringLiteral("editor.replace"), tr("Find and Replace…"), editorArea, {K(Qt::CTRL | Qt::Key_H)}, [this] {
        if (QueryTab* tab = activeView()->currentTab()) tab->findBar()->openReplace();
    }, Context::QueryTab);
    add(QStringLiteral("editor.findNext"), tr("Find Next"), editorArea, {K(Qt::Key_F3), K(Qt::CTRL | Qt::Key_G)},
        onFind(&FindBar::findNext), Context::QueryTab);
    add(QStringLiteral("editor.findPrevious"), tr("Find Previous"), editorArea, {K(Qt::SHIFT | Qt::Key_F3), K(Qt::CTRL | Qt::SHIFT | Qt::Key_G)},
        onFind(&FindBar::findPrevious), Context::QueryTab);
    add(QStringLiteral("nav.splitRight"), tr("Split Pane Right"), navigate, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_D)},
        [this] { splitPane(Qt::Horizontal); });
    add(QStringLiteral("nav.splitDown"), tr("Split Pane Down"), navigate, {},  // no default key
        [this] { splitPane(Qt::Vertical); });
    add(QStringLiteral("nav.closePane"), tr("Close Pane"), navigate, {}, [this] {
        if (activePane_) closePane(activePane_);
    });
    add(QStringLiteral("nav.nextPane"), tr("Select Next Pane"), navigate, {K(Qt::CTRL | Qt::ALT | Qt::Key_BracketRight)},
        [this] { focusPane(1); }, Context::Editor);
    add(QStringLiteral("nav.previousPane"), tr("Select Previous Pane"), navigate, {K(Qt::CTRL | Qt::ALT | Qt::Key_BracketLeft)},
        [this] { focusPane(-1); }, Context::Editor);
    add(QStringLiteral("panel.results"), tr("Toggle Query Results Pane"), view, {K(Qt::CTRL | Qt::Key_QuoteLeft)}, [] {
        EditorOptions::instance().setResultsShown(!EditorOptions::instance().resultsShown());
    }, Context::QueryTab);
    // Ctrl+.: the process list, the front editor's running query picked.
    add(QStringLiteral("tools.processList"), tr("Process List"), tools, {K(Qt::CTRL | Qt::Key_Period)}, [this] {
        QueryTab* tab = activeView()->currentTab();
        showProcessList(tab && tab->isRunning() ? tab->backendPid() : 0);
    });
    // No default key; Customize Toolbar can add its User item.
    add(QStringLiteral("tools.users"), tr("User Management…"), tools, {}, [this] { showUserManagement(); });
    add(QStringLiteral("tools.searchDatabase"), tr("Search in Database…"), tools, {}, [this] { showDatabaseSearch(); });
    add(QStringLiteral("tools.diagram"), tr("Show Diagram"), tools, {}, [this] { showDiagram(); });
    add(QStringLiteral("tools.metrics"), tr("Show Metrics Board"), tools, {}, [this] { showMetricsBoard(); });
    add(QStringLiteral("tools.cancelQueries"), tr("Cancel Running Queries"), tools, {}, [this] {
        QueryTab* tab = activeView()->currentTab();
        showProcessList(tab && tab->isRunning() ? tab->backendPid() : 0);
    });
    add(QStringLiteral("conn.reload"), tr("Reload Workspace"), connection, {K(Qt::CTRL | Qt::Key_R)},
        [this] { reloadWorkspace(); });
    add(QStringLiteral("conn.reloadTab"), tr("Reload Current Tab"), connection, {K(Qt::CTRL | Qt::ALT | Qt::Key_R)},
        [this] { reloadTab(); });
    add(QStringLiteral("conn.reconnect"), tr("Reconnect"), connection, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_R)},
        [this] { reconnect(); });
    add(QStringLiteral("conn.disconnect"), tr("Disconnect"), connection, {K(Qt::CTRL | Qt::ALT | Qt::Key_Period)},
        [this] { emit disconnectRequested(); });
    add(QStringLiteral("conn.new"), tr("New…"), connection, {}, [this] { emit connectionFormRequested({}); });
    add(QStringLiteral("conn.edit"), tr("Edit…"), connection, {}, [this] { emit connectionFormRequested(params_.profile.id); });

    // F11, the Windows key for View > Enter Full Screen.
    QAction* fullScreen = add(QStringLiteral("view.fullScreen"), tr("Enter Full Screen"), view, {K(Qt::Key_F11)}, [this] {
        if (host_->isFullScreen()) host_->showNormal();
        else host_->showFullScreen();
    });
    host_->installEventFilter(this);
    fullScreenAction_ = fullScreen;

    // The grid's keys, answered by the grid itself (Workspace::gridKey) so an edit in
    // progress keeps Return, Tab and Esc; listed here so the Keymap can change them.
    // Tab isn't Edit Cell: it steps along the row and out of the grid, so the grid is no trap.
    for (const auto& [id, title, keys] : {std::tuple{"grid.editCell", tr("Edit Cell"), QList<QKeySequence>{K(Qt::Key_Return)}},
                                          std::tuple{"grid.firstRow", tr("First Row"), QList<QKeySequence>{K(Qt::CTRL | Qt::Key_Up)}},
                                          std::tuple{"grid.lastRow", tr("Last Row"), QList<QKeySequence>{K(Qt::CTRL | Qt::Key_Down)}},
                                          std::tuple{"grid.deselect", tr("Deselect All Rows"), QList<QKeySequence>{K(Qt::Key_Escape)}}}) {
        ActionRegistry::Spec spec;
        spec.id = QString::fromLatin1(id);
        spec.title = title;
        spec.area = edit;
        spec.keys = keys;
        spec.context = Context::Grid;
        spec.passive = true;
        registry_->add(spec);
    }
    // Delete, copy and paste live on each grid (and its pinned columns, a child of it),
    // so a split pane's grid has them too and the Keymap can change them.
    const auto addGridKey = [this, edit](const QString& id, const QString& title, QList<QKeySequence> keys, std::function<void()> run) {
        ActionRegistry::Spec spec;
        spec.id = id;
        spec.title = title;
        spec.area = edit;
        spec.keys = std::move(keys);
        spec.context = Context::Grid;
        spec.scoped = true;
        spec.run = std::move(run);
        registry_->add(spec);
    };
    addGridKey(QStringLiteral("grid.deleteRows"), tr("Delete Rows"), {K(K::Delete)}, [this] { deleteSelectedRows(); });
    addGridKey(QStringLiteral("grid.copyRows"), tr("Copy Rows"), K::keyBindings(K::Copy), [this] { copyAs(gridclipboard::Format::Text); });
    addGridKey(QStringLiteral("grid.copyCells"), tr("Copy Selected Cells"), {K(Qt::CTRL | Qt::SHIFT | Qt::Key_C)}, [this] {
        const QString text = gridclipboard::selectionText(ts_->grid);
        if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
    });
    addGridKey(QStringLiteral("grid.pasteRows"), tr("Paste Rows"), K::keyBindings(K::Paste), [this] { pasteRows(); });
    addGridKey(QStringLiteral("grid.pasteCells"), tr("Paste Into Selected Cells"), {K(Qt::CTRL | Qt::SHIFT | Qt::Key_V)},
            [this] { pasteCells(); });

    // The Help menu.
    const QString help = tr("Help");
    add(QStringLiteral("help.changelog"), tr("Changelogs"), help, {}, [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kChangelogUrl))); });
    add(QStringLiteral("help.report"), tr("Report Bug & Feedback…"), help, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_Slash)}, [] {
        // A new GitHub issue, with the build info filled in as About's Copy Build Info gives it.
        QUrl url(QString::fromLatin1(kSupportUrl));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("body"), QStringLiteral("\n\n---\n```\n%1\n```\n").arg(SettingsSurface::buildInfo()));
        url.setQuery(query);
        QDesktopServices::openUrl(url);
    });
    QAction* scriptLog = add(QStringLiteral("help.scriptLog"), tr("Enable SSH & Bash Script Log"), help, {},
                             [] { rowan::scriptlog::setEnabled(!rowan::scriptlog::enabled()); });
    scriptLog->setCheckable(true);
    scriptLog->setChecked(rowan::scriptlog::enabled());
    connect(scriptLog, &QAction::triggered, scriptLog, [scriptLog] { scriptLog->setChecked(rowan::scriptlog::enabled()); });
    add(QStringLiteral("help.showScriptLog"), tr("Show SSH & Bash Script Log"), help, {}, [] {
        if (!QFileInfo::exists(rowan::scriptlog::path())) rowan::scriptlog::write(QStringLiteral("Rowan"), QStringLiteral("Log file made"));
        revealer()(rowan::scriptlog::path());
    });
    add(QStringLiteral("help.about"), tr("About Rowan"), help, {}, [this] { settings()->openAt(SettingsSurface::Category::About); });

    add(QStringLiteral("nav.openAnything"), tr("Open Anything…"), navigate, {K(Qt::CTRL | Qt::Key_P)},
        [this] { openPalette(); });
    add(QStringLiteral("nav.newSql"), tr("New SQL Editor"), navigate, {K(Qt::CTRL | Qt::Key_E)}, [this] {
        activeView()->newTab();
    });
    add(QStringLiteral("nav.newTab"), tr("New Tab"), navigate, {K(Qt::CTRL | Qt::Key_T)}, [this] { newTab(); });
    add(QStringLiteral("nav.reopenTab"), tr("Reopen Closed Tab"), navigate, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_T)},
        [this] { activeView()->reopenClosedTab(); });
    add(QStringLiteral("nav.renameTab"), tr("Rename Tab"), navigate, {K(Qt::Key_F2)},
        [this] { activeView()->beginRenameCurrent(); }, Context::QueryTab);
    add(QStringLiteral("nav.nextTab"), tr("Select Next Tab"), navigate,
        {K(Qt::CTRL | Qt::Key_BracketRight), K(Qt::CTRL | Qt::Key_Tab)}, [this] { activeView()->selectNextTab(1); });
    add(QStringLiteral("nav.previousTab"), tr("Select Previous Tab"), navigate,
        {K(Qt::CTRL | Qt::Key_BracketLeft), K(Qt::CTRL | Qt::SHIFT | Qt::Key_Backtab)},
        [this] { activeView()->selectNextTab(-1); });
    // Navigate > Select Tab at Index > Tab 1…9.
    for (int n = 1; n <= kTabShortcuts; ++n)
        add(QStringLiteral("nav.tab%1").arg(n), tr("Tab %1").arg(n), navigate,
            {K(QStringLiteral("Ctrl+%1").arg(n))}, [this, n] { activeView()->selectTab(n - 1); })
            ->setProperty("submenu", tr("Select Tab at Index"));
    add(QStringLiteral("nav.back"), tr("Go Back"), navigate, {K(Qt::ALT | Qt::Key_Left)}, [this] { goBack(); });
    add(QStringLiteral("nav.forward"), tr("Go Forward"), navigate, {K(Qt::ALT | Qt::Key_Right)}, [this] { goForward(); });
    add(QStringLiteral("nav.nextWorkspace"), tr("Select Next Workspace"), navigate,
        {K(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketRight)}, [this] { emit workspaceStep(1); });
    add(QStringLiteral("nav.previousWorkspace"), tr("Select Previous Workspace"), navigate,
        {K(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft)}, [this] { emit workspaceStep(-1); });
    add(QStringLiteral("nav.workspaces"), tr("Show All Workspaces"), navigate, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_Backslash)},
        [this] { emit workspacesRequested(); });
    add(QStringLiteral("nav.searchSidebar"), tr("Find Items in Left Sidebar…"), navigate, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_F)},
        [this] {
            if (!host_->sidebar()->isVisible()) toggleLeftSidebar();
            sidebarPanel_->focusSearch();
        });
    add(QStringLiteral("nav.history"), tr("Query History"), navigate, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_H)}, [this] {
        if (!host_->sidebar()->isVisible()) toggleLeftSidebar();
        sidebarPanel_->setTab(WorkspaceSidebar::History);
        sidebarPanel_->focusSearch();
    });
    // .sql files: Ctrl+O opens one, Ctrl+Shift+S saves the tab
    // to its file (asking where the first time), Save SQL As always asks.
    add(QStringLiteral("file.open"), tr("Open…"), file, {K(Qt::CTRL | Qt::Key_O)}, [this] {
        showQuery();
        activeView()->openFileDialog();
    });
    // A .sql window of its own, tied to no connection.
    add(QStringLiteral("file.newViewer"), tr("New SQL Viewer"), file, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_O)}, [] { SqlViewer::open(); });
    add(QStringLiteral("file.save"), tr("Save"), file, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_S)}, [this] {
        showQuery();
        activeView()->saveCurrent();
    });
    add(QStringLiteral("file.saveAs"), tr("Save As…"), file, {}, [this] {
        showQuery();
        activeView()->saveCurrentFileAs();
    });
    add(QStringLiteral("file.addToQueries"), tr("Add to Queries…"), file, {}, [this] {
        showQuery();
        activeView()->addToQueries(false);
    });

    ActionRegistry::Spec open;
    open.id = QStringLiteral("sidebar.open");
    open.title = tr("Open Item");
    open.area = navigate;
    open.keys = {K(Qt::Key_Space)};
    open.context = Context::Sidebar;
    open.scoped = true;
    open.run = [this] {
        const auto tab = sidebarPanel_->tab();
        const QModelIndex index = sidebarPanel_->view(tab)->currentIndex();
        if (!index.isValid()) return;
        if (tab == WorkspaceSidebar::Items) onItemClicked(index);
        else if (tab == WorkspaceSidebar::Queries) onQueryClicked(index);
        else openHistory(index);
    };
    registry_->add(open);

    // Delete or truncate the selected table: Delete asks; Alt+Delete just stages it.
    const auto sidebarTable = [this]() -> std::optional<TableRef> {
        if (sidebarPanel_->tab() != WorkspaceSidebar::Items || params_.profile.readOnly()) return std::nullopt;
        const QModelIndex index = sidebarPanel_->sourceIndex(
            WorkspaceSidebar::Items, sidebarPanel_->view(WorkspaceSidebar::Items)->currentIndex());
        if (index.data(kKindRole).toInt() != KindTable) return std::nullopt;
        return TableRef{index.data(kSchemaRole).toString(), itemName(index)};
    };
    ActionRegistry::Spec drop;
    drop.id = QStringLiteral("sidebar.delete");
    drop.title = tr("Delete Item");
    drop.area = edit;
    drop.keys = {K(Qt::Key_Delete), K(Qt::CTRL | Qt::Key_Delete)};
    drop.context = Context::Sidebar;
    drop.scoped = true;
    drop.run = [this, sidebarTable] {
        // History and Queries have their own rows to delete.
        if (sidebarPanel_->tab() != WorkspaceSidebar::Items) {
            deleteSidebarRow();
            return;
        }
        if (sidebarPanel_->tab() != WorkspaceSidebar::Items || params_.profile.readOnly()) return;
        QAbstractItemView* items = sidebarPanel_->view(WorkspaceSidebar::Items);
        QModelIndexList picked = items->selectionModel() ? items->selectionModel()->selectedRows() : QModelIndexList();
        if (picked.isEmpty() && items->currentIndex().isValid()) picked = {items->currentIndex()};
        for (const QModelIndex& shown : std::as_const(picked)) {
            const QModelIndex index = sidebarPanel_->sourceIndex(WorkspaceSidebar::Items, shown);
            if (index.data(kKindRole).toInt() != KindTable) continue;
            const TableRef table{index.data(kSchemaRole).toString(), itemName(index)};
            if (isView(tableKinds_.value(pageKey(table), TableInfo::Kind::Table))) dropView(table, false);
            else dropTable(table, false);
        }
    };
    registry_->add(drop);
    ActionRegistry::Spec truncate = drop;
    truncate.id = QStringLiteral("sidebar.truncate");
    truncate.title = tr("Truncate Table");
    truncate.keys = {K(Qt::ALT | Qt::Key_Delete)};
    truncate.run = [this, sidebarTable] {
        const auto table = sidebarTable();
        if (table && tableKinds_.value(pageKey(*table), TableInfo::Kind::Table) == TableInfo::Kind::Table)
            truncateTable(*table, false);
    };
    registry_->add(truncate);

    registry_->applyKeymap();
    for (const QString& id : {QStringLiteral("nav.openAnything"), QStringLiteral("nav.newSql"),
                              QStringLiteral("nav.reopenTab"), QStringLiteral("nav.renameTab"),
                              QStringLiteral("file.save"), QStringLiteral("file.open"),
                              QStringLiteral("file.addToQueries"), QStringLiteral("nav.history"),
                              QStringLiteral("conn.runCurrent"), QStringLiteral("conn.runAll"),
                              QStringLiteral("tools.processList"), QStringLiteral("tools.cancelQueries"),
                              QStringLiteral("tools.users"), QStringLiteral("tools.searchDatabase"),
                              QStringLiteral("tools.diagram"), QStringLiteral("tools.metrics"), QStringLiteral("file.backup"), QStringLiteral("file.restore"),
                              QStringLiteral("file.importCsv"), QStringLiteral("file.importJson"), QStringLiteral("file.importSql"),
                              QStringLiteral("conn.reload"),
                              QStringLiteral("conn.reconnect"), QStringLiteral("conn.openDatabase"),
                              QStringLiteral("conn.openConnection"), QStringLiteral("nav.workspaces"),
                              QStringLiteral("view.data"), QStringLiteral("view.structure"),
                              QStringLiteral("view.rightSidebar"), QStringLiteral("view.console"),
                              QStringLiteral("view.leftSidebar"), QStringLiteral("file.export"),
                              QStringLiteral("edit.addRow"), QStringLiteral("edit.commit"),
                              QStringLiteral("edit.preview"), QStringLiteral("edit.discard"),
                              QStringLiteral("edit.formatSql"), QStringLiteral("edit.copySql"),
                              QStringLiteral("app.settings"), QStringLiteral("view.customizeToolbar")})
        if (QAction* action = registry_->action(id)) paletteActions_.append(action);
    // View > Toggle Sidebars, each keeping its whole name elsewhere.
    for (const char* id : {"view.leftSidebar", "view.rightSidebar", "view.console", "panel.results"})
        if (QAction* action = registry_->action(QString::fromLatin1(id))) {
            action->setProperty("submenu", tr("Toggle Sidebars"));
            action->setProperty("titleStands", true);
        }
}

// File, Edit, View, Connection and Navigate, then Settings and Quit, as on Windows.
QMenu* Workspace::buildMenu() {
    auto* menu = new QMenu(this);
    QHash<QString, QMenu*> menus;
    const QStringList order{tr("File"), tr("Edit"), tr("View"), tr("Tools"), tr("Connection"), tr("Navigate"), tr("Help")};
    for (const QString& name : order) menus.insert(name, menu->addMenu(name));
    // The editor's commands sit in Edit, after a line: Find and its kin, case changes, comments.
    menus.insert(tr("Editor"), menus.value(tr("Edit")));
    bool editorLine = false;
    for (QAction* action : registry_->actions()) {
        const QString area = action->property("area").toString();
        QMenu* sub = menus.value(area);
        if (area == tr("Editor") && sub && !editorLine) {
            sub->addSeparator();
            editorLine = true;
        }
        // File > Import > From CSV… and its kind.
        if (const QString nested = action->property("submenu").toString(); sub && !nested.isEmpty()) {
            const QString key = area + u'/' + nested;
            if (!menus.contains(key)) menus.insert(key, sub->addMenu(nested));
            sub = menus.value(key);
        }
        if (sub) sub->addAction(action);
        // Open Recent sits under Open, filled each time it opens.
        if (action == registry_->action(QStringLiteral("file.open"))) {
            QMenu* recent = menus.value(tr("File"))->addMenu(tr("Open Recent"));
            recent->setObjectName(QStringLiteral("OpenRecentMenu"));
            connect(recent, &QMenu::aboutToShow, this, [this, recent] {
                recent->clear();
                const QStringList files = rowan::QueryLibrary::recentFiles();
                for (const QString& path : files)
                    recent->addAction(uikit::menuText(QFileInfo(path).fileName()), this, [this, path] {
                        showQuery();
                        activeView()->openFile(path, true);
                    })->setToolTip(QDir::toNativeSeparators(path));
                if (files.isEmpty()) recent->addAction(tr("No Recent Files"))->setEnabled(false);
                else {
                    recent->addSeparator();
                    recent->addAction(tr("Clear Recent"), this, [] { QSettings().remove(QStringLiteral("files/recent")); });
                }
            });
        }
    }
    // Connection > View Using Encoding: filled when it opens.
    if (QMenu* connectionMenu = menus.value(tr("Connection"))) {
        QMenu* encodings = connectionMenu->addMenu(tr("View Using Encoding"));
        encodings->setObjectName(QStringLiteral("ViewEncodingMenu"));
        connect(encodings, &QMenu::aboutToShow, this, [this, encodings] {
            encodings->clear();
            const QString now = params_.profile.viewEncoding;
            QAction* utf8 = encodings->addAction(tr("UTF-8 (Default)"), this, [this] { setViewEncoding({}); });
            utf8->setCheckable(true);
            utf8->setChecked(now.isEmpty() || now.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0);
            encodings->addSeparator();
            for (const rowan::encoding::Choice& c : rowan::encoding::common()) {
                if (c.name.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0 || c.name.startsWith(QLatin1String("UTF-16"))) continue;
                QAction* item = encodings->addAction(c.label, this, [this, name = c.name] { setViewEncoding(name); });
                item->setCheckable(true);
                item->setChecked(now == c.name);
            }
        });
    }
    menu->addSeparator();
    menu->addAction(registry_->action(QStringLiteral("app.settings")));
    menu->addSeparator();
    menu->addAction(registry_->action(QStringLiteral("app.quit")));
    return menu;
}

// The toolbar, left to right: the sidebar, connections, the commit control,
// databases and SQL; the status pill in the middle; reload, Open Anything and panels.
void Workspace::buildToolbar() {
    TitleBar* bar = host_->titleBar();
    appMenu_ = buildMenu();
    // Each workspace's buttons sit in two groups, so only the one in front shows.
    leadingGroup_ = new QWidget(bar);
    auto* leading = new QHBoxLayout(leadingGroup_);  // filled by applyToolbar
    leading->setContentsMargins(0, 0, 0, 0);
    leading->setSpacing(metric::s4);
    trailingGroup_ = new QWidget(bar);
    auto* trailing = new QHBoxLayout(trailingGroup_);
    trailing->setContentsMargins(0, 0, 0, 0);
    trailing->setSpacing(metric::s4);
    const auto button = [this, bar](const QString& icon, const QString& tip, const QString& id) {
        auto* b = new uikit::IconButton(icon, tip, bar);
        QAction* action = registry_->action(id);
        connect(b, &uikit::IconButton::clicked, action, &QAction::trigger);
        return b;
    };
    auto* left = button(QStringLiteral("panel-left"), tr("Left Sidebar (Ctrl+0)"), QStringLiteral("view.leftSidebar"));
    left->setObjectName(QStringLiteral("LeftSidebarButton"));
    auto* connections = button(QStringLiteral("plug"), tr("Open a Connection (Ctrl+Shift+K)"),
                               QStringLiteral("conn.openConnection"));
    connections->setObjectName(QStringLiteral("ConnectionButton"));
    databaseButton_->setParent(bar);
    databaseButton_->setObjectName(QStringLiteral("DatabaseButton"));
    connect(databaseButton_, &uikit::IconButton::clicked, this, &Workspace::showDatabaseMenu);
    auto* sql = button(QStringLiteral("file-code"), tr("Open SQL Editor (Ctrl+E)"), QStringLiteral("nav.newSql"));
    sql->setObjectName(QStringLiteral("SqlButton"));
    commitControl_->setParent(bar);
    commitControl_->setObjectName(QStringLiteral("CommitControl"));
    safeModeButton_ = new uikit::IconButton(QStringLiteral("shield"), tr("Safe Mode"), bar);
    safeModeButton_->setObjectName(QStringLiteral("SafeModeButton"));
    safeModeButton_->setProperty("noShortcut", true);  // no default key; the Keymap can give it one
    connect(safeModeButton_, &uikit::IconButton::clicked, this, &Workspace::showSafeModeMenu);
    updateSafeModeButton();
    bar->addLeadingAction(leadingGroup_);

    pill_->setParent(bar);
    pill_->hide();
    connect(pill_, &StatusPill::clicked, this, &Workspace::showStatusMenu);

    auto* reload = button(QStringLiteral("refresh-cw"), tr("Reload (Ctrl+R)"), QStringLiteral("conn.reload"));
    reload->setObjectName(QStringLiteral("ReloadButton"));
    auto* anything = button(QStringLiteral("search"), tr("Open Anything (Ctrl+P)"), QStringLiteral("nav.openAnything"));
    anything->setObjectName(QStringLiteral("OpenAnythingButton"));
    panelsControl_->setParent(bar);
    panelsControl_->setObjectName(QStringLiteral("PanelsControl"));
    connect(panelsControl_, &uikit::JoinedButtons::clicked, this, [this](int segment) {
        if (segment == SegmentConsole) toggleConsole();
        else toggleInspector();
    });
    bell_ = new NotificationsButton(bar);
    connect(bell_, &NotificationsButton::clicked, this, &Workspace::showNotifications);
    // Metrics, after Reload.
    auto* metrics = button(QStringLiteral("layout-dashboard"), tr("Metrics Board"), QStringLiteral("tools.metrics"));
    metrics->setObjectName(QStringLiteral("MetricsButton"));
    metrics->setProperty("noShortcut", true);  // no default key
    // Extra items: Connect, User and Workspaces.
    auto* connectButton = new uikit::IconButton(QStringLiteral("cable"), tr("Connect"), bar);
    connectButton->setObjectName(QStringLiteral("ConnectButton"));
    connectButton->setProperty("noShortcut", true);
    QObject::connect(connectButton, &uikit::IconButton::clicked, this, [this, connectButton] {
        auto* menu = new QMenu(connectButton);
        menu->setObjectName(QStringLiteral("ConnectMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        for (const char* id : {"conn.openDatabase", "conn.openConnection", "file.newWindow"})
            if (QAction* action = registry_->action(QString::fromLatin1(id))) menu->addAction(action);
        menu->popup(connectButton->mapToGlobal(QPoint(0, connectButton->height() + metric::s4)));
    });
    auto* user = button(QStringLiteral("users"), tr("User Management"), QStringLiteral("tools.users"));
    user->setObjectName(QStringLiteral("UserButton"));
    user->setProperty("noShortcut", true);
    auto* workspaces = button(QStringLiteral("layers"), tr("Show All Workspaces (Ctrl+Shift+\\)"), QStringLiteral("nav.workspaces"));
    workspaces->setObjectName(QStringLiteral("WorkspacesButton"));
    bar->addAction(trailingGroup_);
    overflowButton_ = new uikit::IconButton(QStringLiteral("chevrons-right"), tr("More Toolbar Items"), trailingGroup_);
    overflowButton_->setObjectName(QStringLiteral("ToolbarOverflow"));
    overflowButton_->setProperty("noShortcut", true);
    connect(overflowButton_, &uikit::IconButton::clicked, this, &Workspace::showToolbarOverflow);
    toolbarItems_ = {{QStringLiteral("left"), left},           {QStringLiteral("connection"), connections},
                     {QStringLiteral("commit"), commitControl_}, {QStringLiteral("safeMode"), safeModeButton_},
                     {QStringLiteral("database"), databaseButton_}, {QStringLiteral("sql"), sql},
                     {QStringLiteral("notifications"), bell_},  {QStringLiteral("reload"), reload},
                     {QStringLiteral("metrics"), metrics},      {QStringLiteral("command"), anything},
                     {QStringLiteral("panels"), panelsControl_}, {QStringLiteral("connect"), connectButton},
                     {QStringLiteral("user"), user},            {QStringLiteral("workspaces"), workspaces}};
    toolbarStash_ = new QWidget(this);
    toolbarStash_->hide();
    applyToolbar();
    QObject::connect(&ToolbarLayout::instance(), &ToolbarLayout::changed, this, &Workspace::applyToolbar);
    // Right-click the toolbar: Customize Toolbar…
    bar->installEventFilter(this);
    leadingGroup_->hide();
    trailingGroup_->hide();
}

// One Settings for the window, shared by its workspaces: made the first time it's
// wanted, or a page at a time once the window has settled (prepareSettings).
SettingsSurface* Workspace::windowSettings(bool pagesLater) {
    if (auto* shared = host_->findChild<SettingsSurface*>(QString(), Qt::FindDirectChildrenOnly)) return shared;
    auto* surface = new SettingsSurface(host_, pagesLater);
    // A connection source added or changed in Settings: the connection lists read again.
    connect(surface, &SettingsSurface::connectionSourcesChanged, host_, [] {
        for (QWidget* window : QApplication::topLevelWidgets())
            if (auto* welcome = qobject_cast<WelcomeWindow*>(window)) welcome->reload();
    });
    // While Settings is open, the controls for the view it covers step aside.
    connect(surface, &uikit::SlidePanel::openChanged, host_->titleBar(), &uikit::TitleBar::setQuiet);
    return surface;
}

SettingsSurface* Workspace::settings() {
    SettingsSurface* surface = windowSettings(false);
    surface->finishPages();
    if (settings_ != surface) {
        settings_ = surface;
        connect(surface, &SettingsSurface::dismissed, this, [this] {
            if (active_) ts_->grid->setFocus();
        });
    }
    // The Keymap lists the actions of the workspace that opened it.
    if (surface->registry() != registry_) surface->setRegistry(registry_);
    return surface;
}

// Building every page takes longer than the rest of a workspace, so it isn't done
// while one opens. Once the window has settled, it's done in small steps, one per
// pass of the event loop: the monospace faces a few at a time, then a page at a
// time, so the first Ctrl+, finds it ready and nothing stalls meanwhile.
void Workspace::prepareSettings() {
    if (host_->findChild<SettingsSurface*>(QString(), Qt::FindDirectChildrenOnly)) return;
    if (!active_ || !host_->isVisible()) {  // the window's front workspace does it, once it shows
        QTimer::singleShot(kSettingsPrepareMs, this, &Workspace::prepareSettings);
        return;
    }
    QPointer<SettingsSurface> surface = windowSettings(true);
    auto step = std::make_shared<std::function<void()>>();
    *step = [surface, weak = std::weak_ptr<std::function<void()>>(step)] {
        const auto next = weak.lock();
        if (!surface || !next || surface->hasAllPages()) return;
        if (!SettingsSurface::fontsPrepared()) SettingsSurface::prepareFonts(kSettingsStepMs);
        else surface->buildNextPage();
        QTimer::singleShot(0, surface, [next] { (*next)(); });
    };
    QTimer::singleShot(0, surface, [step] { (*step)(); });
}

void Workspace::applyToolbar() {
    QStringList left, right;
    const QStringList items = ToolbarLayout::instance().items();
    ToolbarLayout::split(items, &left, &right);
    statusShown_ = items.contains(QStringLiteral("status"));
    // Hidden by its own code (the commit control with nothing pending), not just never
    // shown yet: only that is kept through a move.
    const auto hiddenByCode = [](QWidget* w) { return w->testAttribute(Qt::WA_WState_ExplicitShowHide) && w->isHidden(); };
    // What the overflow menu holds isn't hidden by its own code; it's back, then fitted again.
    for (const QPointer<QWidget>& w : std::as_const(overflowed_))
        if (w) w->show();
    overflowed_.clear();
    // Out of both groups first. Each keeps whether its own code hid it, like the
    // commit control with nothing pending.
    for (QWidget* group : {leadingGroup_, trailingGroup_}) {
        auto* layout = static_cast<QHBoxLayout*>(group->layout());
        while (QLayoutItem* item = layout->takeAt(0)) {
            if (QWidget* w = item->widget()) {
                if (w->property("toolbarSpacer").toBool()) {
                    w->deleteLater();
                } else {
                    const bool hidden = hiddenByCode(w);
                    w->setParent(toolbarStash_);
                    w->setVisible(!hidden);
                }
            }
            delete item;
        }
    }
    // Every item waits in the holder until placed, those never shown too (Connect,
    // User and Workspaces start there), so none is left drawn over the bar.
    for (QWidget* item : std::as_const(toolbarItems_)) {
        if (item->parentWidget() == toolbarStash_) continue;
        const bool hidden = hiddenByCode(item);
        item->setParent(toolbarStash_);
        item->setVisible(!hidden);
    }
    const auto place = [this, hiddenByCode](QWidget* group, const QStringList& ids) {
        auto* layout = static_cast<QHBoxLayout*>(group->layout());
        for (const QString& id : ids) {
            QWidget* w = nullptr;
            if (id == u"separator") {
                w = new uikit::ToolSeparator(group);
            } else if (id == u"space" || id == u"flexibleSpace") {
                // Each group packs against its own edge, so a flexible space past the
                // first is a space like the others.
                w = new QWidget(group);
                w->setFixedSize(metric::s16, metric::s4);
            } else if (QWidget* item = toolbarItems_.value(id)) {
                const bool hidden = hiddenByCode(item);
                item->setParent(group);
                item->setVisible(!hidden);
                layout->addWidget(item);
                continue;
            }
            if (!w) continue;
            w->setProperty("toolbarSpacer", true);
            w->setObjectName(QStringLiteral("ToolbarSpacer"));
            layout->addWidget(w);
        }
    };
    place(leadingGroup_, left);
    place(trailingGroup_, right);
    overflowButton_->setParent(trailingGroup_);
    static_cast<QHBoxLayout*>(trailingGroup_->layout())->addWidget(overflowButton_);
    overflowButton_->hide();
    if (active_) pill_->setVisible(statusShown_);
    host_->titleBar()->updateGeometry();
    fitToolbar();
}

// Too narrow for every item and the status pill's least width: items go into a »
// menu at the toolbar's end, the ones beside the pill first, until the pill fits.
// Widths come from the items themselves, so a customized toolbar fits the same way.
void Workspace::fitToolbar() {
    if (!active_ || !leadingGroup_ || !overflowButton_) return;
    uikit::TitleBar* bar = host_->titleBar();
    const int spacing = metric::s4;
    // In order from the pill outwards: the right group's left end, then the left group's right end.
    QList<QWidget*> candidates;
    QList<QWidget*> wanted;
    const auto collect = [&](QWidget* group, bool fromStart) {
        auto* layout = group->layout();
        QList<QWidget*> items;
        for (int i = 0; i < layout->count(); ++i)
            if (QWidget* w = layout->itemAt(i)->widget(); w && w != overflowButton_ && (w->isVisibleTo(group) || overflowed_.contains(w)))
                items.append(w);
        wanted += items;
        if (!fromStart) std::reverse(items.begin(), items.end());
        for (QWidget* w : items)
            if (w != commitControl_) candidates.append(w);  // pending changes always show their controls
    };
    collect(trailingGroup_, true);
    collect(leadingGroup_, false);
    // Spaces have only a fixed size, no size hint.
    const auto widthOf = [&](QWidget* w) { return w->sizeHint().expandedTo(w->minimumSize()).width() + spacing; };
    int needed = leadingGroup_->parentWidget()->mapTo(bar, QPoint()).x() + bar->dots()->width() + metric::s8 + metric::s16;
    if (pill_->isVisibleTo(bar) || (statusShown_ && active_)) needed += pill_->minimumSizeHint().width() + 2 * metric::s12;
    for (QWidget* w : std::as_const(wanted)) needed += widthOf(w);
    QList<QWidget*> hide;
    int over = needed - bar->width();
    if (over > 0) over += widthOf(overflowButton_);
    for (QWidget* w : std::as_const(candidates)) {
        if (over <= 0) break;
        hide.append(w);
        over -= widthOf(w);
    }
    // Only what changes is touched, so the layout settles instead of going round again.
    for (const QPointer<QWidget>& w : std::as_const(overflowed_))
        if (w && !hide.contains(w)) w->show();
    for (QWidget* w : std::as_const(hide))
        if (!w->isHidden()) w->hide();
    overflowed_.clear();
    for (QWidget* w : std::as_const(hide)) overflowed_.append(w);
    bool menuItems = false;
    for (QWidget* w : std::as_const(hide)) menuItems = menuItems || !w->property("toolbarSpacer").toBool();
    if (overflowButton_->isHidden() == menuItems) overflowButton_->setVisible(menuItems);
}

void Workspace::showToolbarOverflow() {
    auto* menu = new QMenu(overflowButton_);
    menu->setObjectName(QStringLiteral("ToolbarOverflowMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // In the toolbar's own order, left to right.
    QList<QWidget*> items;
    for (QWidget* group : {leadingGroup_, trailingGroup_})
        for (int i = 0; i < group->layout()->count(); ++i)
            if (QWidget* w = group->layout()->itemAt(i)->widget(); w && overflowed_.contains(w)) items.append(w);
    static const QRegularExpression shortcutNote(QStringLiteral("\\s*\\(.*\\)$"));
    for (QWidget* w : std::as_const(items)) {
        if (w == panelsControl_) {
            menu->addAction(tr("Console"), this, &Workspace::toggleConsole);
            menu->addAction(tr("Right Sidebar"), this, &Workspace::toggleInspector);
        } else if (auto* button = qobject_cast<QAbstractButton*>(w)) {
            QString label = button->toolTip();
            label.remove(shortcutNote);
            menu->addAction(uikit::menuText(label), button, [button] { button->click(); });
        }
    }
    menu->popup(overflowButton_->mapToGlobal(QPoint(0, overflowButton_->height() + metric::s4)));
}

void Workspace::showCustomizeToolbar() {
    if (!customizeToolbar_) customizeToolbar_ = new CustomizeToolbar(host_);
    customizeToolbar_->present();
}

QStringList Workspace::sequenceNames() const {
    QStringList out;
    if (catalog_)
        for (const rowan::CatalogObject& sequence : catalog_->sequences) out.append(sequence.schema + u'.' + sequence.name);
    return out;
}

QString Workspace::readOnlyNote() const {
    return params_.profile.readOnly() ? QStringLiteral(" · ") + tr("Read-only") : QString();
}

// Just under the title bar, across the whole window.
void Workspace::placeTagStrip() {
    if (!tagStrip_) return;
    uikit::TitleBar* bar = host_->titleBar();
    const QPoint under = bar->mapTo(host_, QPoint(0, bar->height()));
    tagStrip_->setGeometry(under.x(), under.y(), bar->width(), tagStrip_->fullHeight());
    // Over the content, but under Settings or a sheet that's up, in either theme: a
    // theme switch from Settings places it again and mustn't bring it over Settings.
    for (QObject* child : host_->children())  // bottom to top
        if (auto* panel = qobject_cast<uikit::SlidePanel*>(child); panel && panel->isVisible()) {
            tagStrip_->stackUnder(panel);
            return;
        }
    tagStrip_->raise();
}

// Staged edits are never dropped quietly; a running query is stopped only when asked.
// Discard drops nothing yet: the edits go with the workspace, so a later Cancel keeps them.
void Workspace::requestClose(std::function<void(bool)> done) {
    commitOpenEditor();
    if (!pending_.isEmpty() && !closeConfirmed_) {
        confirmUnsaved([this, done] {
            closeConfirmed_ = true;
            requestClose(done);
        }, [done] { done(false); });
        return;
    }
    QList<QueryTab*> tabs;
    for (QueryView* view : allViews()) tabs += view->queryTabs();
    for (QueryTab* tab : std::as_const(tabs)) {
        if (!tab->isRunning()) continue;
        confirm_->ask(tr("Stop the query and close?"), tr("The query in \"%1\" is still running.").arg(tab->record().title),
                      {tr("Cancel"), tr("Stop and Close")}, [this, done](int choice) {
            if (choice != 1) {
                closeConfirmed_ = false;
                done(false);
                return;
            }
            for (QueryView* view : allViews())
                for (QueryTab* running : view->queryTabs())
                    if (running->isRunning()) running->stop();
            flush();
            done(true);
        }, 1);
        return;
    }
    flush();
    done(true);
}

// A table view's connection: the description and structure it asked for come back to it.
void Workspace::connectSurfaceSession(TableSurface* s) {
    connect(s->session, &Session::described, this, on(s, &Workspace::showDescription));
    connect(s->session, &Session::structureReady, this, on(s, [this](const rowan::TableStructure& structure) {
        if (structure.table == scriptFor_ && !structure.ddl.isEmpty()) {
            scriptFor_ = {};
            QGuiApplication::clipboard()->setText(structure.ddl);
            if (structure.table.name != ts_->currentTable) return;
        }
        if (structure.table == ts_->structureRequested) ts_->structureRequested = {};
        if (structure.table.name != ts_->currentTable) return;  // user moved on
        if (!structure.error.isEmpty()) ts_->structure->showMessage(QStringLiteral("circle-alert"), structure.error);
        else {
            ts_->structure->setStructure(structure);
            showStructureDraft();
        }
        if (ts_->pendingPick) ts_->structure->select(ts_->pendingPick->first, ts_->pendingPick->second);
        ts_->pendingPick.reset();
    }));
    if (!s->ownSession) return;
    connect(s->session, &Session::openFailed, this, on(s, [this](const QString& error) {
        showMessage(QStringLiteral("circle-alert"), error);
    }));
}

// Opens a split pane's connection the first time its table view needs it.
void Workspace::ensureSurfaceSession() {
    if (!ts_->ownSession || ts_->sessionOpen) return;
    ts_->sessionOpen = true;
    ts_->session->open(params_);
}

Workspace::TableSurface* Workspace::focusedSurface(TableSurface* otherwise) const {
    const QWidget* focus = QApplication::focusWidget();
    if (!focus || !inside(focus, this)) return otherwise;
    for (TableSurface* s : surfaces_)
        if (s->box && inside(focus, s->box)) return s;
    if (mainPane_ && inside(focus, mainPane_)) return mainSurface();
    return otherwise;
}

Workspace::TableSurface* Workspace::surfaceFor(const QueryView* view) const {
    for (TableSurface* s : surfaces_)
        if (s->view == view) return s;
    return nullptr;
}

QWidget* Workspace::paneBox(QueryView* view) const {
    const TableSurface* s = surfaceFor(view);
    return s && s->box ? s->box : view;
}

QTableView* Workspace::gridOf(QueryView* view) const { return surfaceFor(view) ? surfaceFor(view)->grid : nullptr; }
TableGridModel* Workspace::modelOf(QueryView* view) const { return surfaceFor(view) ? surfaceFor(view)->model : nullptr; }
TableBar* Workspace::tableBarOf(QueryView* view) const { return surfaceFor(view) ? surfaceFor(view)->tableBar : nullptr; }

// A split pane's table view: its own grid, filter bar, structure and bar, and its
// own connection, in a box with the pane's tab strip and its editors.
Workspace::TableSurface* Workspace::addSurface(QueryView* view) {
    ownedSurfaces_.push_back(std::make_unique<TableSurface>());
    TableSurface* s = ownedSurfaces_.back().get();
    surfaces_.append(s);
    s->view = view;
    s->saveWidthsTimer = new QTimer(this);
    s->filterBar = new FilterBar(this);
    s->filterRow = s->filterBar;
    s->stack = new QStackedWidget(this);
    connect(s->stack, &QStackedWidget::currentChanged, this, [this] {
        if (inspectTimer_) inspectTimer_->start();
    });
    s->message = new EmptyState(QStringLiteral("table-2"), {}, this);
    s->gridPage = new QWidget(this);
    s->readOnlyNotice = new QLabel(this);
    s->failureNotice = new QLabel(this);
    s->grid = new QTableView(this);
    s->grid->installEventFilter(this);  // Return, Tab, Esc and Ctrl+Up/Down: see gridKey
    s->grid->viewport()->installEventFilter(this);  // a double-click below the rows adds one
    s->model = new TableGridModel(this);
    s->structure = new StructureView(this);
    s->tableBar = new TableBar(this);
    s->emptyGrid = new EmptyState(QStringLiteral("inbox"), {}, s->grid->viewport());
    wireSurfaceTop(s);
    s->stack->addWidget(view);
    view->acceptTabDrops(s->stack);  // a tab let go over the pane's body lands at the end of its strip
    wireSurfaceBar(s);
    wireSurfaceView(s);
    wireSurfaceInspect(s);
    wireSurfacePins(s);
    wireSurfaceModel(s);
    s->model->setReadOnly(params_.profile.readOnly());
    if (catalog_) {
        SurfaceScope scope(this, s);
        s->structure->setTypes(catalog_->types);
        s->structure->setSequences(sequenceNames());
        updateForeignKeys();
    }
    s->session = new Session(factory_, this);
    s->ownSession = true;
    s->model->setSession(s->session);
    connectSurfaceSession(s);

    s->box = new QWidget;
    s->box->setObjectName(QStringLiteral("PaneBox"));
    auto* layout = new QVBoxLayout(s->box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(view->takeTabStrip());
    layout->addWidget(s->stack, 1);
    layout->addWidget(s->tableBar);
    s->tableBar->hide();
    s->stack->setCurrentWidget(view);
    s->mode = ModeQuery;
    return s;
}

// Its widgets go with its box; the rest is let go of here.
void Workspace::removeSurface(TableSurface* s) {
    if (s == mainSurface()) return;
    {
        SurfaceScope scope(this, s);
        if (s->saveWidthsTimer->isActive()) saveWidths();
        s->model->setPending(nullptr);
        s->model->abandon();
    }
    if (ts_ == s) ts_ = mainSurface();
    if (detailResult_ == nullptr && inspector_) inspectTimer_->start();
    delete s->countSession;
    if (s->session) s->session->deleteLater();
    s->saveWidthsTimer->deleteLater();
    s->model->deleteLater();
    surfaces_.removeAll(s);
    for (auto it = ownedSurfaces_.begin(); it != ownedSurfaces_.end(); ++it)
        if (it->get() == s) {
            ownedSurfaces_.erase(it);
            break;
        }
}

void Workspace::connectSession() {
    delete session_;
    session_ = new Session(factory_, this);
    TableSurface* main = mainSurface();
    SurfaceScope scope(this, main);  // the own pane's view: what runs now, and what's connected below
    // Counts belong to the old connection and database.
    for (TableSurface* s : std::as_const(surfaces_)) {
        delete s->countSession;
        s->countSession = nullptr;
        s->counting = false;
        ++s->countToken;
    }
    counts_.clear();
    main->session = session_;
    main->model->setSession(session_);
    // A split pane's table view gets a fresh connection of its own, the next time it needs one.
    for (TableSurface* s : std::as_const(surfaces_)) {
        if (!s->ownSession) continue;
        if (s->session) s->session->deleteLater();
        s->session = new Session(factory_, this);
        s->sessionOpen = false;
        s->model->setSession(s->session);
        connectSurfaceSession(s);
    }

    connect(session_, &Session::opened, this, on(main, [this](const rowan::ServerInfo& info) {
        server_ = info;
        setLost(false);
        reconnecting_ = false;
        everConnected_ = true;
        hostKeyAsk_ = 0;
        pill_->setBusy(false);
        pill_->setState(tr("Connected"), StatusPill::State::Good);
        const SecurityCue cue = securityCue(info, params_.profile.host);
        pill_->setSecurity(cue.icon, cue.token, cue.description());
        updatePill();
        // Also when tabs came back while it connected but none is picked: "Connecting…"
        // mustn't stay up once it's connected. Only while it's still showing, though: a
        // restored board or diagram may have taken its place.
        if ((query_->currentPage().isEmpty() && !query_->currentTab()) ||
            (showingConnecting_ && ts_->stack->currentWidget() == ts_->message))
            showMessage(QStringLiteral("table-2"), tr("Choose a table from the sidebar, or press Ctrl+E for a SQL editor"));
        session_->loadDatabases();
        loadSchemaItems();
        session_->loadCatalog();
    }));
    connect(session_, &Session::openFailed, this, on(main, [this](const QString& error) {
        setLost(true);
        // Asked to reconnect: the answer says why it didn't, with another try.
        if (std::exchange(reconnecting_, false))
            askInFront([this, error] {
                // A first try (say, after trusting a new host key) never connected, so it's no "re".
                confirm_->ask((everConnected_ ? tr("Couldn't reconnect to %1") : tr("Couldn't connect to %1")).arg(params_.profile.name),
                              error.trimmed(),
                              {tr("Not Now"), tr("Try Again")}, [this](int choice) {
                    if (choice == 1) reconnect();
                });
            });
        pill_->setBusy(false);
        pill_->setSecurity({}, uikit::Token::TextSecondary, {});
        pill_->setState(tr("Not connected"), StatusPill::State::Bad);
        showMessage(QStringLiteral("circle-alert"), hostkey::wrappingPaths(hostkey::brief(error)));
        ts_->message->setToolTip(hostkey::hasDetails(error) ? error : QString());
        // An SSH host seen for the first time: its fingerprint, then connect again once trusted.
        // Another workspace's answer about the same key settles it, even while this one is behind.
        static int asks = 0;
        const int ask = hostKeyAsk_ = hostkey::asks(error) ? ++asks : 0;
        hostKeyError_ = error;
        hostKeyAsOf_ = hostkey::raised(error);
        askInFront([this, error, ask, asOf = hostKeyAsOf_] {
            if (ask && ask != hostKeyAsk_) return;  // already settled
            hostkey::askToTrust(
                confirm_, error,
                [this] {
                    hostKeyAsk_ = 0;
                    reconnect();
                },
                [this, error, asOf](const QString&) {
                    if (hostkey::follows(error, asOf)) hostKeyAsk_ = 0;  // answered, not just put away
                },
                asOf);
        });
    }));
    connect(session_, &Session::databasesReady, this,
            [this](const QStringList& names, const QString&) { showDatabases(names); });
    connect(session_, &Session::schemasReady, this,
            on(main, [this](const QList<SchemaInfo>& schemas, const QString& error) {
                if (!error.isEmpty()) showMessage(QStringLiteral("circle-alert"), error);
                showSchemas(schemas);
            }));
    connectSurfaceSession(main);
    connect(session_, &Session::catalogReady, this, [this](std::shared_ptr<const rowan::Catalog> catalog) {
        catalog_ = catalog;
        // The Triggers view's menu: every function a trigger can run.
        QStringList functions;
        for (const rowan::CatalogFunction& f : catalog->triggerFunctions) functions.append(f.schema + QLatin1Char('.') + f.name);
        functions.sort();
        for (TableSurface* s : std::as_const(surfaces_)) {
            SurfaceScope each(this, s);
            updateForeignKeys();
            s->structure->setTypes(catalog->types);
            s->structure->setSequences(sequenceNames());
            s->structure->setFunctions(functions);
        }
        fillItems();
        refreshDiagram();
        refreshOverview();  // functions, sequences and types come with the catalog
        completion_->setCatalog(std::move(catalog));
        refreshPalette();
    });
    connect(session_, &Session::sourceReady, this,
            [this](const TableRef& object, const QString& source, const QString& error) {
                if (!sourceTabs_.remove(pageKey(object))) return;
                if (!error.isEmpty()) showMessage(QStringLiteral("circle-alert"), error);
                else activeView()->newTab(source);  // in the pane that asked for it
            });
    connect(session_, &Session::committed, this, &Workspace::onCommitted);
    connect(session_, &Session::executed, this, &Workspace::onExecuted);
    connect(session_, &Session::queryStalled, this, [this](int seconds) {
        const QString waited = seconds < 120 ? tr("%1 seconds").arg(seconds) : tr("%1 minutes").arg(seconds / 60);
        askInFront([this, waited] {
            confirm_->ask(tr("The server is taking too long to respond"),
                          tr("The server hasn't answered in %1. The connection may be gone, or the query is just slow.").arg(waited),
                          {tr("Wait"), tr("Reconnect")}, [this](int choice) {
                if (choice == 1) reconnect();
            });
        });
    });
    connect(session_, &Session::connectionLost, this, [this](const QString& error) {
        setLost(true);
        pill_->setBusy(false);
        pill_->setState(tr("Connection lost"), StatusPill::State::Bad);
        askInFront([this, error] {
            if (lost_) showConnectionLost(error, false);  // unless it came back meanwhile
        });
    });
    connect(session_, &Session::connectionBack, this, [this] {
        if (!lost_) return;
        setLost(false);
        pill_->setState(tr("Connected"), StatusPill::State::Good);
        updatePill();
    });

    pill_->setBusy(true);
    pill_->setState(tr("Connecting…"), StatusPill::State::Warning);
    if (query_->currentPage().isEmpty() && !query_->currentTab()) {
        // Over SSH the wait is mostly the SSH host's, so it's named too.
        const rowan::SshSettings& ssh = params_.profile.ssh;
        showMessage(QStringLiteral("plug"), ssh.enabled ? tr("Connecting to %1 through %2…").arg(params_.profile.host, ssh.host)
                                                        : tr("Connecting to %1…").arg(params_.profile.host));
        showingConnecting_ = true;
    }
    if (metrics_) metrics_->setConnection(params_);  // the board follows a reconnect or a database switch
    session_->open(params_);
}

void Workspace::showMessage(const QString& icon, const QString& text) {
    showingConnecting_ = false;
    ts_->message->setIcon(icon);
    ts_->message->setText(text);
    if (ts_->mode == ModeData && !(ts_->stack->currentWidget() == ts_->gridPage && !ts_->currentTable.isEmpty()))
        ts_->stack->setCurrentWidget(ts_->message);
}

void Workspace::showDatabases(const QStringList& names) {
    databases_ = names;
    refreshPalette();
    if (!databaseSheet_->isOpen()) return;
    // An older list can still arrive first; the pick waits for the one that has it.
    if (!databaseSelect_.isEmpty() && names.contains(databaseSelect_)) {
        databaseSheet_->setDatabases(names, databaseSelect_);
        databaseSheet_->showList();
        databaseSelect_.clear();
    } else {
        databaseSheet_->setDatabases(names, databaseSheet_->selected());
    }
}

// Every schema's tables go to Open Anything; the sidebar shows one schema at a time.
// The sidebar's list: every schema's items, or with lazy loading only the shown one's.
void Workspace::loadSchemaItems() {
    if (!session_) return;
    const bool lazy = sidebarPanel_->itemsOptions().lazyLoad;
    session_->loadSchemas(lazy ? (itemsSchema_.isEmpty() ? QStringLiteral("public") : itemsSchema_) : QString());
}

void Workspace::showSchemas(const QList<SchemaInfo>& incoming) {
    // A schema listed by name only shows the items it had from an earlier read,
    // and stays unread so choosing it reads them again.
    QList<SchemaInfo> all = incoming;
    for (SchemaInfo& schema : all) {
        if (schema.loaded) continue;
        for (const SchemaInfo& before : std::as_const(allSchemas_))
            if (before.name == schema.name) schema.tables = before.tables;
    }
    allSchemas_ = all;
    QList<SchemaInfo> schemas;
    const bool system = sidebarPanel_->itemsOptions().includeSystem;
    for (const SchemaInfo& schema : all)
        if (system || !schema.system) schemas.append(schema);
    schemas_ = schemas;
    tableKinds_.clear();
    QStringList names;
    for (const SchemaInfo& schema : schemas) {
        names.append(schema.name);
        for (const TableInfo& table : schema.tables) {
            estimates_.insert(pageKey(table.ref), table.estimatedRows);
            tableKinds_.insert(pageKey(table.ref), table.kind);
        }
    }
    if (!names.contains(itemsSchema_))
        itemsSchema_ = names.contains(QStringLiteral("public")) ? QStringLiteral("public") : names.value(0);
    sidebarPanel_->setSchemas(names, itemsSchema_);
    fillItems();
    if (savedModel_->rowCount() == 0) loadSavedQueries();
    refreshOverview();  // one shown before the items came
    // A table opened before the list came has its estimate now.
    if (!ts_->currentTable.isEmpty() && ts_->estimatedRows < 0) {
        const auto open = ts_->pageTables.constFind(ts_->view->currentPage());
        if (open != ts_->pageTables.constEnd()) ts_->estimatedRows = estimates_.value(pageKey(*open), -1);
        if (ts_->estimatedRows >= 0 && ts_->mode == ModeData) startCount(false);
    }
    refreshPalette();
}

QString Workspace::itemsKey(const QString& what) const {
    return QStringLiteral("sidebar/%1/").arg(what) + widthsKey().section(u'/', 1, 2);
}

static QString functionKey(const QString& schema, const QString& name, const QString& types) {
    return QStringLiteral("fn:%1.%2(%3)").arg(schema, name, types);
}

void Workspace::rememberRecent(const TableRef& table) {
    if (table.name.isEmpty() || isDraftTable(table)) return;
    QStringList recent = QSettings().value(itemsKey(QStringLiteral("recent"))).toStringList();
    const QString key = pageKey(table);
    if (recent.value(0) == key) return;
    recent.removeAll(key);
    recent.prepend(key);
    while (recent.size() > kRecentKept) recent.removeLast();
    QSettings().setValue(itemsKey(QStringLiteral("recent")), recent);
    if (!sidebarPanel_->itemsOptions().showRecent) return;
    // Not while the pointer is on the list: Recent growing would push the rows under
    // it down, into the next click. It catches up once the pointer leaves.
    QWidget* list = sidebarPanel_->view(WorkspaceSidebar::Items)->viewport();
    if (list->underMouse()) {
        if (!recentWaiting_) list->installEventFilter(this);
        recentWaiting_ = true;
        return;
    }
    QTimer::singleShot(0, this, &Workspace::fillItems);
}

QStringList Workspace::pinnedItems() const { return QSettings().value(itemsKey(QStringLiteral("pins"))).toStringList(); }

void Workspace::setPinned(const QString& key, bool pinned) {
    QStringList pins = pinnedItems();
    pins.removeAll(key);
    if (pinned) pins.append(key);
    QSettings().setValue(itemsKey(QStringLiteral("pins")), pins);
    fillItems();
}

QList<Workspace::ItemGroup> Workspace::itemGroups() const {
    QList<ItemGroup> out;
    const QJsonArray groups = QJsonDocument::fromJson(QSettings().value(itemsKey(QStringLiteral("groups"))).toByteArray()).array();
    for (const QJsonValue& g : groups) {
        ItemGroup group;
        group.name = g[QStringLiteral("name")].toString();
        for (const QJsonValue& item : g[QStringLiteral("items")].toArray()) group.items.append(item.toString());
        if (!group.name.isEmpty()) out.append(group);
    }
    return out;
}

void Workspace::setItemGroups(const QList<ItemGroup>& groups) {
    QJsonArray out;
    for (const ItemGroup& g : groups)
        out.append(QJsonObject{{"name", g.name}, {"items", QJsonArray::fromStringList(g.items)}});
    QSettings().setValue(itemsKey(QStringLiteral("groups")), QJsonDocument(out).toJson(QJsonDocument::Compact));
    fillItems();
}

void Workspace::newGroup(const QString& firstItem) {
    prompt_->ask(tr("New Group"), tr("Groups gather items in the sidebar. Nothing changes on the server."), tr("Group name"),
                 tr("Group"), false, tr("Create"), [this, firstItem](bool accepted, const QString& text) {
        const QString name = text.trimmed();
        if (!accepted || name.isEmpty()) return;
        QList<ItemGroup> groups = itemGroups();
        for (const ItemGroup& g : groups)
            if (g.name == name) return;
        for (ItemGroup& g : groups) g.items.removeAll(firstItem);
        groups.append({name, firstItem.isEmpty() ? QStringList() : QStringList{firstItem}});
        setItemGroups(groups);
    });
}

void Workspace::moveToGroup(const QString& item, const QString& group) {
    QList<ItemGroup> groups = itemGroups();
    for (ItemGroup& g : groups) {
        g.items.removeAll(item);
        if (g.name == group) g.items.append(item);
    }
    setItemGroups(groups);
}

void Workspace::renameGroup(const QString& group) {
    prompt_->ask(tr("Rename Group"), {}, tr("Group name"), group, false, tr("Rename"), [this, group](bool accepted, const QString& text) {
        const QString name = text.trimmed();
        if (!accepted || name.isEmpty() || name == group) return;
        QList<ItemGroup> groups = itemGroups();
        for (const ItemGroup& g : groups)
            if (g.name == name) return;
        for (ItemGroup& g : groups)
            if (g.name == group) g.name = name;
        setItemGroups(groups);
    });
}

void Workspace::removeGroup(const QString& group) {
    QList<ItemGroup> groups = itemGroups();
    groups.erase(std::remove_if(groups.begin(), groups.end(), [&](const ItemGroup& g) { return g.name == group; }), groups.end());
    setItemGroups(groups);
}

// Recent, Pinned and the user's groups first, then Tables, Views and Functions
// with whatever the groups and pins took out of them.
void Workspace::fillItems() {
    tree_->clear();
    const SchemaInfo* schema = nullptr;
    for (const SchemaInfo& s : std::as_const(schemas_))
        if (s.name == itemsSchema_) schema = &s;
    if (!schema) return;
    const ItemsOptions& options = sidebarPanel_->itemsOptions();

    // Columns per table, from the catalog, when asked for.
    QHash<QString, QList<rowan::CatalogColumn>> columnsOf;
    if (catalog_ && options.columns != ItemsOptions::Columns::Off)
        for (const rowan::CatalogTable& t : catalog_->tables) {
            QList<rowan::CatalogColumn> columns = t.columns;
            if (options.columns == ItemsOptions::Columns::Alphabetical)
                std::sort(columns.begin(), columns.end(), [](const auto& l, const auto& r) {
                    return QString::compare(l.name, r.name, Qt::CaseInsensitive) < 0;
                });
            columnsOf.insert(pageKey(t.ref), columns);
        }

    const auto tableItem = [&](const TableInfo& table, bool showSchema) {
        auto* item = new QStandardItem(showSchema ? table.ref.schema + QLatin1Char('.') + table.ref.name : table.ref.name);
        item->setData(tableIcon(table.kind), sidebar::IconRole);
        item->setData(shortCount(table.estimatedRows), sidebar::CountRole);
        QStringList tip;
        if (table.estimatedRows >= 0) tip.append(counted(table.estimatedRows, tr("About 1 row"), tr("About %1 rows")));
        if (table.totalBytes > 0) tip.append(formatBytes(table.totalBytes));
        if (!table.comment.isEmpty()) tip.append(table.comment);
        item->setToolTip(tip.join(QStringLiteral(" · ")));
        item->setData(KindTable, kKindRole);
        item->setData(table.ref.schema, kSchemaRole);
        item->setData(table.ref.name, kNameRole);
        for (const rowan::CatalogColumn& c : columnsOf.value(pageKey(table.ref))) {
            auto* column = new QStandardItem(c.name);
            column->setData(QStringLiteral("columns-2"), sidebar::IconRole);
            column->setData(c.type, sidebar::CountRole);
            column->setData(KindColumn, kKindRole);
            column->setData(table.ref.schema, kSchemaRole);
            column->setFlags(Qt::ItemIsEnabled);
            item->appendRow(column);
        }
        return item;
    };
    const auto functionItem = [&](const rowan::CatalogFunction& f) {
        auto* item = new QStandardItem(QStringLiteral("%1(%2)").arg(f.name, f.arguments));
        item->setData(QStringLiteral("square-function"), sidebar::IconRole);
        item->setData(KindFunction, kKindRole);
        item->setData(f.schema, kSchemaRole);
        item->setData(f.name, kSqlRole);
        item->setData(f.name, kNameRole);
        item->setData(argumentTypes(f.arguments), kArgumentsRole);
        item->setToolTip(tr("Returns %1").arg(f.result));
        return item;
    };
    const auto objectItem = [&](const rowan::CatalogObject& o, bool type) {
        auto* item = new QStandardItem(o.name);
        item->setData(type ? QStringLiteral("shapes") : QStringLiteral("list-ordered"), sidebar::IconRole);
        item->setData(type ? KindType : KindSequence, kKindRole);
        item->setData(o.schema, kSchemaRole);
        item->setData(o.name, kNameRole);
        item->setToolTip(type ? tr("A %1 type").arg(o.detail) : tr("Sequence · %1").arg(o.detail));
        return item;
    };
    const auto addSection = [this](const QString& label, const QList<QStandardItem*>& rows, const QString& overview = {},
                                   const QString& group = {}) {
        if (rows.isEmpty() && group.isEmpty()) return;
        QStandardItem* header = sectionItem(label);
        header->setData(QString::number(rows.size()), sidebar::CountRole);
        if (!overview.isEmpty()) {
            header->setData(overview, kSectionKindRole);
            header->setToolTip(tr("Click to see them all"));
        }
        if (!group.isEmpty()) {
            header->setData(group, kGroupRole);
            header->setData(QStringLiteral("folder"), sidebar::IconRole);
        }
        tree_->appendRow(header);
        for (QStandardItem* row : rows) tree_->appendRow(row);
    };

    // Every item of this schema, by key, so groups and pins can take theirs.
    QMap<QString, const TableInfo*> tables;
    for (const TableInfo& t : schema->tables) tables.insert(pageKey(t.ref), &t);
    QMap<QString, const rowan::CatalogFunction*> functions, procedures;
    QMap<QString, const rowan::CatalogObject*> sequences, types;
    if (catalog_ && options.showFunctions) {
        for (const auto* list : {&catalog_->functions, &catalog_->triggerFunctions})
            for (const rowan::CatalogFunction& f : *list)
                if (f.schema == itemsSchema_) functions.insert(functionKey(f.schema, f.name, argumentTypes(f.arguments)), &f);
        for (const rowan::CatalogFunction& f : catalog_->procedures)
            if (f.schema == itemsSchema_)
                procedures.insert(QStringLiteral("proc:%1.%2(%3)").arg(f.schema, f.name, argumentTypes(f.arguments)), &f);
    }
    if (catalog_ && options.showSequences)
        for (const rowan::CatalogObject& o : catalog_->sequences)
            if (o.schema == itemsSchema_) sequences.insert(QStringLiteral("seq:") + o.schema + QLatin1Char('.') + o.name, &o);
    if (catalog_ && options.showTypes)
        for (const rowan::CatalogObject& o : catalog_->userTypes)
            if (o.schema == itemsSchema_) types.insert(QStringLiteral("type:") + o.schema + QLatin1Char('.') + o.name, &o);
    const auto procedureItem = [&](const rowan::CatalogFunction& f) {
        QStandardItem* item = functionItem(f);
        item->setData(QStringLiteral("square-terminal"), sidebar::IconRole);
        item->setData(KindProcedure, kKindRole);
        item->setToolTip(tr("Procedure"));
        return item;
    };
    const auto itemFor = [&](const QString& key, bool extra) -> QStandardItem* {
        QStandardItem* item = nullptr;
        if (const auto t = tables.constFind(key); t != tables.constEnd()) item = tableItem(**t, false);
        else if (const auto f = functions.constFind(key); f != functions.constEnd()) item = functionItem(**f);
        else if (const auto p = procedures.constFind(key); p != procedures.constEnd()) item = procedureItem(**p);
        else if (const auto q = sequences.constFind(key); q != sequences.constEnd()) item = objectItem(**q, false);
        else if (const auto t = types.constFind(key); t != types.constEnd()) item = objectItem(**t, true);
        if (item && extra) item->setData(true, kExtraRole);
        return item;
    };
    QSet<QString> taken;

    if (options.showRecent) {
        QList<QStandardItem*> rows;
        for (const QString& key : QSettings().value(itemsKey(QStringLiteral("recent"))).toStringList()) {
            if (rows.size() >= kRecentShown) break;
            const auto kind = tableKinds_.constFind(key);
            if (kind == tableKinds_.constEnd()) continue;  // gone since
            TableInfo info;
            info.ref = tableOfKey(key);
            info.kind = *kind;
            for (const SchemaInfo& s : std::as_const(schemas_))
                for (const TableInfo& t : s.tables)
                    if (pageKey(t.ref) == key) info = t;
            QStandardItem* item = tableItem(info, info.ref.schema != itemsSchema_);
            item->setData(true, kExtraRole);
            rows.append(item);
        }
        addSection(tr("Recent"), rows);
    }
    {
        QList<QStandardItem*> rows;
        for (const QString& key : pinnedItems())
            if (QStandardItem* item = itemFor(key, false)) {
                item->setData(true, kPinnedRole);
                rows.append(item);
                taken.insert(key);
            }
        addSection(tr("Pinned"), rows);
    }
    for (const ItemGroup& group : itemGroups()) {
        QList<QStandardItem*> rows;
        for (const QString& key : group.items) {
            if (taken.contains(key)) continue;
            if (QStandardItem* item = itemFor(key, false)) {
                item->setData(group.name, kGroupRole);
                rows.append(item);
                taken.insert(key);
            }
        }
        addSection(group.name, rows, {}, group.name);
    }
    for (const bool views : {false, true}) {
        QList<QStandardItem*> rows;
        for (const TableInfo& table : schema->tables)
            if (isView(table.kind) == views && !taken.contains(pageKey(table.ref))) rows.append(tableItem(table, false));
        addSection(views ? tr("Views") : tr("Tables"), rows, views ? QStringLiteral("views") : QStringLiteral("tables"));
    }
    {
        QList<QStandardItem*> rows;
        for (auto it = functions.constBegin(); it != functions.constEnd(); ++it)
            if (!taken.contains(it.key())) rows.append(functionItem(**it));
        std::sort(rows.begin(), rows.end(), [](QStandardItem* l, QStandardItem* r) { return l->text() < r->text(); });
        addSection(tr("Functions"), rows, QStringLiteral("functions"));
    }
    {
        QList<QStandardItem*> rows;
        for (auto it = procedures.constBegin(); it != procedures.constEnd(); ++it)
            if (!taken.contains(it.key())) rows.append(procedureItem(**it));
        addSection(tr("Procedures"), rows, QStringLiteral("procedures"));
    }
    for (const bool type : {false, true}) {
        QList<QStandardItem*> rows;
        const auto& map = type ? types : sequences;
        for (auto it = map.constBegin(); it != map.constEnd(); ++it)
            if (!taken.contains(it.key())) rows.append(objectItem(**it, type));
        addSection(type ? tr("Types") : tr("Sequences"), rows, type ? QStringLiteral("types") : QStringLiteral("sequences"));
    }
    const auto open = ts_->pageTables.constFind(ts_->view->currentPage());
    if (open != ts_->pageTables.constEnd() && open->schema == itemsSchema_) selectInSidebar(*open);
}

// A section header's items as a tab of their own.
void Workspace::openOverview(const QString& schema, const QString& section) {
    openOtherPage(kOverviewPrefix + schema + QLatin1Char('/') + section, true);
}

// The tabs that aren't a table or an editor: the board, a diagram, a schema's overview.
// select false puts one in behind, unloaded until it's clicked; false back when the key isn't one.
bool Workspace::openOtherPage(const QString& key, bool select) {
    if (key == kMetricsPage) {
        ts_->view->openPage(key, tr("Metrics Board"), QStringLiteral("layout-dashboard"), select);
        return true;
    }
    if (key.startsWith(kDiagramPrefix)) {
        const QString schema = key.mid(kDiagramPrefix.size());
        if (schema.isEmpty()) return false;
        ts_->view->openPage(key, tr("Diagram · %1").arg(schema), QStringLiteral("workflow"), select);
        return true;
    }
    if (key.startsWith(kOverviewPrefix)) {
        static const QMap<QString, std::pair<const char*, const char*>> sections{
            {"tables", {QT_TR_NOOP("Tables"), "table-2"}},          {"views", {QT_TR_NOOP("Views"), "eye"}},
            {"functions", {QT_TR_NOOP("Functions"), "square-function"}}, {"procedures", {QT_TR_NOOP("Procedures"), "square-terminal"}},
            {"sequences", {QT_TR_NOOP("Sequences"), "list-ordered"}}, {"types", {QT_TR_NOOP("Types"), "shapes"}}};
        const QString rest = key.mid(kOverviewPrefix.size());
        const QString schema = rest.section(u'/', 0, -2), section = rest.section(u'/', -1);
        const auto it = sections.constFind(section);
        if (schema.isEmpty() || it == sections.constEnd()) return false;
        ts_->view->openPage(key, tr("%1 · %2").arg(tr(it->first), schema), QString::fromLatin1(it->second), select);
        return true;
    }
    return false;
}

void Workspace::showItemOverview(const QString& key) {
    const QString rest = key.mid(kOverviewPrefix.size());
    const QString schema = rest.section(u'/', 0, 0), section = rest.section(u'/', 1);
    remember(QStringLiteral("page:") + key);
    if (ts_->mode != ModeQuery && !ts_->openTable.name.isEmpty()) saveViewState();
    if (ts_->saveWidthsTimer->isActive()) saveWidths();
    ts_->model->abandon();
    ts_->currentTable.clear();
    ts_->openTable = {};
    overviewSchema_ = schema;
    ts_->mode = ModeData;
    ts_->filterRow->hide();
    ts_->tableBar->hide();
    ts_->readOnlyNotice->hide();
    QList<TableInfo> items;
    for (const SchemaInfo& s : std::as_const(schemas_))
        if (s.name == schema) items = s.tables;
    if (section == u"functions") {
        QList<rowan::CatalogFunction> all;
        if (catalog_) all = catalog_->functions + catalog_->triggerFunctions;
        overview_->showFunctions(schema, all);
    } else if (section == u"procedures") {
        overview_->showFunctions(schema, catalog_ ? catalog_->procedures : QList<rowan::CatalogFunction>(), true);
    } else if (section == u"sequences" || section == u"types") {
        overview_->showObjects(schema, catalog_ ? (section == u"types" ? catalog_->userTypes : catalog_->sequences)
                                                : QList<rowan::CatalogObject>(),
                               section == u"types");
    } else {
        overview_->showTables(schema, items, section == u"views");
    }
    if (ts_->stack->indexOf(overview_) < 0) ts_->stack->addWidget(overview_);  // a split pane's, this time
    ts_->stack->setCurrentWidget(overview_);
    sidebarPanel_->view(WorkspaceSidebar::Items)->setCurrentIndex({});
    updatePill();
    updateExportButton();
}

// An overview in front, filled again: a restored one showed before there was anything to list.
void Workspace::refreshOverview() {
    for (TableSurface* surface : QList<TableSurface*>(surfaces_)) {
        const QString key = surface->view->currentPage();
        if (!key.startsWith(kOverviewPrefix) || surface->stack->currentWidget() != overview_) continue;
        SurfaceScope scope(this, surface);
        showItemOverview(key);
    }
}

void Workspace::loadSavedQueries() {
    rowan::QueryLibrary::instance().list(query_->connectionId(), params_.profile.name, this,
        [this](const rowan::QueryListing& listing) { showSavedQueries(listing); });
}

std::function<QString()>& Workspace::folderChooser() {
    static std::function<QString()> chooser = [] {
        return QFileDialog::getExistingDirectory(QApplication::activeWindow(), QObject::tr("Add a Shared Folder to Queries"));
    };
    return chooser;
}

std::function<void(const QString&)>& Workspace::revealer() {
    static std::function<void(const QString&)> reveal = [](const QString& path) {
        const QString native = QDir::toNativeSeparators(path);
        if (QFileInfo(path).isDir()) QProcess::startDetached(QStringLiteral("explorer.exe"), {native});
        else QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,") + native});
    };
    return reveal;
}

// The connection's own folder, where + and Add to Queries put queries.
QString Workspace::ownQueriesRoot() {
    for (const rowan::QueryPlace& place : std::as_const(listing_.places))
        if (place.kind == rowan::QueryPlace::Connection) return place.root;
    return rowan::QueryLibrary::instance().placeFor(query_->connectionId(), params_.profile.name);
}

// This connection's folders and queries at the top; every connection's and each
// shared folder under a row of their own. Folders first, then queries, in the sort
// the Queries settings pick.
void Workspace::showSavedQueries(const rowan::QueryListing& listing) {
    listing_ = listing;
    saved_.clear();
    for (const rowan::SavedQuery& query : listing.queries) saved_.insert(query.path, query);
    savedModel_->clear();

    QList<rowan::SavedQuery> sorted = listing.queries;
    const auto sort = rowan::QueryLibrary::instance().sort();
    std::stable_sort(sorted.begin(), sorted.end(), [sort](const rowan::SavedQuery& a, const rowan::SavedQuery& b) {
        if (sort == rowan::QueryLibrary::Sort::Created && a.created != b.created) return a.created > b.created;
        if (sort == rowan::QueryLibrary::Sort::Modified && a.modified != b.modified) return a.modified > b.modified;
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    const auto place = [](QStandardItem* item, const QString& root, const QString& folder) {
        item->setData(root, QueriesModel::RootRole);
        item->setData(folder, QueriesModel::FolderRole);
    };
    for (const rowan::QueryPlace& where : listing.places) {
        const QStringList folders = listing.folders.value(where.root);
        bool used = !folders.isEmpty();
        for (const rowan::SavedQuery& query : listing.queries) used |= query.root == where.root;
        QStandardItem* top = savedModel_->invisibleRootItem();
        if (where.kind != rowan::QueryPlace::Connection) {
            if (where.kind == rowan::QueryPlace::Everywhere && !used) continue;  // nothing there yet
            top = new QStandardItem(where.kind == rowan::QueryPlace::Everywhere ? tr("All Connections") : where.title);
            top->setData(where.kind == rowan::QueryPlace::Everywhere ? QStringLiteral("globe") : QStringLiteral("folder-sync"),
                         sidebar::IconRole);
            top->setData(KindQueryPlace, kKindRole);
            top->setData(int(where.kind), kPlaceKindRole);
            top->setToolTip(QDir::toNativeSeparators(where.root));
            top->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled);
            place(top, where.root, {});
            savedModel_->appendRow(top);
        }
        QHash<QString, QStandardItem*> made;
        for (const QString& folder : folders) {  // sorted, so a parent comes before what's in it
            auto* item = new QStandardItem(folder.section(u'/', -1));
            item->setData(QStringLiteral("folder"), sidebar::IconRole);
            item->setData(KindQueryFolder, kKindRole);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled);
            place(item, where.root, folder);
            QStandardItem* parent = folder.contains(u'/') ? made.value(folder.section(u'/', 0, -2), top) : top;
            parent->appendRow(item);
            made.insert(folder, item);
        }
        for (const rowan::SavedQuery& query : std::as_const(sorted)) {
            if (query.root != where.root) continue;
            auto* item = new QStandardItem(query.name);
            item->setData(QStringLiteral("star"), sidebar::IconRole);
            item->setData(KindSavedQuery, kKindRole);
            item->setData(query.path, QueriesModel::PathRole);
            place(item, where.root, query.folder);
            if (!query.keywords.isEmpty()) item->setData(query.keywords.join(QStringLiteral(", ")), sidebar::CountRole);
            QString tip = query.sql.trimmed().left(kQueryTipChars);
            if (!query.keywords.isEmpty()) tip += QStringLiteral("\n\n") + tr("Keywords: %1").arg(query.keywords.join(QStringLiteral(", ")));
            item->setToolTip(tip);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
            (query.folder.isEmpty() ? top : made.value(query.folder, top))->appendRow(item);
        }
    }
    sidebarPanel_->expandAll(WorkspaceSidebar::Queries);

    // Their keywords, for autocomplete.
    QList<CompletionSource::KeywordQuery> keywords;
    for (const rowan::SavedQuery& query : std::as_const(sorted))
        if (query.complete)  // never insert only the start of a huge file
            for (const QString& keyword : query.keywords) keywords.append({keyword, query.name, query.sql});
    completion_->setKeywordQueries(keywords);
}

void Workspace::showQueriesMenu(const QPoint& pos) {
    uikit::SidebarTree* view = sidebarPanel_->view(WorkspaceSidebar::Queries);
    const QModelIndex index = sidebarPanel_->sourceIndex(WorkspaceSidebar::Queries, view->indexAt(pos));
    const int kind = index.data(kKindRole).toInt();
    const QString root = index.data(QueriesModel::RootRole).toString();
    const QString folder = index.data(QueriesModel::FolderRole).toString();
    QMenu menu(this);
    if (kind == KindSavedQuery) {
        const QString path = index.data(QueriesModel::PathRole).toString();
        if (!saved_.contains(path)) return;
        menu.addAction(tr("Run"), this, [this, path] { runSaved(path); });
        menu.addAction(tr("Copy"), this, [this, path] { copySaved(path); });
        menu.addAction(tr("Edit/Rename…"), this, [this, path] { editSaved(path); });
        menu.addSeparator();
        menu.addAction(tr("Open File in Tab"), this, [this, path] {
            if (saved_.contains(path)) query_->openSaved(saved_[path]);
        });
        menu.addAction(tr("Insert into SQL Editor"), this, [this, path] { insertSaved(path); });
        menu.addAction(tr("Show in Explorer"), this, [path] { revealer()(path); });
        // Import…: the query's file through the SQL dump import.
        menu.addAction(tr("Import…"), this, [this, path] { importFile(rowan::import::Kind::Sql, path); })
            ->setEnabled(!params_.profile.readOnly());
        menu.addSeparator();
        menu.addAction(tr("Delete"), this, [this, path] { deleteSaved(path); });
    } else if (kind == KindQueryFolder) {
        menu.addAction(tr("New Query…"), this, [this, root, folder] { newSaved(root, folder); });
        menu.addAction(tr("New Folder…"), this, [this, root, folder] { newQueryFolder(root, folder); });
        menu.addAction(tr("Edit/Rename…"), this, [this, root, folder] { renameQueryFolder(root, folder); });
        menu.addAction(tr("Show in Explorer"), this, [root, folder] { revealer()(root + u'/' + folder); });
        menu.addSeparator();
        menu.addAction(tr("Delete"), this, [this, root, folder] { deleteQueryFolder(root, folder); });
    } else if (kind == KindQueryPlace) {
        menu.addAction(tr("New Query…"), this, [this, root] { newSaved(root, {}); });
        menu.addAction(tr("New Folder…"), this, [this, root] { newQueryFolder(root, {}); });
        menu.addAction(tr("Show in Explorer"), this, [root] { revealer()(root); });
        if (index.data(kPlaceKindRole).toInt() == int(rowan::QueryPlace::Shared)) {
            menu.addSeparator();
            // The folder and its files stay where they are.
            menu.addAction(tr("Remove Shared Folder"), this,
                           [root] { rowan::QueryLibrary::instance().removeSharedFolder(root); });
        }
    } else {
        QMenu* add = menu.addMenu(tr("New"));
        add->addAction(tr("File…"), this, [this] { newSaved(ownQueriesRoot(), {}); });
        add->addAction(tr("Folder…"), this, [this] { newQueryFolder(ownQueriesRoot(), {}); });
        add->addSeparator();
        add->addAction(tr("Add a Shared Folder to Queries…"), this, &Workspace::addSharedFolder);
    }
    menu.exec(view->viewport()->mapToGlobal(pos));
}

// The settings button's menu on the Queries tab: Sort By and Auto Save Queries.
void Workspace::showQueriesSettings(QMenu* menu) {
    rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
    QMenu* sort = menu->addMenu(tr("Sort By"));
    auto* group = new QActionGroup(sort);
    using Sort = rowan::QueryLibrary::Sort;
    for (const auto& [title, value] : {std::pair{tr("Name"), Sort::Name}, std::pair{tr("Date Created"), Sort::Created},
                                       std::pair{tr("Date Modified"), Sort::Modified}}) {
        QAction* action = sort->addAction(title);
        action->setCheckable(true);
        action->setChecked(library.sort() == value);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [value] { rowan::QueryLibrary::instance().setSort(value); });
    }
    QAction* autosave = menu->addAction(tr("Auto Save Queries"));
    autosave->setCheckable(true);
    autosave->setChecked(library.autosave());
    autosave->setToolTip(tr("Edits in a saved query's tab are written to its file as you type"));
    connect(autosave, &QAction::toggled, this, [](bool on) { rowan::QueryLibrary::instance().setAutosave(on); });
    menu->addAction(tr("Add a Shared Folder to Queries…"), this, &Workspace::addSharedFolder);
}

void Workspace::runSaved(const QString& path) {
    if (!saved_.contains(path)) return;
    // A file that can't be opened says so; the tab that was showing mustn't run instead.
    query_->openSaved(saved_[path], [](QueryTab* tab) {
        if (tab) tab->runAll();
    });
}

// A saved query's whole text. The list holds only the start of a big file, so that
// one is read in full, off the UI thread; one that can't be read says why.
void Workspace::withSavedSql(const QString& path, std::function<void(const QString& sql)> use) {
    if (!saved_.contains(path)) return;
    const rowan::SavedQuery& query = saved_[path];
    if (query.complete) {
        use(query.sql);
        return;
    }
    const QString name = query.name;
    rowan::QueryLibrary::instance().read(path, this, [this, name, use = std::move(use)](const rowan::QueryLibrary::SqlFile& read) {
        if (read.ok) use(read.text);
        else confirm_->ask(tr("Couldn't read \"%1\"").arg(name), read.error, {tr("OK")}, [](int) {});
    });
}

void Workspace::copySaved(const QString& path) {
    withSavedSql(path, [](const QString& sql) { QGuiApplication::clipboard()->setText(sql); });
}

void Workspace::insertSaved(const QString& path) {
    withSavedSql(path, [this](const QString& sql) { query_->newTab(sql); });
}

void Workspace::newSaved(const QString& root, const QString& folder) {
    queryEdit_->present(tr("New Query"), {}, folder, listing_.folders.value(root), {}, {},
                        [this, root](const QString& name, const QString& folder, const QStringList& keywords, const QString& sql) {
        rowan::QueryLibrary::instance().create(root, folder, name, sql, keywords, this, [this](const QString&, const QString& error) {
            if (!error.isEmpty()) showMessage(QStringLiteral("circle-alert"), tr("Couldn't save the query: %1").arg(error));
        });
    });
}

void Workspace::editSaved(const QString& path) {
    if (!saved_.contains(path)) return;
    const rowan::SavedQuery query = saved_[path];
    queryEdit_->present(tr("Edit Query"), query.name, query.folder, listing_.folders.value(query.root), query.keywords,
                        query.sql, [this, path, query](const QString& name, const QString& folder, const QStringList& keywords,
                                                       const QString& sql) {
        // A file too big to list whole shows only its start: its text is kept as it is.
        if (!query.complete && sql != query.sql) {
            showMessage(QStringLiteral("circle-alert"), tr("\"%1\" is too big to edit here. Open it in a tab to change its text.").arg(query.name));
            return;
        }
        const QString text = query.complete ? sql : QString();
        rowan::QueryLibrary::instance().edit(path, name, folder, keywords, text, this, [this](const QString&, const QString& error) {
            if (!error.isEmpty()) showMessage(QStringLiteral("circle-alert"), tr("Couldn't save the query: %1").arg(error));
        });
    });
}

void Workspace::deleteSaved(const QString& path) {
    if (!saved_.contains(path)) return;
    confirm_->ask(tr("Delete \"%1\"?").arg(saved_[path].name), tr("Its file goes to the Recycle Bin."),
                  {tr("Cancel"), tr("Delete")}, [path](int choice) {
        if (choice == 1) rowan::QueryLibrary::instance().remove(path);
    }, 1);
}

void Workspace::newQueryFolder(const QString& root, const QString& parent) {
    prompt_->ask(tr("New Folder"), {}, tr("Folder name"), tr("New Folder"), false, tr("Create"),
                 [root, parent](bool accepted, const QString& text) {
        const QString name = text.trimmed();
        if (!accepted || name.isEmpty()) return;
        rowan::QueryLibrary::instance().createFolder(root, parent.isEmpty() ? name : parent + u'/' + name);
    });
}

void Workspace::renameQueryFolder(const QString& root, const QString& folder) {
    prompt_->ask(tr("Rename Folder"), {}, tr("Folder name"), folder.section(u'/', -1), false, tr("Rename"),
                 [root, folder](bool accepted, const QString& text) {
        const QString name = text.trimmed();
        if (accepted && !name.isEmpty()) rowan::QueryLibrary::instance().renameFolder(root, folder, name);
    });
}

void Workspace::deleteQueryFolder(const QString& root, const QString& folder) {
    int count = 0;
    for (const rowan::SavedQuery& query : std::as_const(saved_))
        count += query.root == root && (query.folder == folder || query.folder.startsWith(folder + u'/'));
    const QString text = count ? counted(count, tr("Its query goes to the Recycle Bin with it."), tr("Its %1 queries go to the Recycle Bin with it."))
                               : tr("It goes to the Recycle Bin.");
    confirm_->ask(tr("Delete the folder \"%1\"?").arg(folder.section(u'/', -1)), text, {tr("Cancel"), tr("Delete")},
                  [root, folder](int choice) {
        if (choice == 1) rowan::QueryLibrary::instance().removeFolder(root, folder);
    }, 1);
}

// A folder of .sql files from elsewhere, like a team's synced one, in every connection's Queries.
void Workspace::addSharedFolder() {
    const QString path = folderChooser()();
    if (!path.isEmpty()) rowan::QueryLibrary::instance().addSharedFolder(path);
}

// Pin to Top and the groups, for any table, view or function.
void Workspace::addArrangeActions(QMenu* menu, const QString& key, const QString& group) {
    menu->addSeparator();
    const bool pinned = pinnedItems().contains(key);
    menu->addAction(pinned ? tr("Unpin from Top") : tr("Pin to Top"), this, [this, key, pinned] { setPinned(key, !pinned); });
    QMenu* groups = menu->addMenu(tr("Move to Group"));
    for (const ItemGroup& g : itemGroups())
        if (g.name != group) groups->addAction(uikit::menuText(g.name), this, [this, key, name = g.name] { moveToGroup(key, name); });
    if (!groups->isEmpty()) groups->addSeparator();
    groups->addAction(tr("New Group…"), this, [this, key] { newGroup(key); });
    if (!group.isEmpty()) menu->addAction(tr("Remove from %1").arg(uikit::menuText(group)), this, [this, key] { moveToGroup(key, {}); });
}

void Workspace::showItemsMenu(const QPoint& pos) {
    uikit::SidebarTree* view = sidebarPanel_->view(WorkspaceSidebar::Items);
    const QModelIndex index = sidebarPanel_->sourceIndex(WorkspaceSidebar::Items, view->indexAt(pos));
    const int kind = index.data(kKindRole).toInt();
    const bool editable = !params_.profile.readOnly();
    const QString group = index.data(kGroupRole).toString();
    QMenu menu(this);
    if (index.data(sidebar::SectionRole).toBool() && !group.isEmpty()) {  // a group's header
        menu.addAction(tr("Rename Group…"), this, [this, group] { renameGroup(group); });
        menu.addAction(tr("Delete Group"), this, [this, group] { removeGroup(group); });
        menu.exec(view->viewport()->mapToGlobal(pos));
        return;
    }
    if (kind == KindProcedure) {
        const TableRef procedure{index.data(kSchemaRole).toString(), itemName(index)};
        const QString arguments = index.data(kArgumentsRole).toString();
        menu.addAction(tr("Open in New Tab"), this,
                       [this, procedure, arguments] { editSource(procedure, rowan::SourceKind::Function, arguments); });
        menu.addAction(tr("Copy Name"), this, [procedure] { QGuiApplication::clipboard()->setText(procedure.name); });
        addArrangeActions(&menu, QStringLiteral("proc:%1.%2(%3)").arg(procedure.schema, procedure.name, arguments), group);
        if (editable) {
            menu.addSeparator();
            menu.addAction(tr("Delete…"), this, [this, procedure, arguments] { dropProcedure(procedure, arguments); });
        }
        menu.exec(view->viewport()->mapToGlobal(pos));
        return;
    }
    if (kind == KindSequence || kind == KindType) {
        const TableRef object{index.data(kSchemaRole).toString(), itemName(index)};
        const bool type = kind == KindType;
        menu.addAction(tr("Open Definition"), this, [this, object, type] {
            editSource(object, type ? rowan::SourceKind::Type : rowan::SourceKind::Sequence, {});
        });
        menu.addAction(tr("Copy Name"), this, [object] { QGuiApplication::clipboard()->setText(object.name); });
        addArrangeActions(&menu, (type ? QStringLiteral("type:") : QStringLiteral("seq:")) + pageKey(object), group);
        if (editable) {
            menu.addSeparator();
            menu.addAction(tr("Delete…"), this, [this, object, type] { dropSequenceOrType(object, type); });
        }
        menu.exec(view->viewport()->mapToGlobal(pos));
        return;
    }
    if (kind == KindFunction) {
        const TableRef function{index.data(kSchemaRole).toString(), index.data(kSqlRole).toString()};
        const QString arguments = index.data(kArgumentsRole).toString();
        menu.addAction(tr("Open in New Tab"), this, [this, function, arguments] { editSource(function, rowan::SourceKind::Function, arguments); });
        menu.addAction(tr("Copy Name"), this, [function] { QGuiApplication::clipboard()->setText(function.name); });
        addArrangeActions(&menu, functionKey(function.schema, function.name, arguments), group);
        if (editable) {
            menu.addSeparator();
            menu.addAction(tr("Delete…"), this, [this, function, arguments] { dropFunction(function, arguments); });
        }
        menu.exec(view->viewport()->mapToGlobal(pos));
        return;
    }
    if (kind != KindTable) {  // empty space or a heading: what + makes
        if (kind == KindColumn) return;
        if (editable) {
            menu.addAction(tr("New Table…"), this, &Workspace::newTable);
            menu.addAction(tr("New View…"), this, [this] { newView(false); });
        }
        menu.addAction(tr("New Item Group…"), this, [this] { newGroup(); });
        menu.exec(view->viewport()->mapToGlobal(pos));
        return;
    }
    const TableRef table{index.data(kSchemaRole).toString(), itemName(index)};
    const auto tableKind = tableKinds_.value(pageKey(table), TableInfo::Kind::Table);
    const bool isTable = tableKind == TableInfo::Kind::Table;
    menu.addAction(tr("Open"), this, [this, table] {
        ts_->nextMode = ModeData;
        openTable(table);
    });
    menu.addAction(tr("Open in New Tab"), this, [this, table] {
        ts_->nextMode = ModeData;
        openTable(table, OpenHow::NewTab);
    });
    menu.addAction(tr("Open Structure"), this, [this, table] {
        ts_->nextMode = ModeStructure;
        openTable(table);
    });
    QMenu* exporting = menu.addMenu(tr("Export"));
    exporting->addAction(tr("Export Tables…"), this, [this, table] { showExportWizard({table}); });
    exporting->addAction(tr("Export This Table with Column Selection…"), this, [this, table] { showExportWizard({table}); });
    if (isTable) {
        QMenu* import = menu.addMenu(tr("Import"));
        import->addAction(tr("From CSV…"), this, [this, table] { showImport(rowan::import::Kind::Csv, table); });
        import->addAction(tr("From JSON…"), this, [this, table] { showImport(rowan::import::Kind::Json, table); });
        import->addAction(tr("From SQL Dump…"), this, [this, table] { showImport(rowan::import::Kind::Sql, table); });
    }
    // Its schema's diagram, picked out in it (Show Diagram).
    menu.addAction(tr("Show Diagram"), this, [this, table] {
        showDiagram(table.schema);
        if (diagram_) diagram_->reveal(rowan::diagram::keyOf(table));
    });
    menu.addSeparator();
    menu.addAction(tr("Copy Name"), this, [table] { QGuiApplication::clipboard()->setText(table.name); });
    QMenu* script = menu.addMenu(tr("Copy Script As"));
    script->addAction(tr("Creation"), this, [this, table] { copyScript(table, Script::Create); });
    script->addAction(tr("Select Top 100"), this, [this, table] { copyScript(table, Script::Select); });
    if (isTable) {
        script->addAction(tr("Insert"), this, [this, table] { copyScript(table, Script::Insert); });
        script->addAction(tr("Truncate"), this, [this, table] { copyScript(table, Script::Truncate); });
    }
    script->addAction(tr("Drop"), this, [this, table] { copyScript(table, Script::Drop); });
    addArrangeActions(&menu, pageKey(table), group);
    if (editable) {
        menu.addSeparator();
        if (isTable) {
            menu.addAction(tr("Clone…"), this, [this, table] { cloneTable(table); });
            QAction* truncate = menu.addAction(tr("Truncate…"), this, [this, table] { truncateTable(table); });
            truncate->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Delete));
            QAction* drop = menu.addAction(tr("Delete…"), this, [this, table] { dropTable(table); });
            drop->setShortcut(QKeySequence::Delete);
        } else if (isView(tableKind)) {
            menu.addAction(tr("Edit View…"), this, [this, table] { editSource(table, rowan::SourceKind::View, {}); });
            if (tableKind == TableInfo::Kind::MaterializedView)
                menu.addAction(tr("Refresh"), this, [this, table] { refreshView(table); });
            QAction* drop = menu.addAction(tr("Delete…"), this, [this, table] { dropView(table); });
            drop->setShortcut(QKeySequence::Delete);
        }
    }
    menu.exec(view->viewport()->mapToGlobal(pos));
}

// ---- Objects: everything here is staged, previewed, and committed with Ctrl+S ----

void Workspace::stageObject(const rowan::ObjectChange& change) {
    pending_.snapshot();
    pending_.stageObject(change);
    updateEditing();
    updateChanges();  // the Commit control shows, as for any staged change
}

bool Workspace::isDraftTable(const TableRef& table) const {
    const rowan::TableDraft* draft = pending_.draft(table);
    return draft && draft->isNew();
}

// ---- Split panes ----

QueryView* Workspace::activeView() const { return activePane_ ? activePane_.data() : query_; }

QString Workspace::panesKey() const { return QStringLiteral("panes/") + widthsKey().section(u'/', 1, 2); }
QString Workspace::paneSizesKey() const { return QStringLiteral("paneSizes/") + widthsKey().section(u'/', 1, 2); }

// Tabs come and go between panes: dropped here, or sent from a tab's menu.
void Workspace::showProcessList(int select) {
    if (!processList_) {
        processList_ = new ProcessList(factory_, host_);
        processList_->setGuard([this](const QStringList& statements, std::function<void()> proceed) {
            guardStatements(statements, std::move(proceed), true);
        });
        processList_->setConfirm([this](const QString& title, const QString& text, const QStringList& buttons,
                                        std::function<void(int)> done, int destructive) {
            confirm_->ask(title, text, buttons, std::move(done), destructive);
        });
        connect(processList_, &ProcessList::quickLookRequested, this,
                [this](const QString& column, const QString& value, const QRect& near) {
            QuickLookContent::Cell cell;
            cell.column = column;
            cell.type = QStringLiteral("text");
            cell.value = value;
            quickLook_->open(cell, near);
        });
        connect(processList_, &ProcessList::killed, this, [this](const QList<int>& pids) {
            showTransientState(pids.size() == 1 ? tr("Asked process %1 to stop").arg(pids[0])
                                                : tr("Asked %1 processes to stop").arg(pids.size()),
                               int(StatusPill::State::Good));
        });
    }
    processList_->present(params_, select);
}

// One board tab per window; opening it again goes to it.
void Workspace::newTab() {
    if (GeneralOptions::instance().newTab() == GeneralOptions::NewTab::Empty) openEmptyTab();
    else activeView()->newTab();
}

void Workspace::openEmptyTab() {
    ts_->view->openPage(kEmptyPrefix + QString::number(++emptyTabs_), tr("New Tab"), QStringLiteral("square"));
}

void Workspace::showEmptyPage() {
    if (ts_->mode != ModeQuery && !ts_->openTable.name.isEmpty()) saveViewState();
    if (ts_->saveWidthsTimer->isActive()) saveWidths();
    ts_->model->abandon();
    ts_->currentTable.clear();
    ts_->openTable = {};
    ts_->mode = ModeData;
    ts_->filterRow->hide();
    ts_->tableBar->hide();
    ts_->readOnlyNotice->hide();
    if (!ts_->emptyTab) {
        const QString editor = uikit::keyText(QKeySequence(Qt::CTRL | Qt::Key_E));
        ts_->emptyTab = new uikit::EmptyState(QStringLiteral("mouse-pointer-click"),
                                              tr("Open a table or view from the sidebar, or press %1 for a SQL editor").arg(editor));
        ts_->emptyTab->setObjectName(QStringLiteral("EmptyTab"));
        ts_->stack->addWidget(ts_->emptyTab);
    }
    ts_->stack->setCurrentWidget(ts_->emptyTab);
    sidebarPanel_->view(WorkspaceSidebar::Items)->setCurrentIndex({});
    updatePill();
    updateExportButton();
}

void Workspace::showMetricsBoard() { openOtherPage(kMetricsPage, true); }

void Workspace::showMetricsPage() {
    remember(QStringLiteral("page:") + kMetricsPage);
    if (ts_->mode != ModeQuery && !ts_->openTable.name.isEmpty()) saveViewState();
    if (ts_->saveWidthsTimer->isActive()) saveWidths();
    ts_->model->abandon();
    ts_->currentTable.clear();
    ts_->openTable = {};
    ts_->mode = ModeData;
    ts_->filterRow->hide();
    ts_->tableBar->hide();
    ts_->readOnlyNotice->hide();
    if (!metrics_) {
        metrics_ = new MetricsBoard(host_, factory_, this);
        metrics_->setConnection(params_);
        metrics_->setImporter([this](const QString& format, const QString& table) {
            const auto kind = format == u"json" ? rowan::import::Kind::Json : format == u"sql" ? rowan::import::Kind::Sql : rowan::import::Kind::Csv;
            showImport(kind, table.isEmpty() ? TableRef{} : TableRef{table.section(u'.', 0, 0), table.section(u'.', 1)});
        });
        // Database: back to the workspace.
        connect(metrics_, &MetricsBoard::backRequested, this, [this] {
            if (QAction* back = registry_->action(QStringLiteral("nav.back")); back && back->isEnabled()) back->trigger();
        });
        if (!BoardStore::instance().boards().isEmpty()) metrics_->showBoard(BoardStore::instance().boards().first().id);
    }
    if (ts_->stack->indexOf(metrics_) < 0) ts_->stack->addWidget(metrics_);
    ts_->stack->setCurrentWidget(metrics_);
    updatePill();
    updateExportButton();
}

// The bell's list, under the bell; again closes it.
void Workspace::showNotifications() {
    if (!notifications_) notifications_ = new NotificationsPopover(host_);
    if (notifications_->isOpen()) {
        notifications_->close();
        return;
    }
    notifications_->present(QRect(bell_->mapTo(host_, QPoint(0, 0)), bell_->size()));
}

void Workspace::showExportWizard(const QList<TableRef>& checked) { openExportWizard(checked, false, int(ExportSheet::Rows::All)); }

// Every table and view across schemas; the table tab's filter and page when it
// came from one.
// The wizard, made once; one still running is left to finish and a fresh one made.
ExportSheet* Workspace::exportSheetFor() {
    if (exportSheet_ && exportSheet_->isRunning()) {
        ExportSheet* old = exportSheet_;
        connect(old, &ExportSheet::finished, old, &QObject::deleteLater);
        connect(old, &ExportSheet::stopped, old, &QObject::deleteLater);
        exportSheet_ = nullptr;
    }
    if (!exportSheet_) {
        exportSheet_ = new ExportSheet(host_, factory_);
        exportSheet_->setConfirm([this](const QString& title, const QString& text, const QStringList& buttons,
                                        std::function<void(int)> done, int destructive) {
            confirm_->ask(title, text, buttons, std::move(done), destructive);
        });
        connect(exportSheet_, &ExportSheet::finished, this, [this](bool ok, const QString& message) {
            if (ok) showTransientState(message, int(StatusPill::State::Good));
        });
        connect(exportSheet_, &ExportSheet::resultsRequested, this, &Workspace::exportResults);
        connect(exportSheet_, &ExportSheet::resultsStopped, this, [this] {
            if (resultExport_ && resultExport_->tab) resultExport_->tab->cancelExport();
        });
    }
    return exportSheet_;
}

void Workspace::openExportWizard(const QList<TableRef>& checked, bool fromTable, int rows) {
    exportSheetFor();
    QList<TableInfo> items;
    for (auto it = tableKinds_.cbegin(); it != tableKinds_.cend(); ++it)
        items.append({{it.key().section(u'.', 0, 0), it.key().section(u'.', 1)}, it.value()});
    std::optional<ExportSheet::Current> current;
    if (fromTable && !ts_->openTable.name.isEmpty()) {
        ExportSheet::Current c;
        c.filtered = ts_->model->exportRequest();
        const rowan::PageRequest& request = c.filtered;
        c.page = c.filtered;
        const int size = ts_->model->pageSize();
        const int top = qMax(0, ts_->grid->rowAt(0) - ts_->model->newRowCount());
        c.page.offset = ts_->model->startOffset() + qint64(top / size) * size;
        c.page.limit = size;
        c.hasFilter = !request.where.isEmpty();
        current = c;
    }
    exportSheet_->present(params_, items, checked, current, ExportSheet::Rows(rows));
}

void Workspace::showImport(rowan::import::Kind kind, const TableRef& target) {
    const QString folder = QSettings().value(QStringLiteral("import/folder"),
                                             QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
    const QString path = ImportSheet::fileChooser()(kind, folder);
    if (path.isEmpty()) return;
    QSettings().setValue(QStringLiteral("import/folder"), QFileInfo(path).absolutePath());
    importFile(kind, path, target);
}

// A history entry's SQL, imported as Import… does: a .sql file of its own.
void Workspace::importSql(const QString& sql) {
    historyImport_ = std::make_unique<QTemporaryFile>(QDir::temp().filePath(QStringLiteral("rowan-history-XXXXXX.sql")));
    if (!historyImport_->open()) {
        showMessage(QStringLiteral("circle-alert"), tr("Couldn't make a file to import from: %1").arg(historyImport_->errorString()));
        return;
    }
    historyImport_->write(sql.toUtf8());
    historyImport_->flush();
    importFile(rowan::import::Kind::Sql, historyImport_->fileName());
}

void Workspace::importFile(rowan::import::Kind kind, const QString& path, const TableRef& target) {
    if (importSheet_ && importSheet_->isRunning()) {
        // Still going in the background: it finishes on its own and goes then.
        ImportSheet* old = importSheet_;
        connect(old, &ImportSheet::finished, old, &QObject::deleteLater);
        connect(old, &ImportSheet::stopped, old, &QObject::deleteLater);
        importSheet_ = nullptr;
    }
    if (!importSheet_) {
        importSheet_ = new ImportSheet(host_, factory_);
        // Safe Mode asks as for any write; the import's statements are listed.
        importSheet_->setGuard([this](const QStringList& statements, std::function<void()> proceed) {
            guardStatements(statements, std::move(proceed), true);
        });
        connect(importSheet_, &ImportSheet::finished, this, [this, sheet = importSheet_](bool ok, const QString& message, const TableRef& table) {
            if (!ok) return;
            showTransientState(message, int(StatusPill::State::Good));
            reloadWorkspace();  // new rows and tables, and their counts
            // Open in Notifications goes to the table it went into.
            if (Job* job = sheet->job(); job && !table.name.isEmpty())
                job->setOpener([guard = QPointer<Workspace>(this), table] {
                    if (guard) guard->openTable(table, OpenHow::NewTab);
                });
        });
    }
    QList<TableRef> tables;
    for (auto it = tableKinds_.cbegin(); it != tableKinds_.cend(); ++it)
        if (it.value() == TableInfo::Kind::Table) tables.append({it.key().section(u'.', 0, 0), it.key().section(u'.', 1)});
    const QString schema = !target.schema.isEmpty() ? target.schema : !itemsSchema_.isEmpty() ? itemsSchema_ : QStringLiteral("public");
    importSheet_->present(kind, path, params_, tables, schema, target);
}

// One schema at a time; the sidebar's, or public, to start.
void Workspace::showDiagram(const QString& schema) {
    QString chosen = schema;
    if (chosen.isEmpty()) chosen = !diagramSchema_.isEmpty() ? diagramSchema_ : !itemsSchema_.isEmpty() ? itemsSchema_ : QStringLiteral("public");
    const QString key = kDiagramPrefix + chosen;
    // A diagram tab already open switches to the schema; else a new one.
    for (const QString& page : ts_->view->pages())
        if (page.startsWith(kDiagramPrefix)) {
            ts_->view->replacePage(page, key, tr("Diagram · %1").arg(chosen), QStringLiteral("workflow"));
            return;
        }
    ts_->view->openPage(key, tr("Diagram · %1").arg(chosen), QStringLiteral("workflow"));
}

void Workspace::showDiagramPage(const QString& key) {
    diagramSchema_ = key.mid(kDiagramPrefix.size());
    remember(QStringLiteral("page:") + key);
    if (ts_->mode != ModeQuery && !ts_->openTable.name.isEmpty()) saveViewState();
    if (ts_->saveWidthsTimer->isActive()) saveWidths();
    ts_->model->abandon();
    ts_->currentTable.clear();
    ts_->openTable = {};
    ts_->mode = ModeData;
    ts_->filterRow->hide();
    ts_->tableBar->hide();
    ts_->readOnlyNotice->hide();
    if (!diagram_) {
        diagram_ = new DiagramView(this);
        wireDiagram();
    }
    if (ts_->stack->indexOf(diagram_) < 0) ts_->stack->addWidget(diagram_);
    refreshDiagram();
    ts_->stack->setCurrentWidget(diagram_);
    updatePill();
    updateExportButton();
}

void Workspace::refreshDiagram() {
    if (!diagram_ || !catalog_ || diagramSchema_.isEmpty()) return;
    QStringList schemas;
    for (const QString& schema : catalog_->schemas)
        if (!schema.startsWith(QLatin1String("pg_")) && schema != u"information_schema") schemas.append(schema);
    diagram_->setModel(rowan::diagram::model(*catalog_, diagramSchema_, pending_.schemaChanges()), diagramSchema_, schemas,
                       QStringLiteral("diagram/%1/%2/%3").arg(query_->connectionId(), params_.profile.database, diagramSchema_));
}

void Workspace::wireDiagram() {
    connect(diagram_, &DiagramView::backRequested, this, [this] {
        if (QAction* back = registry_->action(QStringLiteral("nav.back")); back && back->isEnabled()) back->trigger();
    });
    connect(diagram_, &DiagramView::schemaChosen, this, [this](const QString& schema) { showDiagram(schema); });
    connect(diagram_, &DiagramView::renameRequested, this, [this](const TableRef& table, const QString& name) {
        editDraft(table, [name](rowan::TableDraft& draft) { draft.after.name = name; });
    });
    connect(diagram_, &DiagramView::structureRequested, this, [this](const TableRef& table) {
        ts_->nextMode = ModeStructure;
        openTable(table, OpenHow::NewTab);
    });
    connect(diagram_, &DiagramView::indexRequested, this, [this](const TableRef& table) {
        ts_->nextMode = ModeStructure;
        openTable(table, OpenHow::NewTab);
        emit ts_->tableBar->viewActivated(1 + int(StructureView::Page::Indexes));
    });
    connect(diagram_, &DiagramView::dropRequested, this, &Workspace::toggleDropTable);
    connect(diagram_, &DiagramView::addTableRequested, this, &Workspace::addDiagramTable);
    connect(diagram_, &DiagramView::foreignKeyRequested, this,
            [this](const TableRef& from, const QStringList& columns, const TableRef& to, const QStringList& referenced,
                   const QString& onUpdate, const QString& onDelete) {
        editDraft(from, [=](rowan::TableDraft& draft) {
            rowan::ForeignKeyDraft key;
            key.after.kind = rowan::ConstraintInfo::Kind::ForeignKey;
            key.after.name = draft.after.name + u'_' + columns.join(u'_') + QStringLiteral("_fkey");
            key.after.columns = columns;
            key.after.target = to;
            key.after.references = to.schema + u'.' + to.name;
            key.after.referencedColumns = referenced;
            key.after.onUpdate = onUpdate;
            key.after.onDelete = onDelete;
            draft.foreignKeys.append(key);
        });
    });
    // Every key from one table to the other goes when a line is deleted.
    connect(diagram_, &DiagramView::foreignKeyDropRequested, this, [this](const TableRef& from, const TableRef& to) {
        editDraft(from, [to](rowan::TableDraft& draft) {
            for (int i = int(draft.foreignKeys.size()) - 1; i >= 0; --i) {
                rowan::ForeignKeyDraft& key = draft.foreignKeys[i];
                if (!(key.after.target == to)) continue;
                if (key.isNew()) draft.foreignKeys.removeAt(i);
                else key.dropped = true;
            }
        });
    });
    connect(diagram_, &DiagramView::undoRequested, this, &Workspace::undoChange);
    connect(diagram_, &DiagramView::redoRequested, this, &Workspace::redoChange);
}

// Add Table: untitled_table_ and a number, with an id to start from.
void Workspace::addDiagramTable(const QString& schema) {
    if (params_.profile.readOnly()) return;
    QString name;
    for (int n = 1; name.isEmpty() || tableKinds_.contains(pageKey({schema, name})) || pending_.draft({schema, name}); ++n)
        name = QStringLiteral("untitled_table_%1").arg(n);
    rowan::TableDraft draft;
    draft.after = {schema, name};
    rowan::ColumnDraft id;
    id.after.name = QStringLiteral("id");
    id.after.typeName = QStringLiteral("bigint");
    id.after.notNull = true;
    id.after.primaryKey = true;
    id.after.identity = true;
    draft.columns.append(id);
    draft.keyAfter = {QStringLiteral("id")};
    pending_.snapshot();
    pending_.setDraft(draft);
    updateEditing();
    updateChanges();
    if (diagram_) diagram_->reveal(rowan::diagram::keyOf(draft.after));
}

// Marked to go at Commit, and back again; a table that's only staged just goes.
void Workspace::toggleDropTable(const TableRef& table) {
    if (params_.profile.readOnly()) return;
    pending_.snapshot();
    if (const rowan::TableDraft* draft = pending_.draft(table); draft && draft->isNew()) {
        pending_.removeDraft(table);
    } else {
        const QList<rowan::ObjectChange> objects = pending_.schemaChanges().objects;
        int staged = -1;
        for (int i = 0; i < objects.size(); ++i)
            if (objects[i].kind == rowan::ObjectChange::Kind::DropTable && objects[i].target == table) staged = i;
        if (staged >= 0) pending_.unstageObject(staged);
        else {
            rowan::ObjectChange change;
            change.kind = rowan::ObjectChange::Kind::DropTable;
            change.target = table;
            pending_.stageObject(change);
        }
    }
    updateEditing();
    updateChanges();
}

void Workspace::editDraft(const TableRef& table, std::function<void(rowan::TableDraft&)> edit) {
    if (params_.profile.readOnly()) return;
    const auto apply = [this](rowan::TableDraft draft) {
        pending_.snapshot();
        pending_.setDraft(draft);
        updateEditing();
        updateChanges();
    };
    if (const rowan::TableDraft* existing = pending_.draft(table)) {
        rowan::TableDraft draft = *existing;
        edit(draft);
        apply(draft);
        return;
    }
    // Its structure first, on a connection of its own so the open tabs aren't held up.
    const QString key = rowan::diagram::keyOf(table);
    const bool asked = draftEdits_.contains(key) || structureWaits_.contains(key);
    draftEdits_[key].append(std::move(edit));
    ensureDraftSession();
    if (!asked) draftSession_->describeStructure(table);
}

void Workspace::ensureDraftSession() {
    if (draftSession_) return;
    draftSession_ = new Session(factory_, this);
    connect(draftSession_, &Session::structureReady, this, [this](const rowan::TableStructure& structure) {
        const QString key = rowan::diagram::keyOf(structure.table);
        const QList<std::function<void(rowan::TableDraft&)>> edits = draftEdits_.take(key);
        const QList<std::function<void(const rowan::TableStructure&)>> waits = structureWaits_.take(key);
        if (edits.isEmpty() && waits.isEmpty()) return;
        if (!structure.error.isEmpty()) {
            showTransientState(structure.error.section(u'\n', 0, 0), int(StatusPill::State::Bad));
            return;
        }
        for (const auto& each : waits) each(structure);
        if (edits.isEmpty() || params_.profile.readOnly()) return;
        rowan::TableDraft draft = pending_.draft(structure.table) ? *pending_.draft(structure.table)
                                                                   : rowan::TableDraft::from(structure);
        for (const auto& each : edits) each(draft);
        pending_.snapshot();
        pending_.setDraft(draft);
        updateEditing();
        updateChanges();
    });
    draftSession_->open(params_);
}

// Search in Database, in place of the sidebar's lists until Done.
void Workspace::showDatabaseSearch() {
    if (!search_) {
        search_ = new DatabaseSearch(factory_, sidebarPanel_);
        connect(search_, &DatabaseSearch::openRequested, this,
                [this](const TableRef& table, const rowan::TableFilter& filter) { openTableFiltered(table, filter, OpenHow::Reuse); });
        connect(search_, &DatabaseSearch::doneRequested, this, [this] {
            search_->stop();  // its results stay for next time; the search and its connection go
            sidebarPanel_->hidePanel();
            sidebarPanel_->focusSearch();
        });
    }
    if (host_->sidebar()->isHidden()) toggleLeftSidebar();
    sidebarPanel_->showPanel(search_);
    search_->begin(params_, catalog_);
}

void Workspace::showUserManagement() {
    if (!users_) {
        users_ = new UserManagement(factory_, host_);
        users_->setGuard([this](const QStringList& statements, std::function<void()> proceed) {
            guardStatements(statements, std::move(proceed), true);
        });
        // In History, so what Apply ran is logged. A password is there only as its verifier.
        connect(users_, &UserManagement::applied, this, [this](const QStringList& statements) {
            rowan::HistoryEntry entry;
            entry.connection = query_->connectionId();
            entry.database = params_.profile.database;
            entry.sql = statements.join(QStringLiteral(";\n")) + u';';
            entry.ranAt = QDateTime::currentMSecsSinceEpoch();
            entry.rows = int(statements.size());
            rowan::LocalStore::instance().addHistory(entry);
            historyTimer_->start();
            showTransientState(tr("Users updated"), int(StatusPill::State::Good));
        });
    }
    users_->present(params_, catalog_);
}

void Workspace::wireTabMoves(QueryView* view) {
    connect(view, &QueryView::quickLookRequested, this, &Workspace::quickLookResult);
    connect(view, &QueryView::addToMetricsBoard, this, [this](const QString& label, const QString& sql, const rowan::chart::Spec& spec) {
        showMetricsBoard();
        if (!metrics_) return;
        const auto kind = spec.style == rowan::chart::Style::Line ? rowan::metrics::Kind::Line
                          : spec.style == rowan::chart::Style::Pie ? rowan::metrics::Kind::Pie
                                                                   : rowan::metrics::Kind::Bar;
        metrics_->addChart(label, sql, kind, spec.x, spec.y);
    });
    connect(view, &QueryView::cancelRequested, this, [this](QueryTab* tab) {
        showProcessList(tab && tab->isRunning() ? tab->backendPid() : 0);
    });
    connect(view, &QueryView::tabDropped, this, [this, view](QueryView* from, QObject* tab, int at) {
        moveTabTo(from, tab, view, at);
    });
    // On a pane's right or bottom edge: that pane splits, and the tab goes in the new one.
    connect(view, &QueryView::tabDroppedToSplit, this, [this, view](QueryView* from, QObject* tab, Qt::Orientation orientation) {
        activePane_ = view == query_ ? nullptr : view;
        if (QueryView* fresh = splitPane(orientation)) moveTabTo(from, tab, fresh, 0);
    });
    connect(view, &QueryView::moveTabRequested, this, [this, view](QObject* tab, int step) {
        QList<QueryView*> order{query_};
        order += panes_;
        if (order.size() < 2) return;
        const int at = int(order.indexOf(view));
        moveTabTo(view, tab, order[(at + step + int(order.size())) % int(order.size())]);
    });
}

void Workspace::wirePane(QueryView* view) {
    wireTabMoves(view);
    view->setGuard([this](const QStringList& statements, std::function<void()> proceed) {
        guardStatements(statements, std::move(proceed));
    });
    view->setConfirm([this](const QString& title, const QString& text, const QStringList& buttons, std::function<void(int)> done,
                            int destructive) { confirm_->ask(title, text, buttons, std::move(done), destructive); });
    view->setStaged(&pending_);
    connect(view, &QueryView::stagedChanged, this, &Workspace::resultStaged);
    connect(view, &QueryView::readOnlyNotice, this,
            [this](const QString& reason) { showTransientState(reason, int(StatusPill::State::Warning)); });
    view->setAskValues([this](const QString& connection, const QStringList& names,
                              std::function<void(const QHash<QString, QString>&)> done) {
        variables_->present(connection, names, std::move(done));
    });
    view->setCompletionSource(completion_);
    connect(view, &QueryView::statusChanged, this, &Workspace::updateQueryStatus);
    connect(view, &QueryView::statusChanged, this, [this] {
        if (sidebarPanel_->tab() == WorkspaceSidebar::History) historyTimer_->start();
    });
    connect(view, &QueryView::shortcutsRequested, this, [this] { settings()->openAt(SettingsSurface::Category::Keymap); });
    connect(view, &QueryView::historyRequested, this, [this] {
        sidebarPanel_->setTab(WorkspaceSidebar::History);
        sidebarPanel_->focusSearch();
    });
    connect(view, &QueryView::saveNameRequested, this, [this, view](const QString& name) {
        historyToSave_ = QString();
        saveTarget_ = view;
        saveSheet_->present(name);
    });
    connect(view, &QueryView::editorMenuRequested, this, [this, view](QMenu* menu) {
        menu->addAction(tr("Add to Queries…"), this, [view] { view->addToQueries(true); });
        menu->addSeparator();
        menu->addAction(tr("Split Pane Right"), this, [this] { splitPane(Qt::Horizontal); })
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
        menu->addAction(tr("Split Pane Down"), this, [this] { splitPane(Qt::Vertical); });
        menu->addAction(tr("Close Pane"), this, [this, view] { closePane(view); });
    });
}

void Workspace::moveTabTo(QueryView* from, QObject* item, QueryView* to, int at) {
    if (!from || !to || from == to || !item || !surfaceFor(from) || !surfaceFor(to)) return;
    const int index = from->indexOfTab(item);
    if (index < 0) return;
    if (auto* tab = qobject_cast<QueryTab*>(item)) {
        // Its run is tied to the pane it started in; moving it halfway would split the two.
        if (tab->isRunning()) {
            showTransientState(tr("A running query stays in its pane. Stop it or let it finish, then move it."),
                               int(StatusPill::State::Warning));
            return;
        }
        from->releaseTab(tab);
        to->takeTab(tab, at);
    } else {
        moveTableTab(from, from->pageAt(index), to, at);
    }
    activePane_ = to == query_ ? nullptr : to;
    ts_ = surfaceFor(to);
    // Dragged out of a split pane, its last tab takes the pane with it.
    if (from != query_ && from->tabCount() == 0) closePane(from, true);
    from->autosaveNow();
    to->autosaveNow();
}

// A table, view or function tab: closed in one pane's table view and opened in the other's,
// with its place, sort, filter and Data or Structure. What's staged stays as it is, workspace-wide.
void Workspace::moveTableTab(QueryView* from, const QString& key, QueryView* to, int at) {
    TableSurface* source = surfaceFor(from);
    TableSurface* target = surfaceFor(to);
    TableRef table;
    std::optional<ViewState> state;
    std::optional<rowan::TableFilter> filter;
    Mode mode = ModeData;
    {
        SurfaceScope scope(this, source);
        table = ts_->pageTables.value(key);
        if (table.name.isEmpty()) return;
        if (key == from->currentPage() && ts_->openTable == table) {
            saveViewState();
            if (ts_->saveWidthsTimer->isActive()) saveWidths();
            filter = ts_->filterBar->applied();
        }
        if (ts_->viewStates.contains(key)) state = ts_->viewStates.value(key);
        mode = ts_->pageModes.value(key, ModeData);
        from->closePage(key, false);  // no blank editor left behind, so an emptied pane can go
    }
    SurfaceScope scope(this, target);
    if (to->hasPage(key)) {  // already open there: that one shows
        openTable(table, OpenHow::Keep);
        return;
    }
    if (state) ts_->viewStates.insert(key, *state);
    if (filter && !filter->isEmpty()) ts_->pendingFilter = std::pair{table, *filter};
    ts_->nextMode = mode;
    openTable(table, OpenHow::NewTab);
    for (int i = 0; i < to->tabCount(); ++i)
        if (to->pageAt(i) == key && at >= 0) to->moveTab(i, at);  // opened at the end; to where it was let go
}

// Each pane keeps room for its editor and its bars; a split that can't leave both
// that much says so instead of making two cramped ones.
constexpr int kMinPaneWidth = 360;
constexpr int kMinPaneHeight = 220;

// Split from the focused pane: beside it or below it, a new pane with a SQL editor.
QueryView* Workspace::splitPane(Qt::Orientation orientation) {
    QWidget* target = activePane_ ? paneBox(activePane_) : mainPane_;
    const bool across = orientation == Qt::Horizontal;
    const int room = across ? target->width() : target->height();
    const int needed = 2 * (across ? kMinPaneWidth : kMinPaneHeight) + metric::hairline;
    if (target->isVisible() && room < needed) {
        // Closing a pane is advice only when there's one to close.
        const bool split = !panes_.isEmpty();
        showTransientState(across ? (split ? tr("No room to split. Widen the window or close a pane.")
                                           : tr("No room to split. Widen the window."))
                                  : (split ? tr("No room to split. Make the window taller or close a pane.")
                                           : tr("No room to split. Make the window taller.")),
                           int(StatusPill::State::Warning));
        return nullptr;
    }
    int pane = 1;
    for (QueryView* p : std::as_const(panes_)) pane = qMax(pane, p->pane() + 1);
    QueryView* view = addPane(orientation, pane, activeView());
    savePanes();
    // Into its editor once its tabs are in.
    const auto focusIt = [view] {
        if (QueryTab* tab = view->currentTab()) tab->editor()->setFocus();
    };
    if (view->isRestored()) focusIt();
    else connect(view, &QueryView::restored, view, focusIt, Qt::SingleShotConnection);
    activePane_ = view;
    ts_ = surfaceFor(view);  // what opens next opens here, even before focus arrives
    return view;
}

QueryView* Workspace::addPane(Qt::Orientation orientation, int pane, QueryView* from) {
    QWidget* target = from == query_ || !from ? mainPane_ : paneBox(from);
    auto* view = new QueryView(factory_, params_, &rowan::LocalStore::instance(), nullptr, true, pane);
    view->setObjectName(QStringLiteral("SplitPane"));
    wirePane(view);
    // Its last tab closed, the pane goes too, once the close has finished.
    view->setClosesWhenEmpty(true);
    connect(view, &QueryView::emptied, this, [this, view = QPointer<QueryView>(view)] {
        QTimer::singleShot(0, this, [this, view] {
            if (view && view->tabCount() == 0) closePane(view, true);
        });
    });
    // Its own table view, so a table can open here beside the others.
    QWidget* box = addSurface(view)->box;
    box->setMinimumSize(kMinPaneWidth, kMinPaneHeight);
    mainPane_->setMinimumSize(kMinPaneWidth, kMinPaneHeight);
    auto* parent = qobject_cast<QSplitter*>(target->parentWidget());
    const int at = parent->indexOf(target);
    if (parent->count() == 1 || parent->orientation() == orientation) {
        parent->setOrientation(orientation);
        parent->insertWidget(at + 1, box);
    } else {  // across the way it's split already: the two share a split of their own
        auto* nest = new QSplitter(orientation);
        nest->setChildrenCollapsible(false);
        nest->setHandleWidth(metric::hairline);
        watchSplit(nest);
        parent->replaceWidget(at, nest);
        nest->addWidget(target);
        nest->addWidget(box);
        parent = nest;
    }
    QList<int> even(parent->count(), 1000);  // the same share each
    parent->setSizes(even);
    panes_.append(view);
    paneOrigin_.insert(view, {int(orientation), from && from != query_ ? from->pane() : 0});
    placeMainStrip();
    return view;
}

// Its tabs move to the workspace's own pane, so nothing typed is lost.
void Workspace::closePane(QueryView* pane, bool force) {
    if (!panes_.contains(pane)) return;
    bool running = false;
    for (QueryTab* tab : pane->queryTabs()) running |= tab->isRunning();
    if (running && !force) {
        confirm_->ask(tr("Stop the query and close the pane?"), tr("A query in this pane is still running."),
                      {tr("Cancel"), tr("Stop and Close")}, [this, view = QPointer<QueryView>(pane)](int choice) {
            if (choice != 1 || !view) return;
            for (QueryTab* tab : view->queryTabs()) tab->stop();
            closePane(view, true);
        }, 1);
        return;
    }
    // Its table tabs, to open in the own pane once it's gone.
    QList<TableRef> tables;
    if (TableSurface* s = surfaceFor(pane))
        for (const QString& key : pane->pages())
            if (s->pageTables.contains(key)) tables.append(s->pageTables.value(key));
    for (QueryTab* tab : pane->queryTabs()) {
        const rowan::TabRecord record = tab->snapshot();
        if (record.sql.trimmed().isEmpty() && record.file.isEmpty()) rowan::LocalStore::instance().forgetTab(record.id);
        else query_->adoptTab(record);
    }
    query_->autosaveNow();
    panes_.removeAll(pane);
    paneOrigin_.remove(pane);
    QWidget* box = paneBox(pane);
    auto* parent = qobject_cast<QSplitter*>(box->parentWidget());
    box->hide();
    box->setParent(nullptr);
    removeSurface(surfaceFor(pane));
    box->deleteLater();
    // A split left with one side gives its place back to that side.
    if (parent && parent != panesRoot_ && parent->count() == 1) {
        auto* grand = qobject_cast<QSplitter*>(parent->parentWidget());
        QWidget* only = parent->widget(0);
        if (grand) {
            grand->replaceWidget(grand->indexOf(parent), only);
            parent->deleteLater();
        }
    }
    activePane_ = nullptr;
    ts_ = mainSurface();
    placeMainStrip();
    savePanes();
    for (const TableRef& table : std::as_const(tables)) openTable(table, OpenHow::Keep);
    if (tables.isEmpty())
        if (QueryTab* tab = query_->currentTab()) tab->editor()->setFocus();
}

void Workspace::focusPane(int step) {
    QList<QueryView*> order{query_};
    order += panes_;
    if (order.size() < 2) return;
    const int at = int(order.indexOf(activeView()));
    QueryView* next = order[(at + step + int(order.size())) % int(order.size())];
    if (next == query_) {
        activePane_ = nullptr;
        ts_ = mainSurface();
        QStackedWidget* stack = mainSurface()->stack;  // the own pane's, whichever had focus before
        if (QueryTab* tab = query_->currentTab(); tab && stack->currentWidget() == query_) tab->editor()->setFocus();
        else if (stack->currentWidget()) stack->currentWidget()->setFocus();
        return;
    }
    activePane_ = next;
    ts_ = surfaceFor(next);
    if (QueryTab* tab = next->currentTab()) tab->editor()->setFocus();
}

// With split panes, the own pane's tabs sit over it, as each pane's do; alone, across the top.
void Workspace::placeMainStrip() {
    if (!mainStrip_ || !mainPaneLayout_ || !bodyLayout_) return;
    const bool split = !panes_.isEmpty();
    query_->acceptTabDrops(mainSurface()->stack);
    for (QueryView* view : allViews()) view->setPaneNeighbors(split);
    if (split && mainStrip_->parentWidget() != mainPane_) {
        bodyLayout_->removeWidget(mainStrip_);
        mainPaneLayout_->insertWidget(0, mainStrip_);
    } else if (!split && mainStrip_->parentWidget() == mainPane_) {
        mainPaneLayout_->removeWidget(mainStrip_);
        bodyLayout_->insertWidget(0, mainStrip_);
    }
    mainStrip_->show();
    reserveTagRoom();
}

// Down the splits: the last of a side-by-side one, the first of a stacked one.
QueryView* Workspace::cornerPane() const {
    QWidget* at = panesRoot_;
    while (auto* split = qobject_cast<QSplitter*>(at)) {
        if (split->count() == 0) break;
        at = split->widget(split->orientation() == Qt::Horizontal ? split->count() - 1 : 0);
    }
    for (QueryView* view : panes_)
        if (paneBox(view) == at) return view;
    return query_;
}

void Workspace::reserveTagRoom() {
    if (!tagStrip_) return;
    const int reach = tagStrip_->labelReach();
    QueryView* corner = cornerPane();
    for (QueryView* view : allViews()) view->setStripReserve(view == corner ? reach : 0);
}

// The panes come back at the next launch, each with its tabs.
// Depth first from the root, the same order every time the same splits are made.
QList<QSplitter*> Workspace::paneSplits() const {
    QList<QSplitter*> splits;
    std::function<void(QSplitter*)> walk = [&](QSplitter* split) {
        splits.append(split);
        for (int i = 0; i < split->count(); ++i)
            if (auto* inner = qobject_cast<QSplitter*>(split->widget(i))) walk(inner);
    };
    walk(panesRoot_);
    return splits;
}

void Workspace::watchSplit(QSplitter* split) {
    connect(split, &QSplitter::splitterMoved, this, &Workspace::savePaneSizes);
}

void Workspace::savePaneSizes() {
    if (restoringPanes_ || panes_.isEmpty()) return;
    QStringList all;
    for (QSplitter* split : paneSplits()) {
        QStringList sizes;
        for (int size : split->sizes()) sizes.append(QString::number(size));
        all.append(sizes.join(u','));
    }
    QSettings().setValue(paneSizesKey(), all);
}

// Sizes only go back on splits shaped as they were saved; anything else stays even.
void Workspace::restorePaneSizes() {
    const QStringList all = QSettings().value(paneSizesKey()).toStringList();
    const QList<QSplitter*> splits = paneSplits();
    if (all.size() != splits.size()) return;
    for (int i = 0; i < splits.size(); ++i) {
        QList<int> sizes;
        for (const QString& size : all[i].split(u',')) sizes.append(size.toInt());
        if (sizes.size() != splits[i]->count()) continue;
        // Scaled to the room it has now, and never under a pane's minimum: the room is shared
        // out from the largest when a saved size is too small for it.
        QSplitter* split = splits[i];
        const bool across = split->orientation() == Qt::Horizontal;
        const int room = across ? split->width() : split->height();
        qint64 total = 0;
        for (int size : std::as_const(sizes)) total += qMax(0, size);
        if (room > 0 && total > 0) {
            QList<int> minimums;
            int needed = 0;
            for (int w = 0; w < split->count(); ++w) {
                const QSize least = split->widget(w)->minimumSize();
                minimums.append(across ? least.width() : least.height());
                needed += minimums.last();
            }
            const int usable = room - split->handleWidth() * (split->count() - 1);
            if (needed > usable) continue;  // it can't fit as saved: the even split stays
            for (int& size : sizes) size = int(qMax(0, size) * qint64(usable) / total);  // 64-bit: saved sizes can be anything
            for (int w = 0; w < sizes.size(); ++w) {
                const int shortBy = minimums[w] - sizes[w];
                if (shortBy <= 0) continue;
                sizes[w] = minimums[w];
                // Taken from the others' room above their own minimums, the largest first.
                int owed = shortBy;
                while (owed > 0) {
                    int largest = -1;
                    for (int o = 0; o < sizes.size(); ++o)
                        if (o != w && sizes[o] - minimums[o] > 0 && (largest < 0 || sizes[o] - minimums[o] > sizes[largest] - minimums[largest]))
                            largest = o;
                    if (largest < 0) break;
                    const int take = qMin(owed, sizes[largest] - minimums[largest]);
                    sizes[largest] -= take;
                    owed -= take;
                }
            }
        }
        split->setSizes(sizes);
    }
}

void Workspace::savePanes() {
    if (restoringPanes_) return;
    QStringList layout;
    for (QueryView* pane : std::as_const(panes_)) {
        const auto origin = paneOrigin_.value(pane);
        layout.append(QStringLiteral("%1:%2:%3").arg(pane->pane()).arg(origin.first).arg(origin.second));
    }
    if (layout.isEmpty()) {
        QSettings().remove(panesKey());
        QSettings().remove(paneSizesKey());
    } else {
        QSettings().setValue(panesKey(), layout);
        savePaneSizes();  // a new or closed pane starts the split even again
    }
}

void Workspace::restorePanes() {
    restoringPanes_ = true;
    for (const QString& entry : QSettings().value(panesKey()).toStringList()) {
        const QStringList parts = entry.split(u':');
        if (parts.size() != 3) continue;
        QueryView* from = query_;
        for (QueryView* p : std::as_const(panes_))
            if (p->pane() == parts[2].toInt()) from = p;
        addPane(Qt::Orientation(parts[1].toInt()), parts[0].toInt(), from);
    }
    restoringPanes_ = false;
    // Once the splits have their room, or the saved sizes would be squeezed to nothing.
    QTimer::singleShot(0, this, &Workspace::restorePaneSizes);
    for (QueryView* pane : std::as_const(panes_))
        if (!pane->isRestored()) connect(pane, &QueryView::restored, this, &Workspace::checkPanesReady, Qt::SingleShotConnection);
    checkPanesReady();
}

void Workspace::checkPanesReady() {
    if (panesReady_) return;
    for (QueryView* pane : std::as_const(panes_))
        if (!pane->isRestored()) return;
    panesReady_ = true;
    const QList<std::function<void()>> waiting = std::exchange(whenPanesReady_, {});
    for (const auto& run : waiting) run();
}

// Each split pane's tabs back in it, in their order, with the one in front in front.
// A pane that wasn't kept leaves its tabs to the own pane.
void Workspace::restorePanePages() {
    const QJsonArray pages = std::exchange(waitingPages_, {});
    const QJsonArray panes = std::exchange(waitingPanes_, {});
    const auto paneOf = [this](int number) -> QueryView* {
        for (QueryView* pane : std::as_const(panes_))
            if (pane->pane() == number) return pane;
        return nullptr;
    };
    QList<std::pair<TableSurface*, QString>> fronts;
    for (const QJsonValue& value : pages) {
        const QJsonObject page = value.toObject();
        QueryView* pane = paneOf(page["pane"].toInt());
        SurfaceScope scope(this, pane ? surfaceFor(pane) : mainSurface());
        const QString other = page["page"].toString();
        if (!other.isEmpty()) {
            if (openOtherPage(other, false) && page["front"].toBool() && pane) fronts.append({ts_, other});
            continue;
        }
        const TableRef table{page["schema"].toString(), page["name"].toString()};
        if (table.name.isEmpty()) continue;
        if (const QJsonArray sorts = page["sorts"].toArray(); !sorts.isEmpty()) {
            ViewState state;
            for (const QJsonValue& s : sorts) state.sorts.append({s["column"].toString(), s["ascending"].toBool(true)});
            ts_->viewStates.insert(pageKey(table), state);
        }
        ts_->nextMode = page["mode"].toString() == u"structure" ? ModeStructure : ModeData;
        restoringPages_ = true;
        openTable(table, OpenHow::Keep);
        restoringPages_ = false;
        if (page["front"].toBool() && pane) fronts.append({ts_, pageKey(table)});
    }
    // The order and front tab each pane was saved with; sessions from before have only "front".
    for (const QJsonValue& value : panes) {
        const QJsonObject saved = value.toObject();
        QueryView* pane = paneOf(saved["pane"].toInt());
        if (!pane) continue;
        pane->arrangeTabs(saved["order"].toVariant().toStringList());
        const QString current = saved["current"].toString();
        fronts.removeIf([&](const auto& front) { return front.first->view == pane; });
        if (current.startsWith(kQueryTabPrefix)) pane->selectEditor(current.mid(kQueryTabPrefix.size()));
        else if (!current.isEmpty()) fronts.append({surfaceFor(pane), current});
    }
    for (const auto& [surface, key] : std::as_const(fronts)) {
        SurfaceScope scope(this, surface);
        if (const auto it = ts_->pageTables.constFind(key); it != ts_->pageTables.constEnd()) openTable(*it);
        else openOtherPage(key, true);
    }
    emit sessionChanged();
}

void Workspace::showAddMenu() {
    // In Queries, + makes a new saved query.
    if (sidebarPanel_->tab() == WorkspaceSidebar::Queries) {
        newSaved(ownQueriesRoot(), {});
        return;
    }
    if (params_.profile.readOnly()) return;
    QMenu menu(this);
    menu.addAction(tr("New Table…"), this, &Workspace::newTable);
    menu.addAction(tr("New View…"), this, [this] { newView(false); });
    menu.addAction(tr("New Materialized View…"), this, [this] { newView(true); });
    menu.addAction(tr("New Function…"), this, &Workspace::newFunction);
    menu.addSeparator();
    menu.addAction(tr("New Schema…"), this, &Workspace::newSchema);
    menu.addAction(tr("New Item Group…"), this, [this] { newGroup(); });
    uikit::IconButton* add = sidebarPanel_->addButton();
    menu.exec(add->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

// A name, then a structure tab for it with an id key to start from. Nothing is
// sent until Commit.
void Workspace::newTable() {
    if (params_.profile.readOnly()) return;
    const QString schema = itemsSchema_.isEmpty() ? QStringLiteral("public") : itemsSchema_;
    QString name = QStringLiteral("new_table");
    for (int n = 2; tableKinds_.contains(pageKey({schema, name})) || pending_.draft({schema, name}); ++n)
        name = QStringLiteral("new_table_%1").arg(n);
    prompt_->ask(tr("New Table"), tr("In %1. Add its columns next; Commit makes it.").arg(schema), tr("Table name"), name,
                 false, tr("Create"), [this, schema](bool accepted, const QString& text) {
        const QString chosen = text.trimmed();
        if (!accepted || chosen.isEmpty()) return;
        const TableRef table{schema, chosen};
        if (tableKinds_.contains(pageKey(table)) || pending_.draft(table)) {
            showMessage(QStringLiteral("circle-alert"), tr("%1 already exists in %2.").arg(chosen, schema));
            return;
        }
        rowan::TableDraft draft;
        draft.after = table;
        rowan::ColumnDraft id;
        id.after.name = QStringLiteral("id");
        id.after.typeName = QStringLiteral("bigint");
        id.after.notNull = true;
        id.after.primaryKey = true;
        id.after.identity = true;
        draft.columns.append(id);
        draft.keyAfter = {QStringLiteral("id")};
        pending_.snapshot();
        pending_.setDraft(draft);
        updateEditing();
        ts_->nextMode = ModeStructure;
        openTable(table, OpenHow::NewTab);
    });
}

void Workspace::openDraftTable(const TableRef& table) {
    ts_->draftOpened = true;
    ts_->currentTable = table.name;
    overviewSchema_.clear();
    ts_->openTable = table;
    ts_->estimatedRows = -1;
    rowan::TableStructure structure;
    structure.table = table;
    ts_->structure->setStructure(structure);
    showStructureDraft();
    updatePill();
}

// Views and functions are written as SQL in an editor tab and run from there.
void Workspace::newView(bool materialized) {
    const QString schema = itemsSchema_.isEmpty() ? QStringLiteral("public") : itemsSchema_;
    query_->newTab(QStringLiteral("CREATE %1 %2.new_view AS\nSELECT\n    \nFROM %2.;\n")
                       .arg(materialized ? QStringLiteral("MATERIALIZED VIEW") : QStringLiteral("VIEW"), sqlscript::quoteIdent(schema)));
}

void Workspace::newFunction() {
    const QString schema = itemsSchema_.isEmpty() ? QStringLiteral("public") : itemsSchema_;
    query_->newTab(QStringLiteral("CREATE OR REPLACE FUNCTION %1.new_function()\nRETURNS void\nLANGUAGE plpgsql\nAS $$\n"
                                  "BEGIN\n    \nEND;\n$$;\n")
                       .arg(sqlscript::quoteIdent(schema)));
}

void Workspace::editSource(const TableRef& object, rowan::SourceKind kind, const QString& arguments) {
    if (!session_) return;
    sourceTabs_.insert(pageKey(object));
    session_->loadSource(object, kind, arguments);
}

// Its structure first: the columns, for serials, identities and generated columns,
// and whether it's partitioned, which LIKE doesn't copy.
void Workspace::cloneTable(const TableRef& table) {
    withStructure(table, [this, table](const rowan::TableStructure& structure) {
        QString name = table.name + QStringLiteral("_clone");
        for (int n = 2; tableKinds_.contains(pageKey({table.schema, name})); ++n) name = QStringLiteral("%1_clone%2").arg(table.name).arg(n);
        QString note = tr("Columns, defaults, constraints, indexes and comments come along.");
        if (!structure.partitionKey.isEmpty())
            note += u' ' + tr("Partitioning doesn't: the clone is a plain table, with the rows of every partition.");
        prompt_->setOptions({{tr("Duplicate table content"), true}});
        prompt_->ask(tr("Clone %1").arg(table.name), note, tr("New table name"), name, false, tr("Clone"),
                     [this, table, columns = structure.columns](bool accepted, const QString& text) {
            if (!accepted || text.trimmed().isEmpty()) return;
            rowan::ObjectChange change;
            change.kind = rowan::ObjectChange::Kind::CloneTable;
            change.target = table;
            change.newTarget = {table.schema, text.trimmed()};
            change.withData = prompt_->options()->checked(0);
            if (const rowan::TableDraft* draft = pending_.draft(change.target)) {
                for (const rowan::ColumnDraft& c : draft->columns)  // as they'll be when the clone runs
                    if (!c.dropped) change.columns.append(c.after);
            } else {
                change.columns = columns;
            }
            stageObject(change);
        });
    });
}

// A table's structure from the drafts' own connection, then the callback.
void Workspace::withStructure(const TableRef& table, std::function<void(const rowan::TableStructure&)> then) {
    const QString key = rowan::diagram::keyOf(table);
    const bool asked = draftEdits_.contains(key) || structureWaits_.contains(key);
    structureWaits_[key].append(std::move(then));
    ensureDraftSession();
    if (!asked) draftSession_->describeStructure(table);
}

void Workspace::truncateTable(const TableRef& table, bool ask) {
    const auto stage = [this, table](bool restart, bool cascade) {
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::TruncateTable;
        change.target = table;
        change.restartIdentity = restart;
        change.cascade = cascade;
        stageObject(change);
    };
    if (!ask) {
        stage(false, false);
        return;
    }
    confirm_->setOptions({{tr("Cascade"), false}, {tr("Restart identity"), false}});
    confirm_->ask(tr("Truncate %1?").arg(table.name), tr("Every row goes when you commit."), {tr("Cancel"), tr("Truncate")},
                  [this, stage](int choice) {
                      if (choice == 1) stage(confirm_->options()->checked(1), confirm_->options()->checked(0));  // Cascade, then Restart identity
                  }, 1);
}

void Workspace::dropTable(const TableRef& table, bool ask) {
    const auto stage = [this, table](bool cascade) {
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::DropTable;
        change.target = table;
        change.cascade = cascade;
        stageObject(change);
    };
    if (!ask) {
        stage(false);
        return;
    }
    confirm_->setOptions({{tr("Cascade"), false}});
    confirm_->ask(tr("Delete %1?").arg(table.name), tr("The table and its rows go when you commit."), {tr("Cancel"), tr("Delete")},
                  [this, stage](int choice) {
                      if (choice == 1) stage(confirm_->options()->checked(0));
                  }, 1);
}

void Workspace::dropView(const TableRef& view, bool ask) {
    const bool materialized = tableKinds_.value(pageKey(view)) == TableInfo::Kind::MaterializedView;
    if (!ask) {
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::DropView;
        change.target = view;
        change.materialized = materialized;
        stageObject(change);
        return;
    }
    confirm_->setOptions({{tr("Cascade to what depends on it"), false}});
    confirm_->ask(tr("Delete %1?").arg(view.name), tr("The view goes when you commit."), {tr("Cancel"), tr("Delete")},
                  [this, view, materialized](int choice) {
        if (choice != 1) return;
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::DropView;
        change.target = view;
        change.materialized = materialized;
        change.cascade = confirm_->options()->checked(0);
        stageObject(change);
    }, 1);
}

void Workspace::refreshView(const TableRef& view) {
    rowan::ObjectChange change;
    change.kind = rowan::ObjectChange::Kind::RefreshMaterializedView;
    change.target = view;
    change.materialized = true;
    stageObject(change);
}

void Workspace::dropFunction(const TableRef& function, const QString& arguments) {
    confirm_->setOptions({{tr("Cascade to triggers that use it"), false}});
    confirm_->ask(tr("Delete %1?").arg(function.name), tr("The function goes when you commit."), {tr("Cancel"), tr("Delete")},
                  [this, function, arguments](int choice) {
        if (choice != 1) return;
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::DropFunction;
        change.target = function;
        change.definition = arguments;
        change.cascade = confirm_->options()->checked(0);
        stageObject(change);
    }, 1);
}

void Workspace::dropProcedure(const TableRef& procedure, const QString& arguments) {
    confirm_->setOptions({{tr("Cascade to what depends on it"), false}});
    confirm_->ask(tr("Delete %1?").arg(procedure.name), tr("The procedure goes when you commit."), {tr("Cancel"), tr("Delete")},
                  [this, procedure, arguments](int choice) {
        if (choice != 1) return;
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::DropProcedure;
        change.target = procedure;
        change.definition = arguments;
        change.cascade = confirm_->options()->checked(0);
        stageObject(change);
    }, 1);
}

void Workspace::dropSequenceOrType(const TableRef& object, bool type) {
    confirm_->setOptions({{type ? tr("Cascade to columns and functions that use it") : tr("Cascade to defaults that use it"), false}});
    confirm_->ask(tr("Delete %1?").arg(object.name),
                  type ? tr("The type goes when you commit.") : tr("The sequence goes when you commit."), {tr("Cancel"), tr("Delete")},
                  [this, object, type](int choice) {
        if (choice != 1) return;
        rowan::ObjectChange change;
        change.kind = type ? rowan::ObjectChange::Kind::DropType : rowan::ObjectChange::Kind::DropSequence;
        change.target = object;
        change.cascade = confirm_->options()->checked(0);
        stageObject(change);
    }, 1);
}

void Workspace::newSchema() {
    if (params_.profile.readOnly()) return;
    prompt_->ask(tr("New Schema"), {}, tr("Schema name"), {}, false, tr("Create"), [this](bool accepted, const QString& text) {
        if (!accepted || text.trimmed().isEmpty()) return;
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::CreateSchema;
        change.target.schema = text.trimmed();
        stageObject(change);
    });
}

void Workspace::renameSchema(const QString& schema) {
    if (params_.profile.readOnly()) return;
    prompt_->ask(tr("Rename %1").arg(schema), {}, tr("Schema name"), schema, false, tr("Rename"),
                 [this, schema](bool accepted, const QString& text) {
        if (!accepted || text.trimmed().isEmpty() || text.trimmed() == schema) return;
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::RenameSchema;
        change.target.schema = schema;
        change.newTarget.schema = text.trimmed();
        stageObject(change);
    });
}

void Workspace::dropSchema(const QString& schema) {
    if (params_.profile.readOnly()) return;
    confirm_->setOptions({{tr("Cascade to everything in it"), false}});
    confirm_->ask(tr("Delete %1?").arg(schema), tr("Without Cascade, only an empty schema can go."), {tr("Cancel"), tr("Delete")},
                  [this, schema](int choice) {
        if (choice != 1) return;
        rowan::ObjectChange change;
        change.kind = rowan::ObjectChange::Kind::DropSchema;
        change.target.schema = schema;
        change.cascade = confirm_->options()->checked(0);
        stageObject(change);
    }, 1);
}

// The script lands on the clipboard. CREATE is the server's DDL, which may need
// a moment to come.
void Workspace::copyScript(const TableRef& table, Script script) {
    const QString name = sqlscript::quoteIdent(table.schema) + QLatin1Char('.') + sqlscript::quoteIdent(table.name);
    const auto kind = tableKinds_.value(pageKey(table), TableInfo::Kind::Table);
    const QString what = kind == TableInfo::Kind::MaterializedView ? QStringLiteral("MATERIALIZED VIEW")
                         : kind == TableInfo::Kind::View          ? QStringLiteral("VIEW")
                                                                  : QStringLiteral("TABLE");
    switch (script) {
    case Script::Drop: QGuiApplication::clipboard()->setText(QStringLiteral("DROP %1 %2;").arg(what, name)); return;
    case Script::Truncate: QGuiApplication::clipboard()->setText(QStringLiteral("TRUNCATE TABLE %1;").arg(name)); return;
    case Script::Select: QGuiApplication::clipboard()->setText(QStringLiteral("SELECT * FROM %1 LIMIT 100;").arg(name)); return;
    case Script::Insert:
    case Script::Create: break;
    }
    // INSERT and CREATE need the columns: from the structure open here, or asked for.
    if (ts_->structure->hasStructure() && ts_->structure->structure().table == table) {
        const rowan::TableStructure& s = ts_->structure->structure();
        if (script == Script::Create) {
            QGuiApplication::clipboard()->setText(s.ddl);
        } else {
            QStringList columns, values;
            for (const rowan::ColumnInfo& c : s.columns) {
                if (!c.writable()) continue;
                columns.append(sqlscript::quoteIdent(c.name));
                values.append(QStringLiteral("$%1").arg(values.size() + 1));
            }
            QGuiApplication::clipboard()->setText(
                QStringLiteral("INSERT INTO %1 (%2)\nVALUES (%3);").arg(name, columns.join(QStringLiteral(", ")), values.join(QStringLiteral(", "))));
        }
        return;
    }
    if (!session_) return;
    if (script == Script::Insert) {  // the columns are in the catalog, no round trip
        if (catalog_)
            for (const rowan::CatalogTable& t : catalog_->tables)
                if (t.ref == table) {
                    QStringList columns, values;
                    for (const rowan::CatalogColumn& c : t.columns) {
                        columns.append(sqlscript::quoteIdent(c.name));
                        values.append(QStringLiteral("$%1").arg(values.size() + 1));
                    }
                    QGuiApplication::clipboard()->setText(QStringLiteral("INSERT INTO %1 (%2)\nVALUES (%3);")
                                                              .arg(name, columns.join(QStringLiteral(", ")), values.join(QStringLiteral(", "))));
                    return;
                }
        return;
    }
    scriptFor_ = table;
    ts_->model->abandon();  // the lookup shares the connection with paging
    session_->describeStructure(table);
}

void Workspace::loadHistory() {
    const QString text = sidebarPanel_->searchText(WorkspaceSidebar::History).trimmed();
    rowan::LocalStore::instance().searchHistory(query_->connectionId(), text, kHistoryRows, this,
        [this](const QList<rowan::HistoryEntry>& entries) {
        historyModel_->clear();
        // Newest first, under a header for each day: Today, Yesterday, Tuesday, then dates.
        QDate day;
        for (const rowan::HistoryEntry& entry : entries) {
            const QDateTime ran = QDateTime::fromMSecsSinceEpoch(entry.ranAt);
            if (ran.date() != day) {
                day = ran.date();
                auto* header = new QStandardItem(datetext::dayLabel(day));
                header->setData(true, sidebar::SectionRole);
                header->setFlags(Qt::ItemIsEnabled);
                historyModel_->appendRow(header);
            }
            auto* item = new QStandardItem(entry.sql.simplified());
            item->setData(datetext::shortTime(ran), sidebar::CountRole);
            item->setData(!entry.error.isEmpty(), WorkspaceSidebar::HistoryFailedRole);
            item->setData(KindHistory, kKindRole);
            item->setData(entry.sql, kSqlRole);
            item->setData(entry.id, kHistoryIdRole);
            QString tip = entry.sql.trimmed();
            if (!entry.error.isEmpty()) tip += QStringLiteral("\n\n") + entry.error;
            item->setToolTip(tip);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            historyModel_->appendRow(item);
        }
    });
}

void Workspace::openHistory(const QModelIndex& index) {
    const QString sql = index.data(kSqlRole).toString();
    if (!sql.isEmpty()) query_->newTab(sql);
}

// The History menu: Run, Copy, Save As, Insert, Add to Queries, Show in
// Explorer, Delete and Clear All History.
// Delete on a History entry or a saved query or folder.
void Workspace::deleteSidebarRow() {
    const WorkspaceSidebar::Tab tab = sidebarPanel_->tab();
    uikit::SidebarTree* view = sidebarPanel_->view(tab);
    const QModelIndex index = sidebarPanel_->sourceIndex(tab, view->currentIndex());
    if (!index.isValid()) return;
    if (tab == WorkspaceSidebar::History) {
        if (!index.data(kHistoryIdRole).isValid()) return;  // a day's header
        rowan::LocalStore::instance().deleteHistory(index.data(kHistoryIdRole).toLongLong());
        historyTimer_->start();
        return;
    }
    const int kind = index.data(kKindRole).toInt();
    if (kind == KindSavedQuery) deleteSaved(index.data(QueriesModel::PathRole).toString());
    else if (kind == KindQueryFolder)
        deleteQueryFolder(index.data(QueriesModel::RootRole).toString(), index.data(QueriesModel::FolderRole).toString());
}

void Workspace::showHistoryMenu(const QPoint& pos) {
    uikit::SidebarTree* view = sidebarPanel_->view(WorkspaceSidebar::History);
    const QModelIndex index = view->indexAt(pos);
    const QString sql = index.data(kSqlRole).toString();
    if (sql.isEmpty()) return;
    const qint64 id = index.data(kHistoryIdRole).toLongLong();
    QMenu menu(this);
    menu.addAction(tr("Run"), this, [this, sql] {
        if (QueryTab* tab = query_->newTab(sql)) tab->runAll();
    });
    menu.addAction(tr("Copy"), this, [sql] { QGuiApplication::clipboard()->setText(sql); });
    menu.addAction(tr("Save As…"), this, [sql] {
        const QString start = QSettings().value(QStringLiteral("files/lastFolder"),
                                                QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
        QString path = QueryView::fileChooser()(true, start + QStringLiteral("/query.sql"));
        if (path.isEmpty()) return;
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".sql");
        QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
        rowan::QueryLibrary::instance().write(path, sql);
        rowan::QueryLibrary::noteRecentFile(path);
    });
    menu.addAction(tr("Insert into SQL Editor"), this, [this, sql] { query_->newTab(sql); });
    menu.addAction(tr("Add to Queries…"), this, [this, sql] {
        historyToSave_ = sql;
        saveSheet_->present({});
    });
    menu.addAction(tr("Show in Explorer"), this, [] { revealer()(rowan::LocalStore::instance().path()); })
        ->setToolTip(tr("History is kept in one file for every connection"));
    menu.addAction(tr("Import…"), this, [this, sql] { importSql(sql); })->setEnabled(!params_.profile.readOnly());
    menu.addSeparator();
    menu.addAction(tr("Delete"), this, [this, id] {
        rowan::LocalStore::instance().deleteHistory(id);
        historyTimer_->start();
    })->setShortcut(QKeySequence(Qt::Key_Delete));
    menu.addAction(tr("Clear All History"), this, [this] {
        confirm_->ask(tr("Clear all history?"), tr("Everything run on %1 is forgotten.").arg(params_.profile.name),
                      {tr("Cancel"), tr("Clear")}, [this](int choice) {
            if (choice != 1) return;
            rowan::LocalStore::instance().clearHistory(query_->connectionId());
            historyTimer_->start();
        }, 1);
    });
    menu.exec(view->viewport()->mapToGlobal(pos));
}

void Workspace::onItemClicked(const QModelIndex& viewIndex) {
    const QModelIndex index = sidebarPanel_->sourceIndex(WorkspaceSidebar::Items, viewIndex);
    clickedItem_ = {};  // only a table's click makes the double-click about it
    if (const QString section = index.data(kSectionKindRole).toString(); !section.isEmpty()) {
        openOverview(itemsSchema_, section);
        return;
    }
    if (index.data(kKindRole).toInt() == KindTable) {
        clickedItem_ = {index.data(kSchemaRole).toString(), itemName(index)};
        clickedAt_.start();
        openTable(clickedItem_);
    } else if (const auto kind = sourceKindOf(index.data(kKindRole).toInt())) {
        editSource({index.data(kSchemaRole).toString(), itemName(index)}, *kind, index.data(kArgumentsRole).toString());
    }
}

void Workspace::onQueryClicked(const QModelIndex& viewIndex) {
    const QModelIndex index = sidebarPanel_->sourceIndex(WorkspaceSidebar::Queries, viewIndex);
    if (index.data(kKindRole).toInt() != KindSavedQuery) return;
    const QString path = index.data(QueriesModel::PathRole).toString();
    if (saved_.contains(path)) query_->openSaved(saved_[path]);
}

void Workspace::switchDatabase(const QString& name, bool stopConfirmed) {
    if (name == params_.profile.database) return;
    // Another workspace has it already: that one comes forward, so two never share its tabs.
    rowan::ConnectParams there = params_;
    there.profile.database = name;
    if (MainWindow::focusOpen(there)) return;
    commitOpenEditor();
    // A query still running belongs to the old database: stopped only when asked. Asked
    // before the edits, so a Cancel there hasn't already discarded them.
    if (!stopConfirmed) {
        for (QueryView* view : allViews())
            for (QueryTab* tab : view->queryTabs()) {
                if (!tab->isRunning()) continue;
                confirm_->ask(tr("Stop the query and switch?"),
                              tr("The query in \"%1\" is still running on %2.").arg(tab->record().title, params_.profile.database),
                              {tr("Cancel"), tr("Stop and Switch")}, [this, name](int choice) {
                    if (choice == 1) switchDatabase(name, true);
                }, 1);
                return;
            }
    }
    if (!pending_.isEmpty()) {
        confirmUnsaved([this, name, stopConfirmed] {
            dropPending();
            switchDatabase(name, stopConfirmed);
        });
        return;
    }
    // Table tabs belong to the database; editor tabs go along to the new one.
    for (TableSurface* s : std::as_const(surfaces_)) {
        SurfaceScope scope(this, s);
        for (const QString& key : s->view->pages()) s->view->closePage(key);
        s->view->forgetClosedPages();
        s->closedTables.clear();
    }
    // The split layout is saved per database; the panes go along, so it moves with them.
    const QString oldPanes = panesKey();
    const QString oldPaneSizes = paneSizesKey();
    const bool hadPanes = QSettings().contains(oldPanes);
    params_.profile.database = name;
    if (hadPanes) {
        QSettings().remove(oldPanes);
        QSettings().remove(oldPaneSizes);
        savePanes();
    }
    // Every pane's editors, whose running queries are cancelled as their connections go.
    for (QueryView* view : allViews()) {
        for (QueryTab* tab : view->queryTabs())
            if (tab->isRunning()) tab->stop();
        view->setConnection(params_);
    }
    ts_->model->clear();
    ts_->filterBar->setFilter({}, {});
    ts_->filterRow->hide();
    ts_->currentTable.clear();
    ts_->openTable = {};
    overviewSchema_.clear();
    schemas_.clear();
    tree_->clear();
    console_->setSource(rowan::StatementLog::sourceFor(query_->connectionId(), name));
    updatePill();
    connectSession();
}

bool Workspace::hasChangesFor(const TableRef& table) const {
    for (const rowan::TableChanges& changes : pending_.changes())
        if (changes.table == table) return true;
    return false;
}

// Goes to its tab when it's open; otherwise a click reuses a table tab nothing has
// changed in (the one in front first), and only then makes a new one.
void Workspace::openTable(const TableRef& table, OpenHow how) {
    const QString key = pageKey(table);
    const auto kind = tableKinds_.value(key, TableInfo::Kind::Table);
    const bool known = ts_->pageTables.contains(key);
    const Mode mode = ts_->nextMode.value_or(known ? ts_->pageModes.value(key, ModeData) : ModeData);
    ts_->nextMode.reset();
    if (how != OpenHow::Reuse) ts_->kept.insert(key);
    if (known) {
        ts_->pageModes.insert(key, mode);
        ts_->view->openPage(key, table.name, tableIcon(kind), !restoringPages_);
        return;
    }
    QString reuse;
    if (how != OpenHow::NewTab) {
        QStringList candidates{ts_->view->currentPage()};
        candidates += ts_->view->pages();
        for (const QString& page : candidates) {
            if (page.startsWith(kEmptyPrefix)) {  // an empty tab is there to be filled
                reuse = page;
                break;
            }
            if (page.isEmpty() || ts_->kept.contains(page) || !ts_->pageTables.contains(page)) continue;
            if (hasChangesFor(ts_->pageTables[page])) continue;
            reuse = page;
            break;
        }
    }
    ts_->pageTables.insert(key, table);
    ts_->pageModes.insert(key, mode);
    if (reuse.isEmpty()) {
        ts_->view->openPage(key, table.name, tableIcon(kind), !restoringPages_);
        return;
    }
    if (ts_->view->currentPage() == reuse) saveViewState();
    ts_->pageTables.remove(reuse);
    ts_->pageModes.remove(reuse);
    ts_->view->replacePage(reuse, key, table.name, tableIcon(kind));
}

void Workspace::saveViewState() {
    const QString key = pageKey(ts_->openTable);
    if (ts_->openTable.name.isEmpty() || !ts_->pageTables.contains(key)) return;
    ViewState state;
    state.topRow = qMax(0, ts_->grid->rowAt(0));
    state.currentRow = ts_->grid->currentIndex().row();
    state.currentColumn = qMax(0, ts_->grid->currentIndex().column());
    // The model's sort is the one in force; the header can still show one just cleared.
    state.sortSection = ts_->model->sorts().isEmpty() ? -1 : ts_->grid->horizontalHeader()->sortIndicatorSection();
    state.sortOrder = ts_->grid->horizontalHeader()->sortIndicatorOrder();
    state.sorts = ts_->model->sorts();
    state.scrollX = ts_->grid->horizontalScrollBar()->value();
    ts_->viewStates.insert(key, state);
}

// Filter and sort go with the table's load; the place waits for rows to land on.
void Workspace::restoreViewState() {
    if (!ts_->restoring) return;
    const ViewState state = *ts_->restoring;
    const int rows = ts_->model->rowCount();
    if (rows == 0) return;
    ts_->restoring.reset();
    if (state.currentRow >= 0 && state.currentRow < rows)
        ts_->grid->setCurrentIndex(ts_->model->index(state.currentRow, qMin(state.currentColumn, ts_->model->columnCount() - 1)));
    ts_->grid->scrollTo(ts_->model->index(qMin(state.topRow, rows - 1), 0), QAbstractItemView::PositionAtTop);
    ts_->grid->horizontalScrollBar()->setValue(state.scrollX);
}

void Workspace::remember(const QString& place) {
    if (navigating_ || place.isEmpty()) return;
    if (historyAt_ >= 0 && history_.value(historyAt_) == place) return;
    history_ = history_.mid(0, historyAt_ + 1);
    history_.removeAll(place);
    history_.append(place);
    constexpr int kHistoryPlaces = 50;
    if (history_.size() > kHistoryPlaces) history_.removeFirst();
    historyAt_ = int(history_.size()) - 1;
}

void Workspace::goBack() { goTo(historyAt_ - 1); }
void Workspace::goForward() { goTo(historyAt_ + 1); }

// Tabs closed since are skipped over and forgotten.
void Workspace::goTo(int at) {
    const int step = at < historyAt_ ? -1 : 1;
    while (at >= 0 && at < history_.size()) {
        const QString place = history_[at];
        navigating_ = true;
        bool found = false;
        if (place.startsWith(QStringLiteral("page:"))) {
            const QString key = place.mid(5);
            for (TableSurface* s : std::as_const(surfaces_)) {
                if (found || !s->view->hasPage(key)) continue;
                found = true;
                SurfaceScope scope(this, s);
                s->view->openPage(key, s->pageTables.value(key).name, {});
            }
        } else {
            for (QueryView* view : allViews())
                if (!found) found = view->selectEditor(place.mid(7));
        }
        navigating_ = false;
        if (found) {
            historyAt_ = at;
            return;
        }
        history_.removeAt(at);
        if (step < 0) --historyAt_;
        at = step < 0 ? at - 1 : at;
    }
}

void Workspace::activatePage(const QString& key) {
    if (key.startsWith(kEmptyPrefix)) {
        showEmptyPage();
        return;
    }
    if (key == kMetricsPage) {
        showMetricsPage();
        return;
    }
    if (key.startsWith(kDiagramPrefix)) {
        showDiagramPage(key);
        return;
    }
    if (key.startsWith(kOverviewPrefix)) {
        showItemOverview(key);
        return;
    }
    const auto it = ts_->pageTables.constFind(key);
    if (it == ts_->pageTables.constEnd()) return;
    const TableRef table = *it;
    const Mode mode = ts_->pageModes.value(key, ModeData);
    remember(QStringLiteral("page:") + key);
    if (table.name != ts_->currentTable || table.schema != ts_->openTable.schema || ts_->openTable.name.isEmpty()) {
        if (ts_->mode != ModeQuery) saveViewState();
        ts_->mode = mode;
        loadTable(table);
    }
    ts_->mode = mode;
    selectInSidebar(table);
    if (mode == ModeStructure) showStructure();
    else showData();
}

void Workspace::selectInSidebar(const TableRef& table) {
    if (table.schema != itemsSchema_ && !schemas_.isEmpty()) {
        itemsSchema_ = table.schema;
        QStringList names;
        for (const SchemaInfo& s : std::as_const(schemas_)) names.append(s.name);
        sidebarPanel_->setSchemas(names, itemsSchema_);
        fillItems();
        return;  // filling selects it
    }
    const QModelIndexList found = tree_->match(tree_->index(0, 0), Qt::DisplayRole, table.name, -1,
                                               Qt::MatchExactly | Qt::MatchRecursive);
    for (const QModelIndex& item : found) {
        if (item.data(kKindRole).toInt() == KindTable && item.data(kSchemaRole).toString() == table.schema &&
            !item.data(kExtraRole).toBool()) {
            const QModelIndex shown = sidebarPanel_->viewIndex(WorkspaceSidebar::Items, item);
            if (shown.isValid()) sidebarPanel_->view(WorkspaceSidebar::Items)->setCurrentIndex(shown);
            break;
        }
    }
}

void Workspace::loadTable(const TableRef& table) {
    rememberRecent(table);
    if (isDraftTable(table)) {
        openDraftTable(table);
        return;
    }
    ts_->draftOpened = false;
    ts_->currentTable = table.name;
    overviewSchema_.clear();
    ts_->estimatedRows = estimates_.value(pageKey(table), -1);
    ts_->statusTail.clear();  // the last table's columns and time aren't this one's
    // The lookup shares the connection, so a slow page must go first.
    ts_->model->abandon();
    ensureSurfaceSession();
    ts_->session->describe(table);
    if (ts_->mode == ModeStructure) requestStructure(table);
    updatePill();
}

void Workspace::showDescription(const rowan::TableDescription& description) {
    if (!description.error.isEmpty()) {
        if (description.table.name != ts_->currentTable) return;  // user moved on
        // The grid mustn't go on showing the table before this one: it says why this one
        // isn't there, and Reload or Reconnect tries this one again.
        ts_->model->abandon();
        ts_->model->clear();
        ts_->openTable = {};
        ts_->message->setIcon(QStringLiteral("circle-alert"));
        ts_->message->setText(description.error);
        if (ts_->mode != ModeQuery) ts_->stack->setCurrentWidget(ts_->message);
        updateEditing();
        updatePill();
        // A dropped connection is the usual cause: the ping says so, with Reconnect.
        if (ts_->session) ts_->session->ping();
        if (session_ && session_ != ts_->session) session_->ping();
        return;
    }
    if (description.table.name != ts_->currentTable) return;  // user moved on
    // Back to a tab: its filter and sort come with it.
    const auto saved = ts_->viewStates.constFind(pageKey(description.table));
    ts_->restoring.reset();
    if (saved != ts_->viewStates.constEnd()) ts_->restoring = *saved;
    ts_->grid->horizontalHeader()->blockSignals(true);
    ts_->grid->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    ts_->grid->horizontalHeader()->blockSignals(false);
    if (ts_->saveWidthsTimer->isActive()) saveWidths();
    ts_->openTable = description.table;
    loadWidths();
    ts_->needsFit = true;
    // The table's filters as they were left, unless Settings says otherwise.
    QString keyColumn;
    for (const rowan::ColumnInfo& column : description.columns)
        if (column.primaryKey) {
            keyColumn = column.name;
            break;
        }
    ts_->filterBar->setColumns(description.columns, keyColumn);
    const QJsonObject savedFilters = QJsonDocument::fromJson(QSettings().value(filtersKey()).toByteArray()).object();
    const FilterOptions::Visibility visibility = FilterOptions::instance().visibility();
    const bool remember = visibility == FilterOptions::Visibility::Remember;
    const bool matchAll = savedFilters.value("matchAll").toBool(true);
    const rowan::TableFilter shown = remember ? rowan::TableFilter::fromJson(savedFilters.value("rows").toArray(), matchAll)
                                              : rowan::TableFilter{};
    const rowan::TableFilter applied = remember ? rowan::TableFilter::fromJson(savedFilters.value("applied").toArray(), matchAll)
                                                : rowan::TableFilter{};
    ts_->filterBar->setFilter(shown, applied);
    // A foreign key or URL that opened this table brings its own filter.
    rowan::TableFilter opening = applied;
    bool forced = false;
    if (ts_->pendingFilter && ts_->pendingFilter->first == description.table) {
        opening = ts_->pendingFilter->second;
        ts_->filterBar->setFilter(opening, opening);
        ts_->pendingFilter.reset();
        forced = true;
    }
    ts_->filterRow->setVisible(visibility == FilterOptions::Visibility::AlwaysShow ||
                           (remember && savedFilters.value("shown").toBool()) || forced);
    ts_->model->setRowOrder(description.rowOrder);
    ts_->model->setTable(description.table, description.columns, opening);
    // Another table starts at its left edge; one coming back gets its place back once it lands.
    if (!ts_->restoring) ts_->grid->horizontalScrollBar()->setValue(0);
    startCount(false);
    updateCountButton();
    updateForeignKeys();
    updateFilterButton();
    if (forced) saveFilters();
    // Every sort column comes back; the header shows the first.
    if (ts_->restoring && !ts_->restoring->sorts.isEmpty()) {
        QList<rowan::SortKey> sorts;
        for (const rowan::SortKey& key : ts_->restoring->sorts)
            if (ts_->model->columnIndex(key.column) >= 0) sorts.append(key);
        if (!sorts.isEmpty()) {
            QHeaderView* header = ts_->grid->horizontalHeader();
            header->blockSignals(true);
            header->setSortIndicator(ts_->model->columnIndex(sorts.first().column),
                                     sorts.first().ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
            header->blockSignals(false);
            header->viewport()->update();
            ts_->model->setSorts(sorts);
        }
    } else if (ts_->restoring && ts_->restoring->sortSection >= 0 && ts_->restoring->sortSection < ts_->model->columnCount()) {
        ts_->grid->horizontalHeader()->setSortIndicator(ts_->restoring->sortSection, ts_->restoring->sortOrder);
    }
    restorePins();
    restoreHidden();
    if (ts_->mode == ModeData && !ts_->view->currentPage().isEmpty()) {
        ts_->stack->setCurrentWidget(ts_->gridPage);
        ts_->tableBar->show();
    }
    updateEditing();
    updateExportButton();
    if (ts_->mode == ModeStructure) requestStructure(description.table);
    updatePill();
}

QString Workspace::widthsKey() const {
    const auto part = [](const QString& text) { return QString::fromLatin1(text.toUtf8().toPercentEncoding()); };
    const rowan::ConnectionProfile& p = params_.profile;
    return QStringLiteral("grids/%1/%2/%3.%4")
        .arg(part(p.id.isEmpty() ? p.name : p.id), part(p.database), part(ts_->openTable.schema), part(ts_->openTable.name));
}

void Workspace::loadWidths() {
    ts_->savedWidths.clear();
    const QVariantMap stored = QSettings().value(widthsKey()).toMap();
    for (auto it = stored.begin(); it != stored.end(); ++it)
        if (it.value().toInt() > 0) ts_->savedWidths.insert(it.key(), it.value().toInt());  // older saves kept hidden ones at 0
    ts_->columnWidths = ts_->savedWidths;
}

void Workspace::saveWidths() {
    ts_->saveWidthsTimer->stop();
    QVariantMap stored;
    for (auto it = ts_->savedWidths.begin(); it != ts_->savedWidths.end(); ++it) stored.insert(it.key(), it.value());
    QSettings().setValue(widthsKey(), stored);
}

void Workspace::applyWidths() {
    ts_->applyingWidths = true;
    QHeaderView* header = ts_->grid->horizontalHeader();
    for (int i = 0; i < ts_->model->columnCount(); ++i) {
        const auto it = ts_->columnWidths.find(ts_->model->headerData(i, Qt::Horizontal, Qt::DisplayRole).toString());
        if (it != ts_->columnWidths.end()) header->resizeSection(i, *it);
    }
    ts_->applyingWidths = false;
}

// First look at a table: fit each column the user hasn't sized to its header and
// a sample of its data.
void Workspace::fitColumns() {
    ts_->needsFit = false;
    fitColumnsFrom(0);
}

void Workspace::fitColumnsFrom(int firstRow, bool widenOnly) {
    const QFontMetrics cells(ts_->grid->font());
    auto* header = qobject_cast<uikit::GridHeader*>(ts_->grid->horizontalHeader());
    const int rows = ts_->model->rowCount();
    const int last = qMin(rows, firstRow + kFitSampleRows);
    bool changed = false;
    for (int c = 0; c < ts_->model->columnCount(); ++c) {
        const QString name = ts_->model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
        if (ts_->savedWidths.contains(name)) continue;
        const bool numeric = rows > firstRow && ts_->model->index(firstRow, c).data(TableGridModel::NumericRole).toBool();
        if (widenOnly && !numeric) continue;  // text was sized on the first page; only numbers grow
        int width = 0;
        if (!widenOnly) {
            width = header ? header->labelWidth(c) : 0;
            if (ts_->model->isEditable()) width = qMax(width, placeholderWidth(c));
            for (int row = firstRow; row < last; ++row) {
                const QString text = GridDelegate::shownText(ts_->model->index(row, c));
                width = qMax(width, cells.horizontalAdvance(text) + cellPadding());
            }
        }
        // Numbers grow down a sorted page, so a sample from its top misses the widest
        // (an id sorted descending, or a total). One page is cheap to read for them:
        // the longest raw value is the widest once formatted, so only it is formatted.
        // Never more than a page, or every page landing would read all that's loaded.
        const int pageEnd = qMin(rows, firstRow + ts_->model->pageSize());
        if (numeric && pageEnd > (widenOnly ? firstRow : last)) {
            int longestRow = firstRow, longestSize = -1;
            for (int row = firstRow; row < pageEnd; ++row) {
                const int size = int(ts_->model->index(row, c).data(Qt::DisplayRole).toString().size());
                if (size > longestSize) longestSize = size, longestRow = row;
            }
            const QString text = GridDelegate::shownText(ts_->model->index(longestRow, c));
            width = qMax(width, cells.horizontalAdvance(text) + cellPadding());
        }
        width = qBound(kMinColumnWidth, width, kMaxFitWidth);
        const auto had = ts_->columnWidths.constFind(name);
        if (widenOnly && had != ts_->columnWidths.constEnd() && *had >= width) continue;
        ts_->columnWidths.insert(name, width);
        changed = true;
    }
    ts_->fittedRows = rows;
    if (changed || !widenOnly) applyWidths();
}

// Every page after the first: columns the user hasn't sized grow to what it shows,
// so a page of bigger numbers isn't cut off. They never shrink as pages turn. Only
// the page that landed is read: the new rows at the end, or what's on screen when
// an earlier page came back.
void Workspace::widenColumnsToPage() {
    const int rows = ts_->model->rowCount();
    const int start = rows > ts_->fittedRows ? qMax(ts_->fittedRows, rows - ts_->model->pageSize())
                                              : qMax(0, ts_->grid->rowAt(0));
    fitColumnsFrom(start, true);
}

// Cell text's room either side, as the grid draws it, with a little slack so a fitted
// column never clips its last glyph.
int Workspace::cellPadding() {
    constexpr int kFitSlack = 2;
    return 2 * uikit::Theme::instance().gridPadding() + kFitSlack;
}

// The first page sized the columns; rows further down can be wider. This fits every
// column to the rows in view now, the ones the user sized too, since they asked.
void Workspace::fitColumnsToView() {
    if (ts_->model->columnCount() == 0) return;
    ts_->savedWidths.clear();
    fitColumnsFrom(qMax(0, ts_->grid->rowAt(0)));
    saveWidths();
}

void Workspace::onSectionResized(int section, int, int newSize) {
    // Hiding a column reports it as 0 wide; that's not a width to keep.
    if (ts_->applyingWidths || section >= ts_->model->columnCount() || newSize <= 0) return;
    const QString name = ts_->model->headerData(section, Qt::Horizontal, Qt::DisplayRole).toString();
    ts_->columnWidths.insert(name, newSize);
    ts_->savedWidths.insert(name, newSize);
    ts_->saveWidthsTimer->start();
}

void Workspace::updateEditing() {
    const bool onGrid = ts_->stack->currentWidget() == ts_->gridPage;
    const auto failed = pending_.failedTable();
    const bool failedHere = onGrid && failed && failed->schema == ts_->openTable.schema && failed->name == ts_->openTable.name;
    if (failedHere) {
        const QString row = pending_.failureRow().isEmpty() ? tr("The new row") : tr("The row %1").arg(pending_.failureRow());
        const QString reason = pending_.failureMessage().section(QLatin1Char('\n'), 0, 0).trimmed();
        ts_->failureNotice->setText(tr("%1 couldn't be saved. %2").arg(row, reason));
        ts_->failureNotice->setToolTip(pending_.failureMessage());
    }
    ts_->failureNotice->setVisible(failedHere);
    // + is Add Row on the data, Add Column on the structure.
    const bool onStructure = ts_->stack->currentWidget() == ts_->structure && structureEditable();
    ts_->tableBar->addRow()->setVisible((onGrid && ts_->model->isEditable()) || onStructure);
    ts_->tableBar->addRow()->setToolTip(onStructure ? tr("Add Column (Ctrl+I)") : tr("Add Row (Ctrl+I)"));
    QString notice;
    // Only once the table is in: before that the model isn't editable because it's empty,
    // and a table still loading isn't one without a key.
    const bool loaded = !ts_->openTable.name.isEmpty() && ts_->model->table() == ts_->openTable;
    if (onGrid && loaded && !ts_->model->isEditable()) {
        const auto kind = tableKinds_.value(ts_->openTable.schema + QLatin1Char('.') + ts_->openTable.name, TableInfo::Kind::Table);
        notice = ts_->model->isReadOnly() ? tr("This connection is read-only. Edits are off, and the server refuses writes.")
                 : kind == TableInfo::Kind::Table
                     ? tr("This table has no primary key, so it's read-only. Rowan won't guess which row to change.")
                     : tr("Views are read-only.");
    }
    ts_->readOnlyNotice->setText(notice);
    ts_->readOnlyNotice->setVisible(!notice.isEmpty());
}

void Workspace::openReview() {
    commitOpenEditor();
    if (review_->isOpen()) {  // Preview again puts it away
        review_->close();
        return;
    }
    if (pending_.isEmpty()) return;
    review_->present(pending_.changes(), commitPlan(), previewAnchor());
    blockIncomplete();
}

// Under the toolbar's Preview.
QRect Workspace::previewAnchor() const {
    const QRect segment = commitControl_->segmentRect(SegmentPreview);
    return QRect(commitControl_->mapTo(host_, segment.topLeft()), segment.size());
}

// What's open of the preview shows what's staged now, as edits come and go.
void Workspace::refreshPreview() {
    if (!review_) return;
    if (review_->isOpen()) {
        if (pending_.isEmpty()) review_->close();
        else review_->content()->setChanges(pending_.changes(), commitPlan());
    }
    if (review_->windowContent()) review_->windowContent()->setChanges(pending_.changes(), commitPlan());
}

// A new row missing a value only the user can give never goes to the server.
bool Workspace::blockIncomplete() {
    const auto table = pending_.markIncomplete();
    if (!table) return false;
    if (!review_->shown()) review_->present(pending_.changes(), commitPlan(), previewAnchor());
    review_->shown()->showBlocked(tr("Nothing was sent. New row in %1.%2: %3")
                             .arg(table->schema, table->name, pending_.failureMessage()));
    ts_->model->repaintMarkers();
    updateEditing();
    return true;
}

void Workspace::commitReviewed() {
    pending_.clearFailure();
    ts_->model->repaintMarkers();
    updateEditing();
    if (blockIncomplete()) return;
    commitGuarded();
}

// Protection, before anything that changes the database: Confirm shows the
// statements and asks; Strict wants the connection's name typed as well.
// Safe Mode: Alert modes list what's about to be sent and ask; Safe modes also want the
// database password. Mode 2 of each lets SELECT, EXPLAIN and SHOW through.
void Workspace::guardStatements(const QStringList& statements, std::function<void()> proceed, bool asWrite) {
    const rowan::SafeMode mode = params_.profile.safeMode;
    QStringList asked;
    for (const QString& statement : statements)
        if (rowan::safeModeAsks(mode, !asWrite && sqlscript::isPlainQuery(statement))) asked.append(statement);
    if (asked.isEmpty()) {
        proceed();
        return;
    }
    constexpr int kShownStatements = 3;
    constexpr int kStatementChars = 120;
    QStringList lines;
    for (int i = 0; i < asked.size() && i < kShownStatements; ++i) {
        QString line = asked[i].simplified();
        if (line.size() > kStatementChars) line = line.left(kStatementChars) + QStringLiteral("…");
        lines.append(line);
    }
    if (asked.size() > kShownStatements) lines.append(tr("and %1 more").arg(asked.size() - kShownStatements));
    const QString where = params_.profile.name;
    const QString title = asked.size() == 1 ? tr("Send this to %1?").arg(where)
                                            : tr("Send %1 statements to %2?").arg(asked.size()).arg(where);
    const auto done = [proceed = std::move(proceed)](int choice) {
        if (choice == 1) proceed();
    };
    const QStringList buttons{tr("Cancel"), tr("Send")};
    if (!rowan::safeModeWantsPassword(mode)) {
        confirm_->ask(title, lines.join(QLatin1Char('\n')), buttons, done);
        return;
    }
    confirm_->askSafeMode(title, lines.join(QLatin1Char('\n')), params_.profile.name, mode, params_.password,
                          tr("send"), buttons, done);
}

// A commit is all writes, so any level but Silent asks before it goes.
void Workspace::commitGuarded() {
    QString conflict;
    rowan::followSchema(pending_.changes(), pending_.schemaChanges(), &conflict);
    if (!conflict.isEmpty()) {  // row edits on what the structure edits take away
        if (review_->isOpen()) review_->close();
        confirm_->ask(tr("Can't commit these together"),
                      conflict + QStringLiteral("\n\n") + tr("Discard those row edits, or commit them before the structure change."),
                      {tr("OK")}, [](int) {});
        return;
    }
    if (params_.profile.safeMode == rowan::SafeMode::Silent) {
        if (CodePreviewContent* shown = review_->shown()) shown->setBusy(true);
        sendCommit();
        return;
    }
    if (review_->isOpen()) review_->close();
    QStringList statements;
    const rowan::CommitPlan plan = commitPlan();
    for (const rowan::ParamStatement& statement : plan.statements) statements.append(statement.sql);
    for (const rowan::DdlStep& step : plan.after) statements.append(step.sql);
    guardStatements(statements, [this] { sendCommit(); });
}

void Workspace::updateSafeModeButton() {
    if (!safeModeButton_) return;
    const rowan::SafeMode mode = params_.profile.safeMode;
    safeModeButton_->setIcon(connectiontags::safeModeIcon(mode),
                             tr("Safe Mode: %1").arg(connectiontags::safeModeTitle(mode)));
    safeModeButton_->setAccessibleDescription(connectiontags::safeModeHint(mode));
}

void Workspace::showSafeModeMenu() {
    QMenu menu(this);
    for (rowan::SafeMode level : {rowan::SafeMode::Silent, rowan::SafeMode::Alert1, rowan::SafeMode::Alert2,
                                  rowan::SafeMode::Safe1, rowan::SafeMode::Safe2}) {
        QAction* action = menu.addAction(connectiontags::safeModeTitle(level), this, [this, level] { chooseSafeMode(level); });
        action->setCheckable(true);
        action->setChecked(level == params_.profile.safeMode);
        action->setToolTip(connectiontags::safeModeHint(level));
    }
    menu.setToolTipsVisible(true);
    menu.exec(safeModeButton_->mapToGlobal(QPoint(0, safeModeButton_->height())));
}

// Out of Safe Mode 1 or 2, the database password first; into any level, straight away.
void Workspace::chooseSafeMode(rowan::SafeMode mode) {
    const rowan::SafeMode from = params_.profile.safeMode;
    if (mode == from) return;
    if (!rowan::safeModeWantsPassword(from) || rowan::safeModeWantsPassword(mode)) {
        applySafeMode(mode);
        return;
    }
    confirm_->askSafeMode(tr("Change Safe Mode for %1?").arg(params_.profile.name), {}, params_.profile.name, from,
                          params_.password, tr("change it to %1").arg(connectiontags::safeModeTitle(mode)),
                          {tr("Cancel"), tr("Change")}, [this, mode](int choice) {
        if (choice == 1) applySafeMode(mode);
    });
}

// Saved with the connection, and every workspace open on it follows.
void Workspace::applySafeMode(rowan::SafeMode mode) {
    rowan::ProfileStore store;
    for (rowan::ConnectionProfile profile : store.load())
        if (profile.id == params_.profile.id) {
            profile.safeMode = mode;
            store.upsert(profile);
        }
    for (Workspace* workspace : openWorkspaces())
        if (workspace->params_.profile.id == params_.profile.id || workspace == this) {
            workspace->params_.profile.safeMode = mode;
            workspace->updateSafeModeButton();
            if (workspace->metrics_) workspace->metrics_->setConnection(workspace->params_);
        }
    showTransientState(connectiontags::safeModeTitle(mode), int(StatusPill::State::Good));
}

void Workspace::onCommitted(const rowan::CommitResult& result) {
    pill_->setBusy(isExporting());
    if (!result.error.isEmpty()) {
        pill_->setState(tr("Commit failed"), StatusPill::State::Bad);
        // Sent straight from Ctrl+S: the preview opens to say what went wrong.
        if (!review_->shown()) review_->present(pending_.changes(), committingPlan_, previewAnchor());
        // Nothing changed on the server, so the loaded rows still stand and the
        // grid keeps its place. A structure statement isn't a row to point at.
        const int rowStatement = result.failedStatement - committingPlan_.schemaCount;
        const auto table = rowStatement >= 0 ? pending_.markFailed(rowStatement, result.error) : std::nullopt;
        QString where;
        if (table) {
            where = table->schema + QLatin1Char('.') + table->name + QStringLiteral(", ") +
                    (pending_.failureRow().isEmpty() ? tr("new row") : pending_.failureRow());
        }
        review_->shown()->showFailure(result.error, result.failedStatement, where);
        ts_->model->repaintMarkers();
        updateEditing();
        return;
    }
    if (review_->isOpen()) review_->close();
    showTransientState(tr("Committed"), int(StatusPill::State::Good));
    // In History, with what each changed row held before.
    {
        rowan::HistoryEntry entry;
        entry.connection = query_->connectionId();
        entry.database = params_.profile.database;
        entry.sql = rowan::commitHistoryText(committingPlan_, committing_);
        entry.ranAt = QDateTime::currentMSecsSinceEpoch();
        entry.elapsedMs = result.elapsedMs;
        entry.rows = result.statements;
        if (!entry.sql.isEmpty()) rowan::LocalStore::instance().addHistory(entry);
        historyTimer_->start();
    }

    // Statements run table by table: deletes, updates, inserts. Pick out the open
    // table's saved rows so the grid shows them without losing its place; results
    // from any of the tables take theirs too.
    QList<ResultModel::Committed> forResults;
    {
        int at = committingPlan_.schemaCount;
        for (const rowan::TableChanges& table : committing_) {
            ResultModel::Committed done;
            done.table = table.table;
            for (const rowan::RowChange& change : table.deletes) done.deleted.append(change.key);
            at += int(table.deletes.size());
            for (const rowan::RowChange& change : table.updates)
                done.updated.append({change.key, result.returned.value(at++), change.values});
            for (qsizetype i = 0; i < table.inserts.size(); ++i) done.inserted.append(result.returned.value(at++));
            forResults.append(done);
        }
    }
    struct Landing {
        TableSurface* surface;
        QList<TableGridModel::Saved> updated;
        QList<rowan::Row> inserted;
        bool reload = false;
        int oldInserts = 0;
        int keepRow = 0;
    };
    QList<Landing> landings;
    for (TableSurface* surface : std::as_const(surfaces_)) {
        SurfaceScope each(this, surface);
        Landing landing{surface};
        QList<TableGridModel::Saved>& updated = landing.updated;
        QList<rowan::Row>& inserted = landing.inserted;
        bool& reload = landing.reload;
        int& oldInserts = landing.oldInserts;
        int statement = committingPlan_.schemaCount;  // the rows' statements come after the structure's
        for (const rowan::TableChanges& table : committing_) {
            const bool open = table.table.schema == ts_->openTable.schema && table.table.name == ts_->openTable.name;
            statement += int(table.deletes.size());
            if (open && !table.deletes.isEmpty()) reload = true;  // rows below move up
            for (const rowan::RowChange& change : table.updates) {
                const rowan::Row saved = result.returned.value(statement++);
                if (!open) continue;
                if (saved.isEmpty()) reload = true;
                else updated.append({change.key, saved});
            }
            for (qsizetype i = 0; i < table.inserts.size(); ++i) {
                const rowan::Row saved = result.returned.value(statement++);
                if (!open) continue;
                ++oldInserts;
                if (saved.isEmpty()) reload = true;
                else inserted.append(saved);
            }
        }
        landing.keepRow = qMax(0, ts_->grid->rowAt(0));
        landings.append(landing);
    }
    QList<std::pair<TableRef, TableRef>> renamed;
    for (const rowan::TableDraft& draft : pending_.schemaChanges().tables)
        if (!draft.isNew() && draft.before != draft.after) renamed.append({draft.before, draft.after});
    committing_.clear();
    pending_.clear();
    followRenamedTables(renamed);
    for (const Landing& landing : std::as_const(landings)) {
        SurfaceScope each(this, landing.surface);
        ts_->model->applyCommitted(landing.oldInserts, landing.updated, landing.inserted, landing.reload, landing.keepRow);
    }
    for (QueryView* view : allViews()) view->applyCommitted(forResults);
    updateEditing();
    afterCommit_ = committingPlan_.after;
    if (std::exchange(committingSchema_, false)) schemaCommitted();
    runAfterCommit();
}

// The structure's DDL first, then the rows on the names it leaves.
rowan::CommitPlan Workspace::commitPlan() const {
    const rowan::SchemaChanges schema = pending_.schemaChanges();
    return rowan::planCommit(session_->schemaStatements(schema), session_->statementsFor(rowan::followSchema(pending_.changes(), schema)));
}

// One at a time, each after the last answered, so they run in order.
void Workspace::runAfterCommit() {
    if (afterCommit_.isEmpty()) return;
    const rowan::DdlStep step = afterCommit_.takeFirst();
    auto* wait = new QObject(this);
    connect(session_, &Session::executed, wait, [this, wait, step](const QString& sql, const QString& error) {
        if (sql != step.sql) return;
        wait->deleteLater();
        if (!error.isEmpty()) {
            afterCommit_.clear();
            showTransientState(tr("Saved, but %1 failed").arg(step.title), int(StatusPill::State::Bad));
            confirm_->ask(tr("The commit was saved, but this didn't run"), step.title + QStringLiteral("\n\n") + error,
                          {tr("OK")}, [](int) {});
            schemaCommitted();
            return;
        }
        if (afterCommit_.isEmpty()) schemaCommitted();
        runAfterCommit();
    });
    session_->execute(step.sql);
}

// Structure changed: the sidebar, autocomplete and the open table catch up.
void Workspace::schemaCommitted() {
    refreshSchema();
    for (TableSurface* surface : QList<TableSurface*>(surfaces_)) {  // a table open in any pane may have changed
        SurfaceScope scope(this, surface);
        reloadAfterSchema();
    }
}

void Workspace::followRenamedTables(const QList<std::pair<TableRef, TableRef>>& renamed) {
    for (const auto& [was, now] : renamed) {
        const QString from = pageKey(was), to = pageKey(now);
        for (TableSurface* surface : std::as_const(surfaces_)) {
            SurfaceScope scope(this, surface);
            if (ts_->openTable == was) {  // the reload after the commit reads it by its new name
                ts_->openTable = now;
                ts_->currentTable = now.name;
            }
            if (!ts_->pageTables.contains(from)) continue;
            ts_->pageTables.remove(from);
            ts_->pageTables.insert(to, now);
            if (ts_->pageModes.contains(from)) ts_->pageModes.insert(to, ts_->pageModes.take(from));
            if (ts_->viewStates.contains(from)) ts_->viewStates.insert(to, ts_->viewStates.take(from));
            if (ts_->kept.remove(from)) ts_->kept.insert(to);
            ts_->view->rekeyPage(from, to, now.name);
        }
        if (tableKinds_.contains(from)) tableKinds_.insert(to, tableKinds_.take(from));
        // Back and forward go to it under its new name.
        for (QString& place : history_)
            if (place == QStringLiteral("page:") + from) place = QStringLiteral("page:") + to;
    }
}

void Workspace::reloadAfterSchema() {
    if (ts_->draftOpened && !ts_->openTable.name.isEmpty()) {  // made now: load it like any table
        ts_->draftOpened = false;
        loadTable(ts_->openTable);
        // The draft's stand-in has the same name, so it would pass for loaded.
        requestStructure(ts_->openTable, true);
        if (ts_->mode == ModeStructure) showStructure();
        return;
    }
    if (ts_->openTable.name.isEmpty()) return;
    // Its columns may have changed: Data reads them again too, not only Structure.
    const TableRef table = ts_->openTable;
    describeAgain();
    if (ts_->mode == ModeStructure) requestStructure(table, true);
}

// The open table's columns read again, as opening it does, keeping its place, sort and filter.
void Workspace::describeAgain() {
    const TableRef table = ts_->openTable;
    if (table.name.isEmpty()) {
        ts_->model->refresh();
        return;
    }
    saveViewState();
    if (const rowan::TableFilter applied = ts_->model->filter(); !applied.isEmpty()) ts_->pendingFilter = std::pair{table, applied};
    ts_->openTable = {};
    loadTable(table);
}

// From Pending Changes: go to the table and row that stopped the commit.
void Workspace::showFailedRow() {
    const auto table = pending_.failedTable();
    review_->close();
    if (!table) return;
    revealFailure_ = true;
    const bool open = table->schema == ts_->openTable.schema && table->name == ts_->openTable.name;
    if (open && ts_->stack->currentWidget() == ts_->gridPage) {
        revealFailedRow();
        return;
    }
    if (open) showData();
    else openTable(*table);
    revealFailedRow();  // already loaded when the table was open
}

void Workspace::revealFailedRow() {
    if (!revealFailure_ || ts_->stack->currentWidget() != ts_->gridPage) return;
    const auto table = pending_.failedTable();
    if (!table || table->schema != ts_->openTable.schema || table->name != ts_->openTable.name) return;
    // Only loaded rows can be found; the outline still shows on scrolling there.
    revealFailure_ = false;
    const int row = ts_->model->failedRow();
    if (row < 0) return;
    ts_->grid->setCurrentIndex(ts_->model->index(row, 0));
    ts_->grid->selectRow(row);
    ts_->grid->scrollTo(ts_->model->index(row, 0), QAbstractItemView::PositionAtCenter);
    ts_->grid->setFocus();
}

void Workspace::discardChanges() {
    commitOpenEditor(false);  // what it held goes with the rest
    pending_.discard();
    for (TableSurface* s : std::as_const(surfaces_)) s->model->stagedChangedElsewhere();
    for (QueryView* view : allViews()) view->stagedChangedElsewhere();
    showStructureDrafts();
}

// Every pane's Structure, Index and Triggers lists back to what's staged, so a
// discarded draft can't linger on screen and come back with the next edit.
void Workspace::showStructureDrafts() {
    for (TableSurface* s : QList<TableSurface*>(surfaces_)) {
        if (!surfaces_.contains(s) || !s->structure->hasStructure()) continue;
        SurfaceScope scope(this, s);
        showStructureDraft();
    }
}

// Every editor pane: results in any of them may hold staged edits.
QList<QueryView*> Workspace::allViews() const {
    QList<QueryView*> views;
    if (query_) views.append(query_);  // not made yet early in the constructor
    views += panes_;
    return views;
}

void Workspace::resultStaged() {
    for (TableSurface* s : std::as_const(surfaces_)) s->model->stagedChangedElsewhere();  // the same table may be open in a grid
    updateChanges();
    updateEditing();
}

void Workspace::undoChange() {
    if (ts_->stack->currentWidget() == ts_->gridPage) ts_->model->undo();
    else if (ts_->stack->currentWidget() != ts_->gridPage && pending_.undo()) {
        ts_->model->stagedChangedElsewhere();
        showStructureDrafts();
        updateEditing();
    }
    for (TableSurface* s : std::as_const(surfaces_))
        if (s != ts_) s->model->stagedChangedElsewhere();
    for (QueryView* view : allViews()) view->stagedChangedElsewhere();
    updateChanges();
}

void Workspace::redoChange() {
    if (ts_->stack->currentWidget() == ts_->gridPage) ts_->model->redo();
    else if (ts_->stack->currentWidget() != ts_->gridPage && pending_.redo()) {
        ts_->model->stagedChangedElsewhere();
        showStructureDrafts();
        updateEditing();
    }
    for (TableSurface* s : std::as_const(surfaces_))
        if (s != ts_) s->model->stagedChangedElsewhere();
    for (QueryView* view : allViews()) view->stagedChangedElsewhere();
    updateChanges();
}

// The foreign_key cell: where the column points, in a sheet; saved into the draft.
void Workspace::editForeignKey(int row) {
    if (!structureEditable()) return;
    const rowan::TableDraft draft = ts_->structure->columnsModel()->draft();
    if (row < 0 || row >= draft.columns.size()) return;
    const int index = ts_->structure->columnsModel()->foreignKeyFor(row);
    rowan::ConstraintInfo key;
    if (index >= 0) key = draft.foreignKeys[index].after;
    else key.columns = {draft.columns[row].after.name};
    foreignKeySheet_->present(draft.after, key, index >= 0, catalog_,
                              [this, index](std::optional<rowan::ConstraintInfo> chosen) {
        rowan::TableDraft next = ts_->structure->columnsModel()->draft();
        if (index >= 0) {
            rowan::ForeignKeyDraft& existing = next.foreignKeys[index];
            if (!chosen) {
                if (existing.isNew()) next.foreignKeys.removeAt(index);
                else existing.dropped = true;
            } else {
                // Keeps its name unless one was typed.
                if (chosen->name.isEmpty()) chosen->name = existing.after.name;
                existing.after = *chosen;
            }
        } else if (chosen) {
            next.foreignKeys.append({{}, *chosen, false});
        }
        stageDraft(next);
    });
}

// Tables can be changed; views by their definition, and nothing on a read-only connection.
bool Workspace::structureEditable() const {
    return ts_->structure->hasStructure() && ts_->structure->structure().kind == rowan::TableInfo::Kind::Table &&
           !params_.profile.readOnly();
}

// The staged draft when there is one, else the table as it loaded.
void Workspace::showStructureDraft() {
    if (!ts_->structure->hasStructure()) return;
    const rowan::TableStructure& structure = ts_->structure->structure();
    const rowan::TableDraft* staged = pending_.draft(structure.table);
    if (ts_->draftOpened && !staged) {  // undone or discarded before it was made
        ts_->draftOpened = false;
        const QString page = pageKey(structure.table);
        QTimer::singleShot(0, this, [view = QPointer<QueryView>(ts_->view), page] { if (view) view->closePage(page); });
        return;
    }
    ts_->structure->setDraft(staged ? *staged : rowan::TableDraft::from(structure), structureEditable());
    updateAddButton();
}

// + adds what the page lists: a row, a column, an index or a trigger.
void Workspace::updateAddButton() {
    if (ts_->mode != ModeStructure) return;
    const StructureView::Page page = ts_->structure->page();
    ts_->tableBar->addRow()->setVisible(structureEditable() && page != StructureView::Page::Ddl);
    ts_->tableBar->addRow()->setToolTip(page == StructureView::Page::Indexes    ? tr("Add Index (Ctrl+I)")
                                    : page == StructureView::Page::Triggers ? tr("Add Trigger (Ctrl+I)")
                                                                            : tr("Add Column (Ctrl+I)"));
}

void Workspace::stageDraft(const rowan::TableDraft& draft) {
    if (!structureEditable()) return;
    pending_.snapshot();
    if (draft.isNew() && ts_->draftOpened && ts_->structure->structure().table != draft.after) {
        const TableRef was = ts_->structure->structure().table;
        pending_.removeDraft(was);
        rowan::TableStructure renamed = ts_->structure->structure();
        renamed.table = draft.after;
        ts_->structure->setStructure(renamed);
        for (auto it = ts_->pageTables.begin(); it != ts_->pageTables.end(); ++it)
            if (*it == was) *it = draft.after;
        ts_->currentTable = draft.after.name;
        ts_->openTable = draft.after;
        ts_->view->renamePage(ts_->view->currentPage(), draft.after.name);
    }
    pending_.setDraft(draft);
    showStructureDraft();
    updateChanges();  // the toolbar's Commit, the preview, and editing with them
}

// Pastes a block from the top-left of the selection, or fills the selection with
// one copied value, as spreadsheets do. One undo step either way.
void Workspace::pasteCells() {
    if (ts_->stack->currentWidget() != ts_->gridPage || !ts_->model->isEditable()) return;
    const QList<QStringList> rows = gridclipboard::parse(QGuiApplication::clipboard()->text());
    if (rows.isEmpty()) return;
    const QModelIndexList selected = ts_->grid->selectionModel()->selectedIndexes();
    QList<std::pair<QModelIndex, QString>> values;
    // Exactly as pasted: an empty field is '' where the column takes it, NULL or \N is NULL.
    const auto exact = [this, &values](const QModelIndex& index, const QString& field) {
        const std::optional<QString> value = gridclipboard::pastedValue(field, ts_->model->columns()[index.column()]);
        if (!value && index.data(TableGridModel::EditStateRole).toInt() == TableGridModel::InsertedRow) return;  // stays DEFAULT
        values.append({index, value.value_or(QString())});
    };

    if (rows.size() == 1 && rows[0].size() == 1 && selected.size() > 1) {
        for (const QModelIndex& index : selected) exact(index, rows[0][0]);
    } else {
        const QHeaderView* header = ts_->grid->horizontalHeader();
        QModelIndex anchor = ts_->grid->currentIndex();
        for (const QModelIndex& index : selected) {
            if (!anchor.isValid() || index.row() < anchor.row() ||
                (index.row() == anchor.row() && header->visualIndex(index.column()) < header->visualIndex(anchor.column())))
                anchor = index;
        }
        if (!anchor.isValid()) return;
        const int firstVisual = header->visualIndex(anchor.column());
        for (int r = 0; r < rows.size(); ++r) {
            const int row = anchor.row() + r;
            if (row >= ts_->model->rowCount()) break;
            for (int c = 0; c < rows[r].size(); ++c) {
                const int column = header->logicalIndex(firstVisual + c);
                if (column < 0) break;
                exact(ts_->model->index(row, column), rows[r][c]);
            }
        }
    }
    ts_->model->setExact(values);
}

// A new row shows DEFAULT in every unset cell, drawn in the italic data face.
int Workspace::placeholderWidth(int column) const {
    const QString text = ts_->model->placeholder(column);
    const QFontMetrics italic(uikit::font(FontRole::DataItalic));
    if (text.isNull()) return italic.horizontalAdvance(QStringLiteral("NULL")) + 2 * metric::s4 + cellPadding();  // the pill
    return qMin(italic.horizontalAdvance(text) + cellPadding(), kMaxFitWidth);
}

// Columns sized before there was a new row (by the user, or from narrow data)
// widen so DEFAULT reads in full. Not saved: it's for the new row, not a choice.
void Workspace::makeRoomForDefault() {
    QHeaderView* header = ts_->grid->horizontalHeader();
    ts_->applyingWidths = true;
    for (int c = 0; c < ts_->model->columnCount(); ++c) {
        const int needed = placeholderWidth(c);
        if (header->sectionSize(c) >= needed) continue;
        header->resizeSection(c, needed);
        ts_->columnWidths.insert(ts_->model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString(), needed);
    }
    ts_->applyingWidths = false;
}

void Workspace::addRow() {
    if (ts_->stack->currentWidget() == ts_->structure) {  // + Column, Index or Trigger, as the page has it
        switch (ts_->structure->page()) {
        case StructureView::Page::Columns: ts_->structure->addColumn(); break;
        case StructureView::Page::Indexes: ts_->structure->addIndex(); break;
        case StructureView::Page::Triggers: ts_->structure->addTrigger(); break;
        case StructureView::Page::Ddl: break;
        }
        return;
    }
    if (ts_->stack->currentWidget() != ts_->gridPage || !ts_->model->isEditable()) return;
    ts_->model->addRow();
    makeRoomForDefault();
    ts_->grid->scrollToTop();
    ts_->grid->setCurrentIndex(ts_->model->index(0, 0));
    ts_->grid->setFocus();
}

QList<int> Workspace::selectedRows() const {
    QList<int> rows;
    for (const QModelIndex& index : ts_->grid->selectionModel()->selectedIndexes())
        if (!rows.contains(index.row())) rows.append(index.row());
    return rows;
}

void Workspace::deleteSelectedRows() {
    if (ts_->stack->currentWidget() == ts_->gridPage && ts_->model->isEditable()) ts_->model->deleteRows(selectedRows());
}

QString Workspace::pinsKey() const {
    return QStringLiteral("pins/") + widthsKey().section(u'/', 1);
}

QList<int> Workspace::keyColumns() const {
    QList<int> keys;
    for (int c = 0; c < ts_->model->columns().size(); ++c)
        if (ts_->model->columns()[c].primaryKey) keys.append(c);
    return keys;
}

// Pins this table had last time, by column name; a table never pinned starts
// with its key, so a row never loses its name as the rest scrolls.
void Workspace::restorePins() {
    if (!ts_->pins) return;
    QList<int> columns;
    const QVariant stored = QSettings().value(pinsKey());
    if (stored.isValid()) {
        for (const QString& name : stored.toStringList())
            for (int c = 0; c < ts_->model->columns().size(); ++c)
                if (ts_->model->columns()[c].name == name) columns.append(c);
    } else if (GridOptions::instance().pinPrimaryKey()) {
        columns = keyColumns();
    }
    ts_->restoringPins = true;
    ts_->pins->setPinned(columns);
    ts_->restoringPins = false;
    pinKeySetting_ = GridOptions::instance().pinPrimaryKey();
}

QString Workspace::hiddenKey() const { return QStringLiteral("hidden/") + widthsKey().section(u'/', 1); }

bool Workspace::isColumnShown(int column) const { return !ts_->grid->isColumnHidden(column); }

void Workspace::setColumnShown(int column, bool shown) {
    if (column < 0 || column >= ts_->model->columnCount() || isColumnShown(column) == shown) return;
    ts_->grid->setColumnHidden(column, !shown);
    if (ts_->pins) ts_->pins->view()->setColumnHidden(column, !shown || !ts_->pins->isPinned(column));
    saveHidden();
}

void Workspace::showAllColumns() {
    for (int c = 0; c < ts_->model->columnCount(); ++c) setColumnShown(c, true);
}

void Workspace::restoreHidden() {
    const QStringList hidden = QSettings().value(hiddenKey()).toStringList();
    for (int c = 0; c < ts_->model->columnCount(); ++c) {
        const bool hide = hidden.contains(ts_->model->columns()[c].name);
        ts_->grid->setColumnHidden(c, hide);
        if (hide && ts_->pins) ts_->pins->view()->setColumnHidden(c, true);
    }
}

void Workspace::saveHidden() {
    if (ts_->openTable.name.isEmpty()) return;
    QStringList names;
    for (int c = 0; c < ts_->model->columnCount(); ++c)
        if (!isColumnShown(c)) names.append(ts_->model->columns()[c].name);
    if (names.isEmpty()) QSettings().remove(hiddenKey());
    else QSettings().setValue(hiddenKey(), names);
    updateStatus(0);
}

// Ctrl+Alt+F: every column with a checkbox, and a search to find one.
void Workspace::showColumnFilter() {
    if (ts_->openTable.name.isEmpty() || ts_->mode != ModeData) return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("ColumnFilterMenu"));
    auto* form = new QWidget(&menu);
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(metric::s8, metric::s8, metric::s8, metric::s8);
    layout->setSpacing(metric::s8);
    // The column filter: the columns to show, comma-separated, with Add a column.
    auto* names = new QLineEdit(form);
    names->setObjectName(QStringLiteral("ColumnFilterNames"));
    names->setPlaceholderText(tr("All columns"));
    names->setAccessibleName(tr("Columns to show, comma-separated"));
    auto* addColumn = new uikit::IconButton(QStringLiteral("plus"), tr("Add a Column"), form);
    addColumn->setObjectName(QStringLiteral("ColumnFilterAdd"));
    addColumn->setProperty("noShortcut", true);
    auto* namesRow = new QHBoxLayout;
    namesRow->setSpacing(metric::s4);
    namesRow->addWidget(names, 1);
    namesRow->addWidget(addColumn);
    auto* search = new uikit::SearchField(form);
    search->setObjectName(QStringLiteral("ColumnSearch"));
    search->setPlaceholderText(tr("Search columns"));
    auto* list = new QListWidget(form);
    list->setObjectName(QStringLiteral("ColumnList"));
    list->setFrameShape(QFrame::NoFrame);
    list->setFont(uikit::font(FontRole::Ui));  // the menu's smaller face otherwise
    for (int c = 0; c < ts_->model->columnCount(); ++c) {
        auto* item = new QListWidgetItem(ts_->model->columns()[c].name, list);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(isColumnShown(c) ? Qt::Checked : Qt::Unchecked);
        item->setData(Qt::UserRole, c);
        item->setSizeHint(QSize(0, uikit::rowSidebar()));  // a sidebar row each, not packed to the text
    }
    constexpr int kListRows = 12;  // rows shown before the list scrolls
    list->setFixedHeight(qMin(ts_->model->columnCount(), kListRows) * uikit::rowSidebar() + metric::s4);
    auto* buttons = new QHBoxLayout;
    auto* all = new QPushButton(tr("Clear"), form);
    all->setObjectName(QStringLiteral("ColumnShowAll"));
    all->setToolTip(tr("Show every column"));
    auto* apply = new QPushButton(tr("Apply"), form);
    apply->setObjectName(QStringLiteral("ColumnFilterApply"));
    apply->setProperty("primary", true);
    buttons->addStretch();
    buttons->addWidget(all);
    buttons->addWidget(apply);
    layout->addLayout(namesRow);
    layout->addWidget(search);
    layout->addWidget(list);
    layout->addLayout(buttons);
    connect(list, &QListWidget::itemChanged, &menu, [this, list](QListWidgetItem* item) {
        const int column = item->data(Qt::UserRole).toInt();
        int shown = 0;
        for (int c = 0; c < ts_->model->columnCount(); ++c) shown += isColumnShown(c) ? 1 : 0;
        if (item->checkState() == Qt::Unchecked && shown <= 1) {  // the last one stays
            QSignalBlocker block(list);
            item->setCheckState(Qt::Checked);
            return;
        }
        setColumnShown(column, item->checkState() == Qt::Checked);
    });
    connect(search, &QLineEdit::textChanged, &menu, [list](const QString& text) {
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setHidden(!list->item(i)->text().contains(text, Qt::CaseInsensitive));
    });
    // The list and the names follow each other.
    const auto showNames = [this, names] {
        QStringList shown;
        int count = 0;
        for (int c = 0; c < ts_->model->columnCount(); ++c)
            if (isColumnShown(c)) {
                shown.append(ts_->model->columns()[c].name);
                ++count;
            }
        names->setText(count == ts_->model->columnCount() ? QString() : shown.join(QStringLiteral(", ")));
    };
    showNames();
    const auto syncList = [this, list] {
        QSignalBlocker block(list);
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setCheckState(isColumnShown(list->item(i)->data(Qt::UserRole).toInt()) ? Qt::Checked : Qt::Unchecked);
    };
    connect(list, &QListWidget::itemChanged, &menu, [showNames] { showNames(); });
    connect(all, &QPushButton::clicked, &menu, [this, syncList, showNames] {
        showAllColumns();
        syncList();
        showNames();
    });
    // Apply: just the columns named (in any case); none that exist shows them all.
    const auto applyNames = [this, names, syncList, showNames] {
        QSet<int> wanted;
        for (const QString& part : names->text().split(u',', Qt::SkipEmptyParts)) {
            const QString name = part.trimmed();
            for (int c = 0; c < ts_->model->columnCount(); ++c)
                if (ts_->model->columns()[c].name.compare(name, Qt::CaseInsensitive) == 0) wanted.insert(c);
        }
        for (int c = 0; c < ts_->model->columnCount(); ++c) setColumnShown(c, wanted.isEmpty() || wanted.contains(c));
        syncList();
        showNames();
    };
    connect(apply, &QPushButton::clicked, &menu, applyNames);
    connect(names, &QLineEdit::returnPressed, &menu, applyNames);
    connect(addColumn, &QAbstractButton::clicked, &menu, [this, names, addColumn] {
        QStringList listed;
        for (const QString& part : names->text().split(u',', Qt::SkipEmptyParts)) listed.append(part.trimmed().toLower());
        auto* pick = new QMenu(addColumn);
        pick->setObjectName(QStringLiteral("ColumnFilterAddMenu"));
        pick->setAttribute(Qt::WA_DeleteOnClose);
        for (const rowan::ColumnInfo& column : ts_->model->columns()) {
            if (listed.contains(column.name.toLower())) continue;
            pick->addAction(uikit::menuText(column.name), names, [names, name = column.name] {
                const QString now = names->text().trimmed();
                names->setText(now.isEmpty() ? name : now + QStringLiteral(", ") + name);
                names->setFocus();
            });
        }
        pick->popup(addColumn->mapToGlobal(QPoint(0, addColumn->height())));
    });
    menuform::keepIn(form);  // Tab and clicks stay in the form, not the menu around it
    auto* action = new QWidgetAction(&menu);
    action->setDefaultWidget(form);
    menu.addAction(action);
    QTimer::singleShot(0, search, [search] { search->setFocus(); });
    uikit::IconButton* anchor = ts_->tableBar->filters();
    menu.adjustSize();
    const QSize size = menu.sizeHint();
    const int shadow = metric::popupShadow;
    menu.exec(anchor->mapToGlobal(QPoint(2 * shadow, -size.height() + 2 * shadow - 2 * metric::s4)));
}

void Workspace::showSortSheet() {
    if (ts_->openTable.name.isEmpty() || !sortSheet_) return;
    QStringList names;
    for (const rowan::ColumnInfo& column : ts_->model->columns()) names.append(column.name);
    sortSheet_->present(names, ts_->model->sorts(), [this](const QList<rowan::SortKey>& sorts) {
        // The header shows the first; the sheet holds the rest.
        QHeaderView* header = ts_->grid->horizontalHeader();
        const int first = sorts.isEmpty() ? -1 : ts_->model->columnIndex(sorts.first().column);
        header->blockSignals(true);
        header->setSortIndicator(first, sorts.isEmpty() || sorts.first().ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
        header->blockSignals(false);
        header->viewport()->update();
        ts_->model->setSorts(sorts);
    });
}

void Workspace::savePins() {
    if (ts_->restoringPins || ts_->openTable.name.isEmpty()) return;
    QStringList names;
    for (int c : ts_->pins->pinned()) names.append(ts_->model->columns()[c].name);
    QSettings().setValue(pinsKey(), names);
}

// Turning the setting over pins or unpins the open table's key on the spot.
void Workspace::keySettingChanged() {
    const bool on = GridOptions::instance().pinPrimaryKey();
    if (!ts_->pins || on == pinKeySetting_) return;
    pinKeySetting_ = on;
    const QList<int> keys = keyColumns();
    QList<int> others = ts_->pins->pinned();
    for (int key : keys) others.removeAll(key);
    ts_->pins->setPinned(on ? keys + others : others);  // keys lead, in the table's order
}

void Workspace::showGridMenu(const QPoint& pos) {
    const QModelIndex index = ts_->pins ? ts_->pins->indexAt(pos) : ts_->grid->indexAt(pos);
    if (!index.isValid()) return;
    if (!ts_->grid->selectionModel()->isSelected(index)) ts_->grid->setCurrentIndex(index);

    QMenu menu(this);
    QAction* copy = menu.addAction(tr("Copy"), this, [this] { copyAs(gridclipboard::Format::Text); });
    copy->setShortcut(QKeySequence::Copy);
    QAction* copyCells = menu.addAction(tr("Copy Selected Cells"), this,
                                        [this] { QGuiApplication::clipboard()->setText(gridclipboard::selectionText(ts_->grid)); });
    copyCells->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    QMenu* copyAsMenu = menu.addMenu(tr("Copy Rows As"));
    copyAsMenu->setObjectName(QStringLiteral("CopyAsMenu"));
    for (const auto& [format, title] : gridclipboard::formats())
        copyAsMenu->addAction(title, this, [this, format] { copyAs(format); });
    QMenu* cellsAsMenu = menu.addMenu(tr("Copy Selected Cells As"));
    cellsAsMenu->setObjectName(QStringLiteral("CopyCellsAsMenu"));
    for (const auto& [format, title] : gridclipboard::formats())
        cellsAsMenu->addAction(title, this, [this, format] {
            const QString table = rowan::sqlscript::quoteIdent(ts_->openTable.schema) + QLatin1Char('.') +
                                  rowan::sqlscript::quoteIdent(ts_->openTable.name);
            const QString text = gridclipboard::cellsText(ts_->grid, format, ts_->openTable.name.isEmpty() ? QString() : table);
            if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
        });
    // Every value of the column clicked, read from the table, as the header's item does.
    if (index.isValid())
        menu.addAction(tr("Copy All Column Values"), this, [this, column = index.column()] { copyColumnValues(column); });
    menu.addSeparator();
    QAction* look = menu.addAction(tr("Quick Look Editor"), this, [this, index] { quickLook(index); });
    look->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return));
    addQuickFilters(&menu, index);
    if (ts_->model->foreignKeyFor(index.column()) && !index.data(TableGridModel::NullRole).toBool())
        menu.addAction(tr("Open Referenced Row"), this, [this, index] { followForeignKey(index); });
    menu.addSeparator();
    const auto addTail = [this, &menu] {
        menu.addSeparator();
        QAction* refresh = menu.addAction(tr("Refresh"), this, &Workspace::reloadTab);
        refresh->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
        menu.addAction(tr("Export Current Page…"), this, &Workspace::exportCurrentPage);
    };
    if (!ts_->model->isEditable()) {  // read-only: copying, filtering and exporting are all there is
        addTail();
        menu.exec(ts_->grid->viewport()->mapToGlobal(pos));
        return;
    }
    const bool clipboard = !QGuiApplication::clipboard()->text().isEmpty();
    QAction* paste = menu.addAction(tr("Paste"), this, &Workspace::pasteRows);
    paste->setShortcut(QKeySequence::Paste);
    paste->setEnabled(clipboard);
    QAction* pasteInto = menu.addAction(tr("Paste to Selected Cells"), this, &Workspace::pasteCells);
    pasteInto->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
    pasteInto->setEnabled(clipboard);
    menu.addSeparator();

    const QList<int> rows = selectedRows();
    const QModelIndexList cells = ts_->grid->selectionModel()->selectedIndexes();
    if (ts_->model->isDeleted(index.row())) {
        menu.addAction(rows.size() > 1 ? tr("Restore %1 Rows").arg(rows.size()) : tr("Restore Row"), this,
                       [this, rows] { ts_->model->restoreRows(rows); });
    } else {
        QMenu* setValue = menu.addMenu(tr("Set Value"));
        setValue->setObjectName(QStringLiteral("SetValueMenu"));
        addSetValueItems(setValue, cells);
        QAction* duplicate = menu.addAction(tr("Duplicate"),
                                            this, &Workspace::duplicateRows);
        duplicate->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
        QAction* remove = menu.addAction(tr("Delete"),
                                         this, &Workspace::deleteSelectedRows);
        remove->setShortcut(QKeySequence::Delete);
    }
    menu.addSeparator();
    QAction* add = menu.addAction(tr("Add Row"), this, &Workspace::addRow);
    add->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));
    addTail();
    menu.exec(ts_->grid->viewport()->mapToGlobal(pos));
}

// Every value of one column under the current filter and sort, one per line, read
// on a connection of its own so the grid keeps paging. A clipboard holds only so
// much; past a million values it takes the first million and says so.
void Workspace::copyColumnValues(int column) {
    if (ts_->openTable.name.isEmpty() || column < 0 || column >= ts_->model->columnCount() || copySession_) return;
    static constexpr int kMaxValues = 1000000;
    const QString name = ts_->model->columns()[column].name;
    rowan::PageRequest request = ts_->model->exportRequest();
    request.columns = {name};
    request.wktColumns.removeIf([&](const QString& c) { return c != name; });
    request.limit = kMaxValues + 1;  // one more, to know it was cut
    copySession_ = new Session(factory_, this);
    pill_->setBusy(true);
    pill_->setState(tr("Copying %1…").arg(name), StatusPill::State::Idle);
    connect(copySession_, &Session::opened, copySession_, [this, request] { copySession_->collect(request, 1); });
    const auto done = [this](const QString& state, StatusPill::State look) {
        copySession_->deleteLater();
        copySession_ = nullptr;
        pill_->setBusy(false);
        pill_->setState(state, look);
        QTimer::singleShot(kTransientStateMs, this, [this] { updatePill(); });
    };
    connect(copySession_, &Session::openFailed, copySession_, [done](const QString& error) {
        done(error.section(QLatin1Char('\n'), 0, 0), StatusPill::State::Bad);
    });
    connect(copySession_, &Session::collected, copySession_, [this, done, name](quint64, const QList<rowan::Row>& rows, const QString& error) {
        if (!error.isEmpty()) {
            done(error.section(QLatin1Char('\n'), 0, 0), StatusPill::State::Bad);
            return;
        }
        const bool cut = rows.size() > kMaxValues;
        QStringList values;
        values.reserve(qMin(int(rows.size()), kMaxValues));
        for (int i = 0; i < rows.size() && i < kMaxValues; ++i) values.append(rows[i].value(0));  // NULL copies as empty
        QGuiApplication::clipboard()->setText(values.join(QLatin1Char('\n')));
        done(cut ? tr("Copied the first %1 values of %2").arg(QLocale().toString(kMaxValues), name)
                 : tr("Copied %1 of %2").arg(counted(values.size(), tr("1 value"), tr("%1 values")), name),
             StatusPill::State::Good);
    });
    copySession_->open(params_);
}

void Workspace::copyAs(gridclipboard::Format format) {
    const QString table = rowan::sqlscript::quoteIdent(ts_->openTable.schema) + QLatin1Char('.') +
                          rowan::sqlscript::quoteIdent(ts_->openTable.name);
    const QString text = gridclipboard::rowsText(ts_->grid, format, ts_->openTable.name.isEmpty() ? QString() : table);
    if (!text.isNull()) QGuiApplication::clipboard()->setText(text);
}

// Ctrl+V: what's on the clipboard becomes new rows, its columns in the grid's order.
void Workspace::pasteRows() {
    if (ts_->stack->currentWidget() != ts_->gridPage || !ts_->model->isEditable()) return;
    const QList<QStringList> lines = gridclipboard::parse(QGuiApplication::clipboard()->text());
    if (lines.isEmpty()) return;
    const QHeaderView* header = ts_->grid->horizontalHeader();
    QList<int> shown;
    for (int visual = 0; visual < header->count(); ++visual)
        if (const int logical = header->logicalIndex(visual); logical >= 0 && !ts_->grid->isColumnHidden(logical))
            shown.append(logical);
    // Columns a line doesn't fill, short lines included, and empty fields a column can't
    // hold as '' are left to the server's defaults.
    const QList<rowan::ColumnInfo>& columns = ts_->model->columns();
    QList<rowan::Row> rows;
    for (const QStringList& line : lines) {
        rowan::Row row(ts_->model->columnCount(), rowan::sqlvalue::defaultValue());
        for (int i = 0; i < line.size() && i < shown.size(); ++i)
            row[shown[i]] = gridclipboard::pastedValue(line[i], columns[shown[i]]).value_or(rowan::sqlvalue::defaultValue());
        rows.append(row);
    }
    ts_->model->addRows(rows);
    ts_->grid->scrollToTop();
    ts_->grid->setCurrentIndex(ts_->model->index(0, shown.value(0, 0)));
}

// Ctrl+D: copies of the selected rows, staged as new ones.
void Workspace::duplicateRows() {
    if (ts_->stack->currentWidget() != ts_->gridPage || !ts_->model->isEditable()) return;
    QList<rowan::Row> rows;
    for (int row : gridclipboard::selectedRows(ts_->grid)) {
        if (ts_->model->isDeleted(row)) continue;
        rowan::Row values(ts_->model->columnCount());
        for (int c = 0; c < ts_->model->columnCount(); ++c) {
            const QModelIndex cell = ts_->model->index(row, c);
            // The key, identity and serial numbers, and anything with a default (created_at
            // now()) are the server's to fill: copied, the key
            // would always clash.
            const rowan::ColumnInfo& column = ts_->model->columns()[c];
            if (column.primaryKey || column.identity || !column.defaultExpr.isEmpty()) {
                values[c] = rowan::sqlvalue::defaultValue();
                continue;
            }
            values[c] = cell.data(TableGridModel::NullRole).toBool()      ? QString()
                        : cell.data(TableGridModel::DefaultRole).toBool() ? rowan::sqlvalue::defaultValue()
                                                                           : cell.data(Qt::EditRole).toString();
        }
        rows.append(values);
    }
    if (rows.isEmpty()) return;
    ts_->model->addRows(rows);
    ts_->grid->scrollToTop();
    ts_->grid->setCurrentIndex(ts_->model->index(0, qMax(0, ts_->grid->currentIndex().column())));
}

namespace {
bool isTemporal(const rowan::ColumnInfo& column) {
    return column.timestamp || column.typeName.startsWith(QLatin1String("date")) ||
           column.typeName.startsWith(QLatin1String("time"));
}

// The row detail spells a boolean out, as the Booleans setting's text does; typed back,
// any usual spelling is Postgres's t or f.
QString booleanWord(const QString& value) {
    return value == u"t" ? QStringLiteral("true") : value == u"f" ? QStringLiteral("false") : value;
}

QString booleanLetter(const QString& value) {
    static const QStringList yes = {"t", "true", "y", "yes", "1", "on"};
    static const QStringList no = {"f", "false", "n", "no", "0", "off"};
    const QString word = value.trimmed().toLower();
    if (value.isNull()) return value;
    return yes.contains(word) ? QStringLiteral("t") : no.contains(word) ? QStringLiteral("f") : value;
}

// time and time with time zone, not timestamp (which also starts with "time").
bool isTimeOnly(const rowan::ColumnInfo& column) {
    return column.typeName.startsWith(QLatin1String("time")) && !column.typeName.startsWith(QLatin1String("timestamp"));
}
}  // namespace

// EMPTY, NULL, DEFAULT and now(), with a date picker for dates and a file for bytes.
void Workspace::addSetValueItems(QMenu* menu, const QModelIndexList& cells) {
    if (cells.isEmpty()) return;
    bool nullable = false;
    bool temporal = false;
    bool textual = true;  // EMPTY only where '' is a value: no number or date takes it
    for (const QModelIndex& cell : cells) {
        const rowan::ColumnInfo& column = ts_->model->columns()[cell.column()];
        nullable = nullable || !column.notNull;
        temporal = temporal || isTemporal(column);
        textual = textual && gridclipboard::takesEmptyText(column);
    }
    const auto setAll = [this, cells](const QString& value) {
        QList<std::pair<QModelIndex, QString>> values;
        for (const QModelIndex& cell : cells) values.append({cell, value});
        ts_->model->setExact(values);
    };
    if (textual) menu->addAction(tr("EMPTY"), this, [setAll] { setAll(QStringLiteral("")); });
    QAction* null = menu->addAction(tr("NULL"), this, [setAll] { setAll(QString()); });
    null->setEnabled(nullable);
    menu->addAction(tr("DEFAULT"), this, [setAll] { setAll(rowan::sqlvalue::defaultValue()); });
    if (temporal) {
        menu->addAction(tr("NOW()"), this, [setAll] { setAll(rowan::sqlvalue::now()); });
        menu->addAction(tr("Choose Date…"), this, [this, cells, menu] { chooseDate(cells, menu->pos()); });
    }
    const rowan::ColumnInfo& first = ts_->model->columns()[cells.first().column()];
    if (cells.size() == 1 && first.typeName == u"bytea")
        menu->addAction(tr("Add a File…"), this, [this, cell = cells.first()] { loadFileInto(cell); });
}

void Workspace::showSetValueMenu(const QModelIndex& index, const QPoint& globalPos) {
    if (!ts_->model->isEditable() || !index.isValid() || ts_->model->isDeleted(index.row())) return;
    QModelIndexList cells = ts_->grid->selectionModel()->selectedIndexes();
    if (cells.isEmpty()) cells.append(index);
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("SetValuePopup"));
    addSetValueItems(&menu, cells);
    menu.exec(globalPos);
}

// A calendar and a time, written as Postgres reads them.
void Workspace::chooseDate(const QModelIndexList& cells, const QPoint& globalPos) {
    if (cells.isEmpty()) return;
    const rowan::ColumnInfo& column = ts_->model->columns()[cells.first().column()];
    const bool timeOnly = isTimeOnly(column);
    const bool hasDate = !timeOnly;
    const bool hasTime = timeOnly || column.timestamp || column.typeName.startsWith(QLatin1String("timestamp"));
    // Opens on the cell's own value: a date, a time, or both (ignoring fractions and the zone).
    const QString shown = cells.first().data(Qt::EditRole).toString();
    QDateTime current = QDateTime::currentDateTime();
    if (timeOnly) {
        if (const QTime time = QTime::fromString(shown.left(8), QStringLiteral("HH:mm:ss")); time.isValid()) current.setTime(time);
    } else if (const QDateTime both = QDateTime::fromString(shown.left(19), QStringLiteral("yyyy-MM-dd HH:mm:ss")); both.isValid()) {
        current = both;
    } else if (const QDate date = QDate::fromString(shown.left(10), Qt::ISODate); date.isValid()) {
        current = QDateTime(date, QTime(0, 0));
    }
    QMenu menu(this);
    auto* form = new QWidget(&menu);
    form->setObjectName(QStringLiteral("DatePicker"));
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s12);
    layout->setSpacing(metric::s8);
    auto* calendar = new CalendarView(form);
    calendar->setSelectedDate(current.date());
    calendar->setVisible(hasDate);
    auto* time = new QLineEdit(current.time().toString(QStringLiteral("HH:mm:ss")), form);
    time->setObjectName(QStringLiteral("DateTime"));
    time->setInputMask(QStringLiteral("99:99:99"));
    time->setVisible(hasTime);
    auto* now = new QPushButton(tr("Now"), form);
    now->setObjectName(QStringLiteral("DateNow"));
    now->setAutoDefault(false);
    auto* set = new QPushButton(tr("Set"), form);
    set->setObjectName(QStringLiteral("DateSet"));
    set->setProperty("primary", true);
    auto* row = new QHBoxLayout;
    row->setSpacing(metric::s8);
    row->addWidget(time, 1);
    row->addWidget(now);
    row->addWidget(set);
    connect(now, &QPushButton::clicked, &menu, [calendar, time] {
        const QDateTime moment = QDateTime::currentDateTime();
        calendar->setSelectedDate(moment.date());
        time->setText(moment.time().toString(QStringLiteral("HH:mm:ss")));
    });
    // A day double-clicked, or Enter on it, sets it as Set does.
    connect(calendar, &CalendarView::activated, set, &QPushButton::click);
    connect(time, &QLineEdit::returnPressed, set, &QPushButton::click);
    layout->addWidget(calendar);
    layout->addLayout(row);
    connect(set, &QPushButton::clicked, &menu, [this, &menu, calendar, time, cells, hasDate, hasTime] {
        const QString date = calendar->selectedDate().toString(Qt::ISODate);
        const QString clock = QTime::fromString(time->text(), QStringLiteral("HH:mm:ss")).isValid()
                                  ? time->text()
                                  : QStringLiteral("00:00:00");
        const QString value = hasDate && hasTime ? date + QLatin1Char(' ') + clock : hasDate ? date : clock;
        QList<std::pair<QModelIndex, QString>> values;
        for (const QModelIndex& cell : cells) values.append({cell, value});
        ts_->model->setExact(values);
        menu.close();
    });
    menuform::keepIn(form);  // Tab and clicks stay in the form, not the menu around it
    auto* action = new QWidgetAction(&menu);
    action->setDefaultWidget(form);
    menu.addAction(action);
    QTimer::singleShot(0, form, [calendar, time, hasDate] {
        if (hasDate) calendar->setFocus();
        else time->setFocus();
    });
    menu.exec(globalPos);
}

// bytea from a file, as hex the server reads back to the same bytes.
void Workspace::loadFileInto(const QModelIndex& cell) {
    const QString path = QFileDialog::getOpenFileName(this, tr("Load from File"));
    if (path.isEmpty()) return;
    QFile file(path);
    constexpr qint64 kMaxBytes = 64 * 1024 * 1024;  // past this a cell edit is the wrong tool
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxBytes) {
        confirm_->ask(tr("Couldn't load the file"),
                      file.size() > kMaxBytes ? tr("It's over 64 MB.") : file.errorString(), {tr("OK")}, [](int) {});
        return;
    }
    ts_->model->setExact({{cell, QStringLiteral("\\x") + QString::fromLatin1(file.readAll().toHex())}});
}

// Staged edits are real data: leaving with them is never silent.
// discard runs on Discard and decides what to drop; Cancel, Review and Esc run cancelled.
void Workspace::confirmUnsaved(std::function<void()> discard, std::function<void()> cancelled, int count) {
    if (count < 0) count = pending_.changeCount();
    confirm_->ask(count == 1 ? tr("You have 1 unsaved change") : tr("You have %1 unsaved changes").arg(count),
                  tr("Nothing has been written to the database yet."), {tr("Cancel"), tr("Discard"), tr("Review")},
                  [this, discard = std::move(discard), cancelled = std::move(cancelled)](int choice) {
        if (choice == 1) {
            discard();
            return;
        }
        if (choice == 2) QTimer::singleShot(metric::motionPanel, this, &Workspace::openReview);
        if (cancelled) cancelled();
    }, 1);
}

// Every staged edit dropped for good, as leaving the database does.
void Workspace::dropPending() {
    pending_.clear();
    for (TableSurface* s : std::as_const(surfaces_)) s->model->stagedChangedElsewhere();
    for (QueryView* view : allViews()) view->stagedChangedElsewhere();
    showStructureDrafts();
    updateChanges();
}

// A cell editor still open holds a value the change set hasn't seen; it goes in first,
// or with keep false is closed without it.
void Workspace::commitOpenEditor(bool keep) {
    QWidget* focus = QApplication::focusWidget();
    if (!focus || !isAncestorOf(focus)) return;
    for (QWidget* w = focus; w && w != this; w = w->parentWidget()) {
        auto* view = qobject_cast<QAbstractItemView*>(w->parentWidget() ? w->parentWidget()->parentWidget() : nullptr);
        if (!view || w->parentWidget() != view->viewport()) continue;
        // commitData and closeEditor are the view's protected slots: the delegate's own path.
        if (keep) QMetaObject::invokeMethod(view, "commitData", Q_ARG(QWidget*, w));
        QMetaObject::invokeMethod(view, "closeEditor", Q_ARG(QWidget*, w),
                                  Q_ARG(QAbstractItemDelegate::EndEditHint,
                                        keep ? QAbstractItemDelegate::NoHint : QAbstractItemDelegate::RevertModelCache));
        view->setFocus();
        return;
    }
}

void Workspace::requestStructure(const TableRef& table, bool force) {
    if (!session_ || (!force && ts_->structureRequested == table)) return;
    if (isDraftTable(table)) return;  // its structure is the draft
    if (!force && ts_->structure->hasStructure() && ts_->structure->structure().table == table) return;
    ts_->structureRequested = table;
    ts_->structure->showMessage(QStringLiteral("table-2"), tr("Loading %1…").arg(table.name));
    ts_->model->abandon();  // the lookup shares the connection with paging
    ensureSurfaceSession();
    ts_->session->describeStructure(table);
}

// The sidebar and the autocomplete cache, after the schema changed elsewhere.
void Workspace::refreshSchema() {
    if (!session_) return;
    loadSchemaItems();
    session_->loadCatalog();
}

// The current row of whatever grid is showing, one field at a time.
void Workspace::refreshInspector() {
    // The diagram and the Metrics Board have no rows to show: the right sidebar
    // steps aside there and comes back with the next table or editor.
    QWidget* page = ts_->stack->currentWidget();
    inspector_->setSuppressed(page && (page == diagram_ || page == metrics_));
    if (!inspector_->isShown()) return;
    QTableView* view = nullptr;
    const QList<rowan::ColumnInfo>* columns = nullptr;
    if (ts_->stack->currentWidget() == ts_->gridPage) {
        view = ts_->grid;
        columns = &ts_->model->columns();
    } else if (ts_->stack->currentWidget() == ts_->view && ts_->view->currentTab()) {
        view = ts_->view->currentTab()->visibleTable();
    }
    if (ts_->stack->currentWidget() == ts_->structure) {
        detailColumns_.clear();
        // Several columns of a table being edited: a form for them all. One
        // column keeps its summary, with what uses it; its cells edit in the list.
        if (ts_->structure->selected() == StructureView::Selected::Column && ts_->structure->columnsModel()->isEditable() &&
            ts_->structure->selectedColumnRows().size() > 1) {
            inspectColumns();
            return;
        }
        inspectStructure();
        return;
    }
    const QModelIndex current = view ? view->currentIndex() : QModelIndex();
    if (!current.isValid() && ts_->stack->currentWidget() == ts_->view) {
        inspectLastRun();
        return;
    }
    if (!current.isValid()) {
        inspector_->showEmpty(QStringLiteral("rows-3"), tr("Select a row to see its details"));
        return;
    }
    if (view == ts_->grid && !ts_->openTable.name.isEmpty()) {
        detailResult_ = nullptr;
        inspectTableRows();
        return;
    }
    // Rows of a result that can be edited edit here too, as the grid's do.
    if (auto* result = qobject_cast<ResultModel*>(view->model()); result && result->isEditable()) {
        inspectResultRows(view, result);
        return;
    }
    detailResult_ = nullptr;
    const QAbstractItemModel* model = view->model();
    const int row = current.row();
    QList<Inspector::Field> fields;
    QStringList key;
    for (int c = 0; c < model->columnCount(); ++c) {
        const QModelIndex index = model->index(row, c);
        Inspector::Field field;
        field.name = model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
        if (!index.data(Qt::DisplayRole).isValid()) {  // the page is still loading
            inspector_->showEmpty(QStringLiteral("hourglass"), tr("Loading…"));
            return;
        }
        const bool unset = index.data(TableGridModel::DefaultRole).toBool();
        field.value = index.data(TableGridModel::NullRole).toBool() || unset ? QString()
                                                                             : index.data(Qt::DisplayRole).toString();
        field.boolean = index.data(TableGridModel::BooleanRole).toBool();
        if (columns && c < columns->size()) {
            field.type = (*columns)[c].typeName;
            if ((*columns)[c].primaryKey) key.append(field.value.isNull() ? QStringLiteral("NULL") : field.value);
        }
        fields.append(field);
    }
    QString title;
    if (view == ts_->grid && ts_->model->data(ts_->model->index(row, 0), TableGridModel::EditStateRole).toInt() == TableGridModel::InsertedRow)
        title = tr("New Row");
    else if (!key.isEmpty()) title = tr("Row %1").arg(key.join(QStringLiteral(", ")));
    else title = tr("Row %1").arg(QLocale().toString(row + 1));
    inspector_->setRow(title, fields);
}

// An inspector link to a row in Structure, in this table or another.
QUrl Workspace::structureLink(const QString& list, const QString& name, const TableRef& table) const {
    QUrl url;
    url.setScheme(QStringLiteral("rowan"));
    url.setPath(list);
    QUrlQuery query;
    if (!name.isEmpty()) query.addQueryItem(QStringLiteral("name"), name);
    if (!table.name.isEmpty()) {
        query.addQueryItem(QStringLiteral("schema"), table.schema);
        query.addQueryItem(QStringLiteral("table"), table.name);
    }
    url.setQuery(query);
    return url;
}

void Workspace::followStructureLink(const QUrl& link) {
    const QUrlQuery query(link);
    const QString name = query.queryItemValue(QStringLiteral("name"), QUrl::FullyDecoded);
    const TableRef table{query.queryItemValue(QStringLiteral("schema"), QUrl::FullyDecoded),
                         query.queryItemValue(QStringLiteral("table"), QUrl::FullyDecoded)};
    const auto list = link.path() == u"index"        ? StructureView::Selected::Index
                      : link.path() == u"constraint" ? StructureView::Selected::Constraint
                                                     : StructureView::Selected::None;
    if (table.name.isEmpty() || table == ts_->openTable) {
        ts_->structure->select(list, name);
        return;
    }
    // Another table: open its structure, then pick the row once it's loaded.
    ts_->pendingPick = {list, name};
    ts_->nextMode = ModeStructure;
    openTable(table);
}

// In Query with no row picked: what the last run did, rather than an empty panel.
void Workspace::inspectLastRun() {
    QueryTab* tab = ts_->view->currentTab();
    const auto run = tab ? tab->runSummary() : std::nullopt;
    if (!run) {
        inspector_->showEmpty(QStringLiteral("play"), tr("Run a query to see what it did here"));
        return;
    }
    QList<Inspector::Field> fields;
    fields.append({run->failed ? tr("Error") : tr("Result"), {}, run->outcome});
    fields.append({tr("Duration"), {}, durationText(run->elapsedMs)});
    fields.append({tr("Finished"), {}, datetext::shortDateTime(run->finished)});
    inspector_->setRow(run->failed ? tr("Failed Run") : tr("Last Run"), fields, run->sql.trimmed(), tr("Statement"));
}

// A column, index or constraint picked in Structure, every part of it in full:
// long defaults, CHECK bodies and comments are cut short in the lists.
void Workspace::inspectStructure() {
    const rowan::TableStructure& s = ts_->structure->structure();
    const int row = ts_->structure->selectedRow();
    QList<Inspector::Field> fields;
    const auto add = [&fields](const QString& name, const QString& value) {
        if (!value.isEmpty()) fields.append({name, {}, value});  // an absent part is left out, not shown blank
    };
    // A part every column has, a faint dash when it's empty, as in the lists.
    const auto always = [&fields](const QString& name, const QString& value) {
        if (value.isEmpty()) fields.append({name, {}, kEmptyValue, false, true});
        else fields.append({name, {}, value});
    };
    QString title;
    switch (ts_->structure->selected()) {
    case StructureView::Selected::Column: {
        const rowan::ColumnInfo& c = s.columns.value(row);
        title = tr("Column");
        add(tr("Name"), c.name);
        add(tr("Type"), c.typeName);
        add(tr("Nullable"), c.notNull ? tr("No") : tr("Yes"));
        always(tr("Default"), StructureView::defaultText(c));
        always(tr("Comment"), c.comment);

        // One list: the constraints and indexes that include it, then other
        // tables' foreign keys that point at it. An index a constraint made is
        // the constraint, so it's listed once.
        // Each one links to its row, so the inspector can follow it.
        QStringList usedBy;
        QList<QUrl> links;
        for (const rowan::ConstraintInfo& constraint : s.constraints)
            if (constraint.columns.contains(c.name)) {
                usedBy.append(tr("%1 (%2)").arg(constraint.name, StructureView::constraintKind(constraint.kind).toLower()));
                links.append(structureLink(QStringLiteral("constraint"), constraint.name));
            }
        for (const rowan::IndexInfo& index : s.indexes)
            if (!index.constraint && index.uses.contains(c.name)) {
                usedBy.append(tr("%1 (index)").arg(index.name));
                links.append(structureLink(QStringLiteral("index"), index.name));
            }
        for (const rowan::ConstraintInfo& ref : s.referencedBy)
            if (ref.columns.contains(c.name)) {
                usedBy.append(tr("%1 (foreign key from %2)").arg(ref.name, ref.table));
                links.append(structureLink(QStringLiteral("constraint"), ref.name, ref.from));
            }
        always(tr("Used By"), usedBy.join(QLatin1Char('\n')));
        if (!usedBy.isEmpty()) fields.last().links = links;
        break;
    }
    case StructureView::Selected::Index: {
        const rowan::IndexInfo& i = s.indexes.value(row);
        title = tr("Index");
        add(tr("Name"), i.name);
        add(tr("Columns"), i.columns);
        add(tr("Method"), i.method);
        add(tr("Unique"), i.unique ? tr("Yes") : tr("No"));
        if (i.primary) add(tr("Key"), tr("Primary key"));
        add(tr("Condition"), i.predicate);
        add(tr("Definition"), i.definition);
        break;
    }
    case StructureView::Selected::Constraint: {
        const rowan::ConstraintInfo& c = s.constraints.value(row);
        title = tr("Constraint");
        add(tr("Name"), c.name);
        add(tr("Type"), StructureView::constraintKind(c.kind));
        add(tr("Columns"), c.columns.join(QStringLiteral(", ")));
        // What people want from a foreign key: where it points, and what a change there does here.
        if (c.kind == rowan::ConstraintInfo::Kind::ForeignKey) {
            add(tr("References"), tr("%1 (%2)").arg(c.references, c.referencedColumns.join(QStringLiteral(", "))));
            fields.last().links = {structureLink(QStringLiteral("table"), {}, c.target)};
            add(tr("On Delete"), c.onDelete);
            add(tr("On Update"), c.onUpdate);
        }
        add(tr("Definition"), c.definition);
        break;
    }
    case StructureView::Selected::None:
        inspector_->showEmpty(QStringLiteral("columns-3"), tr("Select a column, index or constraint to see its details"));
        return;
    }
    inspector_->setRow(title, fields);
}

void Workspace::updateEmptyGrid() {
    const bool empty = !ts_->currentTable.isEmpty() && ts_->model->columnCount() > 0 && ts_->model->rowCount() == 0;
    if (empty) {
        const QList<rowan::FilterCondition> active = ts_->model->filter().active();
        const bool one = active.size() == 1 && !active.first().value.isEmpty() &&
                         active.first().target != rowan::FilterCondition::Target::RawSql;
        // Past the end of the rows (Offset too far) isn't an empty table.
        const bool pastEnd = ts_->model->startOffset() > 0;
        ts_->emptyGrid->setIcon(pastEnd ? QStringLiteral("list-ordered") : active.isEmpty() ? QStringLiteral("inbox") : QStringLiteral("search"));
        ts_->emptyGrid->setText(pastEnd  ? tr("No rows at offset %1. Set a smaller Offset in Limit and Offset (Ctrl+G).")
                                              .arg(QLocale().toString(ts_->model->startOffset()))
                            : one                    ? tr("No rows match “%1”").arg(active.first().value)
                            : !active.isEmpty()    ? tr("No rows match these filters")
                            : ts_->model->isEditable() ? tr("This table is empty. Press Ctrl+I to add a row.")
                                                   : tr("This table is empty"));
        ts_->emptyGrid->setGeometry(ts_->grid->viewport()->rect());
    }
    ts_->emptyGrid->setVisible(empty);
}

// The window filters every event in the app (for Alt), so keep this cheap.
// The toolbar, then the panes (tabs, filter rows, grid, bottom bar), the right sidebar,
// the console and the left sidebar; each area top to bottom, each row left to right.
void Workspace::orderTabChain() {
    if (!active_) return;
    QList<QWidget*> chain;
    const auto take = [&](QWidget* area, const QList<QWidget*>& skip) {
        if (!area) return;
        QList<QWidget*> found;
        std::function<void(QWidget*)> walk = [&](QWidget* parent) {
            for (QObject* object : parent->children()) {
                auto* w = qobject_cast<QWidget*>(object);
                if (!w || w->isWindow() || skip.contains(w)) continue;
                if ((w->focusPolicy() & Qt::TabFocus) && !w->focusProxy() && !chain.contains(w)) found.append(w);
                // A list, pop-up or field takes Tab as one stop, whatever it holds.
                if (!qobject_cast<QAbstractItemView*>(w) && !qobject_cast<QComboBox*>(w) && !qobject_cast<QAbstractSpinBox*>(w))
                    walk(w);
            }
        };
        walk(area);
        const QWidget* top = window();
        const auto centerY = [top](const QWidget* w) { return w->mapTo(top, QPoint(0, w->height() / 2)).y(); };
        std::stable_sort(found.begin(), found.end(), [&](QWidget* a, QWidget* b) { return centerY(a) < centerY(b); });
        // Rows: controls whose middles are within a few pixels, then left to right.
        constexpr int kRowSlack = metric::s8;
        for (qsizetype start = 0; start < found.size();) {
            qsizetype end = start + 1;
            while (end < found.size() && centerY(found[end]) - centerY(found[start]) <= kRowSlack) ++end;
            std::stable_sort(found.begin() + start, found.begin() + end,
                             [top](QWidget* a, QWidget* b) { return a->mapTo(top, QPoint()).x() < b->mapTo(top, QPoint()).x(); });
            start = end;
        }
        chain += found;
    };
    take(host_->titleBar(), {});
    take(this, {inspector_, console_, sidebarPanel_});
    take(inspector_, {});
    take(console_, {});
    take(sidebarPanel_, {});
    for (qsizetype i = 1; i < chain.size(); ++i) QWidget::setTabOrder(chain[i - 1], chain[i]);
}

bool Workspace::eventFilter(QObject* watched, QEvent* event) {
    // Rows come and go in the filter bar; once laid out, they take their place in the Tab order.
    if (tabChainTimer_ && !surfaces_.isEmpty() && watched == ts_->filterBar &&
        (event->type() == QEvent::ChildAdded || event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show))
        tabChainTimer_->start();
    if (watched == consoleSplit_ && event->type() == QEvent::Resize) fitConsole();
    // A pane added or closed, a panel shown or hidden, the sidebar's width: the room panes need changes.
    if (watched == consoleSplit_ && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
        fitWindowToPanes();
    if (active_ && watched == host_->titleBar() && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
        fitToolbar();
    if (recentWaiting_ && event->type() == QEvent::Leave && watched == sidebarPanel_->view(WorkspaceSidebar::Items)->viewport()) {
        watched->removeEventFilter(this);
        recentWaiting_ = false;
        QTimer::singleShot(0, this, &Workspace::fillItems);
    }
    if (watched == host_ && event->type() == QEvent::WindowStateChange && fullScreenAction_)
        fullScreenAction_->setText(host_->isFullScreen() ? tr("Exit Full Screen") : tr("Enter Full Screen"));
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)
        for (const TableSurface* surface : std::as_const(surfaces_))
            if (watched == surface->grid || (surface->pins && watched == surface->pins->view())) {
                if (gridKey(static_cast<QTableView*>(watched), static_cast<QKeyEvent*>(event))) {
                    event->accept();
                    return true;
                }
                break;
            }
    // Right-click on the toolbar, past its buttons: Customize Toolbar…
    if (event->type() == QEvent::ContextMenu && watched == host_->titleBar() && active_) {
        auto* menu = new QMenu(host_->titleBar());
        menu->setObjectName(QStringLiteral("ToolbarMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction(registry_->action(QStringLiteral("view.customizeToolbar")));
        menu->popup(static_cast<QContextMenuEvent*>(event)->globalPos());
        return true;
    }
    // The first click can refill the list (Recent moves up), so the second may land on
    // another row, or none: the double-click is about the table the first one opened.
    // A press too late to be its second click starts afresh.
    if (event->type() == QEvent::MouseButtonPress && watched == sidebarPanel_->view(WorkspaceSidebar::Items)->viewport() &&
        (!clickedAt_.isValid() || clickedAt_.elapsed() > QApplication::doubleClickInterval()))
        clickedItem_ = {};
    if (event->type() == QEvent::MouseButtonDblClick && watched == sidebarPanel_->view(WorkspaceSidebar::Items)->viewport() &&
        static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton && !clickedItem_.name.isEmpty() &&
        clickedAt_.isValid() && clickedAt_.elapsed() <= 2 * QApplication::doubleClickInterval()) {
        const TableRef table = std::exchange(clickedItem_, {});
        openTable(table, OpenHow::Keep);
        return true;
    }
    if (event->type() == QEvent::Resize && watched == ts_->grid->viewport()) ts_->emptyGrid->setGeometry(ts_->grid->viewport()->rect());
    // Double-click below the last row adds one.
    if (event->type() == QEvent::MouseButtonDblClick && watched == ts_->grid->viewport()) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const int rows = ts_->model->rowCount();
        const int last = rows > 0 ? ts_->grid->rowViewportPosition(rows - 1) + ts_->grid->rowHeight(rows - 1) : 0;
        if (mouse->button() == Qt::LeftButton && !ts_->grid->indexAt(mouse->position().toPoint()).isValid() &&
            mouse->position().y() >= last && ts_->model->isEditable()) {
            addRow();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// Keys from the keymap, so a rebinding holds. Mid-edit the keys go to the cell's
// editor, not the grid, so an edit keeps Return, Tab and Esc. Tab and Shift+Tab step
// along the row and leave the grid at its ends, unless the Keymap gives Tab to Edit Cell.
bool Workspace::gridKey(QTableView* grid, QKeyEvent* key) {
    const QKeySequence pressed = ActionRegistry::normalized(QKeySequence(key->keyCombination()));
    const auto is = [&](const char* id) {
        QAction* action = registry_->action(QString::fromLatin1(id));
        if (!action) return false;
        for (const QKeySequence& k : action->shortcuts())
            if (ActionRegistry::normalized(k) == pressed) return true;
        return false;
    };
    const bool press = key->type() == QEvent::KeyPress;
    QAbstractItemModel* model = grid->model();
    const QModelIndex current = grid->currentIndex();
    const bool tab = key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab;
    if (is("grid.editCell") && current.isValid() && (model->flags(current) & Qt::ItemIsEditable) &&
        !(tab && current.data(TableGridModel::BooleanRole).toBool())) {
        // A checkbox has no text to edit: Enter ticks it, over the whole selection. Space
        // stays the right sidebar's; Tab still moves on.
        if (current.data(TableGridModel::BooleanRole).toBool()) {
            if (press) {
                QModelIndexList cells = grid->selectionModel() ? grid->selectionModel()->selectedIndexes() : QModelIndexList();
                if (!cells.contains(current)) cells = {current};
                if (auto* table = qobject_cast<TableGridModel*>(model)) table->toggleBooleans(cells);
            }
            return true;
        }
        if (press) grid->edit(current);
        return true;
    }
    // Along the row, then out of the grid; never round to another row.
    if (tab && GridDelegate::tabAlongRow(grid, key)) return true;
    if (is("grid.firstRow") || is("grid.lastRow")) {
        if (!model || model->rowCount() == 0) return true;
        if (press) {
            const int row = is("grid.firstRow") ? 0 : model->rowCount() - 1;
            const QModelIndex to = model->index(row, current.isValid() ? current.column() : 0);
            // Ctrl is still down, which would keep the old selection: the new row is the selection.
            grid->selectionModel()->setCurrentIndex(to, QItemSelectionModel::ClearAndSelect);
            grid->scrollTo(to);
        }
        return true;
    }
    if (is("grid.deselect")) {
        if (!grid->selectionModel() || !grid->selectionModel()->hasSelection()) return false;  // Esc goes on to what else wants it
        if (press) grid->clearSelection();
        return true;
    }
    // Copy goes by the keymap: with Copy Rows moved off Ctrl+C, Qt's own copy of the
    // current cell mustn't answer it instead. Only the press is taken, so a shortcut
    // the key was given elsewhere still fires.
    if (press && key->matches(QKeySequence::Copy) && !is("grid.copyRows")) return true;
    return false;
}

bool Workspace::isExporting() const { return exportSession_ || (exportingTab_ && exportingTab_->isExporting()); }

void Workspace::exportCurrent() {
    if (isExporting()) return;
    const bool fromQuery = ts_->mode == ModeQuery;
    const QString dir = QSettings().value(kExportDirKey, QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
    // In the Chart view, Export saves the chart as an image.
    if (fromQuery && activeView()->currentTab() && activeView()->currentTab()->showsChart()) {
        QueryTab* tab = activeView()->currentTab();
        const QString base = tab->record().title.isEmpty() ? tr("Chart") : tab->record().title;
        QString path = QueryTab::imageChooser()(QDir(dir).filePath(base + QStringLiteral(".png")));
        if (path.isEmpty()) return;
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".png");
        QSettings().setValue(kExportDirKey, QFileInfo(path).absolutePath());
        if (tab->chart()->image().save(path, "PNG")) showTransientState(tr("Saved %1").arg(QFileInfo(path).fileName()), int(StatusPill::State::Good));
        else showMessage(QStringLiteral("circle-alert"), tr("Couldn't save %1.").arg(QFileInfo(path).fileName()));
        return;
    }
    // A table tab, or nothing open: the export wizard on what's showing.
    if (!fromQuery) {
        const bool page = std::exchange(pageOnly_, false);
        if (ts_->openTable.name.isEmpty()) {
            openExportWizard({}, false, int(ExportSheet::Rows::All));
            return;
        }
        const bool filtered = !ts_->model->exportRequest().where.isEmpty();
        openExportWizard({ts_->openTable}, true,
                         int(page ? ExportSheet::Rows::Page : filtered ? ExportSheet::Rows::Filtered : ExportSheet::Rows::All));
        return;
    }
    // A query tab: the export wizard on its results, the one in front checked.
    if (QueryTab* tab = ts_->view->currentTab(); tab && !tab->exportableResults().isEmpty()) {
        QList<ExportSheet::ResultItem> results;
        for (const QueryTab::Exportable& e : tab->exportableResults()) results.append({e.index, e.label, e.columns, e.source});
        exportSheetFor()->presentResults(params_, results, tab->currentResultIndex());
        return;
    }
    if (!(ts_->view->currentTab() && ts_->view->currentTab()->canExport())) return;
    const QString base = fromQuery ? (ts_->view->currentTab()->record().title.isEmpty() ? tr("Query Results")
                                                                                     : ts_->view->currentTab()->record().title)
                                   : ts_->openTable.name;
    QString chosenFilter;
    const QString csv = tr("CSV (*.csv)");
    const QString json = tr("JSON (*.json)");
    QString path = QFileDialog::getSaveFileName(this, tr("Export"), QDir(dir).filePath(base + QStringLiteral(".csv")),
                                                csv + QStringLiteral(";;") + json, &chosenFilter);
    if (path.isEmpty()) return;
    // The file type decides, unless the name says otherwise.
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != u"csv" && suffix != u"json") path += chosenFilter == json ? QStringLiteral(".json") : QStringLiteral(".csv");
    QSettings().setValue(kExportDirKey, QFileInfo(path).absolutePath());
    exportTo(path);
}

// Each chosen result in turn, with the wizard's options; the wizard hears of each.
void Workspace::exportResults(const rowan::exportjob::Plan& plan, const QList<int>& results, const QStringList& files) {
    if (resultExport_) disconnect(resultExport_->link);
    ResultExport run;
    run.tab = ts_->view->currentTab();
    run.plan = plan;
    for (int i = 0; i < results.size(); ++i) run.queue.append({results[i], files.value(i)});
    if (run.tab)
        run.link = connect(run.tab, &QueryTab::exportFinished, this, [this](const rowan::ExportResult& r) {
            if (!resultExport_) return;
            if (exportSheet_) exportSheet_->resultDone(r.error.isEmpty() && !r.cancelled, r.rows, r.error, r.cancelled);
            if (!r.error.isEmpty() || r.cancelled) {
                disconnect(resultExport_->link);
                resultExport_.reset();
            } else {
                exportNextResult();
            }
        });
    resultExport_ = run;
    exportNextResult();
}

void Workspace::exportNextResult() {
    if (!resultExport_ || resultExport_->queue.isEmpty() || !resultExport_->tab) {
        if (resultExport_) disconnect(resultExport_->link);
        resultExport_.reset();
        return;
    }
    const auto [index, path] = resultExport_->queue.takeFirst();
    const rowan::exportjob::Plan& p = resultExport_->plan;
    QueryTab* tab = resultExport_->tab;
    rowan::ExportRequest request;
    request.path = path;
    request.format = p.format == rowan::exportjob::Format::Json    ? rowan::ExportRequest::Format::Json
                     : p.format == rowan::exportjob::Format::Sql   ? rowan::ExportRequest::Format::Sql
                     : p.format == rowan::exportjob::Format::Excel ? rowan::ExportRequest::Format::Excel
                                                                   : rowan::ExportRequest::Format::Csv;
    request.csv.delimiter = p.csv.delimiter;
    request.csv.quoteIfNeeded = p.csv.quote;
    request.csv.lineBreak = p.csv.lineBreak;
    request.csv.decimal = p.csv.decimal;
    request.header = p.csv.header;
    request.nullAsEmpty = p.csv.nullAsEmpty;
    request.flattenLineBreaks = p.csv.flattenLineBreaks;
    request.byteOrderMark = p.csv.byteOrderMark;
    request.encoding = p.csv.encoding;
    request.datesAsText = p.excelDatesAsText;
    request.localTime = p.localTime;
    if (p.localTime) request.zone = QString::fromUtf8(QTimeZone::systemTimeZoneId());
    // The columns chosen, when one result was, by their place.
    for (const QueryTab::Exportable& e : tab->exportableResults()) {
        if (e.index != index) continue;
        request.into = e.source.isEmpty() ? e.label : e.source;
        if (p.items.size() == 1 && !p.items.first().columns.isEmpty())
            for (int c = 0; c < e.columns.size(); ++c)
                if (p.items.first().columns.contains(e.columns[c].name)) request.keep.append(c);
    }
    tab->exportResultAt(index, request);
}

void Workspace::exportCurrentPage() {
    if (ts_->openTable.name.isEmpty() || ts_->mode != ModeData) return;
    pageOnly_ = true;
    exportCurrent();
    pageOnly_ = false;
}

void Workspace::exportTo(const QString& path) {
    if (isExporting()) return;
    const auto format = QFileInfo(path).suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0
                            ? rowan::ExportRequest::Format::Json
                            : rowan::ExportRequest::Format::Csv;
    exportFile_ = QFileInfo(path).fileName();

    if (ts_->mode == ModeQuery) {
        QueryTab* tab = ts_->view->currentTab();
        if (!tab || !tab->canExport()) return;
        exportingTab_ = tab;
        connect(tab, &QueryTab::exportProgress, this, &Workspace::showExportProgress, Qt::UniqueConnection);
        connect(tab, &QueryTab::exportFinished, this, &Workspace::finishExport, Qt::UniqueConnection);
        tab->exportResult(path, format);
    } else {
        if (ts_->openTable.name.isEmpty()) return;
        rowan::ExportRequest request;
        request.path = path;
        request.format = format;
        request.csv = GeneralOptions::instance().csv();
        request.columns = ts_->model->columns();
        request.table = ts_->model->exportRequest();
        if (std::exchange(pageOnly_, false)) {
            const int size = ts_->model->pageSize();
            const int top = qMax(0, ts_->grid->rowAt(0) - ts_->model->newRowCount());
            request.table.offset = ts_->model->startOffset() + qint64(top / size) * size;
            request.table.limit = size;
        }
        // Its own connection, so browsing carries on while millions of rows go to disk.
        exportSession_ = new Session(factory_, this);
        connect(exportSession_, &Session::exportProgress, this, &Workspace::showExportProgress);
        connect(exportSession_, &Session::exported, this, &Workspace::finishExport);
        connect(exportSession_, &Session::opened, exportSession_, [session = exportSession_, request] {
            session->exportRows(request);
        });
        connect(exportSession_, &Session::openFailed, this, [this, path](const QString& error) {
            rowan::ExportResult result;
            result.path = path;
            result.error = error;
            finishExport(result);
        });
        exportSession_->open(params_);
    }
    exportJob_ = JobCenter::instance().start(Job::Kind::Export, tr("Export to %1").arg(exportFile_),
                                             tr("%1 · %2").arg(params_.profile.name, params_.profile.database), host_);
    exportJob_->setStopper([this] {
        if (exportSession_) exportSession_->cancelExport();
        if (exportingTab_) exportingTab_->cancelExport();
    });
    showExportProgress(0);
    uikit::IconButton* button = ts_->mode == ModeQuery ? queryExport_ : ts_->tableBar->exportButton();
    button->setIcon(QStringLiteral("square"), tr("Stop Export"));
    button->show();
    exportSpinner()->show();
}

void Workspace::showExportProgress(qint64 rows) {
    for (uikit::Spinner* spinner : {querySpinner_, ts_->tableBar->spinner()})
        spinner->setToolTip(counted(rows, tr("Exporting 1 row…"), tr("Exporting %1 rows…")));
    pill_->setBusy(true);
    pill_->setState(tr("Exporting %1 to %2…").arg(counted(rows, tr("1 row"), tr("%1 rows")), exportFile_),
                    StatusPill::State::Warning);
    if (exportJob_) exportJob_->setProgress(-1, counted(rows, tr("1 row…"), tr("%1 rows…")));
}

void Workspace::finishExport(const rowan::ExportResult& result) {
    if (exportSession_) {
        exportSession_->deleteLater();
        exportSession_ = nullptr;
    }
    exportingTab_ = nullptr;
    querySpinner_->hide();
    ts_->tableBar->spinner()->hide();
    queryExport_->setIcon(QStringLiteral("download"), tr("Export (Ctrl+Shift+E)"));
    ts_->tableBar->exportButton()->setIcon(QStringLiteral("download"), tr("Export (Ctrl+Shift+E)"));
    pill_->setBusy(false);
    const QString file = QFileInfo(result.path).fileName();
    if (result.cancelled) {
        showTransientState(tr("Export stopped. Nothing was saved."), int(StatusPill::State::Idle));
        if (exportJob_) exportJob_->finish(Job::State::Stopped, tr("Stopped. Nothing was saved."));
    } else if (!result.error.isEmpty()) {
        showTransientState(tr("Export failed: %1").arg(result.error.section(QLatin1Char('\n'), 0, 0)),
                           int(StatusPill::State::Bad));
        if (exportJob_) exportJob_->finish(Job::State::Failed, result.error.section(QLatin1Char('\n'), 0, 0));
    } else {
        const QString rows = result.rows == 1 ? tr("1 row") : tr("%1 rows").arg(QLocale().toString(result.rows));
        showTransientState(tr("Exported %1 to %2").arg(rows, file), int(StatusPill::State::Good));
        if (exportJob_) exportJob_->finish(Job::State::Done, tr("Exported %1 to %2.").arg(rows, file), QFileInfo(result.path).absolutePath());
    }
    exportJob_ = nullptr;
    updateExportButton();
}

// A message in the state slot that gives way to "Connected" after a moment.
// A note still showing, like why a tab didn't move: it stays its few seconds.
bool Workspace::notingNow() const { return !transientState_.isEmpty() && pill_->stateText() == transientState_; }

void Workspace::showTransientState(const QString& text, int state) {
    pill_->setState(text, StatusPill::State(state), true);  // a passing note shows even when all is well
    transientState_ = text;
    QTimer::singleShot(kTransientStateMs, this, [this, text] {
        if (transientState_ != text || pill_->stateText() != text) return;  // something newer is showing
        transientState_.clear();
        // A run that ended under the note, stopped from the Process List say, stops the spinner now.
        updateQueryStatus();
        if (session_ && !server_.version.isEmpty() && !isExporting() && !lost_ && !runShown_) {
            pill_->setBusy(false);
            pill_->setState(tr("Connected"), StatusPill::State::Good);
        }
    });
}

void Workspace::updateChanges() {
    for (QueryView* view : allViews()) view->stagedChangedElsewhere();
    refreshPreview();
    refreshDiagram();
    const int count = pending_.changeCount();
    commitControl_->setVisible(count > 0);  // quiet until there's something to send
    const QString changes = count == 1 ? tr("1 pending change") : tr("%1 pending changes").arg(count);
    commitControl_->setToolTipAt(SegmentCommit, tr("Commit %1 (Ctrl+S)").arg(changes));
    commitControl_->setAccessibleDescription(changes);
    // A "needs a value" marker follows the edits: it clears once the value is in.
    if (pending_.isIncompleteMarked()) {
        pending_.recheckIncomplete();
        ts_->model->repaintMarkers();
    }
    // The failure notice belongs to staged edits: a discard takes it away, and
    // undoing the discard brings it back.
    updateEditing();
    // So does the pill's: once no row is marked failed, the commit's failure is old news.
    if (pill_->stateText() == tr("Commit failed") && !pending_.failedTable() && !lost_)
        pill_->setState(tr("Connected"), StatusPill::State::Good);
}

void Workspace::commitNow() {
    commitOpenEditor();
    if (pending_.isEmpty()) {
        if (activeView()->currentTab() && ts_->stack->currentWidget() == ts_->view) activeView()->saveCurrent();
        return;
    }
    if (review_->isOpen()) {  // the preview is up: its Commit is the one
        review_->content()->clickCommit();
        return;
    }
    pending_.clearFailure();
    ts_->model->repaintMarkers();
    updateEditing();
    if (pending_.markIncomplete()) {  // the preview says what's missing
        openReview();
        return;
    }
    commitGuarded();
}

void Workspace::sendCommit() {
    ts_->model->abandon();  // an in-flight page would hold the commit up
    committing_ = pending_.changes();
    committingPlan_ = commitPlan();
    committingSchema_ = committingPlan_.schemaCount > 0 || !committingPlan_.after.isEmpty();
    pill_->setBusy(true);
    pill_->setState(tr("Committing…"), StatusPill::State::Warning);
    session_->commit(committingPlan_.statements);
}

// Goes to an editor tab: the current one, the last one used, or a new one.
void Workspace::showQuery() {
    if (ts_->view->currentTab()) {
        enterQuery();
        return;
    }
    // The last editor used, when it's in this pane; else this pane's first.
    const QList<QueryTab*> tabs = ts_->view->queryTabs();
    QueryTab* tab = lastEditor_ && tabs.contains(lastEditor_.data()) ? lastEditor_.data() : tabs.value(0);
    if (!tab) {
        ts_->view->newTab();  // becoming current shows it
        return;
    }
    for (int i = 0; i < ts_->view->tabCount(); ++i)
        if (ts_->view->tabAt(i) == tab) ts_->view->selectTab(i);
}

void Workspace::enterQuery() {
    if (ts_->mode != ModeQuery) saveViewState();
    ts_->mode = ModeQuery;
    remember(QStringLiteral("editor:") + ts_->view->currentEditorId());
    lastEditor_ = ts_->view->currentTab();
    ts_->tableBar->hide();
    ts_->stack->setCurrentWidget(ts_->view);
    if (QueryTab* tab = ts_->view->currentTab()) tab->editor()->setFocus();
    updatePill();
    updateQueryStatus();
    updateExportButton();
    inspectTimer_->start();
}

void Workspace::showData() { setTableMode(ModeData); }
void Workspace::showStructure() { setTableMode(ModeStructure); }

// Data and Structure belong to a table tab. From an editor, they go back to the
// table last open.
void Workspace::setTableMode(Mode mode) {
    const QString key = pageKey(ts_->openTable.name.isEmpty() ? TableRef{overviewSchema_, ts_->currentTable} : ts_->openTable);
    if (ts_->view->currentPage().isEmpty() && ts_->view->hasPage(key)) {
        ts_->pageModes.insert(key, mode);
        ts_->view->openPage(key, ts_->currentTable, tableIcon(tableKinds_.value(key, TableInfo::Kind::Table)));
        return;
    }
    if (const QString page = ts_->view->currentPage(); !page.isEmpty()) ts_->pageModes.insert(page, mode);
    ts_->mode = mode;
    emit sessionChanged();
    const bool hasTable = !ts_->currentTable.isEmpty();
    ts_->tableBar->setVisible(hasTable);
    ts_->tableBar->setView(mode == ModeStructure ? 1 + int(ts_->structure->page()) : 0);
    if (mode == ModeData && ts_->draftOpened) {
        showMessage(QStringLiteral("table-2"), tr("%1 is new. Commit it (Ctrl+S) to add rows.").arg(ts_->currentTable));
        ts_->tableBar->setVisible(true);
    } else if (mode == ModeData) {
        ts_->stack->setCurrentWidget(hasTable ? ts_->gridPage : static_cast<QWidget*>(ts_->message));
        updateEditing();
        if (hasTable) updateStatus(0);
    } else {
        ts_->readOnlyNotice->hide();
        ts_->stack->setCurrentWidget(ts_->structure);
        ts_->tableBar->info()->setText(server_.version);
        updateCountButton();
        const bool loaded = ts_->structure->hasStructure() && ts_->structure->structure().table == ts_->openTable;
        if (!hasTable) {
            ts_->structure->showMessage(QStringLiteral("table-2"), overviewSchema_.isEmpty()
                                                                   ? tr("Choose a table to see its structure")
                                                                   : tr("Choose a table in %1").arg(overviewSchema_));
        } else if (!loaded && !ts_->openTable.name.isEmpty()) {
            requestStructure(ts_->openTable);
        }
    }
    ts_->tableBar->addRow()->setVisible(mode == ModeData && ts_->model->isEditable() && !ts_->draftOpened);
    ts_->tableBar->addRow()->setToolTip(tr("Add Row (Ctrl+I)"));
    updateAddButton();
    ts_->tableBar->filters()->setVisible(mode == ModeData);
    updatePill();
    updateExportButton();
    inspectTimer_->start();
}

void Workspace::toggleInspector() {
    const bool shown = !inspector_->isShown();
    inspector_->setShown(shown);
    QSettings().setValue(kInspectorKey, shown);
    if (shown) refreshInspector();
    updatePanels();
}

// The console eases its height open and shut; the content above takes up the room.
void Workspace::toggleConsole() {
    const bool shown = !uikit::isSlidingOpen(console_);
    QSettings().setValue(kConsoleKey, shown);
    const int total = consoleSplit_->height() - consoleSplit_->handleWidth();
    const int full = qMax(console_->minimumSizeHint().height(), qMin(consoleWanted_, total - kContentRoom));
    // Below its own minimum while it moves (a splitter reads 0 as "use the hint");
    // the rows past the edge are cut off, not squeezed.
    console_->setMinimumHeight(1);
    uikit::slidePanel(
        console_, shown, full,
        [this, total](int height) {
            if (total > 0) consoleSplit_->setSizes({total - height, height});
        },
        [this, shown] {
            console_->setMinimumHeight(0);
            if (shown) fitConsole();
            updatePanels();
        });
    updatePanels();
}

void Workspace::fitConsole() {
    if (!consoleSplit_ || console_->isHidden() || consoleSplit_->count() < 2) return;
    const int total = consoleSplit_->height() - consoleSplit_->handleWidth();
    if (total <= 0) return;
    const int least = console_->minimumSizeHint().height();
    const int height = qMax(least, qMin(consoleWanted_, total - kContentRoom));
    if (consoleSplit_->sizes().value(1) == height) return;
    consoleSplit_->setSizes({total - height, height});
}

void Workspace::fitWindowToPanes() {
    if (!active_ || !consoleSplit_) return;
    if (panes_.isEmpty()) {
        host_->setContentMinimum({});
        return;
    }
    // What's around the panes (title bar, tab strip, sidebars) keeps its size; the
    // panes, the right sidebar and the console need at least their minimums.
    const QSize around = host_->size() - consoleSplit_->size();
    host_->setContentMinimum(around + consoleSplit_->minimumSizeHint());
}

// The left sidebar eases its width open and shut. Its content keeps its full width
// meanwhile and is cut at the edge, so nothing inside reflows.
void Workspace::toggleLeftSidebar() {
    uikit::Sidebar* bar = host_->sidebar();
    const bool shown = !uikit::isSlidingOpen(bar);
    QSettings().setValue(kSidebarKey, shown);
    if (!uikit::isSliding(bar)) bar->setProperty("fullWidth", bar->maximumWidth());
    const int full = bar->property("fullWidth").toInt();
    QWidget* content = bar->layout() && bar->layout()->count() ? bar->layout()->itemAt(0)->widget() : nullptr;
    if (content) {
        const QMargins m = bar->layout()->contentsMargins();
        content->setMinimumWidth(full - m.left() - m.right());
    }
    uikit::slidePanel(
        bar, shown, full, [bar](int width) { bar->setFixedWidth(width); },
        [bar, content, full] {
            bar->setFixedWidth(full);
            if (content) content->setMinimumWidth(0);
        });
}

void Workspace::updatePanels() {
    panelsControl_->setChecked(SegmentConsole, !console_->isHidden());
    panelsControl_->setChecked(SegmentInspector, inspector_->isShown());
}

// Connection · database · what's open, and Read-only when it is.
void Workspace::updatePill() {
    pill_->setConnection(params_.profile.name, params_.profile.database, params_.profile.color);
    QString detail;
    if (ts_->mode != ModeQuery && !ts_->currentTable.isEmpty()) detail = ts_->currentTable;
    else if (ts_->mode == ModeQuery && ts_->view->currentTab()) detail = ts_->view->currentTab()->record().title;
    pill_->setDetail(detail);
    pill_->setBadge(params_.profile.readOnly() ? tr("Read-only") : QString());
    QString tip = server_.version;
    pill_->setToolTip(tip);
}

void Workspace::showStatusMenu() {
    // Lost: a click reconnects.
    if (pill_->state() == StatusPill::State::Bad) {
        reconnect();
        return;
    }
    auto* popup = new QMenu(this);
    popup->setObjectName(QStringLiteral("StatusMenu"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    QMenu& menu = *popup;
    QStringList about;
    if (!server_.version.isEmpty()) about.append(server_.version);
    about.append(params_.profile.user.isEmpty() ? params_.profile.host
                                                : params_.profile.user + QLatin1Char('@') + params_.profile.host);
    QAction* where = menu.addAction(uikit::menuText(about.join(QStringLiteral(" · "))));
    where->setEnabled(false);
    const SecurityCue cue = securityCue(server_, params_.profile.host);
    if (!cue.text.isEmpty()) menu.addAction(cue.text)->setEnabled(false);
    if (!pill_->stateText().isEmpty() && pill_->state() != StatusPill::State::Good)
        menu.addAction(pill_->stateText())->setEnabled(false);
    if (!params_.profile.database.isEmpty()) menu.addAction(tr("Database: %1").arg(uikit::menuText(params_.profile.database)))->setEnabled(false);
    menu.addSeparator();
    QAction* edit = menu.addAction(tr("Edit Connection…"));
    connect(edit, &QAction::triggered, this, [this] { emit connectionFormRequested(params_.profile.id); });
    // The status color, the tag's or another; saved with the connection.
    QMenu* colors = menu.addMenu(tr("Status Color"));
    colors->setObjectName(QStringLiteral("StatusColorMenu"));
    QAction* none = colors->addAction(tr("No Color"), this, [this] { setStatusColor({}); });
    none->setCheckable(true);
    none->setChecked(params_.profile.color.isEmpty());
    colors->addSeparator();
    for (const QString& tag : uikit::Theme::tagNames()) {
        QPixmap dot(metric::icon, metric::icon);
        dot.fill(Qt::transparent);
        {
            QPainter p(&dot);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(uikit::Theme::instance().tagColor(tag));
            p.drawEllipse(QRectF(dot.rect()).adjusted(3, 3, -3, -3));
        }
        QString name = tag;
        name[0] = name[0].toUpper();
        QAction* item = colors->addAction(QIcon(dot), uikit::menuText(name), this, [this, tag] { setStatusColor(tag); });
        item->setCheckable(true);
        item->setChecked(params_.profile.color == tag);
    }
    menu.addSeparator();
    menu.addAction(registry_->action(QStringLiteral("conn.reconnect")));
    menu.addAction(registry_->action(QStringLiteral("conn.disconnect")));
    menu.addSeparator();
    menu.addAction(registry_->action(QStringLiteral("conn.openDatabase")));
    menu.addAction(registry_->action(QStringLiteral("conn.openConnection")));
    popup->popup(pill_->mapToGlobal(QPoint(0, pill_->height() + metric::s4)));
}

// Kept with the connection; the session reconnects so every page reads the new way.
void Workspace::setViewEncoding(const QString& name) {
    if (name == params_.profile.viewEncoding) return;
    rowan::ProfileStore store;
    for (rowan::ConnectionProfile profile : store.load())
        if (profile.id == params_.profile.id) {
            profile.viewEncoding = name;
            store.upsert(profile);
        }
    params_.profile.viewEncoding = name;
    reconnect();
}

// Saved with the connection; every workspace open on it repaints its strip and pill.
void Workspace::setStatusColor(const QString& tag) {
    rowan::ProfileStore store;
    for (rowan::ConnectionProfile profile : store.load())
        if (profile.id == params_.profile.id) {
            profile.color = tag;
            store.upsert(profile);
        }
    for (Workspace* workspace : openWorkspaces())
        if (workspace->params_.profile.id == params_.profile.id || workspace == this) {
            workspace->params_.profile.color = tag;
            if (workspace->metrics_) workspace->metrics_->setConnection(workspace->params_);
            workspace->tagStrip_->setTag(uikit::Theme::instance().tagColor(tag), workspace->params_.profile.label);
            workspace->placeTagStrip();
            workspace->updatePill();
        }
}

void Workspace::profileSaved(const rowan::ConnectParams& saved) {
    if (saved.profile.id.isEmpty()) return;
    for (Workspace* workspace : QList<Workspace*>(openWorkspaces()))
        if (workspace->params_.profile.id == saved.profile.id) workspace->applyProfile(saved);
}

// What only changes how it looks or what it allows applies at once: name, tag, color,
// Safe Mode, read-only. Read-only needs fresh sessions, since the server enforces it per
// session, so it reconnects. How it reaches the server (host, user, SSL, SSH, password,
// bootstrap) waits for the next connect, and the user is asked whether that's now.
void Workspace::applyProfile(const rowan::ConnectParams& saved) {
    const rowan::ConnectParams before = params_;
    rowan::ConnectParams next = saved;
    next.profile.database = before.profile.database;  // the workspace stays on its own database
    next.profile.lastUsed = before.profile.lastUsed;
    // A password asked for each time isn't saved; the one this workspace was given still stands.
    if (next.password.isEmpty() && next.profile.passwordMode != rowan::PasswordMode::Keychain) next.password = before.password;
    const rowan::ConnectionProfile& a = before.profile;
    const rowan::ConnectionProfile& b = next.profile;
    const bool serverChanged = a.host != b.host || a.port != b.port || a.user != b.user || a.sslMode != b.sslMode ||
                               a.sslRootCert != b.sslRootCert || a.sslCert != b.sslCert || a.sslKey != b.sslKey ||
                               a.passwordMode != b.passwordMode || a.passwordCommand != b.passwordCommand ||
                               a.bootstrap != b.bootstrap || a.viewEncoding != b.viewEncoding || !(a.ssh == b.ssh) ||
                               before.password != next.password || before.sslKeyPassword != next.sslKeyPassword ||
                               before.sshSecret != next.sshSecret;
    const bool readOnlyChanged = a.readOnly() != b.readOnly();
    params_ = next;
    for (QueryView* view : allViews()) view->updateParams(params_);
    if (metrics_) metrics_->setConnection(params_);
    // How it looks: the stack, the pill, the color strip and the shield.
    tagStrip_->setTag(uikit::Theme::instance().tagColor(b.color), b.label);
    reserveTagRoom();
    if (active_) placeTagStrip();
    updateSafeModeButton();
    emit titleChanged();
    // What it allows.
    for (TableSurface* surface : std::as_const(surfaces_)) {
        surface->model->setReadOnly(b.readOnly());
        SurfaceScope scope(this, surface);
        updateEditing();
    }
    updatePill();
    emit sessionChanged();
    if (readOnlyChanged) {
        reconnect();
        showTransientState(b.readOnly() ? tr("Reconnected read-only") : tr("Reconnected with edits on"), int(StatusPill::State::Good));
        return;
    }
    if (!serverChanged) return;
    askInFront([this, name = b.name] {
        confirm_->ask(tr("Reconnect to %1?").arg(name),
                      tr("Its connection settings changed. They're used from the next connect; reconnecting now uses them "
                         "here. Staged changes are kept, and running queries stop."),
                      {tr("Later"), tr("Reconnect")}, [this](int choice) {
            if (choice == 1) reconnect();
        });
    });
}

// Ctrl+K: this connection's databases. The full database list comes with workspaces.
// Ctrl+K: the connection's databases, to open, create, rename or drop.
void Workspace::showDatabaseMenu() {
    if (session_) session_->loadDatabases();  // fresh, in case another client changed them
    databaseSheet_->present(databases_, params_.profile.database, !params_.profile.readOnly());
}

void Workspace::runDatabaseStatement(const QString& sql, const QString& select) {
    guardStatements({sql}, [this, sql, select] {
        databaseSelect_ = select;
        databaseStatement_ = sql;
        session_->execute(sql);
    });
}

void Workspace::onExecuted(const QString& sql, const QString& error) {
    if (sql != databaseStatement_) return;
    databaseStatement_.clear();
    if (!error.isEmpty()) {
        if (databaseSheet_->isOpen()) {
            databaseSheet_->showError(error);
        } else {
            confirm_->ask(tr("That didn't work"), error.section(QLatin1Char('\n'), 0, 0), {tr("OK")}, [](int) {});
        }
        return;
    }
    session_->loadDatabases();  // the sheet shows the change when they arrive
}

void Workspace::reloadWorkspace() {
    // The connection is gone: reloading on it would only empty the sidebar, so it
    // connects again, which reads everything afresh.
    if (lost_) {
        reconnect();
        return;
    }
    refreshSchema();
    for (TableSurface* surface : QList<TableSurface*>(surfaces_)) {  // every pane's table
        SurfaceScope scope(this, surface);
        reloadTab();
    }
}

// The tab is what's reloaded: its table, even when the last load of it failed.
void Workspace::reloadTab() {
    const TableRef tab = ts_->pageTables.value(ts_->view->currentPage());
    if (ts_->mode != ModeQuery && !tab.name.isEmpty() && (tab != ts_->openTable || ts_->model->table() != tab)) {
        ts_->openTable = {};
        loadTable(tab);
        return;
    }
    if (ts_->mode == ModeData && !ts_->currentTable.isEmpty()) describeAgain();  // a column added elsewhere shows too
    else if (ts_->mode == ModeStructure && !ts_->openTable.name.isEmpty()) requestStructure(ts_->openTable, true);
}

void Workspace::showConnectionLost(const QString& error, bool detailed) {
    const bool more = !detailed && hostkey::hasDetails(error);
    QStringList buttons{tr("Not Now"), tr("Reconnect")};
    if (more) buttons.prepend(tr("Details"));
    confirm_->ask(tr("The connection to %1 was lost").arg(params_.profile.name), detailed ? error : hostkey::brief(error),
                  buttons, [this, error, more](int choice) {
        if (more && choice == 0) {
            // Asked again in the next turn, once this sheet has finished closing.
            QTimer::singleShot(0, this, [this, error] { showConnectionLost(error, true); });
            return;
        }
        if (choice == (more ? 2 : 1)) reconnect();
    });
}

// Staged edits live here, not on the server, so they survive a new connection.
void Workspace::reconnect() {
    for (TableSurface* surface : std::as_const(surfaces_)) surface->model->abandon();
    for (QueryView* view : allViews()) view->reconnectTabs();  // each editor tab has a connection of its own
    reconnecting_ = true;
    connectSession();
    for (TableSurface* surface : QList<TableSurface*>(surfaces_)) {  // each pane's table, on its new connection
        SurfaceScope scope(this, surface);
        // The tab's table, which a failed load left the grid without.
        const TableRef tab = ts_->pageTables.value(ts_->view->currentPage());
        const TableRef table = !tab.name.isEmpty() && ts_->mode != ModeQuery ? tab : ts_->openTable;
        if (table.name.isEmpty()) continue;
        ts_->openTable = {};
        loadTable(table);
    }
}

void Workspace::showFilter() {
    if (ts_->mode == ModeStructure && ts_->stack->currentWidget() == ts_->structure) {
        ts_->structure->focusSearch();
        return;
    }
    if (ts_->mode != ModeData || ts_->currentTable.isEmpty()) return;
    ts_->filterRow->show();
    ts_->filterBar->focusValue(ts_->filterBar->currentRow());
    saveFilters();
}

// Esc and the Filters button close the bar; what's applied stays applied.
void Workspace::hideFilters() {
    ts_->filterRow->hide();
    ts_->grid->setFocus();
    saveFilters();
}

void Workspace::applyFilter(const rowan::TableFilter& filter) {
    // Raw SQL goes into the page's query as typed, so Alert and Safe Mode 1 see that query first.
    bool raw = false;
    for (const rowan::FilterCondition& c : filter.active()) raw |= c.target == rowan::FilterCondition::Target::RawSql;
    if (raw && rowan::safeModeAsks(params_.profile.safeMode, true)) {
        rowan::PageRequest request = ts_->model->exportRequest();
        request.where = filter;
        request.limit = ts_->model->pageSize();
        guardStatements({session_->pageSql(request)}, on(ts_, [this, filter] { setFilterNow(filter); }));
        return;
    }
    setFilterNow(filter);
}

void Workspace::setFilterNow(const rowan::TableFilter& filter) {
    ts_->model->setFilter(filter);
    startCount(false);
    saveFilters();
    updateFilterButton();
    updateStatus(0);
}

// By what the filter does, so a blank row or an unchecked one doesn't count as different.
QString Workspace::countKey() const {
    rowan::TableFilter effective;
    effective.conditions = ts_->model->filter().active();
    effective.matchAll = ts_->model->filter().matchAll || effective.conditions.size() < 2;
    return pageKey(ts_->openTable) + QLatin1Char('|') + (effective.matchAll ? u'&' : u'|') +
           QString::fromUtf8(QJsonDocument(effective.toJson()).toJson(QJsonDocument::Compact));
}

// Small tables get an exact count by themselves; big ones when asked, since
// count(*) reads the whole table. It runs on a connection of its own, so the
// grid keeps paging meanwhile.
void Workspace::startCount(bool asked) {
    if (ts_->openTable.name.isEmpty() || ts_->model->columns().isEmpty()) return;
    const QString key = countKey();
    if (counts_.contains(key)) {
        updateStatus(0);
        return;
    }
    const int threshold = GridOptions::instance().countThreshold();
    const bool small = ts_->estimatedRows >= 0 && ts_->estimatedRows < threshold;
    if (!asked && !small) {
        cancelCount();
        updateStatus(0);
        return;
    }
    cancelCount();
    if (!ts_->countSession) {
        ts_->countSession = new Session(factory_, this);
        // Answers come back to the table view that asked, wherever the focus is by then.
        connect(ts_->countSession, &Session::rowsCounted, this, on(ts_, [this](quint64 token, qint64 rows, const QString& error) {
            if (token != ts_->countToken) return;  // an older count, or one let go
            ts_->counting = false;
            if (rows >= 0) counts_.insert(countKey(), rows);
            else if (!error.isEmpty() && !error.contains(QStringLiteral("canceling"))) ts_->tableBar->count()->setToolTip(error);
            updateStatus(0);
        }));
        connect(ts_->countSession, &Session::openFailed, this, on(ts_, [this](const QString&) {
            ts_->counting = false;
            ts_->countSession->deleteLater();
            ts_->countSession = nullptr;
            updateStatus(0);
        }));
        ts_->countSession->open(params_);
    }
    rowan::PageRequest request = ts_->model->exportRequest();
    ts_->counting = true;
    ts_->countSession->countRows(request, ++ts_->countToken);
    updateStatus(0);
}

void Workspace::cancelCount() {
    if (!ts_->counting) return;
    ts_->counting = false;
    ++ts_->countToken;  // whatever comes back now is ignored
    if (ts_->countSession) ts_->countSession->cancel();
    updateStatus(0);
}

// Next and previous move by a page of rows; before the start, the offset moves back.
void Workspace::nextPage() {
    if (ts_->openTable.name.isEmpty()) return;
    // Pages are the table's rows; new rows staged on top sit above them.
    const int size = ts_->model->pageSize();
    const int head = ts_->model->headRowCount();
    const int top = qMax(0, ts_->grid->rowAt(0) - head);
    const int target = head + (top / size + 1) * size;
    if (target < ts_->model->rowCount()) {
        const QModelIndex index = ts_->model->index(target, qMax(0, ts_->grid->currentIndex().column()));
        ts_->grid->setCurrentIndex(index);
        ts_->grid->scrollTo(index, QAbstractItemView::PositionAtTop);
    } else if (ts_->model->canFetchMore({})) {
        ts_->pendingScroll = target;
        ts_->model->fetchMore({});
    }
}

void Workspace::previousPage() {
    if (ts_->openTable.name.isEmpty()) return;
    const int size = ts_->model->pageSize();
    const int head = ts_->model->headRowCount();
    const int top = qMax(0, ts_->grid->rowAt(0) - head);
    if (ts_->grid->rowAt(0) > 0) {
        const int target = top > 0 ? head + ((top - 1) / size) * size : 0;  // from the first page, up to the new rows
        const QModelIndex index = ts_->model->index(target, qMax(0, ts_->grid->currentIndex().column()));
        ts_->grid->setCurrentIndex(index);
        ts_->grid->scrollTo(index, QAbstractItemView::PositionAtTop);
    } else if (ts_->model->startOffset() > 0) {
        ts_->model->setWindow(qMax<qint64>(0, ts_->model->startOffset() - size), ts_->model->limit());
        updateStatus(0);
    }
}

// Limit and Offset: rows per fetch, and where the grid starts.
namespace {

// Tab and Shift+Tab round a few widgets in a popup menu, which takes them for its items.
class TabChain : public QObject {
public:
    TabChain(QList<QWidget*> chain, QObject* parent) : QObject(parent), chain_(std::move(chain)) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::KeyPress) return false;
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key != Qt::Key_Tab && key != Qt::Key_Backtab) return false;
        const qsizetype at = chain_.indexOf(static_cast<QWidget*>(watched));
        if (at < 0) return false;
        const qsizetype step = key == Qt::Key_Backtab ? -1 : 1;
        QWidget* next = chain_[(at + step + chain_.size()) % chain_.size()];
        next->setFocus(Qt::TabFocusReason);
        if (auto* edit = qobject_cast<QLineEdit*>(next)) edit->selectAll();
        return true;
    }

private:
    QList<QWidget*> chain_;
};

}  // namespace

void Workspace::showPageSettings() {
    if (ts_->openTable.name.isEmpty()) return;
    QMenu menu(this);
    auto* form = new QWidget(&menu);
    form->setObjectName(QStringLiteral("PageSettingsForm"));
    // A click on a label or between the fields stays in the form: the menu would take
    // it as choosing its one item and close, sending what's typed next to the grid.
    form->setAttribute(Qt::WA_NoMousePropagation);
    auto* layout = new QGridLayout(form);
    layout->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s8);
    layout->setHorizontalSpacing(metric::s8);
    layout->setVerticalSpacing(metric::s8);
    auto* limit = new QLineEdit(form);
    limit->setObjectName(QStringLiteral("PageLimit"));
    limit->setValidator(new QIntValidator(1, 100000, limit));
    limit->setPlaceholderText(QLocale().toString(rowan::pageSize()));
    if (ts_->model->limit() > 0) limit->setText(QString::number(ts_->model->limit()));
    auto* offset = new QLineEdit(form);
    offset->setObjectName(QStringLiteral("PageOffset"));
    offset->setValidator(new QIntValidator(0, std::numeric_limits<int>::max(), offset));
    offset->setPlaceholderText(QStringLiteral("0"));
    if (ts_->model->startOffset() > 0) offset->setText(QString::number(ts_->model->startOffset()));
    auto* go = new QPushButton(tr("Go"), form);
    go->setObjectName(QStringLiteral("PageGo"));
    go->setProperty("primary", true);
    auto* limitLabel = new QLabel(tr("Limit"), form);
    auto* offsetLabel = new QLabel(tr("Offset"), form);
    layout->addWidget(limitLabel, 0, 0);
    layout->addWidget(limit, 0, 1);
    layout->addWidget(offsetLabel, 1, 0);
    layout->addWidget(offset, 1, 1);
    layout->addWidget(go, 2, 1, Qt::AlignRight);
    const auto apply = [this, limit, offset, &menu] {
        ts_->model->setWindow(offset->text().toLongLong(), limit->text().toInt());
        updateStatus(0);
        menu.close();
    };
    connect(go, &QPushButton::clicked, &menu, apply);
    connect(limit, &QLineEdit::returnPressed, &menu, apply);
    connect(offset, &QLineEdit::returnPressed, &menu, apply);
    // Tab and Shift+Tab go round the fields and Go; the menu would take them for its items.
    const QList<QWidget*> chain{limit, offset, go};
    auto* tabs = new TabChain(chain, form);
    for (QWidget* w : chain) w->installEventFilter(tabs);
    auto* action = new QWidgetAction(&menu);
    action->setDefaultWidget(form);
    menu.addAction(action);
    QTimer::singleShot(0, limit, [limit] {
        limit->setFocus();
        limit->selectAll();
    });
    uikit::IconButton* anchor = ts_->tableBar->pageSettings();
    // Opens upward from the bottom bar, its panel's right edge on the button's. The
    // style pulls every menu up and left by its shadow; this undoes that for upward.
    menu.adjustSize();
    const QSize size = menu.sizeHint();
    const int shadow = metric::popupShadow;
    menu.exec(anchor->mapToGlobal(QPoint(anchor->width() - size.width() + 2 * shadow,
                                         -size.height() + 2 * shadow - metric::s4 - metric::s4)));
}

void Workspace::openTableFiltered(const TableRef& table, const rowan::TableFilter& filter, OpenHow how) {
    ts_->pendingFilter = std::make_pair(table, filter);
    openTable(table, how);
}

void Workspace::updateForeignKeys() {
    QList<rowan::CatalogForeignKey> keys;
    if (catalog_)
        for (const rowan::CatalogForeignKey& key : catalog_->foreignKeys)
            if (key.from == ts_->openTable) keys.append(key);
    ts_->model->setForeignKeys(keys);
}

// The arrow in a foreign key cell: the row it points at, in a tab of its own.
void Workspace::followForeignKey(const QModelIndex& index) {
    const std::optional<rowan::CatalogForeignKey> key = ts_->model->foreignKeyFor(index.column());
    if (!key) return;
    rowan::TableFilter filter;
    for (int i = 0; i < key->fromColumns.size() && i < key->toColumns.size(); ++i) {
        const int column = ts_->model->columnIndex(key->fromColumns[i]);
        if (column < 0) return;
        const QModelIndex cell = ts_->model->index(index.row(), column);
        if (cell.data(TableGridModel::NullRole).toBool()) return;  // points nowhere
        rowan::FilterCondition c;
        c.column = key->toColumns[i];
        c.value = cell.data(Qt::EditRole).toString();
        filter.conditions.append(c);
    }
    openTableFiltered(key->to, filter);
}

// Show the bar on this column, ready for a value.
void Workspace::filterWithColumn(int column) {
    if (column < 0 || column >= ts_->model->columns().size()) return;
    rowan::FilterCondition c;
    c.column = ts_->model->columns()[column].name;
    c.op = FilterOptions::instance().defaultOp();
    rowan::TableFilter shown;
    shown.conditions.append(c);
    ts_->filterBar->setFilter(shown, ts_->filterBar->applied());
    showFilter();
    ts_->filterBar->focusValue(0);
}

// The cell menu's Quick Filter: this value, or the selected ones, in one click.
void Workspace::addQuickFilters(QMenu* menu, const QModelIndex& index) {
    if (!index.isValid() || index.column() >= ts_->model->columns().size()) return;
    const QString column = ts_->model->columns()[index.column()].name;
    const bool isNull = index.data(TableGridModel::NullRole).toBool();
    const QString value = index.data(Qt::EditRole).toString();
    QMenu* quick = menu->addMenu(tr("Quick Filter"));
    quick->setObjectName(QStringLiteral("QuickFilterMenu"));
    const auto add = [this, quick, column](const QString& title, rowan::FilterOp op, const QString& text) {
        quick->addAction(uikit::menuText(title), this, [this, column, op, text] {
            rowan::FilterCondition c;
            c.column = column;
            c.op = op;
            c.value = text;
            ts_->filterRow->show();
            ts_->filterBar->applyCondition(c);
        });
    };
    const QFontMetrics metrics(uikit::font(FontRole::Ui));  // the face menus draw in
    const QString shown = metrics.elidedText(value, Qt::ElideMiddle, metrics.averageCharWidth() * 24);
    if (!isNull) {
        add(tr("%1 = %2").arg(column, shown), rowan::FilterOp::Equal, value);
        add(tr("%1 Contains %2").arg(column, shown), rowan::FilterOp::Contains, value);
        add(tr("%1 Has prefix %2").arg(column, shown), rowan::FilterOp::HasPrefix, value);
    }
    // IN takes every selected value in this column.
    QStringList values;
    for (const QModelIndex& cell : ts_->grid->selectionModel()->selectedIndexes()) {
        if (cell.column() != index.column() || cell.data(TableGridModel::NullRole).toBool()) continue;
        QString v = cell.data(Qt::EditRole).toString();
        if (v.contains(QLatin1Char(',')) || v.contains(QLatin1Char('"'))) v = QLatin1Char('"') + v.replace(QStringLiteral("\""), QStringLiteral("\"\"")) + QLatin1Char('"');
        if (!values.contains(v)) values.append(v);
    }
    if (values.size() > 1) add(tr("%1 IN %2 Values").arg(column).arg(values.size()), rowan::FilterOp::In, values.join(u", "));
    add(isNull ? tr("%1 IS NULL").arg(column) : tr("%1 IS NOT NULL").arg(column),
        isNull ? rowan::FilterOp::IsNull : rowan::FilterOp::IsNotNull, {});
}

// The picked rows, field by field. Several rows edit together; where they
// disagree the field says so.
void Workspace::inspectTableRows() {
    QList<int> rows = gridclipboard::selectedRows(ts_->grid);
    if (rows.isEmpty() && ts_->grid->currentIndex().isValid()) rows.append(ts_->grid->currentIndex().row());
    if (rows.isEmpty()) {
        inspector_->showEmpty(QStringLiteral("rows-3"), tr("Select a row to see its details"));
        return;
    }
    // A field being typed in keeps its rows until it's done.
    if (inspector_->showsDetail() && inspector_->detail()->isEditing() && rows != detailRows_) return;
    QList<RowDetail::Field> fields;
    QStringList key;
    bool deleted = false;
    for (int row : rows) deleted = deleted || ts_->model->isDeleted(row);
    QList<int> fieldColumns;
    for (int c = 0; c < ts_->model->columnCount(); ++c) {
        const rowan::ColumnInfo& column = ts_->model->columns()[c];
        // A column hidden in the grid stays out of the detail too, but still names the row.
        const bool hidden = !isColumnShown(c);
        RowDetail::Field field;
        field.name = column.name;
        field.type = column.typeName;
        field.nullable = !column.notNull;
        field.temporal = column.timestamp || column.typeName.startsWith(QLatin1String("date")) ||
                         column.typeName.startsWith(QLatin1String("time"));
        field.json = column.json;
        field.bytea = column.typeName == u"bytea";
        field.editable = ts_->model->isEditable() && column.writable() && !deleted;
        bool first = true;
        for (int row : rows) {
            const QModelIndex index = ts_->model->index(row, c);
            if (!index.data(Qt::DisplayRole).isValid()) {  // the page is still loading
                inspector_->showEmpty(QStringLiteral("hourglass"), tr("Loading…"));
                return;
            }
            const bool unset = index.data(TableGridModel::DefaultRole).toBool();
            const QString value = index.data(TableGridModel::NullRole).toBool() || unset ? QString()
                                                                                         : index.data(Qt::EditRole).toString();
            if (first) {
                field.value = value;
                field.unset = unset;
                if (unset) field.placeholder = index.data(TableGridModel::PlaceholderRole).toString();
                first = false;
            } else if (value != field.value || value.isNull() != field.value.isNull() || unset != field.unset) {
                field.mixed = true;
            }
        }
        if (column.primaryKey && rows.size() == 1) key.append(field.value.isNull() ? QStringLiteral("NULL") : field.value);
        if (hidden) continue;
        field.textual = gridclipboard::takesEmptyText(column);
        if (column.boolean) field.value = booleanWord(field.value);
        field.boolean = column.boolean;
        fields.append(field);
        fieldColumns.append(c);
    }
    detailRows_ = rows;
    detailFields_ = fieldColumns;
    QString title;
    if (rows.size() > 1) title = tr("%1 Rows").arg(rows.size());
    else if (ts_->model->data(ts_->model->index(rows.first(), 0), TableGridModel::EditStateRole).toInt() == TableGridModel::InsertedRow)
        title = tr("New Row");
    else if (!key.isEmpty()) title = tr("Row %1").arg(key.join(QStringLiteral(", ")));
    else title = tr("Row %1").arg(QLocale().toString(rows.first() + 1));
    inspector_->setDetail(title, fields);
}

// A result's picked rows in the row detail: its table's columns edit, computed ones don't.
void Workspace::inspectResultRows(QTableView* view, ResultModel* result) {
    QList<int> rows = gridclipboard::selectedRows(view);
    if (rows.isEmpty() && view->currentIndex().isValid()) rows.append(view->currentIndex().row());
    if (rows.isEmpty()) {
        inspector_->showEmpty(QStringLiteral("rows-3"), tr("Select a row to see its details"));
        return;
    }
    if (inspector_->showsDetail() && inspector_->detail()->isEditing() && rows != detailRows_ && detailResult_ == result) return;
    bool deleted = false;
    for (int row : rows) deleted = deleted || result->isDeleted(row);
    QList<RowDetail::Field> fields;
    for (int c = 0; c < result->columnCount(); ++c) {
        const rowan::ColumnInfo& column = result->columns()[c];
        RowDetail::Field field;
        field.name = column.name;
        field.type = column.typeName;
        field.nullable = !column.notNull;
        field.temporal = column.timestamp || column.typeName.startsWith(QLatin1String("date")) ||
                         column.typeName.startsWith(QLatin1String("time"));
        field.json = column.json;
        field.bytea = column.typeName == u"bytea";
        field.editable = result->isColumnEditable(c) && !deleted;
        bool first = true;
        for (int row : rows) {
            const QModelIndex index = result->index(row, c);
            // A new row's unset cell says what it will get, as in the grid.
            const bool unset = index.data(TableGridModel::DefaultRole).toBool();
            const QString value = index.data(TableGridModel::NullRole).toBool() || unset ? QString() : index.data(Qt::EditRole).toString();
            if (first) {
                field.value = value;
                field.unset = unset;
                if (unset) field.placeholder = index.data(TableGridModel::PlaceholderRole).toString();
                first = false;
            } else if (value != field.value || value.isNull() != field.value.isNull() || unset != field.unset) {
                field.mixed = true;
            }
        }
        field.textual = gridclipboard::takesEmptyText(column);
        if (column.boolean) field.value = booleanWord(field.value);
        field.boolean = column.boolean;
        fields.append(field);
    }
    detailRows_ = rows;
    detailFields_.clear();
    detailResult_ = result;
    inspector_->setDetail(rows.size() > 1 ? tr("%1 Rows").arg(rows.size()) : tr("Row %1").arg(QLocale().toString(rows.first() + 1)),
                          fields);
}

// The cell, larger: JSON as text or a tree, bytes as an image or hex.
void Workspace::quickLook(const QModelIndex& index) {
    if (!index.isValid() || index.model() != ts_->model || !index.data(Qt::DisplayRole).isValid()) return;
    const rowan::ColumnInfo& column = ts_->model->columns()[index.column()];
    QuickLookContent::Cell cell;
    cell.column = column.name;
    cell.type = column.typeName;
    cell.value = index.data(TableGridModel::NullRole).toBool() || index.data(TableGridModel::DefaultRole).toBool()
                     ? QString()
                     : index.data(Qt::EditRole).toString();
    cell.editable = ts_->model->isEditable() && column.writable() && !ts_->model->isDeleted(index.row());
    cell.json = column.json;
    cell.bytea = column.typeName == u"bytea";
    quickLookCell_ = index;
    quickLookResult_ = nullptr;
    const QRect rect = ts_->grid->visualRect(index);
    quickLook_->open(cell, QRect(ts_->grid->viewport()->mapTo(host_, rect.topLeft()), rect.size()));
}

// Quick Look on a query result's cell, as on a table's: saving stages the edit in the
// result, as typing in it would.
void Workspace::quickLookResult(QTableView* table, const QModelIndex& index) {
    auto* model = qobject_cast<ResultModel*>(const_cast<QAbstractItemModel*>(index.model()));
    if (!table || !model || !index.isValid() || index.column() >= model->columns().size()) return;
    const rowan::ColumnInfo& column = model->columns()[index.column()];
    QuickLookContent::Cell cell;
    cell.column = column.name;
    cell.type = column.typeName;
    cell.value = index.data(TableGridModel::NullRole).toBool() ? QString() : index.data(Qt::EditRole).toString();
    cell.editable = (model->flags(index) & Qt::ItemIsEditable) && !model->isDeleted(index.row());
    cell.json = column.json;
    cell.bytea = column.typeName == u"bytea";
    quickLookCell_ = index;
    quickLookResult_ = model;
    const QRect rect = table->visualRect(index);
    quickLook_->open(cell, QRect(table->viewport()->mapTo(host_, rect.topLeft()), rect.size()));
}

// A field edited in the row detail: every picked row gets it, as one undo step.
// The picked columns' name, type, nullable, default and comment, from the draft. A part
// they differ in shows as mixed; an edit goes to every one of them.
void Workspace::inspectColumns() {
    ColumnsModel* model = ts_->structure->columnsModel();
    const QList<int> rows = ts_->structure->selectedColumnRows();
    if (rows.isEmpty()) {
        inspectStructure();
        return;
    }
    detailResult_ = nullptr;
    detailRows_.clear();
    detailColumns_ = rows;
    const int parts[] = {ColumnsModel::Name, ColumnsModel::Type, ColumnsModel::Nullable, ColumnsModel::Default, ColumnsModel::Comment};
    QList<RowDetail::Field> fields;
    for (int part : parts) {
        RowDetail::Field field;
        field.name = model->headerData(part, Qt::Horizontal, Qt::DisplayRole).toString();
        field.type = part == ColumnsModel::Nullable ? QStringLiteral("boolean") : QStringLiteral("text");
        field.value = model->index(rows.first(), part).data(Qt::EditRole).toString();
        for (int row : rows)
            if (model->index(row, part).data(Qt::EditRole).toString() != field.value) field.mixed = true;
        if (field.value.isNull()) field.value = QStringLiteral("");  // empty, not NULL: a column's part is text
        field.editable = (model->flags(model->index(rows.first(), part)) & Qt::ItemIsEditable) && (part != ColumnsModel::Name || rows.size() == 1);
        field.nullable = false;
        fields.append(field);
    }
    inspector_->setDetail(rows.size() > 1 ? tr("%1 Columns").arg(rows.size()) : tr("Column %1").arg(model->index(rows.first(), ColumnsModel::Name).data().toString()),
                          fields);
}

void Workspace::onDetailEdited(int column, const QString& value) {
    if (!detailColumns_.isEmpty()) {  // the column form: the part, for every picked column
        static const int parts[] = {ColumnsModel::Name, ColumnsModel::Type, ColumnsModel::Nullable, ColumnsModel::Default, ColumnsModel::Comment};
        ColumnsModel* model = ts_->structure->columnsModel();
        if (column < 0 || column >= int(std::size(parts))) return;
        for (int row : std::as_const(detailColumns_))
            if (row < model->rowCount()) model->setData(model->index(row, parts[column]), value, Qt::EditRole);
        inspectTimer_->start();
        return;
    }
    if (detailResult_) {
        // The detail shows true and false; the result keeps Postgres's t and f.
        const bool boolean = detailResult_->columns().value(column).boolean;
        QList<std::pair<QModelIndex, QString>> values;
        for (int row : std::as_const(detailRows_))
            if (row < detailResult_->rowCount() && !detailResult_->isDeleted(row))
                values.append({detailResult_->index(row, column), boolean ? booleanLetter(value) : value});
        detailResult_->setValues(values);
        inspectTimer_->start();
        return;
    }
    column = detailFields_.value(column, -1);  // fields skip hidden columns
    if (!ts_->model->isEditable() || column < 0 || column >= ts_->model->columnCount()) return;
    QList<std::pair<QModelIndex, QString>> values;
    for (int row : std::as_const(detailRows_))
        if (row < ts_->model->rowCount() && !ts_->model->isDeleted(row)) values.append({ts_->model->index(row, column), value});
    ts_->model->setExact(values);
    inspectTimer_->start();
}

// The Filters button lights up while a filter is on, so a closed bar isn't forgotten.
void Workspace::updateFilterButton() {
    uikit::IconButton* button = ts_->tableBar->filters();
    button->setCheckable(true);
    button->setChecked(!ts_->model->filter().isEmpty());
    button->setToolTip(ts_->model->filter().isEmpty() ? tr("Filters (Ctrl+F)") : tr("Filters (Ctrl+F): some rows are hidden"));
}

QString Workspace::filtersKey() const { return QStringLiteral("filters/") + widthsKey().section(u'/', 1); }

void Workspace::saveFilters() {
    if (ts_->openTable.name.isEmpty()) return;
    const rowan::TableFilter shown = ts_->filterBar->filter();
    const QJsonObject state{{"rows", shown.toJson()},
                            {"applied", ts_->filterBar->applied().toJson()},
                            {"matchAll", shown.matchAll},
                            {"shown", ts_->filterRow->isVisible()}};
    QSettings().setValue(filtersKey(), QJsonDocument(state).toJson(QJsonDocument::Compact));
}

// The query the filters make, in a SQL editor to read or change.
// SQL: a popover with the query this filter makes and the one all
// the checked filters make, each to copy, and Open in SQL Editor for the second.
void Workspace::showFilterSql() {
    if (ts_->openTable.name.isEmpty()) return;
    rowan::PageRequest request = ts_->model->exportRequest();
    request.limit = ts_->model->pageSize();
    rowan::PageRequest one = request;
    one.where = {};
    one.where.conditions.append(ts_->filterBar->focusedCondition());
    one.where.conditions.first().enabled = true;
    request.where = ts_->filterBar->filter();
    request.where.conditions.erase(std::remove_if(request.where.conditions.begin(), request.where.conditions.end(),
                                                  [](const rowan::FilterCondition& c) { return !c.enabled; }),
                                   request.where.conditions.end());
    const QString current = session_->pageSql(one);
    const QString all = session_->pageSql(request);
    if (all.isEmpty()) return;
    auto* anchor = ts_->filterBar->findChild<QPushButton*>(QStringLiteral("FilterSql"));
    QWidget* at = anchor ? static_cast<QWidget*>(anchor) : static_cast<QWidget*>(this);
    auto* menu = new QMenu(at);
    menu->setObjectName(QStringLiteral("FilterSqlPopover"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto* body = new QWidget(menu);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s8);
    layout->setSpacing(metric::s4);
    const auto section = [&](const QString& title, const QString& sql, const char* name) {
        auto* heading = new QLabel(title, body);
        heading->setProperty("role", "secondary");
        heading->setFont(uikit::font(uikit::FontRole::SectionLabel));
        auto* text = new QLabel(sql + u';', body);
        text->setObjectName(QString::fromLatin1(name));
        text->setFont(uikit::font(uikit::FontRole::Code));
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        text->setWordWrap(true);
        text->setMaximumWidth(kFilterSqlWidth);
        layout->addWidget(heading);
        layout->addWidget(text);
    };
    section(tr("CURRENT FILTER"), current, "FilterSqlCurrent");
    section(tr("ALL CHECKED FILTERS"), all, "FilterSqlAll");
    auto* shown = new QWidgetAction(menu);
    shown->setDefaultWidget(body);
    menu->addAction(shown);
    menu->addSeparator();
    menu->addAction(tr("Copy Current Filter"), this, [current] { QGuiApplication::clipboard()->setText(current + u';'); });
    menu->addAction(tr("Copy All Checked Filters"), this, [all] { QGuiApplication::clipboard()->setText(all + u';'); });
    menu->addAction(tr("Open in SQL Editor"), this, [this, all] { ts_->view->newTab(all + QLatin1Char(';')); });
    menu->popup(at->mapToGlobal(QPoint(0, -menu->sizeHint().height())));
}

void Workspace::showOverview(const QString& schema) {
    if (ts_->saveWidthsTimer->isActive()) saveWidths();
    ts_->model->abandon();
    ts_->model->clear();  // staged edits stay staged; they belong to the connection
    ts_->currentTable.clear();
    ts_->openTable = {};
    overviewSchema_ = schema;
    ts_->estimatedRows = -1;
    ts_->mode = ModeData;
    ts_->filterRow->hide();
    if (!schema.isEmpty() && schema != itemsSchema_) {
        itemsSchema_ = schema;
        QStringList names;
        for (const SchemaInfo& s : std::as_const(schemas_)) names.append(s.name);
        sidebarPanel_->setSchemas(names, itemsSchema_);
        fillItems();
    }
    sidebarPanel_->view(WorkspaceSidebar::Items)->setCurrentIndex({});
    ts_->message->setIcon(QStringLiteral("table-2"));
    ts_->message->setText(schema.isEmpty() ? tr("Choose a table from the sidebar, or press Ctrl+E for a SQL editor")
                                       : tr("Choose a table in %1").arg(schema));
    ts_->emptyGrid->hide();
    ts_->tableBar->hide();
    ts_->stack->setCurrentWidget(ts_->message);
    updatePill();
    updateExportButton();
    inspectTimer_->start();
}

// A run anywhere in the workspace shows in the pill with how long it's been going;
// the focused pane's editor is the one it times when several run.
void Workspace::updateQueryStatus() {
    QueryTab* focused = activeView()->currentTab();
    QueryTab* running = focused && focused->isRunning() ? focused : nullptr;
    for (QueryView* view : allViews())
        for (QueryTab* tab : view->queryTabs())
            if (!running && tab->isRunning()) running = tab;
    if (running != timedRun_) {
        // A run that ended isn't active any more: the Process List, if it's up, says so.
        if (timedRun_ && !timedRun_->isRunning() && processList_ && processList_->isOpen()) processList_->refresh();
        timedRun_ = running;
        runClock_.start();
    }
    if (running) runTicker_->start();
    else runTicker_->stop();
    // Under a note the text waits its turn, but the spinner follows the run.
    if (notingNow() && (running || runShown_)) pill_->setBusy(running || isExporting());
    if (!notingNow() && !lost_ && (running || runShown_)) {
        pill_->setBusy(running || isExporting());
        constexpr qint64 kShowAfterMs = 1000;
        const qint64 ms = runClock_.elapsed();
        const QString text = ms < kShowAfterMs ? tr("Running…") : tr("Running… %1 s").arg(ms / kShowAfterMs);
        pill_->setState(running ? text : tr("Connected"), running ? StatusPill::State::Idle : StatusPill::State::Good);
        runShown_ = running != nullptr;
    }
    if (ts_->mode != ModeQuery) return;
    updatePill();
    updateExportButton();
}

// The bar's row count, for the table the tab shows, on Data or Structure.
void Workspace::updateCountButton() {
    QPushButton* count = ts_->tableBar->count();
    // While another tab's table is still the loaded one, its count isn't this tab's.
    const bool loaded = ts_->pageTables.value(ts_->view->currentPage()) == ts_->openTable;
    const qint64 exact = loaded ? counts_.value(countKey(), -1) : -1;
    const bool filtered = !ts_->model->filter().isEmpty();
    if (ts_->counting) {
        count->setText(tr("Counting… (click to stop)"));
    } else if (exact >= 0) {
        count->setText(exact == 1 ? tr("1 row") : tr("%1 rows").arg(QLocale().toString(exact)));
    } else if (!filtered && ts_->estimatedRows >= 0) {
        count->setText(counted(ts_->estimatedRows, tr("~1 row"), tr("~%1 rows")));
    } else {
        count->setText(tr("Count rows"));
    }
    count->setToolTip(exact >= 0 || ts_->counting ? QString() : tr("Count every row exactly. It reads the whole table."));
    count->setVisible(!ts_->openTable.name.isEmpty());
}

void Workspace::updateStatus(int elapsedMs) {
    updateCountButton();
    if (ts_->stack->currentWidget() != ts_->gridPage) return;
    QStringList parts;
    // Where the grid starts, when it doesn't start at the top.
    if (ts_->model->startOffset() > 0)
        parts.append(tr("from row %1").arg(QLocale().toString(ts_->model->startOffset() + 1)));
    const int columns = ts_->model->columnCount();
    parts.append(columns == 1 ? tr("1 column") : tr("%1 columns").arg(columns));
    parts.append(durationText(elapsedMs));
    ts_->statusTail = parts.join(QStringLiteral(" · "));
    updateRowRange();
    if (!isExporting() && pill_->state() != StatusPill::State::Good && session_ && !server_.version.isEmpty() &&
        pill_->stateText() != tr("Committing…") && !notingNow() && !lost_)
        pill_->setState(tr("Connected"), StatusPill::State::Good);
}

// The scrollbar covers the rows fetched so far, not a 5 M row table, so the bar says
// which rows are in view, counted from the table's first (Offset included). New rows
// staged on top aren't the table's and don't count.
void Workspace::updateRowRange() {
    // Structure's bar says other things; a load behind it mustn't write the grid's over them.
    if (!ts_->tableBar || ts_->stack->currentWidget() != ts_->gridPage) return;
    QString range;
    const int head = ts_->model->headRowCount();
    const int loaded = ts_->model->loadedRowCount();
    if (loaded > 0 && ts_->stack->currentWidget() == ts_->gridPage) {
        const int top = qMax(head, ts_->grid->rowAt(0));
        int bottom = ts_->grid->rowAt(ts_->grid->viewport()->height() - 1);
        if (bottom < 0) bottom = ts_->model->rowCount() - 1;
        if (bottom >= head) {
            const qint64 first = ts_->model->startOffset() + (top - head) + 1;
            const qint64 last = ts_->model->startOffset() + (bottom - head) + 1;
            range = tr("rows %1–%2").arg(QLocale().toString(first), QLocale().toString(last));
        }
    }
    QStringList parts;
    if (!ts_->statusTail.isEmpty()) parts.append(ts_->statusTail);
    if (!range.isEmpty()) parts.append(range);  // last, beside the row count
    ts_->tableBar->info()->setText(parts.join(QStringLiteral(" · ")));
}

uikit::Spinner* Workspace::exportSpinner() const {
    return ts_->mode == ModeQuery ? querySpinner_ : ts_->tableBar->spinner();
}

// Quiet until needed: only where there's something to export.
void Workspace::updateExportButton() {
    const bool queryCan = query_->currentTab() && query_->currentTab()->canExport();
    const bool tableCan = !ts_->currentTable.isEmpty() && !ts_->openTable.name.isEmpty();
    queryExport_->setVisible(queryCan || (isExporting() && exportingTab_));
    ts_->tableBar->exportButton()->setVisible(tableCan || (isExporting() && exportSession_));
}

// Everything a user can reach in a few keystrokes: tables, actions, saved and recent queries.
// Open Anything's list: features, databases, schemas, tables, functions and saved queries.
QList<CommandPalette::Item> Workspace::paletteItems() {
    QList<CommandPalette::Item> items;
    // Features under the names Open Anything gives them.
    static const QHash<QString, const char*> named{{QStringLiteral("tools.diagram"), QT_TR_NOOP("Diagram")},
                                                   {QStringLiteral("tools.metrics"), QT_TR_NOOP("Metrics Board")},
                                                   {QStringLiteral("conn.openDatabase"), QT_TR_NOOP("Open Database")},
                                                   {QStringLiteral("conn.openConnection"), QT_TR_NOOP("Open Connection")},
                                                   {QStringLiteral("tools.users"), QT_TR_NOOP("Database User Management")},
                                                   {QStringLiteral("nav.workspaces"), QT_TR_NOOP("Workspace Overview")}};
    for (QAction* action : std::as_const(paletteActions_)) {
        const QString id = action->property("actionId").toString();
        QString shortcut = uikit::keyText(action->shortcut());
        // Cancel Running Queries shares Ctrl+. with the process list, which it opens.
        if (id == u"tools.cancelQueries" && shortcut.isEmpty())
            shortcut = uikit::keyText(QKeySequence(Qt::CTRL | Qt::Key_Period));
        items.append({QStringLiteral("zap"), named.contains(id) ? tr(named.value(id)) : actionTitle(action), {}, shortcut,
                      [action] { action->trigger(); }, 1});
    }
    for (const QString& name : std::as_const(databases_)) {
        if (name == params_.profile.database) continue;
        items.append({QStringLiteral("database"), name, tr("Database"), {},
                      [this, name] { switchDatabase(name); }, 1});
    }
    for (const SchemaInfo& schema : std::as_const(schemas_)) {
        items.append({QStringLiteral("folder"), schema.name, tr("Schema"), {},
                      [this, name = schema.name] { showOverview(name); }, 1});
    }
    for (auto it = tableKinds_.begin(); it != tableKinds_.end(); ++it) {
        const QString schema = it.key().section(QLatin1Char('.'), 0, 0);
        const QString name = it.key().section(QLatin1Char('.'), 1);
        items.append({tableIcon(it.value()), name, schema, {},
                      [this, schema, name] { openTable({schema, name}); }, 0,
                      [this, schema, name] { openTable({schema, name}, OpenHow::NewTab); }});
    }
    // Functions and procedures, from the schema cache.
    if (catalog_) {
        for (const auto* list : {&catalog_->functions, &catalog_->triggerFunctions, &catalog_->procedures}) {
            const bool procedure = list == &catalog_->procedures;
            for (const rowan::CatalogFunction& f : *list) {
                // The server's own (pg_catalog, information_schema) would crowd out the app's features.
                if (f.schema.startsWith(QLatin1String("pg_")) || f.schema == u"information_schema") continue;
                items.append({procedure ? QStringLiteral("square-terminal") : QStringLiteral("square-function"), QStringLiteral("%1(%2)").arg(f.name, f.arguments), f.schema, {},
                              [this, f] { editSource({f.schema, f.name}, rowan::SourceKind::Function, argumentTypes(f.arguments)); },
                              procedure ? 1 : 0});
            }
        }
    }
    for (const rowan::SavedQuery& saved : std::as_const(saved_)) {
        items.append({QStringLiteral("star"), saved.name, saved.folder.isEmpty() ? tr("Saved query") : saved.folder, {},
                      [this, path = saved.path] {
                          if (saved_.contains(path)) query_->openSaved(saved_[path]);
                      }, 2});
    }
    return items;
}

// The tables and databases come from the server; until they're in, Enter waits for them.
bool Workspace::paletteLoading() const { return server_.version.isEmpty() || schemas_.isEmpty() || databases_.isEmpty(); }

// More arrived while Open Anything is up: its list catches up, what's typed kept.
void Workspace::refreshPalette() {
    if (!palette_ || !palette_->isOpen()) return;
    palette_->replaceItems(paletteItems());
    palette_->setLoading(paletteLoading());
}

void Workspace::openPalette() {
    if (palette_->isOpen()) {
        palette_->close();
        return;
    }
    if (palette_->takeClosedByPress()) return;  // that click was on its button: closed
    palette_->open(paletteItems());
    palette_->setLoading(paletteLoading());
    rowan::LocalStore::instance().searchHistory(query_->connectionId(), {}, kPaletteHistory, palette_,
        [this](const QList<rowan::HistoryEntry>& entries) {
        QList<CommandPalette::Item> recent;
        QSet<QString> seen;
        for (const rowan::HistoryEntry& entry : entries) {
            const QString line = entry.sql.simplified();
            if (!entry.error.isEmpty() || seen.contains(line)) continue;
            seen.insert(line);
            recent.append({QStringLiteral("history"), line,
                           datetext::shortDateTime(QDateTime::fromMSecsSinceEpoch(entry.ranAt)), {},
                           [this, sql = entry.sql] { query_->newTab(sql); }, 3});
        }
        palette_->addItems(recent);
    });
}
