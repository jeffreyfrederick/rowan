#include "QueryView.h"

#include <QAction>
#include <QApplication>
#include <QResizeEvent>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QFileDialog>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QTextCursor>
#include <QActionGroup>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMetaMethod>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QSet>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include "MenuChip.h"
#include "ProfileStore.h"
#include "QueryLibrary.h"
#include "QueryTab.h"
#include "SqlScript.h"
#include "SqlEditor.h"
#include "VimMode.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

using rowan::Session;
using rowan::TabRecord;
using uikit::IconButton;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kStripHeight = metric::barHeight;
constexpr int kControlsHeight = metric::barHeight;
constexpr int kTabCloseSize = metric::s16 + metric::s4;
constexpr int kTabCloseGlyph = 12;
constexpr int kAutosaveMs = 500;
constexpr int kMaxTitleWidth = 180;
constexpr int kRenameExtraWidth = metric::s24;
constexpr int kDropMarkWidth = 2;  // the accent line where a dragged tab lands
constexpr qreal kSplitMarkAlpha = 0.16;   // the half a tab dropped on an edge would take
constexpr qreal kSplitEdge = 0.25;        // how near the right or bottom a drop splits
const QString kEditedDot = QStringLiteral("• ");
const char* const kPageKey = "pageKey";
// A tab on its way from one pane to another. Drags stay in the app, so the tab itself
// is kept here; the mime type only says what kind of drag it is.
const char* const kTabMime = "application/x-rowan-tab";
struct TabDrag {
    QPointer<QueryView> from;
    QPointer<QObject> tab;
};
TabDrag& tabDrag() {
    static TabDrag drag;
    return drag;
}

// The accent line a dragged tab will land at.
class DropMark : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), uikit::color(Token::Accent));
    }
};

// Where a dragged tab would make a pane of its own: the half it would take, tinted.
class SplitMark : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        QColor tint = uikit::color(Token::Accent);
        tint.setAlphaF(kSplitMarkAlpha);
        p.fillRect(rect(), tint);
        p.fillRect(rect().adjusted(0, 0, 0, -(height() - metric::hairline)), uikit::color(Token::Accent));
    }
};
const char* const kTabIcon = "tabIcon";
const char* const kShownTitle = "shownTitle";  // the title the strip shows, to tell when it changes
const QString kEditorIcon = QStringLiteral("file-code");

// A linked tab's file as Rowan last read or wrote it. Kept on the tab, so it goes
// along when the tab moves to another pane.
using Stamp = rowan::QueryLibrary::FileStamp;
const char* const kFileRead = "fileRead";          // its text was read: only then does it autosave
const char* const kFileLoading = "fileLoading";    // a read is on its way
const char* const kFileHeld = "fileHeld";          // changed on disk: no autosave until the user picks
const char* const kFileBase = "fileBase";          // the tab's text when its read was asked for
const char* const kFileSize = "fileSize";
const char* const kFileModified = "fileModified";
// For a file whose state isn't known: matches nothing but Rowan's own last write.
const Stamp kUnknownStamp{0, -1};

Stamp stampOn(const QObject* tab) {
    const QVariant size = tab->property(kFileSize);
    return size.isValid() ? Stamp{size.toLongLong(), tab->property(kFileModified).toLongLong()} : kUnknownStamp;
}

void setStamp(QObject* tab, const Stamp& stamp) {
    const Stamp known = stamp.isNull() ? kUnknownStamp : stamp;  // never one that writes regardless
    tab->setProperty(kFileSize, known.size);
    tab->setProperty(kFileModified, known.modified);
}

bool flag(const QObject* tab, const char* name) { return tab->property(name).toBool(); }

// The row of tabs, with a hairline under it.
class TabStrip : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), uikit::color(Token::BgWindow));
        p.fillRect(0, height() - metric::hairline, width(), metric::hairline, uikit::color(Token::Separator));
    }
};

}  // namespace

QueryView::QueryView(Session::DriverFactory factory, rowan::ConnectParams params, rowan::LocalStore* store,
                     QWidget* parent, bool keepOneTab, int pane)
    : QWidget(parent),
      factory_(std::move(factory)),
      params_(std::move(params)),
      store_(store),
      strip_(new TabStrip(this)),
      stripLayout_(new QHBoxLayout(strip_)),
      tabs_(new QTabBar(strip_)),
      controls_(new QWidget(this)),
      stack_(new QStackedWidget(this)),
      runButton_(new IconButton(QStringLiteral("play"), tr("Run Current Query (Ctrl+Enter)"), this)),
      runMenuButton_(new IconButton(QStringLiteral("chevron-down"), tr("Run Options"), this)),
      rowLimit_(new MenuChip(this)),
      vimStatus_(new QLabel(this)),
      runSettings_(new IconButton(QStringLiteral("settings"), tr("SQL Editor Settings"), this)),
      beautify_(new IconButton(QStringLiteral("wand-sparkles"), tr("Beautify (Ctrl+I)"), this)),
      stopButton_(new IconButton(QStringLiteral("square"), tr("Cancel (Ctrl+.)"), this)),
      saveButton_(new IconButton(QStringLiteral("star"), tr("Add to Queries"), this)),
      historyButton_(new IconButton(QStringLiteral("history"), tr("History (Ctrl+Shift+H)"), this)),
      status_(new QLabel(this)),
      autosave_(new QTimer(this)),
      keepOneTab_(keepOneTab),
      pane_(pane) {
    tabs_->setObjectName(QStringLiteral("QueryTabs"));
    tabs_->setDrawBase(false);
    tabs_->setExpanding(false);
    tabs_->setMovable(true);
    tabs_->setElideMode(Qt::ElideNone);  // titles are shortened in the middle by hand
    tabs_->setContextMenuPolicy(Qt::CustomContextMenu);
    tabs_->setIconSize(QSize(metric::icon, metric::icon));
    tabs_->installEventFilter(this);
    acceptTabDrops(tabs_);

    addButton_ = new IconButton(QStringLiteral("plus"), tr("New Tab (Ctrl+T)"), strip_);
    addButton_->setObjectName(QStringLiteral("NewTabButton"));
    strip_->setObjectName(QStringLiteral("TabStrip"));
    strip_->setFixedHeight(kStripHeight);
    stripLayout_->setContentsMargins(metric::s8, metric::s4, metric::s8, metric::s4);
    stripLayout_->setSpacing(metric::s4);
    stripLayout_->addWidget(tabs_);
    stripLayout_->addWidget(addButton_);
    stripLayout_->addStretch();
    updateStrip();  // none yet: the empty bar stays out of the way
    acceptTabDrops(strip_);

    // The editor's own bar, at the bottom like a table's.
    stopButton_->hide();
    status_->setProperty("role", "secondary");
    status_->setObjectName(QStringLiteral("QueryStatus"));
    // Gives way when the pane is narrow: ends in "…", the whole text on hover.
    status_->setMinimumWidth(0);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    status_->installEventFilter(this);
    toolbar_ = new QHBoxLayout(controls_);
    toolbar_->setContentsMargins(metric::s8, 0, metric::s12, 0);
    toolbar_->setSpacing(metric::s4);
    runButton_->setObjectName(QStringLiteral("RunButton"));
    runMenuButton_->setObjectName(QStringLiteral("RunMenu"));
    runMenuButton_->setCompact(metric::s16 + metric::s4, metric::iconSmall);
    rowLimit_->setObjectName(QStringLiteral("RowLimit"));
    rowLimit_->setAccessibleName(tr("Row limit"));
    runSettings_->setObjectName(QStringLiteral("ResultsSettings"));
    // Menus with no key of their own; what's in them has keys.
    runMenuButton_->setProperty("noShortcut", true);
    runSettings_->setProperty("noShortcut", true);
    toolbar_->addWidget(runButton_);
    toolbar_->addWidget(runMenuButton_);
    toolbar_->addWidget(stopButton_);
    beautify_->setObjectName(QStringLiteral("BeautifyButton"));
    toolbar_->addWidget(beautify_);
    toolbar_->addWidget(rowLimit_);
    toolbar_->addWidget(runSettings_);
    toolbar_->addWidget(new uikit::ToolSeparator(controls_));
    toolbar_->addWidget(saveButton_);
    toolbar_->addWidget(historyButton_);
    toolbar_->addStretch(1);
    vimStatus_->setObjectName(QStringLiteral("VimStatus"));
    vimStatus_->setFont(uikit::font(uikit::FontRole::Data));
    vimStatus_->setProperty("role", "secondary");
    vimStatus_->hide();
    toolbar_->addWidget(vimStatus_);
    toolbar_->addSpacing(metric::s12);
    toolbar_->addWidget(status_, 3);
    controls_->setObjectName(QStringLiteral("QueryControls"));
    controls_->setFixedHeight(kControlsHeight);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(strip_);
    layout->addWidget(stack_, 1);
    layout->addWidget(controls_);

    autosave_->setSingleShot(true);
    autosave_->setInterval(kAutosaveMs);
    connect(autosave_, &QTimer::timeout, this, &QueryView::autosaveNow);

    connect(addButton_, &IconButton::clicked, this, [this] { newTab(); });
    connect(tabs_, &QTabBar::currentChanged, this, &QueryView::onCurrentChanged);
    connect(tabs_, &QTabBar::tabMoved, autosave_, qOverload<>(&QTimer::start));
    connect(tabs_, &QTabBar::tabBarDoubleClicked, this, &QueryView::beginRename);
    connect(tabs_, &QWidget::customContextMenuRequested, this, &QueryView::showTabMenu);
    connect(this, &QueryView::statusChanged, this, [this] { fitStatus(); });
    connect(runButton_, &IconButton::clicked, this, &QueryView::runDefault);
    connect(runMenuButton_, &IconButton::clicked, this, &QueryView::showRunMenu);
    connect(rowLimit_, &QAbstractButton::clicked, this, [this] { showRowLimitMenu(); });
    connect(runSettings_, &IconButton::clicked, this, &QueryView::showRunSettings);
    connect(beautify_, &IconButton::clicked, this, [this] {
        if (QueryTab* tab = currentTab()) tab->editor()->formatSql();
    });
    connect(&EditorOptions::instance(), &EditorOptions::changed, this, [this] {
        updateRunButton();
        updateRowLimit();
    });
    updateRunButton();
    updateRowLimit();
    // Cancel opens the process list, the tab's own query picked; on its own, it stops it.
    connect(stopButton_, &IconButton::clicked, this, [this] {
        QueryTab* tab = currentTab();
        if (!tab) return;
        if (isSignalConnected(QMetaMethod::fromSignal(&QueryView::cancelRequested))) emit cancelRequested(tab);
        else tab->stop();
    });
    saveButton_->setProperty("noShortcut", true);  // no default key; the Keymap can give it one
    connect(saveButton_, &IconButton::clicked, this, [this] { addToQueries(false); });
    connect(historyButton_, &IconButton::clicked, this, &QueryView::historyRequested);
    // Icons are drawn in the theme's colors.
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, [this] {
        for (int i = 0; i < tabs_->count(); ++i) refreshLabel(i);
    });

    // Linked tabs follow their files: moved or renamed, deleted, or changed outside.
    rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
    connect(&library, &rowan::QueryLibrary::autosaveChanged, this, &QueryView::refreshAutosaves);
    connect(&library, &rowan::QueryLibrary::moved, this, [this](const QString& from, const QString& to) {
        for (QueryTab* tab : queryTabs()) {
            const QString file = tab->record().file;
            QString now;
            if (file.compare(from, Qt::CaseInsensitive) == 0) now = to;
            else if (file.startsWith(from + u'/', Qt::CaseInsensitive)) now = to + file.mid(from.size());
            if (now.isEmpty()) continue;
            tab->record().file = now;
            tab->record().title = QFileInfo(now).completeBaseName();
            refreshLabel(indexOf(tab));
        }
        autosave_->start();
    });
    connect(&library, &rowan::QueryLibrary::removed, this, [this](const QString& path) {
        for (QueryTab* tab : queryTabs()) {
            const QString file = tab->record().file;
            if (file.compare(path, Qt::CaseInsensitive) != 0 && !file.startsWith(path + u'/', Qt::CaseInsensitive)) continue;
            tab->linkTo({}, {});  // scratch now, with its text
            tab->setAutosaves(false);
            refreshLabel(indexOf(tab));
        }
        autosave_->start();
    });
    connect(&library, &rowan::QueryLibrary::migrated, this, [this](const QHash<qint64, QString>& paths) {
        for (QueryTab* tab : queryTabs()) {
            if (!tab->record().savedQueryId || !paths.contains(tab->record().savedQueryId)) continue;
            tab->record().file = paths.value(tab->record().savedQueryId);
            adoptSavedSql(tab);
        }
    });
    connect(&library, &rowan::QueryLibrary::changed, this, &QueryView::reloadLinked);

    // Tabs from before they were kept per database go to one database: the one last in front.
    QString home = QSettings().value(tabsHomeSetting(connectionId())).toString();
    if (home.isEmpty()) {
        for (const rowan::ConnectionProfile& p : rowan::ProfileStore().load())
            if (p.id == params_.profile.id) home = p.database;
        if (!home.isEmpty()) QSettings().setValue(tabsHomeSetting(connectionId()), home);
    }
    const QString adoptFrom = home == params_.profile.database ? connectionId() : QString();
    store_->loadTabs(tabsKey(), this, [this](const QList<TabRecord>& records) {
        for (const TabRecord& record : records) addTab(record, false);
        if (records.isEmpty() && tabCount() == 0 && keepOneTab_) newTab();
        else if (!records.isEmpty() && currentPage().isEmpty()) tabs_->setCurrentIndex(indexOf(queryTabs().value(0)));
        for (QueryTab* tab : queryTabs())
            if (!tab->record().file.isEmpty()) adoptSavedSql(tab);
        restored_ = true;
        emit restored();
    }, pane_, adoptFrom);
}

QString QueryView::connectionId() const {
    return params_.profile.id.isEmpty() ? params_.profile.name : params_.profile.id;
}

QString QueryView::tabsKey() const { return connectionId() + u'/' + params_.profile.database; }

QString QueryView::tabsHomeSetting(const QString& connection) { return QStringLiteral("tabs/home/") + connection; }

QWidget* QueryView::takeTabStrip() {
    if (!stripTaken_) {
        layout()->removeWidget(strip_);
        strip_->setParent(nullptr);
        stripTaken_ = true;
    }
    return strip_;
}

void QueryView::setStripReserve(int width) {
    stripLayout_->setContentsMargins(metric::s8, metric::s4, metric::s8 + width, metric::s4);
}

void QueryView::addControl(QWidget* widget) {
    widget->setParent(controls_);
    toolbar_->insertWidget(toolbar_->indexOf(historyButton_) + 1, widget);
}

void QueryView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), uikit::color(Token::BgWindow));
    p.fillRect(0, controls_->y(), width(), metric::hairline, uikit::color(Token::Separator));
}

// Tabs restored while this view was hidden never reached the strip's layout,
// which leaves the bar collapsed to zero height.
void QueryView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    tabs_->updateGeometry();
    stripLayout_->invalidate();
    stripLayout_->activate();
}

// A switch to another database takes the open editor tabs along: they're its now.
void QueryView::setConnection(const rowan::ConnectParams& params) {
    params_ = params;
    QList<TabRecord> moved;
    for (QueryTab* tab : queryTabs()) {
        tab->setConnection(params_);
        if (tab->record().connection == tabsKey()) continue;
        tab->record().connection = tabsKey();
        moved.append(tab->snapshot());
    }
    if (!moved.isEmpty()) store_->saveTabs(moved);
    // And the new database's own tabs, from last time it was open, join them.
    store_->loadTabs(tabsKey(), this, [this, key = tabsKey()](const QList<TabRecord>& records) {
        if (key != tabsKey()) return;  // switched on again meanwhile
        QStringList open;
        for (QueryTab* tab : queryTabs()) open.append(tab->record().id);
        for (const TabRecord& record : records)
            if (!open.contains(record.id)) {
                QueryTab* tab = addTab(record, false);
                if (!tab->record().file.isEmpty()) adoptSavedSql(tab);
            }
    }, pane_);
}

void QueryView::updateParams(const rowan::ConnectParams& params) {
    params_ = params;
    for (QueryTab* tab : queryTabs()) tab->updateParams(params);
}

void QueryView::reconnectTabs() {
    for (QueryTab* tab : queryTabs()) tab->dropSession();
}

QueryTab* QueryView::tabAt(int index) const {
    return index < 0 || index >= tabs_->count() ? nullptr
                                                : qobject_cast<QueryTab*>(tabs_->tabData(index).value<QObject*>());
}

QList<QueryTab*> QueryView::queryTabs() const {
    QList<QueryTab*> out;
    for (int i = 0; i < tabs_->count(); ++i)
        if (QueryTab* tab = tabAt(i)) out.append(tab);
    return out;
}

int QueryView::indexOf(const QObject* tab) const {
    if (!tab) return -1;
    for (int i = 0; i < tabs_->count(); ++i)
        if (tabs_->tabData(i).value<QObject*>() == tab) return i;
    return -1;
}

int QueryView::pageIndex(const QString& key) const {
    for (int i = 0; i < tabs_->count(); ++i)
        if (pageAt(i) == key && !key.isEmpty()) return i;
    return -1;
}

QString QueryView::pageAt(int index) const {
    if (index < 0 || index >= tabs_->count()) return {};
    const QObject* data = tabs_->tabData(index).value<QObject*>();
    return data ? data->property(kPageKey).toString() : QString();
}

QString QueryView::currentPage() const { return pageAt(tabs_->currentIndex()); }

QStringList QueryView::pages() const {
    QStringList out;
    for (int i = 0; i < tabs_->count(); ++i)
        if (const QString key = pageAt(i); !key.isEmpty()) out.append(key);
    return out;
}

QStringList QueryView::tabOrder() const {
    QStringList out;
    for (int i = 0; i < tabs_->count(); ++i) {
        if (const QString key = pageAt(i); !key.isEmpty()) out.append(key);
        else if (const QueryTab* tab = tabAt(i)) out.append(QStringLiteral("query:") + tab->record().id);
    }
    return out;
}

void QueryView::arrangeTabs(const QStringList& order) {
    int at = 0;
    for (const QString& id : order) {
        const int index = tabOrder().indexOf(id);
        if (index < 0) continue;  // closed since, or not kept
        if (index != at) tabs_->moveTab(index, at);
        ++at;
    }
}

bool QueryView::hasPage(const QString& key) const { return pageIndex(key) >= 0; }

void QueryView::setConfirm(Confirm confirm) {
    confirm_ = std::move(confirm);
    for (QueryTab* tab : findChildren<QueryTab*>()) tab->setConfirm(confirm_);
}

void QueryView::setStaged(rowan::PendingChanges* staged) {
    staged_ = staged;
    for (QueryTab* tab : findChildren<QueryTab*>()) tab->setStaged(staged_);
}

void QueryView::stagedChangedElsewhere() {
    for (QueryTab* tab : queryTabs()) tab->stagedChangedElsewhere();
}

void QueryView::applyCommitted(const QList<ResultModel::Committed>& committed) {
    for (QueryTab* tab : queryTabs()) tab->applyCommitted(committed);
}

void QueryView::setAskValues(AskValues ask) {
    askValues_ = std::move(ask);
    for (QueryTab* tab : findChildren<QueryTab*>()) tab->setAskValues(askValues_);
}

void QueryView::setGuard(Guard guard) {
    guard_ = std::move(guard);
    for (QueryTab* tab : findChildren<QueryTab*>()) tab->setGuard(guard_);
}

QueryTab* QueryView::currentTab() const { return tabAt(tabs_->currentIndex()); }

int QueryView::tabCount() const { return tabs_->count(); }

QString QueryView::tabLabel(int index) const { return tabs_->tabText(index).replace(QStringLiteral("&&"), QStringLiteral("&")); }

QString QueryView::statusText() const {
    const QueryTab* tab = currentTab();
    return tab ? tab->statusText() : QString();
}

QString QueryView::nextDefaultTitle() const {
    QSet<QString> used;
    for (const QueryTab* tab : queryTabs()) used.insert(tab->record().title);
    for (int n = 1;; ++n) {
        const QString title = tr("Query %1").arg(n);
        if (!used.contains(title)) return title;
    }
}

QueryTab* QueryView::newTab(const QString& sql) {
    TabRecord record;
    record.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    record.connection = tabsKey();
    record.title = nextDefaultTitle();
    record.sql = sql;
    QueryTab* tab = addTab(record);
    autosave_->start();
    return tab;
}

void QueryView::setCompletionSource(CompletionSource* source) {
    completion_ = source;
    for (QueryTab* tab : queryTabs()) tab->attachCompletion(source);
}

// Qt's built-in close button ignores margins, so it would sit on the tab's edge.
void QueryView::addCloseButton(int index, QObject* owner) {
    auto* holder = new QWidget(tabs_);
    auto* holderLayout = new QHBoxLayout(holder);
    holderLayout->setContentsMargins(0, 0, metric::s8, 0);
    auto* close = new IconButton(QStringLiteral("x"), tr("Close Tab (Ctrl+W)"), holder);
    close->setCompact(kTabCloseSize, kTabCloseGlyph);
    holderLayout->addWidget(close);
    tabs_->setTabButton(index, QTabBar::RightSide, holder);
    QPointer<QObject> guard(owner);
    connect(close, &IconButton::clicked, this, [this, guard] {
        if (guard) closeTab(indexOf(guard));
    });
}

QueryTab* QueryView::adoptTab(const TabRecord& record) {
    QueryTab* tab = addTab(record, false);
    if (!tab->record().file.isEmpty()) adoptSavedSql(tab);
    autosave_->start();
    return tab;
}

QueryTab* QueryView::addTab(const TabRecord& given, bool select) {
    TabRecord record = given;
    record.pane = pane_;
    auto* tab = new QueryTab(factory_, params_, store_, record, stack_);
    tab->setProperty(kTabIcon, kEditorIcon);
    wireTab(tab);
    stack_->addWidget(tab);
    const int index = tabs_->addTab(QString());
    tabs_->setTabData(index, QVariant::fromValue<QObject*>(tab));
    addCloseButton(index, tab);
    updateStrip();
    showTab(tab, index, select);
    return tab;
}

// What a tab needs from the view it's in, made here or moved here.
void QueryView::wireTab(QueryTab* tab) {
    tab->setConfirm(confirm_);
    tab->setGuard(guard_);
    tab->setAskValues(askValues_);
    tab->setStaged(staged_);
    connect(tab, &QueryTab::stagedChanged, this, &QueryView::stagedChanged);
    connect(tab, &QueryTab::readOnlyNotice, this, &QueryView::readOnlyNotice);
    connect(tab, &QueryTab::addToMetricsBoard, this, &QueryView::addToMetricsBoard);
    connect(tab, &QueryTab::quickLookRequested, this, &QueryView::quickLookRequested);
    connect(tab, &QueryTab::rowLimitRequested, this, [this](QWidget* anchor) { showRowLimitMenu(anchor); });
    tab->attachCompletion(completion_);
    tab->editor()->setMenuExtender([this](QMenu* menu) { emit editorMenuRequested(menu); });
    connect(tab, &QueryTab::runningChanged, this, &QueryView::updateControls);
    connect(tab, &QueryTab::runningChanged, this, &QueryView::statusChanged);  // the pill shows a run from its start
    connect(tab, &QueryTab::statusChanged, this, &QueryView::statusChanged);
    connect(tab->editor()->vim(), &VimMode::statusChanged, this, [this, tab] {
        if (tab == currentTab()) updateVimStatus();
    });
    connect(tab, &QueryTab::contentChanged, autosave_, qOverload<>(&QTimer::start));
    connect(tab->editor()->vim(), &VimMode::writeRequested, this, [this, tab] {
        tabs_->setCurrentIndex(indexOf(tab));
        saveCurrent();
    });
    connect(tab, &QueryTab::editedChanged, this, [this, tab] { refreshLabel(indexOf(tab)); });
    connect(tab, &QueryTab::currentRowChanged, this, [this, tab] {
        if (tab == currentTab()) emit currentRowChanged();
    });
    acceptTabDrops(tab->editor()->viewport());  // it takes text drops; a tab dropped on it moves here
}

void QueryView::showTab(QueryTab* tab, int index, bool select) {
    refreshLabel(index);
    // Restored tabs go in behind whatever was opened meanwhile.
    if (!select && tabs_->currentIndex() != index) {
        updateControls();
        return;
    }
    // The first tab into an empty strip became current before it was filled in.
    if (tabs_->currentIndex() == index) onCurrentChanged(index);
    else tabs_->setCurrentIndex(index);
    stack_->setCurrentWidget(tab);
    if (isVisible()) tab->editor()->setFocus();  // restoring must not pull focus
    updateControls();
}

void QueryView::releaseTab(QueryTab* tab) {
    const int index = indexOf(tab);
    if (index < 0) return;
    if (renameEdit_) commitRename(false);
    disconnect(tab, nullptr, this, nullptr);
    disconnect(tab, nullptr, autosave_, nullptr);
    disconnect(tab->editor()->vim(), nullptr, this, nullptr);
    tab->editor()->viewport()->removeEventFilter(this);
    dropAreas_.removeAll(tab->editor()->viewport());
    tabs_->removeTab(index);
    stack_->removeWidget(tab);
    tab->hide();
    tab->setParent(nullptr);
    updateStrip();
    if (QueryTab* current = currentTab()) stack_->setCurrentWidget(current);
    updateControls();
    autosave_->start();
}

void QueryView::takeTab(QueryTab* tab, int at) {
    tab->record().pane = pane_;
    tab->setParent(stack_);
    wireTab(tab);
    stack_->addWidget(tab);
    const int index = tabs_->insertTab(at < 0 || at > tabs_->count() ? tabs_->count() : at, QString());
    tabs_->setTabData(index, QVariant::fromValue<QObject*>(tab));
    addCloseButton(index, tab);
    updateStrip();
    tab->show();
    showTab(tab, index, true);
    tab->editor()->setFocus();
    autosave_->start();
}

void QueryView::moveTab(int from, int to) {
    if (from < 0 || from >= tabs_->count()) return;
    to = qBound(0, to, tabs_->count() - 1);
    if (from != to) tabs_->moveTab(from, to);
    tabs_->setCurrentIndex(to);
    // Moving the current tab leaves the strip where it was, so bring it into view;
    // a tab bar does that on every resize.
    QResizeEvent same(tabs_->size(), tabs_->size());
    QCoreApplication::sendEvent(tabs_, &same);
    autosave_->start();
}

QObject* QueryView::tabObject(int index) const {
    return index < 0 || index >= tabs_->count() ? nullptr : tabs_->tabData(index).value<QObject*>();
}

void QueryView::setDraggedTab(QueryView* from, QObject* tab) { tabDrag() = {from, tab}; }
const char* QueryView::tabMimeType() { return kTabMime; }

void QueryView::setPaneNeighbors(bool any) { paneNeighbors_ = any; }

void QueryView::acceptTabDrops(QWidget* area) {
    if (!area || dropAreas_.contains(area)) return;
    dropAreas_.append(area);
    area->setAcceptDrops(true);
    area->installEventFilter(this);
}

// Where a drop at pos goes: before the tab whose middle it's left of; off the strip, at the end.
int QueryView::dropIndex(QWidget* area, const QPoint& pos) const {
    if (area != tabs_ && area != strip_) return tabs_->count();
    const QPoint at = area == tabs_ ? pos : tabs_->mapFrom(area, pos);
    for (int i = 0; i < tabs_->count(); ++i)
        if (at.x() < tabs_->tabRect(i).center().x()) return i;
    return tabs_->count();
}

void QueryView::showDropMark(int at) {
    if (!dropMark_) {
        dropMark_ = new DropMark(strip_);
        dropMark_->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    const int count = tabs_->count();
    const QRect tab = count == 0 ? QRect(0, 0, 0, tabs_->height())
                                 : at < count ? tabs_->tabRect(at) : tabs_->tabRect(count - 1);
    const int x = count == 0 ? 0 : at < count ? tab.left() : tab.right() + 1;
    const QPoint top = tabs_->mapTo(strip_, QPoint(x, tab.top()));
    dropMark_->setGeometry(top.x() - kDropMarkWidth / 2, top.y(), kDropMarkWidth, tab.height());
    dropMark_->raise();
    dropMark_->show();
}

bool QueryView::handleDrop(QWidget* area, QEvent* event) {
    if (event->type() == QEvent::DragLeave) {
        if (dropMark_) dropMark_->hide();
        if (splitMark_) splitMark_->hide();
        return false;
    }
    const TabDrag& drag = tabDrag();
    auto* drop = static_cast<QDropEvent*>(event);
    if (!drop->mimeData()->hasFormat(QLatin1String(kTabMime)) || !drag.tab || !drag.from) return false;
    // Over the editor's right or bottom edge: a pane of its own there, as VS Code does.
    const Qt::Orientation* split = nullptr;
    static const Qt::Orientation across = Qt::Horizontal, below = Qt::Vertical;
    if (area != tabs_ && area != strip_) {
        const QPointF pos = drop->position();
        if (pos.x() > area->width() * (1 - kSplitEdge)) split = &across;
        else if (pos.y() > area->height() * (1 - kSplitEdge)) split = &below;
    }
    if (split) {
        if (dropMark_) dropMark_->hide();
        if (!splitMark_) {
            splitMark_ = new SplitMark(this);
            splitMark_->setObjectName(QStringLiteral("SplitDropMark"));
            splitMark_->setAttribute(Qt::WA_TransparentForMouseEvents);
        }
        const QRect pane = rect();
        splitMark_->setGeometry(*split == Qt::Horizontal ? pane.adjusted(pane.width() / 2, 0, 0, 0) : pane.adjusted(0, pane.height() / 2, 0, 0));
        splitMark_->raise();
        splitMark_->show();
        drop->acceptProposedAction();
        if (event->type() != QEvent::Drop) return true;
        splitMark_->hide();
        QTimer::singleShot(0, this, [this, from = QPointer<QueryView>(drag.from), tab = QPointer<QObject>(drag.tab), o = *split] {
            if (from && tab) emit tabDroppedToSplit(from, tab, o);
        });
        return true;
    }
    if (splitMark_) splitMark_->hide();
    const int at = dropIndex(area, drop->position().toPoint());
    if (event->type() != QEvent::Drop) {
        showDropMark(at);
        drop->acceptProposedAction();
        return true;
    }
    if (dropMark_) dropMark_->hide();
    drop->acceptProposedAction();
    QueryView* from = drag.from;
    QObject* tab = drag.tab;
    if (from == this) {  // back onto its own pane: a reorder
        const int index = indexOf(tab);
        moveTab(index, at > index ? at - 1 : at);
    } else {
        // After the drag returns, so the tab isn't moved while its strip is still dragging it.
        QTimer::singleShot(0, this, [this, from = QPointer<QueryView>(from), tab = QPointer<QObject>(tab), at] {
            if (from && tab) emit tabDropped(from, tab, at);
        });
    }
    return true;
}

// Dragged off the strip: a drag another pane can take. Qt's own reordering ends first.
void QueryView::startTabDrag(QObject* tab) {
    if (indexOf(tab) < 0) return;
    const QPoint cursor = QCursor::pos();
    QMouseEvent release(QEvent::MouseButtonRelease, tabs_->mapFromGlobal(cursor), cursor, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(tabs_, &release);
    const QRect rect = tabs_->tabRect(indexOf(tab));
    auto* drag = new QDrag(this);
    auto* mime = new QMimeData;
    mime->setData(QLatin1String(kTabMime), QByteArray());
    drag->setMimeData(mime);
    drag->setPixmap(tabs_->grab(rect));
    drag->setHotSpot(QPoint(rect.width() / 2, rect.height() / 2));
    tabDrag() = {this, tab};
    dragging_ = true;
    emit tabDragStarted(tab);
    drag->exec(Qt::MoveAction);
    dragging_ = false;
    tabDrag() = {};
    if (dropMark_) dropMark_->hide();
}

void QueryView::openPage(const QString& key, const QString& title, const QString& icon, bool select) {
    int index = pageIndex(key);
    if (index < 0) {
        auto* page = new QObject(tabs_);
        page->setProperty(kPageKey, key);
        page->setProperty(kTabIcon, icon);
        page->setObjectName(title);
        index = tabs_->addTab(QString());
        tabs_->setTabData(index, QVariant::fromValue<QObject*>(page));
        addCloseButton(index, page);
        refreshLabel(index);
        updateStrip();
    }
    if (!select) return;
    if (tabs_->currentIndex() == index) emit pageActivated(key);
    else tabs_->setCurrentIndex(index);
}

void QueryView::renamePage(const QString& key, const QString& title) {
    const int index = pageIndex(key);
    if (index < 0) return;
    tabs_->tabData(index).value<QObject*>()->setObjectName(title);
    refreshLabel(index);
}

void QueryView::rekeyPage(const QString& from, const QString& to, const QString& title) {
    const int index = pageIndex(from);
    if (index < 0) return;
    QObject* page = tabs_->tabData(index).value<QObject*>();
    page->setProperty(kPageKey, to);
    page->setObjectName(title);
    refreshLabel(index);
}

void QueryView::replacePage(const QString& from, const QString& to, const QString& title, const QString& icon) {
    const int index = pageIndex(from);
    if (index < 0) return;
    QObject* page = tabs_->tabData(index).value<QObject*>();
    page->setProperty(kPageKey, to);
    page->setProperty(kTabIcon, icon);
    page->setObjectName(title);
    refreshLabel(index);
    if (tabs_->currentIndex() == index) emit pageActivated(to);
    else tabs_->setCurrentIndex(index);
}

bool QueryView::selectEditor(const QString& id) {
    for (QueryTab* tab : queryTabs())
        if (tab->record().id == id) {
            tabs_->setCurrentIndex(indexOf(tab));
            return true;
        }
    return false;
}

QString QueryView::currentEditorId() const {
    const QueryTab* tab = currentTab();
    return tab ? tab->record().id : QString();
}

void QueryView::closePage(const QString& key, bool refill) {
    const int index = pageIndex(key);
    if (index < 0) return;
    QObject* page = tabs_->tabData(index).value<QObject*>();
    if (refill && keepOneTab_ && !closesWhenEmpty_ && tabCount() == 1) newTab();  // there's always somewhere to type
    tabs_->removeTab(indexOf(page));
    page->deleteLater();
    updateStrip();
    emit pageClosed(key);
}

// New Tab stays with none open too, so an empty strip still offers somewhere to start.
// An empty tab bar still takes room, which pushed New Tab in from the edge.
void QueryView::updateStrip() {
    tabs_->setVisible(tabs_->count() > 0);
    addButton_->setVisible(true);
}

void QueryView::onCurrentChanged(int index) {
    updateStrip();
    if (QueryTab* tab = tabAt(index)) {
        stack_->setCurrentWidget(tab);
        updateControls();
        emit editorActivated();
        emit statusChanged();
        emit currentRowChanged();
        return;
    }
    if (const QString key = pageAt(index); !key.isEmpty()) emit pageActivated(key);
    else if (tabs_->count() == 0) emit emptied();
}

void QueryView::selectTab(int index) {
    if (index >= 0 && index < tabs_->count()) tabs_->setCurrentIndex(index);
}

void QueryView::selectNextTab(int step) {
    const int count = tabs_->count();
    if (count < 2) return;
    tabs_->setCurrentIndex(((tabs_->currentIndex() + step) % count + count) % count);
}

void QueryView::refreshLabel(int index) {
    if (index < 0 || index >= tabs_->count()) return;
    QObject* data = tabs_->tabData(index).value<QObject*>();
    if (!data) return;
    const QueryTab* tab = tabAt(index);
    const QString title = tab ? tab->record().title : data->objectName();
    const QString shown = QFontMetrics(tabs_->font()).elidedText(title, Qt::ElideMiddle, kMaxTitleWidth);
    const QString was = data->property(kShownTitle).toString();
    data->setProperty(kShownTitle, title);
    // A tab's & would mark a mnemonic and vanish: "Orders & refunds" shows as written.
    tabs_->setTabText(index, (tab && tab->isEdited() ? kEditedDot : QString()) + QString(shown).replace(u'&', QStringLiteral("&&")));
    if (was != title && index == tabs_->currentIndex()) emit currentTitleChanged();
    tabs_->setTabToolTip(index, shown == title ? QString() : title);
    tabs_->setTabIcon(index, uikit::icons::icon(data->property(kTabIcon).toString(),
                                                uikit::color(Token::TextSecondary), metric::icon));
    updateSaveButton();
}

void QueryView::autosaveNow() {
    autosave_->stop();
    QList<TabRecord> records;
    int order = 0;
    for (QueryTab* tab : queryTabs()) {
        tab->record().sortOrder = order++;
        // Only the tabs that changed: a multi-MB script nobody touched isn't copied
        // and written out again on every pause in another tab.
        if (!tab->changedSinceAutosave()) continue;
        tab->markAutosaved();
        records.append(tab->snapshot());
        // Saved queries write back as they're edited (Auto Save Queries).
        if (tab->autosaves() && tab->differsFromFile()) saveLinked(tab, records.last().sql);
    }
    if (!records.isEmpty()) store_->saveTabs(records);
}

void QueryView::closeTab(int index) {
    if (const QString key = pageAt(index); !key.isEmpty()) {
        closePages({key});
        return;
    }
    QueryTab* tab = tabAt(index);
    if (!tab) return;

    if (tab->isRunning()) {
        if (!confirm_) return;
        confirm_(tr("Stop the query and close?"), tr("The query in \"%1\" is still running.").arg(tab->record().title),
                 {tr("Cancel"), tr("Stop and Close")}, [this, tab](int choice) {
            if (choice != 1 || indexOf(tab) < 0) return;
            tab->stop();
            finishClose(tab);
        }, 1);
        return;
    }
    if (tab->isEdited() && confirm_) {
        confirm_(tr("Save changes to \"%1\"?").arg(tab->record().title),
                 tr("This tab is linked to %1 and has unsaved edits.").arg(QFileInfo(tab->record().file).fileName()),
                 {tr("Cancel"), tr("Don't Save"), tr("Save")}, [this, tab](int choice) {
            if (choice <= 0 || indexOf(tab) < 0) return;
            if (choice == 2) {
                tabs_->setCurrentIndex(indexOf(tab));
                saveCurrent();
            }
            finishClose(tab);
        }, -1);
        return;
    }
    finishClose(tab);
}

void QueryView::finishClose(QueryTab* tab) {
    if (keepOneTab_ && !closesWhenEmpty_ && tabCount() == 1) newTab();  // there's always somewhere to type

    const TabRecord record = tab->snapshot();
    if (tab->autosaves() && tab->differsFromFile()) {
        // The tab is gone by the time a changed file is found: say so, its text kept for Ctrl+Shift+T.
        const QPointer<QueryView> self(this);
        rowan::QueryLibrary::instance().save(record.file, record.sql, stampOn(tab), this, [self, record](const auto& saved) {
            if (!self || !saved.conflict || !self->confirm_) return;
            self->confirm_(tr("Didn't save over \"%1\"").arg(QFileInfo(record.file).fileName()),
                           tr("It changed outside Rowan. The closed tab's text is kept; Ctrl+Shift+T reopens it."),
                           {tr("OK")}, [](int) {}, -1);
        });
    }
    if (record.sql.trimmed().isEmpty() && record.file.isEmpty()) {
        store_->forgetTab(record.id);
    } else {
        store_->closeTab(record);
        rememberClosed({}, indexOf(tab));
    }

    tabs_->removeTab(indexOf(tab));
    stack_->removeWidget(tab);
    updateStrip();
    tab->deleteLater();
    if (QueryTab* current = currentTab()) stack_->setCurrentWidget(current);
    updateControls();
    autosave_->start();
}

// Right to left, so the indexes still to go stay put. The pages' guard asks once for all
// of them; each editor tab can still ask for itself.
void QueryView::closeIndexes(QList<int> indexes) {
    QList<QPointer<QObject>> doomed;
    QStringList keys;
    for (int index : indexes) {
        doomed.append(tabs_->tabData(index).value<QObject*>());
        if (const QString key = pageAt(index); !key.isEmpty()) keys.append(key);
    }
    const QPointer<QueryView> self(this);
    const auto closeAll = [self, doomed] {
        if (!self) return;
        for (qsizetype i = doomed.size() - 1; i >= 0; --i) {
            if (!doomed[i]) continue;
            const int at = self->indexOf(doomed[i]);
            if (const QString key = self->pageAt(at); !key.isEmpty()) {
                self->rememberClosed(key, at);
                self->closePage(key);
            } else {
                self->closeTab(at);
            }
        }
    };
    if (keys.isEmpty() || !pageGuard_) {
        closeAll();
        return;
    }
    pageGuard_(keys, [closeAll](bool ok) {
        if (ok) closeAll();
    });
}

void QueryView::closePages(const QStringList& keys) {
    const QPointer<QueryView> self(this);
    const auto close = [self, keys](bool ok) {
        if (!ok || !self) return;
        for (const QString& key : keys) {
            if (!self->hasPage(key)) continue;
            self->rememberClosed(key, self->pageIndex(key));
            self->closePage(key);
        }
    };
    if (pageGuard_) pageGuard_(keys, close);
    else close(true);
}

void QueryView::rememberClosed(const QString& key, int at) {
    constexpr int kClosedKept = 20;
    closedOrder_.append(key);
    closedAt_.append(at);
    while (closedOrder_.size() > kClosedKept) {
        closedOrder_.removeFirst();
        closedAt_.removeFirst();
    }
}

QStringList QueryView::closedPages() const {
    QStringList out;
    for (const QString& key : closedOrder_)
        if (!key.isEmpty()) out.append(key);
    return out;
}

void QueryView::forgetClosedPages() {
    for (qsizetype i = closedOrder_.size() - 1; i >= 0; --i)
        if (!closedOrder_[i].isEmpty()) {
            closedOrder_.removeAt(i);
            closedAt_.removeAt(i);
        }
}

void QueryView::closeCurrentTab() {
    closeTab(tabs_->currentIndex());
    if (QueryTab* tab = currentTab()) tab->editor()->setFocus();
}

// Back in its old place in the strip, as a browser does.
void QueryView::reopenClosedTab() {
    int at = -1;
    while (!closedOrder_.isEmpty()) {
        const QString key = closedOrder_.takeLast();
        at = closedAt_.takeLast();
        if (key.isEmpty()) break;  // an editor tab: the store has it
        if (!hasPage(key) && pageReopener_ && pageReopener_(key)) {
            if (at >= 0) moveTab(pageIndex(key), at);
            return;
        }
        at = -1;
    }
    store_->reopenTab(tabsKey(), this, [this, at](std::optional<TabRecord> record) {
        if (!record) return;
        // A lone empty tab is what closing the last one left behind, so replace it.
        QueryTab* blank = tabCount() == 1 && tabAt(0) && tabAt(0)->snapshot().sql.trimmed().isEmpty() ? tabAt(0) : nullptr;
        QueryTab* tab = addTab(*record);
        if (!tab->record().file.isEmpty()) adoptSavedSql(tab);
        if (blank) finishClose(blank);
        else if (at >= 0) moveTab(indexOf(tab), at);
        autosave_->start();
    });
}

// Only a tab whose file's text it has read, and that isn't waiting on a changed file.
void QueryView::updateAutosaves(QueryTab* tab) {
    const rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
    tab->setAutosaves(library.autosave() && library.contains(tab->record().file) && flag(tab, kFileRead) &&
                      !flag(tab, kFileHeld));
}

// The file's text is what the tab now holds, as of stamp.
void QueryView::markRead(QueryTab* tab, const QString& file, const QString& text, const Stamp& stamp) {
    tab->setProperty(kFileRead, true);
    tab->setProperty(kFileHeld, false);
    setStamp(tab, stamp);
    tab->linkTo(file, text);
    updateAutosaves(tab);
    refreshLabel(indexOf(tab));
}

// Written back with the stamp it was read at; a file changed since by someone else isn't
// written over, and the user is asked.
void QueryView::saveLinked(QueryTab* tab, const QString& sql) {
    const QString file = tab->record().file;
    const QString before = tab->savedSql();
    tab->linkTo(file, sql);  // as saved meanwhile, so the next pause doesn't send it again
    QPointer<QueryTab> guard(tab);
    rowan::QueryLibrary::instance().save(file, sql, stampOn(tab), this, [this, guard, file, sql, before](const auto& saved) {
        if (!guard || guard->record().file.compare(file, Qt::CaseInsensitive) != 0) return;
        if (saved.error.isEmpty()) {
            setStamp(guard, saved.stamp);
            return;
        }
        if (guard->savedSql() == sql) guard->linkTo(file, before);  // not saved after all
        if (saved.conflict) askChangedOnDisk(guard);
        refreshLabel(indexOf(guard));
    });
}

// As editors ask: keep this tab's text, overwriting the file, or take the file's.
void QueryView::askChangedOnDisk(QueryTab* tab) {
    if (flag(tab, kFileHeld)) return;  // already asking
    tab->setProperty(kFileHeld, true);
    updateAutosaves(tab);  // off, so the dot shows the text isn't saved
    refreshLabel(indexOf(tab));
    if (!confirm_) return;
    const QString file = tab->record().file;
    QPointer<QueryTab> guard(tab);
    confirm_(tr("\"%1\" changed on disk").arg(QFileInfo(file).fileName()),
             tr("It was changed outside Rowan since this tab read it. Save this tab's text over it, or load the file's?"),
             {tr("Cancel"), tr("Load File"), tr("Overwrite")}, [this, guard, file](int choice) {
        if (!guard || guard->record().file.compare(file, Qt::CaseInsensitive) != 0) return;
        rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
        if (choice == 2) {
            const QString sql = guard->snapshot().sql;
            library.save(file, sql, {}, this, [this, guard, file, sql](const auto& saved) {
                if (!guard || !saved.error.isEmpty()) return;
                markRead(guard, file, sql, saved.stamp);
            });
        } else if (choice == 1) {
            library.read(file, this, [this, guard, file](const rowan::QueryLibrary::SqlFile& read) {
                if (!guard || !read.ok || guard->record().file.compare(file, Qt::CaseInsensitive) != 0) return;
                if (guard->editor()->toPlainText() != read.text) replaceText(guard, read.text);
                markRead(guard, file, read.text, read.stamp);
            });
        }
        // Cancel: held, with the dot, until Save asks again.
    }, 2);
}

void QueryView::refreshAutosaves() {
    for (QueryTab* tab : queryTabs()) {
        if (tab->record().file.isEmpty()) continue;
        updateAutosaves(tab);
        refreshLabel(indexOf(tab));
    }
}

// Edited state is measured against the file's text, which tabs don't store. A saved
// query that autosaves takes the file's text: they only differ if it changed outside.
// The file is read on the library's worker; until it's in, the tab shows the text it
// was restored with and doesn't autosave. One that can't be read never autosaves.
void QueryView::adoptSavedSql(QueryTab* tab) {
    const QString file = tab->record().file;
    tab->setProperty(kFileRead, false);
    tab->setProperty(kFileLoading, true);
    tab->setProperty(kFileBase, tab->editor()->toPlainText());
    tab->setAutosaves(false);
    QPointer<QueryTab> guard(tab);
    rowan::QueryLibrary::instance().read(file, this, [this, guard, file](const rowan::QueryLibrary::SqlFile& read) {
        if (!guard || guard->record().file != file) return;
        guard->setProperty(kFileLoading, false);
        if (!read.exists) {
            guard->linkTo({}, {});  // the file is gone, so this is scratch now
            guard->setAutosaves(false);
            refreshLabel(indexOf(guard));
            return;
        }
        if (!read.ok) return;  // held by a sync for a moment, or too big: the tab stays as it was
        // Typed into while it loaded: those edits are kept, and saved over the file as usual.
        const bool untouched = guard->editor()->toPlainText() == guard->property(kFileBase).toString();
        guard->setProperty(kFileRead, true);
        updateAutosaves(guard);
        if (guard->autosaves() && untouched && guard->editor()->toPlainText() != read.text) replaceText(guard, read.text);
        markRead(guard, file, read.text, read.stamp);
    });
}

// A file changed outside Rowan, by a teammate's sync or another editor: tabs without
// edits of their own show the new text. One whose file couldn't be read tries again.
void QueryView::reloadLinked() {
    for (QueryTab* tab : queryTabs()) {
        const QString file = tab->record().file;
        if (file.isEmpty() || flag(tab, kFileLoading) || flag(tab, kFileHeld)) continue;
        if (!flag(tab, kFileRead)) {
            if (tab->editor()->toPlainText() == tab->property(kFileBase).toString()) adoptSavedSql(tab);
            continue;
        }
        if (tab->differsFromFile()) continue;
        QPointer<QueryTab> guard(tab);
        const QString saved = tab->savedSql();
        rowan::QueryLibrary::instance().read(file, this, [this, guard, file, saved](const rowan::QueryLibrary::SqlFile& read) {
            // Gone (removed() says so), mid-sync or locked (the next change brings it), or edited meanwhile.
            if (!guard || !read.ok || guard->record().file != file) return;
            if (guard->differsFromFile() || guard->savedSql() != saved) return;
            if (read.text != saved) replaceText(guard, read.text);
            markRead(guard, file, read.text, read.stamp);
        });
    }
}

// The whole text, as one undo step, the caret kept where it was.
void QueryView::replaceText(QueryTab* tab, const QString& text) {
    SqlEditor* editor = tab->editor();
    const int at = editor->textCursor().position();
    QTextCursor all(editor->document());
    all.select(QTextCursor::Document);
    all.insertText(text);
    QTextCursor caret = editor->textCursor();
    caret.setPosition(qBound(0, at, int(text.size())));
    editor->setTextCursor(caret);
}

void QueryView::beginRenameCurrent() { beginRename(tabs_->currentIndex()); }

void QueryView::beginRename(int index) {
    QueryTab* tab = tabAt(index);
    if (!tab) return;  // a table's tab is named after the table
    commitRename(false);
    renameIndex_ = index;
    tabs_->setCurrentIndex(index);
    QWidget* host = tabs_->window();  // not the tab bar, which would clip it
    renameEdit_ = new QLineEdit(host);
    renameEdit_->setObjectName(QStringLiteral("TabRename"));
    renameEdit_->setText(tab->record().title);
    renameEdit_->selectAll();
    const QRect rect = tabs_->tabRect(index);
    const QPoint origin = tabs_->mapTo(host, rect.topLeft());
    renameEdit_->setGeometry(origin.x(), origin.y(), rect.width() + kRenameExtraWidth, tabs_->height());
    renameEdit_->raise();
    renameEdit_->installEventFilter(this);
    renameEdit_->show();
    renameEdit_->setFocus();
    connect(renameEdit_, &QLineEdit::returnPressed, this, [this] { commitRename(true); });
}

void QueryView::fitStatus() {
    const QString full = statusText();
    const QString shown = status_->fontMetrics().elidedText(full, Qt::ElideRight, status_->width());
    status_->setText(shown);
    status_->setToolTip(shown == full ? QString() : full);
    status_->setProperty("fullText", full);
}

bool QueryView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == status_ && event->type() == QEvent::Resize) fitStatus();
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::DragLeave:
    case QEvent::Drop:
        for (const QPointer<QWidget>& area : std::as_const(dropAreas_))
            if (area == watched && handleDrop(area, event)) return true;
        break;
    default: break;
    }
    if (watched == tabs_ && event->type() == QEvent::MouseButtonPress) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        pressedTab_ = mouse->button() == Qt::LeftButton ? tabObject(tabs_->tabAt(mouse->position().toPoint())) : nullptr;
    }
    if (watched == tabs_ && event->type() == QEvent::MouseButtonRelease) pressedTab_ = nullptr;
    // Pulled well clear of the strip, a tab comes off it, to drop on another pane.
    if (watched == tabs_ && event->type() == QEvent::MouseMove && pressedTab_ && paneNeighbors_) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const int tearOff = tabs_->height() / 2;
        if ((mouse->buttons() & Qt::LeftButton) &&
            !tabs_->rect().adjusted(-tearOff, -tearOff, tearOff, tearOff).contains(mouse->position().toPoint())) {
            QObject* tab = std::exchange(pressedTab_, nullptr);
            QTimer::singleShot(0, this, [this, guard = QPointer<QObject>(tab)] {
                if (guard) startTabDrag(guard);
            });
            return true;
        }
    }
    if (watched == renameEdit_) {
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            commitRename(false);
            return true;
        }
        if (event->type() == QEvent::FocusOut) commitRename(true);
    }
    // Middle-click closes, as in browsers.
    if (watched == tabs_ && event->type() == QEvent::MouseButtonRelease) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::MiddleButton) {
            const int index = tabs_->tabAt(mouse->position().toPoint());
            if (index >= 0) closeTab(index);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void QueryView::commitRename(bool accept) {
    if (!renameEdit_) return;
    QLineEdit* edit = std::exchange(renameEdit_, nullptr);
    if (accept) renameTab(renameIndex_, edit->text());
    edit->removeEventFilter(this);
    edit->hide();
    edit->deleteLater();
    if (QueryTab* tab = currentTab()) tab->editor()->setFocus();
}

void QueryView::renameTab(int index, const QString& name) {
    QueryTab* tab = tabAt(index);
    if (!tab) return;
    const QString title = name.trimmed();
    TabRecord& record = tab->record();

    if (!record.file.isEmpty()) {
        // One name, one source of truth: the file takes it. A file can't be nameless.
        if (title.isEmpty() || title == record.title) return;
        record.title = title;
        rowan::QueryLibrary::instance().rename(record.file, title);
    } else if (title.isEmpty()) {
        record.title.clear();
        record.title = nextDefaultTitle();
        record.hasCustomTitle = false;
    } else {
        record.title = title;
        record.hasCustomTitle = true;
    }
    refreshLabel(index);
    autosave_->start();
}

void QueryView::showTabMenu(const QPoint& pos) {
    const int index = tabs_->tabAt(pos);
    if (index < 0) return;
    QMenu menu(this);
    menu.addAction(tr("New Tab"), this, [this] { newTab(); });
    menu.addAction(tr("Close Tab"), this, [this, index] { closeTab(index); });
    QList<int> others, right, all;
    for (int i = 0; i < tabs_->count(); ++i) {
        all.append(i);
        if (i != index) others.append(i);
        if (i > index) right.append(i);
    }
    menu.addAction(tr("Close Other Tabs"), this, [this, others] { closeIndexes(others); })->setEnabled(!others.isEmpty());
    menu.addAction(tr("Close Tabs to the Right"), this, [this, right] { closeIndexes(right); })->setEnabled(!right.isEmpty());
    menu.addAction(tr("Close All Tabs"), this, [this, all] { closeIndexes(all); });
    if (tabAt(index)) {
        menu.addSeparator();
        menu.addAction(tr("Rename Tab…"), this, [this, index] { beginRename(index); });
    }
    if (paneNeighbors_) {
        menu.addSeparator();
        QPointer<QObject> tab = tabObject(index);
        menu.addAction(tr("Move to Next Pane"), this, [this, tab] { if (tab) emit moveTabRequested(tab, 1); });
        menu.addAction(tr("Move to Previous Pane"), this, [this, tab] { if (tab) emit moveTabRequested(tab, -1); });
    }
    menu.exec(tabs_->mapToGlobal(pos));
}

std::function<QString(bool save, const QString& suggested)>& QueryView::fileChooser() {
    static std::function<QString(bool, const QString&)> chooser = [](bool save, const QString& suggested) {
        const QString filter = QObject::tr("SQL Files (*.sql);;All Files (*)");
        return save ? QFileDialog::getSaveFileName(QApplication::activeWindow(), QObject::tr("Save SQL As"), suggested, filter)
                    : QFileDialog::getOpenFileName(QApplication::activeWindow(), QObject::tr("Open SQL File"), suggested, filter);
    };
    return chooser;
}

namespace {

QString lastFolder() {
    return QSettings().value(QStringLiteral("files/lastFolder"),
                             QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
}

}  // namespace

// Ctrl+Shift+S: the tab's file, or a new one when it has none.
void QueryView::saveCurrent() {
    QueryTab* tab = currentTab();
    if (!tab) return;
    if (tab->record().file.isEmpty()) {
        saveCurrentFileAs();
        return;
    }
    const QString sql = tab->snapshot().sql;
    writeFile(tab, tab->record().file, sql);
}

void QueryView::saveCurrentFileAs() {
    QueryTab* tab = currentTab();
    if (!tab) return;
    const QString start = tab->record().file.isEmpty()
                              ? lastFolder() + u'/' + rowan::QueryLibrary::safeName(tab->record().title) + QStringLiteral(".sql")
                              : tab->record().file;
    QString path = fileChooser()(true, start);
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".sql");
    QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
    writeFile(tab, path, tab->snapshot().sql);
}

void QueryView::writeFile(QueryTab* tab, const QString& path, const QString& sql) {
    QPointer<QueryTab> guard(tab);
    // Its own file is checked for changes made elsewhere; another one the picker already asked about.
    const bool own = tab->record().file.compare(QDir::cleanPath(path), Qt::CaseInsensitive) == 0;
    const Stamp expected = !own ? Stamp{} : flag(tab, kFileRead) ? stampOn(tab) : kUnknownStamp;
    rowan::QueryLibrary::instance().save(path, sql, expected, this, [this, guard, sql](const auto& saved) {
        if (!guard) return;
        const QString written = saved.path;
        if (saved.conflict) {
            guard->setProperty(kFileHeld, false);  // asked now, as a save was asked for
            askChangedOnDisk(guard);
            return;
        }
        if (!saved.error.isEmpty()) {
            if (confirm_) confirm_(tr("Couldn't save \"%1\"").arg(QFileInfo(written).fileName()), saved.error, {tr("OK")}, [](int) {}, -1);
            return;
        }
        const bool renamed = guard->record().file.compare(written, Qt::CaseInsensitive) != 0;
        if (renamed) {
            guard->record().title = QFileInfo(written).completeBaseName();
            guard->record().hasCustomTitle = true;
            rowan::QueryLibrary::noteRecentFile(written);
        }
        markRead(guard, QDir::cleanPath(written), sql, saved.stamp);
        autosave_->start();
    });
}

// Add to Queries: the whole tab from the run menu, or the selection (or the
// statement at the cursor) from the editor's menu.
void QueryView::addToQueries(bool selectionOnly) {
    QueryTab* tab = currentTab();
    if (!tab) return;
    pendingAddSql_ = QString();
    if (selectionOnly) {
        const QTextCursor cursor = tab->editor()->textCursor();
        if (cursor.hasSelection()) {
            pendingAddSql_ = cursor.selectedText().replace(QChar::ParagraphSeparator, u'\n');
        } else {
            const QString script = tab->editor()->toPlainText();
            const QList<rowan::SqlStatement> all = rowan::sqlscript::split(script);
            if (!all.isEmpty()) pendingAddSql_ = all[rowan::sqlscript::indexAt(script, all, cursor.position())].text + u';';
        }
        if (pendingAddSql_.trimmed().isEmpty()) pendingAddSql_ = QString();
    }
    emit saveNameRequested(selectionOnly ? QString() : tab->record().title);
}

void QueryView::saveCurrentAs(const QString& name, const QString& folder, const QStringList& keywords, bool everyConnection) {
    QueryTab* tab = currentTab();
    if (!tab) return;
    rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
    const QString place = library.placeFor(everyConnection ? QString() : connectionId(), params_.profile.name);
    const bool whole = pendingAddSql_.isNull();
    const QString sql = whole ? tab->snapshot().sql : std::exchange(pendingAddSql_, QString());
    QPointer<QueryTab> guard(tab);
    library.create(place, folder, name, sql, keywords, this, [this, guard, whole, sql](const QString& path, const QString& error) {
        if (!error.isEmpty()) {
            if (confirm_) confirm_(tr("Couldn't add to Queries"), error, {tr("OK")}, [](int) {}, -1);
            return;
        }
        if (!whole || !guard) {
            openFile(path, false);  // the part saved opens in a tab of its own
            return;
        }
        guard->record().title = QFileInfo(path).completeBaseName();
        guard->record().hasCustomTitle = true;
        markRead(guard, path, sql, kUnknownStamp);  // just written by Rowan, which the next save accepts
        autosave_->start();
    });
}

void QueryView::openSaved(const rowan::SavedQuery& query, Opened opened) { openFile(query.path, false, std::move(opened)); }

void QueryView::openFileDialog() {
    const QString path = fileChooser()(false, lastFolder());
    if (path.isEmpty()) return;
    QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
    openFile(path, true);
}

// A tab linked to the file; the one already showing it, if there is one. The file is
// read on the library's worker and the tab opens once it's in; opened gets it, or null
// when the file can't be read (which is said).
void QueryView::openFile(const QString& path, bool recent, Opened opened) {
    const QString file = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (recent) rowan::QueryLibrary::noteRecentFile(file);
    for (QueryTab* tab : queryTabs()) {
        if (tab->record().file.compare(file, Qt::CaseInsensitive) != 0) continue;
        tabs_->setCurrentIndex(indexOf(tab));
        if (opened) opened(tab);
        return;
    }
    // Asked again while it loads: one tab, and everyone who asked hears about it.
    const QString key = file.toLower();
    const bool reading = opening_.contains(key);
    opening_[key].append(std::move(opened));
    if (reading) return;
    rowan::QueryLibrary::instance().read(file, this, [this, file, key](const rowan::QueryLibrary::SqlFile& read) {
        const QList<Opened> waiting = opening_.take(key);
        QueryTab* tab = nullptr;
        for (QueryTab* each : queryTabs())
            if (each->record().file.compare(file, Qt::CaseInsensitive) == 0) tab = each;
        if (tab) {
            tabs_->setCurrentIndex(indexOf(tab));
        } else if (!read.ok) {
            if (confirm_)
                confirm_(tr("Couldn't open \"%1\"").arg(QFileInfo(file).fileName()), read.error, {tr("OK")}, [](int) {}, -1);
        } else {
            TabRecord record;
            record.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            record.connection = tabsKey();
            record.title = QFileInfo(file).completeBaseName();
            record.hasCustomTitle = true;
            record.sql = read.text;
            record.file = file;
            tab = addTab(record);
            markRead(tab, file, read.text, read.stamp);
            autosave_->start();
        }
        for (const Opened& each : waiting)
            if (each) each(tab);
    });
}

void QueryView::updateVimStatus() {
    const QueryTab* tab = currentTab();
    const QString text = tab ? tab->editor()->vim()->statusText() : QString();
    vimStatus_->setText(text);
    vimStatus_->setVisible(!text.isEmpty());
}

void QueryView::updateControls() {
    updateVimStatus();
    const QueryTab* tab = currentTab();
    const bool running = tab && tab->isRunning();
    runButton_->setVisible(!running);
    runMenuButton_->setVisible(!running);
    stopButton_->setVisible(running);
    updateSaveButton();
}

void QueryView::runDefault() {
    QueryTab* tab = currentTab();
    if (!tab) return;
    if (EditorOptions::instance().runAllByDefault()) tab->runAll();
    else tab->run();
}

void QueryView::updateRunButton() {
    runButton_->setToolTip(EditorOptions::instance().runAllByDefault() ? tr("Run All Queries (Ctrl+Shift+Enter)")
                                                                       : tr("Run Current Query (Ctrl+Enter)"));
}

void QueryView::updateRowLimit() {
    const int limit = EditorOptions::instance().rowLimit(connectionId());
    rowLimit_->setText(limit ? tr("Limit %1").arg(QLocale().toString(limit)) : tr("No limit"));
    rowLimit_->setToolTip(limit ? tr("SELECTs without a LIMIT of their own get LIMIT %1").arg(limit)
                                : tr("Add a LIMIT to SELECTs that have none"));
    rowLimit_->updateGeometry();
}

void QueryView::showRunMenu() {
    QMenu menu(this);
    QueryTab* tab = currentTab();
    QAction* current = menu.addAction(tr("Run Current Query"), this, [tab] { if (tab) tab->run(); });
    current->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return));
    QAction* all = menu.addAction(tr("Run All Queries"), this, [tab] { if (tab) tab->runAll(); });
    all->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Return));
    menu.addSeparator();
    QMenu* defaults = menu.addMenu(tr("Default"));
    auto* group = new QActionGroup(defaults);
    for (const auto& [title, runAll] : {std::pair{tr("Run Current Query"), false}, std::pair{tr("Run All Queries"), true}}) {
        QAction* action = defaults->addAction(title);
        action->setCheckable(true);
        action->setChecked(EditorOptions::instance().runAllByDefault() == runAll);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [runAll] { EditorOptions::instance().setRunAllByDefault(runAll); });
    }
    menu.addSeparator();
    menu.addAction(tr("Add to Queries…"), this, [this] { addToQueries(false); });
    menu.addAction(tr("Save As…"), this, &QueryView::saveCurrentFileAs);
    menu.addAction(tr("Change Shortcut Keys…"), this, &QueryView::shortcutsRequested);
    menu.exec(runMenuButton_->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void QueryView::showRowLimitMenu(QWidget* anchor) {
    QMenu menu(this);
    auto* group = new QActionGroup(&menu);
    const int current = EditorOptions::instance().rowLimit(connectionId());
    for (int limit : EditorOptions::rowLimits()) {
        QAction* action = menu.addAction(limit ? tr("%1 rows").arg(QLocale().toString(limit)) : tr("No limit"));
        action->setCheckable(true);
        action->setChecked(limit == current);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, limit] { EditorOptions::instance().setRowLimit(connectionId(), limit); });
        if (!limit) menu.addSeparator();
    }
    if (!anchor) anchor = rowLimit_;
    menu.exec(anchor->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void QueryView::showRunSettings() {
    QMenu menu(this);
    EditorOptions& options = EditorOptions::instance();
    auto* group = new QActionGroup(&menu);
    QMenu* mode = menu.addMenu(tr("Result View Mode"));
    mode->setObjectName(QStringLiteral("ResultViewModeMenu"));
    QAction* split = mode->addAction(tr("Split Results into Tabs"));
    QAction* append = mode->addAction(tr("Append All Results in One Tab"));
    for (QAction* action : {split, append}) {
        action->setCheckable(true);
        group->addAction(action);
    }
    (options.splitResults() ? split : append)->setChecked(true);
    connect(split, &QAction::triggered, this, [] { EditorOptions::instance().setSplitResults(true); });
    connect(append, &QAction::triggered, this, [] { EditorOptions::instance().setSplitResults(false); });
    QAction* invisibles = menu.addAction(tr("Show Invisible Characters"));
    invisibles->setCheckable(true);
    invisibles->setChecked(options.showInvisibles());
    connect(invisibles, &QAction::toggled, this, [](bool on) { EditorOptions::instance().setShowInvisibles(on); });
    menu.addSeparator();
    QAction* stop = menu.addAction(tr("Return on Error"));
    stop->setCheckable(true);
    stop->setChecked(options.returnOnError());
    stop->setToolTip(tr("Stop at the first statement that fails"));
    connect(stop, &QAction::toggled, this, [](bool on) { EditorOptions::instance().setReturnOnError(on); });
    menu.addSeparator();
    // Query params options, under the same gear.
    QMenu* params = menu.addMenu(tr("Query Params Options"));
    params->setObjectName(QStringLiteral("QueryParamsMenu"));
    QAction* enable = params->addAction(tr("Enable Query Params"));
    enable->setCheckable(true);
    enable->setChecked(options.queryParams());
    connect(enable, &QAction::toggled, this, [](bool on) { EditorOptions::instance().setQueryParams(on); });
    QMenu* formats = params->addMenu(tr("Change Query Params Format"));
    auto* formatGroup = new QActionGroup(formats);
    using rowan::queryparams::Format;
    // The format's name, then how a parameter looks in it.
    for (const auto& [format, name] : {std::pair{Format::Colon, tr("Colon")}, std::pair{Format::Percent, tr("Percent")},
                                       std::pair{Format::Question, tr("Question Mark")}, std::pair{Format::DollarBraces, tr("Dollar Braces")},
                                       std::pair{Format::Dollar, tr("Dollar")}, std::pair{Format::DoubleBraces, tr("Double Braces")}}) {
        QAction* action = formats->addAction(name + QStringLiteral("\t") + rowan::queryparams::example(format));
        action->setCheckable(true);
        action->setChecked(options.paramFormat() == format);
        formatGroup->addAction(action);
        connect(action, &QAction::triggered, this, [format] { EditorOptions::instance().setParamFormat(format); });
    }
    QAction* strings = params->addAction(tr("Allow Searching for Variables in Quoted Strings"));
    strings->setCheckable(true);
    strings->setChecked(options.paramsInStrings());
    connect(strings, &QAction::toggled, this, [](bool on) { EditorOptions::instance().setParamsInStrings(on); });
    for (QAction* action : {formats->menuAction(), strings}) action->setEnabled(options.queryParams());
    menu.exec(runSettings_->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void QueryView::updateSaveButton() {
    const QueryTab* tab = currentTab();
    // A tab already linked to a file is saved with Ctrl+Shift+S, so the star is for adding.
    saveButton_->setVisible(!tab || tab->record().file.isEmpty());
}
