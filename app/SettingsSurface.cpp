#include "SettingsSurface.h"

#include <limits>

#include "FilterOptions.h"

#include "AppController.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QScrollArea>
#include <QSysInfo>
#include <QUrl>
#include <QComboBox>
#include <QFontDatabase>
#include <QLocale>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QShortcut>
#include <QAction>
#include <QSettings>
#include <QScrollBar>
#include <QKeyEvent>
#include <QIntValidator>
#include <QLineEdit>
#include <QFileDialog>
#include <QPushButton>
#include <QSet>
#include <QTimer>
#include <QElapsedTimer>
#include <QPainter>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "Completer.h"
#include "AppIcon.h"
#include "GridDelegate.h"
#include "ActionRegistry.h"
#include "Storage.h"
#include "QueryLibrary.h"
#include "ProfileStore.h"
#include "GeneralOptions.h"
#include "SafetyOptions.h"
#include "PasscodeLock.h"
#include "QuerySheets.h"
#include "ConnectionTags.h"
#include "SqlEditor.h"
#include "VimMode.h"
#include "uikit/EdgeFade.h"
#include "uikit/ColorSwatches.h"
#include "uikit/FramelessWindow.h"
#include "Version.h"
#include "uikit/Icons.h"
#include "uikit/SearchField.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Sidebar.h"
#include "uikit/Style.h"
#include "uikit/Switch.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Theme;
namespace metric = uikit::metric;

namespace {

constexpr int kPageMaxWidth = 640;
constexpr int kAboutIcon = 64;   // the app tile on About
constexpr int kCopiedMs = 1500;  // how long "Copied" shows

// How far a settings column sits from the page's sides: centered in what the rail
// leaves, at least the page margin.
int columnInset(int width) { return qMax(int(metric::s32), (width - kPageMaxWidth) / 2); }

// Keeps a widget's layout margins at columnInset() as it resizes.
class CenteredColumn : public QObject {
public:
    CenteredColumn(QWidget* watched, QLayout* layout, int rightTrim = 0)
        : QObject(watched), layout_(layout), rightTrim_(rightTrim) {
        watched->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Resize) {
            const int side = columnInset(static_cast<QWidget*>(watched)->width());
            const QMargins m = layout_->contentsMargins();
            if (m.left() != side || m.right() != side - rightTrim_)
                layout_->setContentsMargins(side, m.top(), side - rightTrim_, m.bottom());
        }
        return false;
    }

private:
    QLayout* layout_;
    int rightTrim_;
};

constexpr int kFamilyChars = 18;  // font boxes fit a name this long
constexpr int kSourceNameChars = 12;  // a connection source's name field, in wide letters

// Monospace faces on this computer, the bundled one first. Asking a face whether it's
// fixed pitch loads it, and loading them all takes about half a second, so the faces
// are asked a few at a time while the window is idle, and only once.
struct MonospaceScan {
    QStringList families;  // every face, to ask in turn
    qsizetype next = 0;
    QStringList found;
    bool started = false;

    bool done() const { return started && next >= families.size(); }
    // Asks faces until the budget is spent; true once every face has been asked.
    bool scan(qint64 budgetMs) {
        if (!started) {
            started = true;
            families = QFontDatabase::families();
            found = {Theme::defaultDataFamily()};
        }
        QElapsedTimer spent;
        spent.start();
        while (next < families.size() && spent.elapsed() < budgetMs) {
            const QString& family = families[next++];
            if (!family.startsWith(u'@') && !found.contains(family) && QFontDatabase::isFixedPitch(family)) found.append(family);
        }
        return done();
    }
};

MonospaceScan& monospaceScan() {
    static MonospaceScan scan;
    return scan;
}

QStringList monospaceFamilies() {
    monospaceScan().scan(std::numeric_limits<qint64>::max());
    return monospaceScan().found;
}

// From small print to a projector; 12.5 is the code default.
constexpr int kPathFieldWidth = 320;  // the Queries and History path, typed
const QList<qreal> kFontSizes = {9, 10, 11, 12, 12.5, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 36};

// A small-caps heading over a group, with room above it.
void addSection(QWidget* page, const QString& title) {
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    auto* label = new QLabel(title.toUpper(), page);
    label->setFont(uikit::font(FontRole::SectionLabel));
    label->setProperty("role", "secondary");
    label->setObjectName(QStringLiteral("SettingsSection"));  // hidden with its group when a search leaves it empty
    if (layout->count() > 3) layout->addSpacing(metric::s16);  // the first comes right under the subtitle
    layout->addWidget(label);
    layout->addSpacing(metric::s4);
}

uikit::FormGroup* addGroup(QWidget* page) {
    auto* group = new uikit::FormGroup(page);
    group->setMaximumWidth(kPageMaxWidth);
    page->layout()->addWidget(group);
    return group;
}

// Every font on this computer, the default one first.
QStringList allFamilies(const QString& first) {
    QStringList families{first};
    for (const QString& family : QFontDatabase::families())
        if (!family.startsWith(u'@') && !families.contains(family)) families.append(family);
    return families;
}

QComboBox* familyBox(QWidget* page, const char* name, const QString& accessible, const QStringList& families, const QString& current) {
    auto* box = new QComboBox(page);
    box->setObjectName(QString::fromLatin1(name));
    box->setAccessibleName(accessible);
    // One width for every font box, whatever names the list holds.
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(kFamilyChars);
    for (const QString& family : families) {
        box->addItem(family, family);
        box->setItemData(box->count() - 1, QFont(family), Qt::FontRole);
    }
    box->setCurrentIndex(qMax(0, box->findData(current)));
    return box;
}

QComboBox* sizeBox(QWidget* page, const char* name, const QString& accessible, qreal current) {
    auto* box = new QComboBox(page);
    box->setObjectName(QString::fromLatin1(name));
    box->setAccessibleName(accessible);
    for (qreal px : kFontSizes) box->addItem(QObject::tr("%1 px").arg(QLocale().toString(px)), px);
    box->setCurrentIndex(qMax(0, box->findData(current)));
    return box;
}

// A shortcut in the Keymap: click, and it waits for keys. Esc
// cancels, Delete or Backspace clears to Not Set; a shortcut needs Ctrl or Alt
// unless it's a function key, so typing is never taken.
class KeyRecorder : public QPushButton {
public:
    explicit KeyRecorder(QWidget* parent) : QPushButton(parent) {
        setCursor(Qt::PointingHandCursor);
        setFont(uikit::font(FontRole::Status));
        connect(this, &QPushButton::clicked, this, &KeyRecorder::start);
    }
    std::function<void(const QKeySequence& key)> recorded;  // empty: Not Set

    void setShown(const QString& keys) {
        shown_ = keys;
        if (!recording_) setText(keys.isEmpty() ? QObject::tr("Not Set") : keys);
    }
    bool isRecording() const { return recording_; }
    void start() {
        recording_ = true;
        setText(QObject::tr("Type shortcut…"));
        setFocus(Qt::OtherFocusReason);
        grabKeyboard();
    }

protected:
    bool event(QEvent* event) override {
        if (recording_) {
            switch (event->type()) {
            case QEvent::ShortcutOverride:  // every key is ours while recording, Ctrl+S too
                event->accept();
                return true;
            case QEvent::KeyPress:
                take(static_cast<QKeyEvent*>(event));
                return true;
            case QEvent::KeyRelease:
                return true;
            case QEvent::FocusOut:
                stop();
                break;
            default:
                break;
            }
        }
        return QPushButton::event(event);
    }

private:
    void stop() {
        if (!recording_) return;
        recording_ = false;
        releaseKeyboard();
        setShown(shown_);
    }
    void take(QKeyEvent* key) {
        const int k = key->key();
        if (k == Qt::Key_Control || k == Qt::Key_Shift || k == Qt::Key_Alt || k == Qt::Key_Meta || k == Qt::Key_AltGr ||
            k == Qt::Key_unknown)
            return;  // still choosing modifiers
        const Qt::KeyboardModifiers mods = key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
        if (k == Qt::Key_Escape && mods == Qt::NoModifier) {
            stop();
            return;
        }
        if ((k == Qt::Key_Delete || k == Qt::Key_Backspace) && mods == Qt::NoModifier) {
            stop();
            if (recorded) recorded({});
            return;
        }
        const bool function = k >= Qt::Key_F1 && k <= Qt::Key_F35;
        if (!function && !(mods & (Qt::ControlModifier | Qt::AltModifier))) {
            setText(QObject::tr("Add Ctrl or Alt"));
            return;
        }
        stop();
        if (recorded) recorded(ActionRegistry::normalized(QKeySequence(QKeyCombination(mods, Qt::Key(k)))));
    }

    QString shown_;
    bool recording_ = false;
};

uikit::Switch* makeSwitch(QWidget* page, const char* name, const QString& label, bool on) {
    auto* toggle = new uikit::Switch(page);
    toggle->setObjectName(QString::fromLatin1(name));
    toggle->setAccessibleName(label);
    toggle->setChecked(on);
    return toggle;
}

}  // namespace

SettingsSurface::SettingsSurface(uikit::FramelessWindow* host, bool pagesLater)
    : SlidePanel(Mode::Surface, host), pages_(new QStackedWidget(this)) {
    auto* rail = new uikit::Sidebar(this);
    rail->setFixedWidth(metric::sidebarWidth);  // as wide as the window's own sidebar
    auto* list = new QListWidget(rail);
    list->setObjectName(QStringLiteral("SettingsRail"));
    list->setItemDelegate(new uikit::SidebarDelegate(list));
    list->setFrameShape(QFrame::NoFrame);
    list->setMouseTracking(true);
    list->setAttribute(Qt::WA_TranslucentBackground);
    list->viewport()->setAutoFillBackground(false);
    for (const auto& [label, icon] : {std::pair{tr("General"), "settings"}, std::pair{tr("Table"), "table-2"},
                                      std::pair{tr("Editor"), "file-code"}, std::pair{tr("Fonts & Colors"), "type"},
                                      std::pair{tr("Security"), "shield"}, std::pair{tr("Connections"), "plug"},
                                      std::pair{tr("Keymap"), "keyboard"}, std::pair{tr("About"), "info"}}) {
        auto* item = new QListWidgetItem(label, list);
        item->setData(uikit::sidebar::IconRole, QString::fromLatin1(icon));
    }
    // Says where you are: the title bar above stays live, so the surface needs a name of its own.
    auto* title = new QLabel(tr("Settings"), rail);
    title->setObjectName(QStringLiteral("SettingsTitle"));
    title->setFont(uikit::font(FontRole::Title));
    title->setContentsMargins(metric::s16, metric::s16, metric::s16, metric::s8);
    title->setAccessibleName(tr("Settings"));
    rail->setContent(title);
    // Settings search (Ctrl+F): rows whose label or hint match, on every page.
    search_ = new uikit::SearchField(rail);
    search_->setObjectName(QStringLiteral("SettingsSearch"));
    search_->setPlaceholderText(tr("Search settings"));
    search_->setMinimumWidth(0);  // the field's own minimum is wider than the rail
    search_->setMaximumWidth(QWIDGETSIZE_MAX);
    auto* searchBox = new QWidget(rail);
    auto* searchLayout = new QHBoxLayout(searchBox);
    searchLayout->setContentsMargins(metric::s12, 0, metric::s12, metric::s8);
    searchLayout->addWidget(search_);
    rail->setContent(searchBox);
    rail->setContent(list);
    setAccessibleName(tr("Settings"));

    // Long pages scroll; Shortcuts has a list that scrolls on its own.
    const auto scrolling = [this](QWidget* page) -> QWidget* {
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName(QStringLiteral("SettingsPageScroll"));
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->viewport()->setAutoFillBackground(false);
        scroll->setWidget(page);
        page->setAutoFillBackground(false);  // after setWidget, which turns it on: the surface's page shows through
        // Content running past the bottom fades out rather than stopping at a hard edge.
        uikit::EdgeFade::install(scroll, uikit::Token::BgGrouped, Qt::Vertical);
        return scroll;
    };
    // In the categories' order.
    pendingPages_ = {[=, this] { return scrolling(buildGeneralPage()); },
                     [=, this] { return scrolling(buildTablePage()); },
                     [=, this] { return scrolling(buildEditorPage()); },
                     [=, this] { return scrolling(buildFontsPage()); },
                     [=, this] { return scrolling(buildSecurityPage()); },
                     [=, this] { return scrolling(buildConnectionsPage()); },
                     [=, this] { return buildKeymapPage(); },
                     [=, this] { return scrolling(buildAboutPage()); }};
    connect(list, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
    list->setCurrentRow(0);
    categories_ = list;
    connect(search_, &QLineEdit::textChanged, this, &SettingsSurface::filterSettings);
    auto* find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this] {
        // On the Keymap the page's own search finds shortcuts; elsewhere, settings.
        if (pages_->currentIndex() == int(Category::Keymap)) {
            if (auto* own = pages_->currentWidget()->findChild<QLineEdit*>(QStringLiteral("ShortcutSearch"))) own->setFocus();
            return;
        }
        search_->setFocus();
        search_->selectAll();
    });

    auto* done = new QPushButton(tr("Done"), this);
    done->setProperty("primary", true);
    connect(done, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(metric::s16, 0, metric::s16, metric::s12);
    // Done ends where the column does.
    new CenteredColumn(pages_, footer, metric::focusInset);
    footer->addStretch();
    footer->addWidget(done);

    auto* right = new QVBoxLayout;
    right->setSpacing(0);
    right->addWidget(pages_, 1);
    right->addLayout(footer);

    auto* content = new QWidget(this);
    auto* layout = new QHBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(rail);
    layout->addLayout(right, 1);
    setContent(content);
    if (!pagesLater) finishPages();
}

bool SettingsSurface::buildNextPage() {
    if (pendingPages_.isEmpty()) return false;
    pages_->addWidget(pendingPages_.takeFirst()());
    if (pendingPages_.isEmpty() && search_ && !search_->text().isEmpty()) filterSettings(search_->text());
    return !pendingPages_.isEmpty();
}

int SettingsSurface::builtPages() const { return pages_->count(); }

void SettingsSurface::finishPages() {
    while (buildNextPage()) {
    }
}

bool SettingsSurface::prepareFonts(int budgetMs) { return monospaceScan().scan(budgetMs); }

bool SettingsSurface::fontsPrepared() { return monospaceScan().done(); }

QWidget* SettingsSurface::buildPage(const QString& title, const QString& subtitle) {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::s32, metric::s24, metric::s32, metric::s16);
    new CenteredColumn(page, layout);
    layout->setSpacing(metric::s4);
    auto* heading = new QLabel(title, page);
    heading->setFont(uikit::font(FontRole::Title));
    auto* line = new QLabel(subtitle, page);
    line->setProperty("role", "secondary");
    line->setWordWrap(true);
    layout->addWidget(heading);
    layout->addWidget(line);
    layout->addSpacing(metric::s16);
    return page;
}

// General: Application, CSV File and Connections.
QWidget* SettingsSurface::buildGeneralPage() {
    QWidget* page = buildPage(tr("General"), tr("Starting up, new tabs, CSV and connections."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    GeneralOptions& general = GeneralOptions::instance();

    auto* reopen = makeSwitch(page, "ReopenWorkspaces", tr("Reopen closed workspaces at startup"), AppController::reopensWorkspaces());
    connect(reopen, &uikit::Switch::toggled, this, [](bool on) { AppController::setReopensWorkspaces(on); });
    auto* newTab = new uikit::SegmentedControl({tr("SQL Editor"), tr("Empty Tab")}, page);
    newTab->setObjectName(QStringLiteral("NewTabOpens"));
    newTab->setAccessibleName(tr("Ctrl + T to open"));
    newTab->setCurrentIndex(int(general.newTab()));
    connect(newTab, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { GeneralOptions::instance().setNewTab(GeneralOptions::NewTab(index)); });
    auto* names = makeSwitch(page, "StackNames", tr("Show names in the database stack"), general.stackNames());
    connect(names, &uikit::Switch::toggled, this, [](bool on) { GeneralOptions::instance().setStackNames(on); });
    addSection(page, tr("Application"));
    uikit::FormGroup* app = addGroup(page);
    app->addSettingRow(tr("Reopen closed workspaces at startup"), reopen,
                       tr("When off, Rowan opens to the connection list."));
    app->addSettingRow(tr("%1 to open").arg(uikit::keyText(QKeySequence(Qt::CTRL | Qt::Key_T))), newTab,
                       tr("An empty tab is filled by the next table you open."));
    app->addSettingRow(tr("Database stack names"), names, tr("When off, the stack is a narrow strip of icons."));

    // CSV File: written by result exports and Copy as CSV, and where the export wizard starts.
    const rowan::CsvStyle csv = general.csv();
    auto* delimiter = new uikit::SegmentedControl({tr("Tab"), QStringLiteral(","), QStringLiteral(";")}, page);
    delimiter->setObjectName(QStringLiteral("CsvDelimiter"));
    delimiter->setAccessibleName(tr("Delimiter"));
    delimiter->setCurrentIndex(int(GeneralOptions::delimiters().indexOf(csv.delimiter)));
    auto* quote = new uikit::SegmentedControl({tr("If needed"), tr("Always \""), tr("Always '"), tr("Never")}, page);
    quote->setObjectName(QStringLiteral("CsvQuote"));
    quote->setAccessibleName(tr("Quote"));
    quote->setCurrentIndex(int(csv.quote));
    auto* lineBreak = new uikit::SegmentedControl({QStringLiteral("\\n"), QStringLiteral("\\r\\n"), QStringLiteral("\\r")}, page);
    lineBreak->setObjectName(QStringLiteral("CsvLineBreak"));
    lineBreak->setAccessibleName(tr("Line break"));
    lineBreak->setFont(uikit::font(FontRole::Data));
    lineBreak->setCurrentIndex(int(GeneralOptions::lineBreaks().indexOf(csv.lineBreak)));
    auto* decimal = new uikit::SegmentedControl({QStringLiteral("."), QStringLiteral(",")}, page);
    decimal->setObjectName(QStringLiteral("CsvDecimal"));
    decimal->setAccessibleName(tr("Decimal"));
    decimal->setCurrentIndex(csv.decimal == u',' ? 1 : 0);
    const auto applyCsv = [delimiter, quote, lineBreak, decimal] {
        rowan::CsvStyle style;
        style.delimiter = GeneralOptions::delimiters().value(delimiter->currentIndex(), u',');
        style.quote = rowan::CsvStyle::Quote(qMax(0, quote->currentIndex()));
        style.lineBreak = GeneralOptions::lineBreaks().value(lineBreak->currentIndex(), QStringLiteral("\r\n"));
        style.decimal = decimal->currentIndex() == 1 ? u',' : u'.';
        GeneralOptions::instance().setCsv(style);
    };
    for (auto* control : {delimiter, quote, lineBreak, decimal}) connect(control, &uikit::SegmentedControl::currentChanged, this, applyCsv);
    addSection(page, tr("CSV File"));
    uikit::FormGroup* csvGroup = addGroup(page);
    csvGroup->addSettingRow(tr("Delimiter"), delimiter, tr("For exported results, Copy as CSV and the export wizard."));
    QWidget* quoteRow = csvGroup->addSettingRow(tr("Quote"), quote, tr("NULL stays an empty field either way."));
    // Never's warning shows only while it's chosen.
    auto* quoteHint = quoteRow->findChild<QLabel*>(QStringLiteral("SettingHint"));
    const auto showQuoteHint = [quote, quoteHint] {
        if (!quoteHint) return;
        quoteHint->setText(quote->currentIndex() == int(rowan::CsvStyle::Quote::Never)
                               ? tr("A value with the delimiter, a quote or a line break will break the file.")
                               : tr("NULL stays an empty field either way."));
        quoteHint->setProperty("role", quote->currentIndex() == int(rowan::CsvStyle::Quote::Never) ? "warning" : "secondary");
        quoteHint->style()->unpolish(quoteHint);
        quoteHint->style()->polish(quoteHint);
    };
    showQuoteHint();
    connect(quote, &uikit::SegmentedControl::currentChanged, quoteRow, showQuoteHint);
    csvGroup->addSettingRow(tr("Line break"), lineBreak, tr("Copy as CSV keeps \\n, the clipboard's own."));
    QWidget* decimalRow = csvGroup->addSettingRow(tr("Decimal"), decimal, tr("For numbers. Excel in much of Europe wants a comma."));
    // Warn when the delimiter and the decimal are both commas: 1,5 would split.
    auto* decimalHint = decimalRow->findChild<QLabel*>(QStringLiteral("SettingHint"));
    const auto showDecimalHint = [delimiter, decimal, decimalHint] {
        if (!decimalHint) return;
        const bool clash = delimiter->currentIndex() == 1 && decimal->currentIndex() == 1;
        decimalHint->setText(clash ? tr("With a comma for both, numbers split across fields. Pick another delimiter.")
                                   : tr("For numbers. Excel in much of Europe wants a comma."));
        decimalHint->setObjectName(QStringLiteral("SettingHint"));
        decimalHint->setProperty("role", clash ? "warning" : "secondary");
        decimalHint->style()->unpolish(decimalHint);
        decimalHint->style()->polish(decimalHint);
    };
    showDecimalHint();
    connect(delimiter, &uikit::SegmentedControl::currentChanged, decimalRow, showDecimalHint);
    connect(decimal, &uikit::SegmentedControl::currentChanged, decimalRow, showDecimalHint);

    // Connections: keep-alive and the query timeout, together.
    SafetyOptions& safety = SafetyOptions::instance();
    auto* keepAlive = makeSwitch(page, "KeepAlive", tr("Keep connection alive"), safety.keepAlive());
    connect(keepAlive, &uikit::Switch::toggled, this, [](bool on) { SafetyOptions::instance().setKeepAlive(on); });
    // Seconds, typed: empty is the default, 0 never asks.
    auto* queryTimeout = new QLineEdit(page);
    queryTimeout->setObjectName(QStringLiteral("QueryTimeout"));
    queryTimeout->setAccessibleName(tr("Query timeout, in seconds"));
    queryTimeout->setValidator(new QIntValidator(0, SafetyOptions::kMaxQueryTimeout, queryTimeout));
    queryTimeout->setPlaceholderText(QString::number(SafetyOptions::kDefaultQueryTimeout));
    queryTimeout->setFixedWidth(queryTimeout->fontMetrics().horizontalAdvance(QStringLiteral("000000")) + 2 * metric::s12);
    queryTimeout->setAlignment(Qt::AlignRight);
    const auto showTimeout = [queryTimeout] {
        const int now = SafetyOptions::instance().queryTimeout();
        queryTimeout->setText(now == SafetyOptions::kDefaultQueryTimeout ? QString() : QString::number(now));
    };
    showTimeout();
    connect(queryTimeout, &QLineEdit::editingFinished, this, [queryTimeout, showTimeout] {
        const QString typed = queryTimeout->text().trimmed();
        SafetyOptions::instance().setQueryTimeout(typed.isEmpty() ? SafetyOptions::kDefaultQueryTimeout : typed.toInt());
        showTimeout();
    });

    addSection(page, tr("Connections"));
    uikit::FormGroup* connections = addGroup(page);
    connections->addSettingRow(tr("Keep connection alive"), keepAlive,
                               tr("Pings every 30 seconds, so idle connections aren't dropped and a lost one shows at once."));
    connections->addSettingRow(tr("Query timeout"), queryTimeout,
                               tr("Seconds before Rowan offers to reconnect. Leave it empty for %1, or enter 0 to never ask.")
                                   .arg(SafetyOptions::kDefaultQueryTimeout));
    const auto syncTimeout = [queryTimeout] { queryTimeout->setEnabled(SafetyOptions::instance().keepAlive()); };
    syncTimeout();
    connect(keepAlive, &uikit::Switch::toggled, page, syncTimeout);

    layout->addStretch();
    return page;
}

// Fonts & Colors, in Rowan's own themes: appearance, then the editor's,
// grid's and sidebar's fonts, then the edit tints.
QWidget* SettingsSurface::buildFontsPage() {
    QWidget* page = buildPage(tr("Fonts & Colors"), tr("How Rowan looks on this computer."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    Theme& theme = Theme::instance();

    auto* mode = new uikit::SegmentedControl({tr("System"), tr("Light"), tr("Dark")}, page);
    mode->setCurrentIndex(int(theme.appearance()));
    mode->setAccessibleName(tr("Appearance"));
    connect(mode, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { Theme::instance().setAppearance(Theme::Appearance(index)); });

    auto* translucent = makeSwitch(page, "Translucent", tr("Translucent sidebar"), theme.sidebarTranslucent());
    connect(translucent, &uikit::Switch::toggled, this,
            [](bool on) { Theme::instance().setSidebarTranslucent(on); });

    auto* density = new uikit::SegmentedControl({tr("Comfortable"), tr("Compact")}, page);
    density->setObjectName(QStringLiteral("Density"));
    density->setAccessibleName(tr("Density"));
    density->setCurrentIndex(int(theme.density()));
    connect(density, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { Theme::instance().setDensity(Theme::Density(index)); });

    auto* accent = new uikit::ColorSwatches(page);
    accent->setObjectName(QStringLiteral("Accent"));
    accent->setAccessibleName(tr("Accent color"));
    const QString names[] = {tr("Blue"), tr("Purple"), tr("Pink"), tr("Red"), tr("Orange"), tr("Green"), tr("Graphite")};
    const auto refreshAccents = [accent, names] {
        QList<uikit::ColorSwatches::Choice> choices;
        for (int i = 0; i < int(Theme::Accent::Count_); ++i)
            choices.append({Theme::accentColor(Theme::Accent(i), Theme::instance().isDark()), names[i]});
        accent->setChoices(choices);
    };
    refreshAccents();
    connect(&theme, &Theme::changed, accent, refreshAccents);
    accent->setCurrentIndex(int(theme.accent()));
    connect(accent, &uikit::ColorSwatches::currentChanged, this,
            [](int index) { Theme::instance().setAccent(Theme::Accent(index)); });

    addSection(page, tr("Theme"));
    uikit::FormGroup* group = addGroup(page);
    group->addSettingRow(tr("Theme"), mode);
    group->addSettingRow(tr("Accent color"), accent);
    group->addSettingRow(tr("Density"), density, tr("Compact fits more rows in the grid and sidebar."));
    group->addSettingRow(tr("Translucent sidebar"), translucent, tr("Needs Windows 11 with transparency effects on."));

    // SQL Editor: font and size.
    auto* codeFamily = familyBox(page, "CodeFont", tr("SQL editor font"), monospaceFamilies(), theme.codeFamily());
    auto* codeSize = sizeBox(page, "CodeFontSize", tr("SQL editor font size"), theme.codePx());
    const auto applyCode = [codeFamily, codeSize] {
        Theme::instance().setCodeFont(codeFamily->currentData().toString(), codeSize->currentData().toReal());
    };
    connect(codeFamily, &QComboBox::activated, this, applyCode);
    connect(codeSize, &QComboBox::activated, this, applyCode);
    auto* codeRow = new QHBoxLayout;
    codeRow->addWidget(codeFamily);
    codeRow->addWidget(codeSize);
    addSection(page, tr("SQL Editor"));
    uikit::FormGroup* code = addGroup(page);
    code->addSettingRow(tr("Font"), codeRow, tr("Ctrl+= and Ctrl+- zoom from this size."));

    // Data Table: font, size and padding.
    auto* dataFamily = familyBox(page, "DataFont", tr("Data table font"), monospaceFamilies(), theme.dataFamily());
    auto* dataSize = sizeBox(page, "DataFontSize", tr("Data table font size"), theme.dataPx());
    const auto applyData = [dataFamily, dataSize] {
        Theme::instance().setDataFont(dataFamily->currentData().toString(), dataSize->currentData().toReal());
    };
    connect(dataFamily, &QComboBox::activated, this, applyData);
    connect(dataSize, &QComboBox::activated, this, applyData);
    auto* dataRow = new QHBoxLayout;
    dataRow->addWidget(dataFamily);
    dataRow->addWidget(dataSize);
    auto* padding = new QComboBox(page);
    padding->setObjectName(QStringLiteral("GridPadding"));
    padding->setAccessibleName(tr("Cell padding"));
    for (int px : Theme::gridPaddings()) padding->addItem(tr("%1 px").arg(px), px);
    padding->setCurrentIndex(qMax(0, padding->findData(theme.gridPadding())));
    connect(padding, &QComboBox::activated, this,
            [padding](int index) { Theme::instance().setGridPadding(padding->itemData(index).toInt()); });
    addSection(page, tr("Data Table"));
    uikit::FormGroup* data = addGroup(page);
    data->addSettingRow(tr("Font"), dataRow, tr("Rows grow to fit a bigger size."));
    data->addSettingRow(tr("Cell padding"), padding, tr("Space at each side of a value."));

    // Sidebar: font, size and padding.
    auto* sideFamily = familyBox(page, "SidebarFont", tr("Sidebar font"), allFamilies(Theme::defaultSidebarFamily()), theme.sidebarFamily());
    auto* sideSize = sizeBox(page, "SidebarFontSize", tr("Sidebar font size"), theme.sidebarPx());
    const auto applySide = [sideFamily, sideSize] {
        Theme::instance().setSidebarFont(sideFamily->currentData().toString(), sideSize->currentData().toReal());
    };
    connect(sideFamily, &QComboBox::activated, this, applySide);
    connect(sideSize, &QComboBox::activated, this, applySide);
    auto* sideRow = new QHBoxLayout;
    sideRow->addWidget(sideFamily);
    sideRow->addWidget(sideSize);
    auto* sidePadding = new QComboBox(page);
    sidePadding->setObjectName(QStringLiteral("SidebarPadding"));
    sidePadding->setAccessibleName(tr("Sidebar padding"));
    for (int px = 0; px <= Theme::kMaxSidebarPadding; ++px) sidePadding->addItem(tr("%1 px").arg(px), px);
    sidePadding->setCurrentIndex(theme.sidebarPadding());
    connect(sidePadding, &QComboBox::activated, this, [](int index) { Theme::instance().setSidebarPadding(index); });
    addSection(page, tr("Sidebar"));
    uikit::FormGroup* side = addGroup(page);
    side->addSettingRow(tr("Font"), sideRow, tr("Items, queries and history."));
    side->addSettingRow(tr("Padding"), sidePadding, tr("Extra room above and below each row."));

    // Colors: the tints staged edits wear, from the tag colors. Orange, green and red
    // are the warning, success and danger tokens themselves, so they're the defaults.
    QList<uikit::ColorSwatches*> tints;
    const QStringList tags = Theme::tagNames();
    using Tint = Theme::EditTint;
    const auto defaultTag = [](Tint kind) {
        return kind == Tint::Edited ? QStringLiteral("orange") : kind == Tint::Inserted ? QStringLiteral("green") : QStringLiteral("red");
    };
    const auto shownTag = [defaultTag](Tint kind) {
        const QString tag = Theme::instance().editTint(kind);
        return tag.isEmpty() ? defaultTag(kind) : tag;
    };
    const auto tintChoices = [tags](Tint) {
        QList<uikit::ColorSwatches::Choice> choices;
        for (const QString& tag : tags) {
            QString name = tag;
            name[0] = name[0].toUpper();
            choices.append({Theme::tagColor(tag, Theme::instance().isDark()), name});
        }
        return choices;
    };
    addSection(page, tr("Colors"));
    uikit::FormGroup* colors = addGroup(page);
    const std::pair<Tint, QString> rows[] = {{Tint::Edited, tr("Modified rows")}, {Tint::Inserted, tr("New rows")}, {Tint::Deleted, tr("Deleted rows")}};
    const char* swatchNames[] = {"TintEdited", "TintInserted", "TintDeleted"};
    for (int i = 0; i < 3; ++i) {
        const Tint kind = rows[i].first;
        auto* swatches = new uikit::ColorSwatches(page);
        swatches->setObjectName(QString::fromLatin1(swatchNames[i]));
        swatches->setAccessibleName(rows[i].second);
        swatches->setChoices(tintChoices(kind));
        swatches->setCurrentIndex(int(tags.indexOf(shownTag(kind))));  // -1 for a color typed as hex
        connect(swatches, &uikit::ColorSwatches::currentChanged, this, [kind, tags, defaultTag](int index) {
            if (index < 0) return;
            const QString tag = tags.value(index);
            Theme::instance().setEditTint(kind, tag == defaultTag(kind) ? QString() : tag);
        });
        // Any color as hex, and Reset.
        auto* hex = new QLineEdit(page);
        hex->setObjectName(QString::fromLatin1(swatchNames[i]) + QStringLiteral("Hex"));
        hex->setAccessibleName(rows[i].second + tr(", hex"));
        hex->setMaxLength(7);
        hex->setFixedWidth(hex->fontMetrics().horizontalAdvance(QStringLiteral("#MMMMMM")) + 2 * metric::s8);
        auto* resetTint = new QPushButton(tr("Reset"), page);
        resetTint->setObjectName(QString::fromLatin1(swatchNames[i]) + QStringLiteral("Reset"));
        resetTint->setProperty("role", "link");
        const auto showHex = [hex, resetTint, kind] {
            hex->setText(Theme::instance().editColor(kind).name());
            resetTint->setEnabled(!Theme::instance().editTint(kind).isEmpty());
        };
        showHex();
        connect(hex, &QLineEdit::editingFinished, this, [hex, kind, showHex] {
            QString typed = hex->text().trimmed();
            if (!typed.startsWith(u'#')) typed.prepend(u'#');
            if (Theme::validTint(typed)) Theme::instance().setEditTint(kind, typed);
            showHex();
        });
        connect(resetTint, &QPushButton::clicked, this, [kind] { Theme::instance().setEditTint(kind, {}); });
        connect(&theme, &Theme::metricsChanged, hex, showHex);
        connect(&theme, &Theme::changed, hex, showHex);
        auto* tintRow = new QHBoxLayout;
        tintRow->setSpacing(metric::s8);
        tintRow->addWidget(swatches, 1);
        tintRow->addWidget(hex);
        tintRow->addWidget(resetTint);
        connect(&theme, &Theme::changed, swatches, [swatches, kind, tintChoices] {
            const int at = swatches->currentIndex();
            swatches->setChoices(tintChoices(kind));
            swatches->setCurrentIndex(at);
        });
        colors->addSettingRow(rows[i].second, tintRow, i == 0 ? tr("Staged edits, before they're committed.") : QString());
        tints.append(swatches);
    }

    // Restore Defaults: fonts, sizes, padding and tints; the theme stays.
    auto* restore = new QPushButton(tr("Restore Defaults"), page);
    restore->setObjectName(QStringLiteral("RestoreFontDefaults"));
    connect(restore, &QPushButton::clicked, this, [this] {
        if (!keymapConfirm_) keymapConfirm_ = new ConfirmSheet(host());
        keymapConfirm_->ask(tr("Restore fonts and colors to their defaults?"),
                            tr("Fonts, sizes, padding and edit tints go back to Rowan's own. The theme stays."),
                            {tr("Cancel"), tr("Restore Defaults")}, [](int choice) {
            if (choice == 1) Theme::instance().restoreFontDefaults();
        }, 1);
    });
    auto* restoreRow = new QHBoxLayout;
    restoreRow->addWidget(restore);
    restoreRow->addStretch();
    layout->addSpacing(metric::s16);
    layout->addLayout(restoreRow);
    // Restore, and anything else that moves these, shows here.
    connect(&theme, &Theme::metricsChanged, page, [=, this] {
        const Theme& t = Theme::instance();
        codeFamily->setCurrentIndex(qMax(0, codeFamily->findData(t.codeFamily())));
        codeSize->setCurrentIndex(qMax(0, codeSize->findData(t.codePx())));
        dataFamily->setCurrentIndex(qMax(0, dataFamily->findData(t.dataFamily())));
        dataSize->setCurrentIndex(qMax(0, dataSize->findData(t.dataPx())));
        padding->setCurrentIndex(qMax(0, padding->findData(t.gridPadding())));
        sideFamily->setCurrentIndex(qMax(0, sideFamily->findData(t.sidebarFamily())));
        sideSize->setCurrentIndex(qMax(0, sideSize->findData(t.sidebarPx())));
        sidePadding->setCurrentIndex(t.sidebarPadding());
        const Tint kinds[] = {Tint::Edited, Tint::Inserted, Tint::Deleted};
        for (int i = 0; i < 3; ++i) {
            const QSignalBlocker block(tints[i]);
            tints[i]->setCurrentIndex(int(tags.indexOf(shownTag(kinds[i]))));
        }
    });

    layout->addStretch();
    return page;
}

QWidget* SettingsSurface::buildTablePage() {
    QWidget* page = buildPage(tr("Table"), tr("How table data shows and is counted."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    GridOptions& options = GridOptions::instance();

    auto* striped = makeSwitch(page, "AlternatingRows", tr("Alternating row background colors"), Theme::instance().alternatingRows());
    connect(striped, &uikit::Switch::toggled, this, [](bool on) { Theme::instance().setAlternatingRows(on); });
    auto* scrollers = makeSwitch(page, "AutoHideScrollers", tr("Auto hide table scrollers"), Theme::instance().autoHideGridScrollbars());
    connect(scrollers, &uikit::Switch::toggled, this, [](bool on) { Theme::instance().setAutoHideGridScrollbars(on); });

    auto* rows = new QComboBox(page);
    rows->setObjectName(QStringLiteral("RowsPerPage"));
    rows->setAccessibleName(tr("Rows per page"));
    for (int size : GridOptions::pageSizes()) rows->addItem(QLocale().toString(size), size);
    rows->setCurrentIndex(rows->findData(options.rowsPerPage()));
    connect(rows, &QComboBox::activated, this,
            [rows](int index) { GridOptions::instance().setRowsPerPage(rows->itemData(index).toInt()); });

    auto* zone = new uikit::SegmentedControl({tr("Server"), tr("Local")}, page);
    zone->setObjectName(QStringLiteral("TimeZone"));
    zone->setAccessibleName(tr("Time zone"));
    zone->setCurrentIndex(int(options.timeZone()));
    connect(zone, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { GridOptions::instance().setTimeZone(GridOptions::TimeZone(index)); });

    auto* full = makeSwitch(page, "FullTimestamps", tr("Full timestamps"), options.fullTimestamps());
    connect(full, &uikit::Switch::toggled, this, [](bool on) { GridOptions::instance().setFullTimestamps(on); });

    auto* thousands = makeSwitch(page, "ThousandsSeparators", tr("Thousands separators"), options.thousandsSeparators());
    connect(thousands, &uikit::Switch::toggled, this,
            [](bool on) { GridOptions::instance().setThousandsSeparators(on); });

    auto* booleans = new uikit::SegmentedControl({tr("Checkbox"), tr("true / false")}, page);
    booleans->setObjectName(QStringLiteral("Booleans"));
    booleans->setAccessibleName(tr("Booleans"));
    booleans->setCurrentIndex(options.booleansAsText() ? 1 : 0);
    connect(booleans, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { GridOptions::instance().setBooleansAsText(index == 1); });

    auto* cut = new QComboBox(page);
    cut->setObjectName(QStringLiteral("LongText"));
    cut->setAccessibleName(tr("Long text"));
    for (int length : GridOptions::truncateLengths())
        cut->addItem(length == 0 ? tr("Show in full") : tr("Cut after %1 characters").arg(QLocale().toString(length)),
                     length);
    cut->setCurrentIndex(cut->findData(options.truncateAt()));
    connect(cut, &QComboBox::activated, this,
            [cut](int index) { GridOptions::instance().setTruncateAt(cut->itemData(index).toInt()); });

    auto* counting = new QComboBox(page);
    counting->setObjectName(QStringLiteral("CountThreshold"));
    counting->setAccessibleName(tr("Count rows exactly"));
    for (int rows : GridOptions::countThresholds())
        counting->addItem(rows == 0                           ? tr("Only when asked")
                          : rows == GridOptions::kCountAlways ? tr("Always")
                                                              : tr("Under %1 rows").arg(QLocale().toString(rows)),
                          rows);
    counting->setCurrentIndex(counting->findData(options.countThreshold()));
    connect(counting, &QComboBox::activated, this,
            [counting](int index) { GridOptions::instance().setCountThreshold(counting->itemData(index).toInt()); });

    auto* order = new QComboBox(page);
    order->setObjectName(QStringLiteral("DefaultOrder"));
    order->setAccessibleName(tr("Default sort"));
    order->addItems({tr("Primary key, ascending"), tr("Primary key, descending"), tr("None, as stored")});
    order->setCurrentIndex(int(options.defaultOrder()));
    connect(order, &QComboBox::activated, this,
            [](int index) { GridOptions::instance().setDefaultOrder(GridOptions::DefaultOrder(index)); });
    auto* fuzzyFields = new QComboBox(page);
    fuzzyFields->setObjectName(QStringLiteral("FieldSearchMatching"));
    fuzzyFields->setAccessibleName(tr("Row detail search"));
    fuzzyFields->addItems({tr("Fuzzy"), tr("Contains")});
    fuzzyFields->setCurrentIndex(options.fuzzyFieldSearch() ? 0 : 1);
    connect(fuzzyFields, &QComboBox::activated, this, [](int index) { GridOptions::instance().setFuzzyFieldSearch(index == 0); });
    auto* prettyJson = makeSwitch(page, "AutoPrettyJson", tr("Pretty JSON"), options.autoPrettyJson());
    connect(prettyJson, &uikit::Switch::toggled, this, [](bool on) { GridOptions::instance().setAutoPrettyJson(on); });
    auto* wkt = makeSwitch(page, "GeometryAsWkt", tr("Convert PostGIS geometry to WKT"), options.geometryAsWkt());
    connect(wkt, &uikit::Switch::toggled, this, [](bool on) { GridOptions::instance().setGeometryAsWkt(on); });

    auto* pin = makeSwitch(page, "PinPrimaryKey", tr("Pin primary key"), options.pinPrimaryKey());
    connect(pin, &uikit::Switch::toggled, this, [](bool on) { GridOptions::instance().setPinPrimaryKey(on); });

    addSection(page, tr("Data Rendering"));
    uikit::FormGroup* rendering = addGroup(page);
    rendering->addSettingRow(tr("Alternating row background colors"), striped);
    rendering->addSettingRow(tr("Auto hide table scrollers"), scrollers, tr("When off, a grid's scroll bars stay in view."));
    rendering->addSettingRow(tr("Count rows exactly"), counting, tr("Bigger tables show an estimate; click it to count."));
    rendering->addSettingRow(tr("Convert PostGIS geometry to WKT"), wkt, tr("PostGIS values read as POINT(1 2), not hex."));

    addSection(page, tr("Values"));
    auto* group = new uikit::FormGroup(page);
    group->setMaximumWidth(kPageMaxWidth);
    group->addSettingRow(tr("Rows per page"), rows, tr("Fetched at a time, for tables and query results."));
    group->addSettingRow(tr("Time zone"), zone, tr("Local converts timestamps that carry a zone."));
    group->addSettingRow(tr("Full timestamps"), full, tr("Adds fractions of a second and the offset."));
    group->addSettingRow(tr("Thousands separators"), thousands, tr("Copy and export keep the plain number."));
    group->addSettingRow(tr("Booleans"), booleans);
    group->addSettingRow(tr("Long text"), cut, tr("The row detail and copy always give it in full."));
    group->addSettingRow(tr("Pin primary key"), pin, tr("Any column can be pinned from its header's menu."));
    group->addSettingRow(tr("Default sort"), order, tr("For tables you haven't sorted. None keeps the order rows are stored in."));
    group->addSettingRow(tr("Row detail search"), fuzzyFields, tr("Fuzzy finds order_lines from ordli."));
    group->addSettingRow(tr("Pretty JSON"), prettyJson, tr("Indents JSON in the row detail and Quick Look."));
    layout->addWidget(group);

    FilterOptions& filters = FilterOptions::instance();
    const auto choice = [page](const char* name, const QString& accessible, const QStringList& items, int current) {
        auto* box = new QComboBox(page);
        box->setObjectName(QString::fromLatin1(name));
        box->setAccessibleName(accessible);
        box->addItems(items);
        box->setCurrentIndex(current);
        return box;
    };
    auto* filterColumn = choice("FilterDefaultColumn", tr("Default filter column"),
                                {tr("Primary key"), tr("Any column"), tr("Raw SQL")}, int(filters.defaultColumn()));
    connect(filterColumn, &QComboBox::activated, this,
            [](int index) { FilterOptions::instance().setDefaultColumn(FilterOptions::Column(index)); });
    auto* filterOp = choice("FilterDefaultOperator", tr("Default filter operator"), {QStringLiteral("="), tr("Contains")},
                            filters.defaultOp() == rowan::FilterOp::Contains ? 1 : 0);
    connect(filterOp, &QComboBox::activated, this, [](int index) {
        FilterOptions::instance().setDefaultOp(index == 1 ? rowan::FilterOp::Contains : rowan::FilterOp::Equal);
    });
    auto* filterSort = choice("FilterColumnOrder", tr("Filter column order"), {tr("Table order"), tr("By name")},
                              filters.sortColumnsByName() ? 1 : 0);
    connect(filterSort, &QComboBox::activated, this, [](int index) { FilterOptions::instance().setSortColumnsByName(index == 1); });
    auto* filterShow = choice("FilterVisibility", tr("Filter bar"),
                              {tr("Remember per table"), tr("Always show"), tr("Always hide")}, int(filters.visibility()));
    connect(filterShow, &QComboBox::activated, this,
            [](int index) { FilterOptions::instance().setVisibility(FilterOptions::Visibility(index)); });
    addSection(page, tr("Filters"));
    auto* filterGroup = new uikit::FormGroup(page);
    filterGroup->setMaximumWidth(kPageMaxWidth);
    filterGroup->addSettingRow(tr("Filter column"), filterColumn, tr("Where a new filter starts."));
    filterGroup->addSettingRow(tr("Filter operator"), filterOp);
    filterGroup->addSettingRow(tr("Column order"), filterSort, tr("In the filter's column menu."));
    filterGroup->addSettingRow(tr("Filter bar"), filterShow, tr("Remembered tables keep their filters too."));
    layout->addWidget(filterGroup);

    layout->addStretch();
    return page;
}

QWidget* SettingsSurface::buildEditorPage() {
    QWidget* page = buildPage(tr("Editor"), tr("Writing SQL in query tabs."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    CompletionOptions& options = CompletionOptions::instance();

    auto* typing = new uikit::Switch(page);
    typing->setObjectName(QStringLiteral("SuggestWhileTyping"));
    typing->setAccessibleName(tr("Suggest while typing"));
    typing->setChecked(options.suggestWhileTyping());
    connect(typing, &uikit::Switch::toggled, this, [](bool on) { CompletionOptions::instance().setSuggestWhileTyping(on); });

    auto* keywordCase = new uikit::SegmentedControl({tr("UPPER"), tr("lower"), tr("As Typed")}, page);
    keywordCase->setObjectName(QStringLiteral("KeywordCase"));
    keywordCase->setAccessibleName(tr("Suggestion keyword case"));
    keywordCase->setCurrentIndex(int(options.keywordCase()));
    connect(keywordCase, &uikit::SegmentedControl::currentChanged, this, [](int index) {
        CompletionOptions::instance().setKeywordCase(rowan::completion::KeywordCase(index));
    });


    EditorOptions& editor = EditorOptions::instance();
    QStringList sizes;
    for (int size : EditorOptions::tabSizes()) sizes.append(QString::number(size));
    auto* tabs = new uikit::SegmentedControl(sizes, page);
    tabs->setObjectName(QStringLiteral("TabSize"));
    tabs->setAccessibleName(tr("Tab size"));
    tabs->setCurrentIndex(int(EditorOptions::tabSizes().indexOf(editor.tabSize())));
    connect(tabs, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { EditorOptions::instance().setTabSize(EditorOptions::tabSizes().value(index, 4)); });
    auto* spaces = makeSwitch(page, "InsertSpaces", tr("Insert spaces"), editor.insertSpaces());
    connect(spaces, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setInsertSpaces(on); });
    auto* close = makeSwitch(page, "AutoClose", tr("Auto-close brackets and quotes"), editor.autoClose());
    connect(close, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setAutoClose(on); });
    auto* line = makeSwitch(page, "HighlightLine", tr("Highlight current line"), editor.highlightCurrentLine());
    connect(line, &uikit::Switch::toggled, this,
            [](bool on) { EditorOptions::instance().setHighlightCurrentLine(on); });
    auto* invisibles = makeSwitch(page, "ShowInvisibles", tr("Show invisible characters"), editor.showInvisibles());
    connect(invisibles, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setShowInvisibles(on); });
    auto* binding = new uikit::SegmentedControl({tr("Standard"), tr("Vim")}, page);
    binding->setObjectName(QStringLiteral("KeyBinding"));
    binding->setAccessibleName(tr("Key binding"));
    binding->setCurrentIndex(editor.vimMode() ? 1 : 0);
    connect(binding, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { EditorOptions::instance().setVimMode(index == 1); });
    auto* vimClipboard = makeSwitch(page, "VimClipboard", tr("Use the system clipboard"), editor.vimSystemClipboard());
    connect(vimClipboard, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setVimSystemClipboard(on); });
    auto* vimScroll = makeSwitch(page, "VimScroll", tr("Ctrl+D and Ctrl+U scroll"), editor.vimTakesScroll());
    connect(vimScroll, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setVimTakesScroll(on); });
    auto* vimRedo = makeSwitch(page, "VimRedo", tr("Ctrl+R redoes"), editor.vimTakesRedo());
    connect(vimRedo, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setVimTakesRedo(on); });
    auto* vimFile = new QPushButton(tr("Open rowan.vimrc"), page);
    vimFile->setObjectName(QStringLiteral("VimSettingsFile"));
    connect(vimFile, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(VimConfig::instance().ensureFile()));
    });
    auto* vimProblems = new QLabel(page);
    vimProblems->setObjectName(QStringLiteral("VimSettingsProblems"));
    vimProblems->setProperty("role", "danger");
    vimProblems->setWordWrap(true);
    const auto showProblems = [vimProblems] {
        const QStringList problems = VimConfig::instance().problems;
        vimProblems->setText(problems.isEmpty() ? QString()
                                                : tr("Lines Rowan doesn't understand: %1").arg(problems.join(QStringLiteral("; "))));
        vimProblems->setVisible(!problems.isEmpty());
    };
    showProblems();
    connect(&VimConfig::instance(), &VimConfig::changed, vimProblems, showProblems);
    auto* completeKey = new uikit::SegmentedControl({tr("Enter or Tab"), tr("Enter"), tr("Tab")}, page);
    completeKey->setObjectName(QStringLiteral("CompleteKey"));
    completeKey->setAccessibleName(tr("Accept suggestions with"));
    completeKey->setCurrentIndex(int(editor.completeKey()));
    connect(completeKey, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { EditorOptions::instance().setCompleteKey(EditorOptions::CompleteKey(index)); });

    auto* formatCase = new uikit::SegmentedControl({tr("UPPER"), tr("lower"), tr("As Typed")}, page);
    formatCase->setObjectName(QStringLiteral("FormatKeywords"));
    formatCase->setAccessibleName(tr("Format keyword case"));
    formatCase->setCurrentIndex(int(editor.formatKeywords()));
    connect(formatCase, &uikit::SegmentedControl::currentChanged, this, [](int index) {
        EditorOptions::instance().setFormatKeywords(rowan::sqlformat::KeywordCase(index));
    });
    auto* layoutType = new uikit::SegmentedControl({tr("Standard"), tr("Tabular Left"), tr("Tabular Right")}, page);
    layoutType->setObjectName(QStringLiteral("FormatLayout"));
    layoutType->setAccessibleName(tr("Indent type"));
    layoutType->setCurrentIndex(int(editor.formatLayout()));
    connect(layoutType, &uikit::SegmentedControl::currentChanged, this, [](int index) {
        EditorOptions::instance().setFormatLayout(rowan::sqlformat::Layout(index));
    });
    auto* commas = new uikit::SegmentedControl({tr("Trailing"), tr("Leading")}, page);
    commas->setObjectName(QStringLiteral("FormatCommas"));
    commas->setAccessibleName(tr("Commas"));
    commas->setCurrentIndex(editor.leadingCommas() ? 1 : 0);
    connect(commas, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { EditorOptions::instance().setLeadingCommas(index == 1); });

    auto* autosave = makeSwitch(page, "AutoSaveQueries", tr("Automatically save queries while editing"),
                                rowan::QueryLibrary::instance().autosave());
    connect(autosave, &uikit::Switch::toggled, this, [](bool on) { rowan::QueryLibrary::instance().setAutosave(on); });
    connect(&rowan::QueryLibrary::instance(), &rowan::QueryLibrary::autosaveChanged, autosave, [autosave](bool on) {
        const QSignalBlocker block(autosave);
        autosave->setChecked(on);
    });
    auto* results = new uikit::SegmentedControl({tr("Split into Tabs"), tr("Append in One Tab")}, page);
    results->setObjectName(QStringLiteral("ResultView"));
    results->setAccessibleName(tr("Results"));
    results->setCurrentIndex(editor.splitResults() ? 0 : 1);
    connect(results, &uikit::SegmentedControl::currentChanged, this,
            [](int index) { EditorOptions::instance().setSplitResults(index == 0); });
    auto* stop = makeSwitch(page, "ReturnOnError", tr("Return on error"), editor.returnOnError());
    connect(stop, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setReturnOnError(on); });
    // The run bar's gear changes these too.
    connect(&EditorOptions::instance(), &EditorOptions::changed, page, [results, stop] {
        const QSignalBlocker a(results), b(stop);
        results->setCurrentIndex(EditorOptions::instance().splitResults() ? 0 : 1);
        stop->setChecked(EditorOptions::instance().returnOnError());
    });

    addSection(page, tr("SQL Editor"));
    auto* group = new uikit::FormGroup(page);
    group->setMaximumWidth(kPageMaxWidth);
    group->addSettingRow(tr("Automatically save queries while editing"), autosave,
                         tr("A saved query's file is written as you type, with no dot on its tab."));
    group->addSettingRow(tr("Results"), results, tr("For a run with more than one statement."));
    group->addSettingRow(tr("Return on error"), stop, tr("Stops at the first statement that fails."));
    group->addSettingRow(tr("Key binding"), binding, tr("Vim's modes and commands in the SQL editor. Ctrl+Enter still runs."));
    // Vim's own options, shown while it's on.
    QList<QWidget*> vimRows;
    vimRows.append(group->addSettingRow(tr("Vim: use the system clipboard"), vimClipboard,
                                        tr("Every yank and delete goes to the Windows clipboard, and p puts what's there. When off, use \"+.")));
    vimRows.append(group->addSettingRow(tr("Vim: Ctrl+D and Ctrl+U scroll"), vimScroll,
                                        tr("When off, they're Rowan's Select Next Occurrence.")));
    vimRows.append(group->addSettingRow(tr("Vim: Ctrl+R redoes"), vimRedo, tr("When off, it's Rowan's Reload Workspace.")));
    vimRows.append(group->addSettingRow(tr("Vim settings file"), vimFile,
                                        tr("Mappings like imap jk <Esc>. Saved changes apply at once.")));
    layout->addWidget(vimProblems);
    const auto showVimRows = [vimRows, binding] {
        for (QWidget* row : vimRows)
            if (row) row->setVisible(EditorOptions::instance().vimMode());
        binding->setCurrentIndex(EditorOptions::instance().vimMode() ? 1 : 0);  // turned on elsewhere too
    };
    showVimRows();
    connect(&EditorOptions::instance(), &EditorOptions::changed, page, showVimRows);
    group->addSettingRow(tr("Indent width"), tabs);
    group->addSettingRow(tr("Indent with spaces"), spaces, tr("When off, Tab types a real tab."));
    group->addSettingRow(tr("Auto-close brackets"), close, tr("Quotes too. Typing the closing one steps past it."));
    group->addSettingRow(tr("Highlight current line"), line);
    group->addSettingRow(tr("Show invisible characters"), invisibles, tr("Spaces, tabs and line ends, drawn faintly."));
    group->addSettingRow(tr("Suggest while typing"), typing,
                         tr("Ctrl+Space shows suggestions anytime. Tab or Enter accepts one."));
    group->addSettingRow(tr("Suggestion keyword case"), keywordCase);
    group->addSettingRow(tr("Accept suggestions with"), completeKey,
                         tr("A list that opens by itself always takes Tab."));
    layout->addWidget(group);

    auto* formatTitle = new QLabel(tr("FORMAT SQL"), page);
    formatTitle->setFont(uikit::font(FontRole::SectionLabel));
    formatTitle->setProperty("role", "secondary");
    auto* formatKeys = new QLabel(tr("%1 beautifies the selection, or the statement at the cursor; %2 puts it on one line.")
                                      .arg(uikit::keyText(QKeySequence(Qt::CTRL | Qt::Key_I)),
                                           uikit::keyText(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I))),
                                  page);
    formatKeys->setObjectName(QStringLiteral("FormatShortcut"));
    formatKeys->setFont(uikit::font(FontRole::Status));
    formatKeys->setProperty("role", "secondary");
    auto* formatHeading = new QHBoxLayout;
    formatHeading->setSpacing(metric::s8);
    formatHeading->addWidget(formatTitle);
    formatHeading->addWidget(formatKeys);
    formatHeading->addStretch();
    layout->addSpacing(metric::s16);
    layout->addLayout(formatHeading);
    layout->addSpacing(metric::s4);
    auto* formatGroup = new uikit::FormGroup(page);
    formatGroup->setMaximumWidth(kPageMaxWidth);
    formatGroup->addSettingRow(tr("Indent type"), layoutType, tr("Tabular always indents 10 spaces."));
    formatGroup->addSettingRow(tr("Keyword case"), formatCase);
    formatGroup->addSettingRow(tr("Commas"), commas, tr("Trailing ends a line with the comma; leading starts the next."));
    layout->addWidget(formatGroup);

    // Query parameters, also under the run bar's gear.
    auto* params = makeSwitch(page, "QueryParams", tr("Enable query params"), editor.queryParams());
    connect(params, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setQueryParams(on); });
    using rowan::queryparams::Format;
    const QList<Format> formats{Format::Colon, Format::Percent, Format::Question, Format::DollarBraces, Format::Dollar,
                                Format::DoubleBraces};
    QStringList formatNames;
    for (Format format : formats) formatNames.append(rowan::queryparams::example(format));
    auto* paramFormat = new uikit::SegmentedControl(formatNames, page);
    paramFormat->setObjectName(QStringLiteral("ParamFormat"));
    paramFormat->setAccessibleName(tr("Parameter format"));
    paramFormat->setFont(uikit::font(FontRole::Data));
    paramFormat->setCurrentIndex(int(formats.indexOf(editor.paramFormat())));
    connect(paramFormat, &uikit::SegmentedControl::currentChanged, this, [formats](int index) {
        if (index >= 0 && index < formats.size()) EditorOptions::instance().setParamFormat(formats[index]);
    });
    auto* inStrings = makeSwitch(page, "ParamsInStrings", tr("Look inside quoted strings"), editor.paramsInStrings());
    connect(inStrings, &uikit::Switch::toggled, this, [](bool on) { EditorOptions::instance().setParamsInStrings(on); });
    auto* paramsTitle = new QLabel(tr("QUERY PARAMETERS"), page);
    paramsTitle->setFont(uikit::font(FontRole::SectionLabel));
    paramsTitle->setProperty("role", "secondary");
    layout->addSpacing(metric::s16);
    layout->addWidget(paramsTitle);
    layout->addSpacing(metric::s4);
    auto* paramsGroup = new uikit::FormGroup(page);
    paramsGroup->setMaximumWidth(kPageMaxWidth);
    paramsGroup->addSettingRow(tr("Enable query params"), params,
                               tr("Placeholders ask for a value before running; values are bound, never pasted in."));
    paramsGroup->addSettingRow(tr("Format"), paramFormat);
    paramsGroup->addSettingRow(tr("Look inside quoted strings"), inStrings,
                               tr("Finds placeholders in '…' too; the value goes in escaped."));
    layout->addWidget(paramsGroup);
    // The gear's menu changes the same options; this follows it.
    const auto syncParams = [params, paramFormat, inStrings, formats] {
        const EditorOptions& options = EditorOptions::instance();
        const QSignalBlocker a(params), b(paramFormat), c(inStrings);
        params->setChecked(options.queryParams());
        paramFormat->setCurrentIndex(int(formats.indexOf(options.paramFormat())));
        inStrings->setChecked(options.paramsInStrings());
        paramFormat->setEnabled(options.queryParams());
        inStrings->setEnabled(options.queryParams());
    };
    syncParams();
    connect(&EditorOptions::instance(), &EditorOptions::changed, page, syncParams);

    layout->addStretch();
    return page;
}

QWidget* SettingsSurface::buildSecurityPage() {
    QWidget* page = buildPage(tr("Security"), tr("Guards against the mistakes everyone makes once, and a passcode."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    SafetyOptions& options = SafetyOptions::instance();

    auto* confirm = makeSwitch(page, "ConfirmUnfiltered", tr("Confirm UPDATE and DELETE without WHERE"),
                               options.confirmUnfiltered());
    connect(confirm, &uikit::Switch::toggled, this, [](bool on) { SafetyOptions::instance().setConfirmUnfiltered(on); });

    auto* timeout = new QComboBox(page);
    timeout->setObjectName(QStringLiteral("StatementTimeout"));
    timeout->setAccessibleName(tr("Statement timeout"));
    for (int seconds : SafetyOptions::timeouts()) {
        const QString label = seconds == 0      ? tr("Never")
                              : seconds < 60    ? tr("%1 seconds").arg(seconds)
                              : seconds == 60   ? tr("1 minute")
                                                : tr("%1 minutes").arg(seconds / 60);
        timeout->addItem(label, seconds);
    }
    timeout->setCurrentIndex(timeout->findData(options.statementTimeout()));
    connect(timeout, &QComboBox::activated, this,
            [timeout](int index) { SafetyOptions::instance().setStatementTimeout(timeout->itemData(index).toInt()); });

    auto* safeMode = new QComboBox(page);
    safeMode->setObjectName(QStringLiteral("DefaultSafeMode"));
    safeMode->setAccessibleName(tr("Default Safe Mode for new connection"));
    for (rowan::SafeMode level : {rowan::SafeMode::Silent, rowan::SafeMode::Alert1, rowan::SafeMode::Alert2,
                                  rowan::SafeMode::Safe1, rowan::SafeMode::Safe2})
        safeMode->addItem(connectiontags::safeModeTitle(level), int(level));
    safeMode->setCurrentIndex(safeMode->findData(int(options.defaultSafeMode())));
    connect(safeMode, &QComboBox::activated, this, [safeMode](int index) {
        SafetyOptions::instance().setDefaultSafeMode(rowan::SafeMode(safeMode->itemData(index).toInt()));
    });

    addSection(page, tr("Safe Mode"));
    auto* group = new uikit::FormGroup(page);
    group->setMaximumWidth(kPageMaxWidth);
    group->addSettingRow(tr("Default Safe Mode for new connection"), safeMode,
                         tr("Alert modes ask before a query is sent; Safe modes also want the database password."));
    group->addSettingRow(tr("Confirm writes without WHERE"), confirm,
                         tr("Asks before an UPDATE or DELETE changes every row."));
    group->addSettingRow(tr("Statement timeout"), timeout, tr("The server stops a runaway query. Doesn't apply to exports."));
    layout->addWidget(group);

    // Passcode, under Security.
    PasscodeLock& lock = PasscodeLock::instance();
    passcodeSwitch_ = makeSwitch(page, "Passcode", tr("Enable passcode"), lock.isEnabled());
    connect(passcodeSwitch_, &uikit::Switch::toggled, this, [this](bool on) {
        if (on == PasscodeLock::instance().isEnabled()) return;  // set back after a cancel
        if (on) turnPasscodeOn();
        else turnPasscodeOff();
    });
    changePasscode_ = new QPushButton(tr("Change Passcode…"), page);
    changePasscode_->setObjectName(QStringLiteral("ChangePasscode"));
    connect(changePasscode_, &QPushButton::clicked, this, [this] { changePasscode(); });
    auto* autoLock = new QComboBox(page);
    autoLock_ = autoLock;
    autoLock->setObjectName(QStringLiteral("AutoLock"));
    autoLock->setAccessibleName(tr("Auto lock if away for"));
    for (int seconds : PasscodeLock::autoLockChoices()) {
        const int minutes = seconds / 60, hours = seconds / 3600;
        autoLock->addItem(seconds < 3600 ? (minutes == 1 ? tr("1 minute") : tr("%1 minutes").arg(minutes))
                                         : (hours == 1 ? tr("1 hour") : tr("%1 hours").arg(hours)),
                          seconds);
    }
    autoLock->setCurrentIndex(autoLock->findData(lock.autoLockSeconds()));
    connect(autoLock, &QComboBox::activated, this,
            [autoLock](int index) { PasscodeLock::instance().setAutoLockSeconds(autoLock->itemData(index).toInt()); });
    addSection(page, tr("Passcode"));
    auto* passcode = new uikit::FormGroup(page);
    passcode->setMaximumWidth(kPageMaxWidth);
    passcode->addSettingRow(tr("Enable passcode"), passcodeSwitch_,
                            tr("Asks for it when Rowan opens and after it's been away. Queries keep running while locked."));
    passcode->addSettingRow(tr("Passcode"), changePasscode_);
    passcode->addSettingRow(tr("Auto lock if away for"), autoLock);
    layout->addWidget(passcode);
    connect(&lock, &PasscodeLock::changed, this, &SettingsSurface::updatePasscodeRows);
    updatePasscodeRows();

    auto* hint = new QLabel(tr("Safe Mode, read-only and tags are set for each connection, in Edit Connection. Safe Mode "
                               "can also be changed from the toolbar's shield."),
                            page);
    hint->setProperty("role", "secondary");
    hint->setWordWrap(true);
    hint->setMaximumWidth(kPageMaxWidth);
    layout->addWidget(hint);
    layout->addStretch();
    return page;
}

std::function<QString(const QString&, const QString&)>& SettingsSurface::folderChooser() {
    static std::function<QString(const QString&, const QString&)> chooser = [](const QString& title, const QString& start) {
        return QFileDialog::getExistingDirectory(QApplication::activeWindow(), title, start);
    };
    return chooser;
}

// Connections: sources whose connections join the list, and where saved
// queries and history are kept.
QWidget* SettingsSurface::buildConnectionsPage() {
    QWidget* page = buildPage(tr("Connections"), tr("Where connections, saved queries and history come from."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());

    addSection(page, tr("Connection Sources"));
    auto* holder = new QWidget(page);
    holder->setObjectName(QStringLiteral("ConnectionSources"));
    auto* holderLayout = new QVBoxLayout(holder);
    holderLayout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(holder);
    auto* add = new QPushButton(tr("Add Source…"), page);
    add->setObjectName(QStringLiteral("AddConnectionSource"));
    auto* addRow = new QHBoxLayout;
    addRow->addWidget(add);
    addRow->addStretch();
    layout->addSpacing(metric::s8);
    layout->addLayout(addRow);

    // Rebuilt after every change: Local first, then each source with its name, folder and Remove.
    auto fill = std::make_shared<std::function<void()>>();
    *fill = [this, holder, holderLayout, fill] {
        while (QLayoutItem* item = holderLayout->takeAt(0)) {
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        auto* group = new uikit::FormGroup(holder);
        group->setMaximumWidth(kPageMaxWidth);
        holderLayout->addWidget(group);
        auto* local = new QLabel(tr("This computer"), group);
        local->setProperty("role", "secondary");
        group->addSettingRow(tr("Local"), local, QDir::toNativeSeparators(QFileInfo(rowan::ProfileStore::defaultPath()).absolutePath()));
        const QList<rowan::ConnectionSource> sources = rowan::ProfileStore::sources();
        for (int i = 0; i < sources.size(); ++i) {
            auto* name = new QLineEdit(sources[i].name, group);
            name->setObjectName(QStringLiteral("SourceName"));
            name->setAccessibleName(tr("Source name"));
            name->setMaximumWidth(name->fontMetrics().horizontalAdvance(QLatin1Char('M')) * kSourceNameChars);
            auto* folder = new QPushButton(tr("Folder…"), group);
            folder->setObjectName(QStringLiteral("SourceFolder"));
            auto* remove = new QPushButton(tr("Remove"), group);
            remove->setObjectName(QStringLiteral("RemoveSource"));
            remove->setToolTip(tr("Takes it off the list. Its folder and files stay where they are."));
            auto* controls = new QHBoxLayout;
            controls->addWidget(name);
            controls->addWidget(folder);
            controls->addWidget(remove);
            group->addSettingRow(tr("Source"), controls, QDir::toNativeSeparators(sources[i].folder));
            connect(name, &QLineEdit::editingFinished, this, [this, i, name, fill] {
                QList<rowan::ConnectionSource> all = rowan::ProfileStore::sources();
                const QString clean = name->text().trimmed().remove(u'/');
                if (i >= all.size() || clean.isEmpty() || clean == all[i].name) {
                    if (i < all.size()) name->setText(all[i].name);
                    return;
                }
                all[i].name = clean;
                rowan::ProfileStore::setSources(all);
                emit connectionSourcesChanged();
                QTimer::singleShot(0, this, *fill);
            });
            connect(folder, &QPushButton::clicked, this, [this, i, fill] {
                QList<rowan::ConnectionSource> all = rowan::ProfileStore::sources();
                if (i >= all.size()) return;
                const QString chosen = folderChooser()(tr("Choose the Source's Folder"), all[i].folder);
                if (chosen.isEmpty()) return;
                all[i].folder = chosen;
                rowan::ProfileStore::setSources(all);
                emit connectionSourcesChanged();
                (*fill)();
            });
            connect(remove, &QPushButton::clicked, this, [this, i, fill] {
                QList<rowan::ConnectionSource> all = rowan::ProfileStore::sources();
                if (i >= all.size()) return;
                all.removeAt(i);
                rowan::ProfileStore::setSources(all);
                emit connectionSourcesChanged();
                QTimer::singleShot(0, this, *fill);
            });
        }
    };
    (*fill)();
    connect(add, &QPushButton::clicked, this, [this, fill] {
        const QString chosen = folderChooser()(tr("Choose a Folder of Connections"), QDir::homePath());
        if (chosen.isEmpty()) return;
        QList<rowan::ConnectionSource> all = rowan::ProfileStore::sources();
        // Named for its folder, kept apart from the others' names.
        QString name = QFileInfo(chosen).fileName().remove(u'/');
        if (name.isEmpty()) name = tr("Shared");
        QString unique = name;
        for (int n = 2; std::any_of(all.begin(), all.end(), [&](const auto& s) { return s.name.compare(unique, Qt::CaseInsensitive) == 0; }); ++n)
            unique = QStringLiteral("%1 %2").arg(name).arg(n);
        all.append({unique, chosen});
        rowan::ProfileStore::setSources(all);
        emit connectionSourcesChanged();
        (*fill)();
    });

    // Queries/History: one folder for both.
    addSection(page, tr("Queries and History"));
    uikit::FormGroup* storage = addGroup(page);
    auto* choose = new QPushButton(tr("Choose…"), page);
    choose->setObjectName(QStringLiteral("ChooseStorageFolder"));
    auto* reset = new QPushButton(tr("Restore Default"), page);
    reset->setObjectName(QStringLiteral("RestoreStorageFolder"));
    auto* problem = new QLabel(page);
    problem->setObjectName(QStringLiteral("StorageProblem"));
    problem->setProperty("role", "danger");
    problem->setWordWrap(true);
    problem->hide();
    // Typed in place: Return moves there, empty is the default.
    auto* path = new QLineEdit(page);
    path->setObjectName(QStringLiteral("StorageFolderField"));
    path->setAccessibleName(tr("Folder for queries and history"));
    path->setPlaceholderText(QDir::toNativeSeparators(rowan::storage::defaultFolder()));
    path->setFixedWidth(kPathFieldWidth);
    auto* controls = new QHBoxLayout;
    controls->addWidget(choose);
    controls->addWidget(reset);
    QWidget* row = storage->addSettingRow(tr("Folder"), controls, rowan::storage::folder());
    storage->addSettingRow(tr("Path"), path, tr("Type a folder and press Enter. Leave it empty for the default."));
    auto* where = row->findChild<QLabel*>(QStringLiteral("SettingHint"));
    if (where) where->setObjectName(QStringLiteral("StorageFolder"));
    const auto show = [where, reset, path] {
        const QString folder = rowan::storage::folder();
        const bool own = QDir::cleanPath(folder).compare(QDir::cleanPath(rowan::storage::defaultFolder()), Qt::CaseInsensitive) != 0;
        path->setText(own ? QDir::toNativeSeparators(folder) : QString());
        if (where) {
            where->setText(QDir::toNativeSeparators(folder));
            where->setToolTip(QDir::toNativeSeparators(folder));
        }
        reset->setEnabled(QDir::cleanPath(folder).compare(QDir::cleanPath(rowan::storage::defaultFolder()), Qt::CaseInsensitive) != 0);
    };
    show();
    const auto moveTo = [show, problem](const QString& folder) {
        const QString error = rowan::storage::moveTo(folder);
        problem->setText(error);
        problem->setVisible(!error.isEmpty());
        show();
    };
    connect(choose, &QPushButton::clicked, this, [moveTo] {
        const QString chosen = folderChooser()(tr("Choose a Folder for Queries and History"), rowan::storage::folder());
        if (!chosen.isEmpty()) moveTo(chosen);
    });
    connect(reset, &QPushButton::clicked, this, [moveTo] { moveTo({}); });
    connect(path, &QLineEdit::returnPressed, this, [moveTo, path] {
        const QString typed = QDir::fromNativeSeparators(path->text().trimmed());
        moveTo(typed);  // empty: back to the default
    });
    auto* note = new QLabel(tr("Saved queries go in its Queries folder, history beside them. What's here now moves along "
                               "when the new folder has none of its own."),
                            page);
    note->setProperty("role", "secondary");
    note->setWordWrap(true);
    note->setMaximumWidth(kPageMaxWidth);
    layout->addWidget(note);
    layout->addWidget(problem);

    layout->addStretch();
    return page;
}

// Every page but the Keymap (which has its own search) and About: rows whose label or
// hint holds the text stay; groups and sections left empty go; so do pages with none,
// from the category list, which moves to the first page that has some.
void SettingsSurface::filterSettings(const QString& typed) {
    const QString text = typed.trimmed();
    int firstHit = -1;
    for (int i = 0; i < pages_->count(); ++i) {
        if (i == int(Category::Keymap) || i == int(Category::About)) {
            categories_->item(i)->setHidden(!text.isEmpty());
            continue;
        }
        QWidget* page = pages_->widget(i);
        if (auto* scroll = qobject_cast<QScrollArea*>(page)) page = scroll->widget();
        int hits = 0;
        for (QLabel* label : page->findChildren<QLabel*>(QStringLiteral("SettingLabel"))) {
            QWidget* row = label->parentWidget();
            const auto* hint = row->findChild<QLabel*>(QStringLiteral("SettingHint"));
            const bool match = text.isEmpty() || label->text().contains(text, Qt::CaseInsensitive) ||
                               (hint && hint->text().contains(text, Qt::CaseInsensitive));
            row->setVisible(match);
            hits += match ? 1 : 0;
        }
        // Each group with the section heading above it, in the page's order.
        if (QLayout* layout = page->layout()) {
            QWidget* heading = nullptr;
            for (int k = 0; k < layout->count(); ++k) {
                QWidget* w = layout->itemAt(k)->widget();
                if (!w) continue;
                if (w->objectName() == u"SettingsSection") {
                    heading = w;
                } else if (auto* group = qobject_cast<uikit::FormGroup*>(w)) {
                    bool any = false;
                    for (QLabel* label : group->findChildren<QLabel*>(QStringLiteral("SettingLabel")))
                        any = any || !label->parentWidget()->isHidden();
                    group->setVisible(any);
                    if (heading) heading->setVisible(any);
                    heading = nullptr;
                }
            }
        }
        categories_->item(i)->setHidden(!text.isEmpty() && hits == 0);
        if (hits > 0 && firstHit < 0) firstHit = i;
    }
    if (!text.isEmpty() && categories_->item(categories_->currentRow())->isHidden() && firstHit >= 0)
        categories_->setCurrentRow(firstHit);
}

ActionRegistry* SettingsSurface::registry() const { return registry_; }

void SettingsSurface::setRegistry(ActionRegistry* registry) {
    registry_ = registry;
    refreshKeymap();
}

// Every action with a shortcut, by area, read from the window so the list can't go stale.
void SettingsSurface::openAt(Category category) {
    finishPages();
    categories_->setCurrentRow(int(category));
    slideOpen();
}

QList<SettingsSurface::Shortcut> SettingsSurface::shortcuts() const {
    QList<Shortcut> out;
    QSet<QString> seen;
    for (QAction* action : host()->findChildren<QAction*>()) {
        const QString area = action->property("area").toString();
        if (area.isEmpty()) continue;
        for (const QKeySequence& keys : action->shortcuts()) {
            const QString text = uikit::keyText(keys);
            const QString name = action->text().remove(u'&').remove(QChar(0x2026));
            if (text.isEmpty() || seen.contains(name + text)) continue;
            seen.insert(name + text);
            out.append({area, name, text});
        }
    }
    for (const auto& [name, key] : ActionRegistry::editorKeys())
        out.append({tr("SQL Editor"), name, uikit::keyText(key)});
    const QStringList order{tr("General"), tr("File"), tr("Edit"), tr("View"), tr("Connection"), tr("Navigate"), tr("SQL Editor")};
    std::stable_sort(out.begin(), out.end(), [&](const Shortcut& a, const Shortcut& b) {
        return order.indexOf(a.area) < order.indexOf(b.area);
    });
    return out;
}

QWidget* SettingsSurface::buildKeymapPage() {
    QWidget* page = buildPage(tr("Keymap"), tr("Click a shortcut and press the new keys. Delete clears it; Esc leaves it as it was."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    auto* search = new uikit::SearchField(page);
    search->setObjectName(QStringLiteral("ShortcutSearch"));
    search->setPlaceholderText(tr("Search shortcuts"));
    auto* restore = new QPushButton(tr("Restore Defaults"), page);
    restore->setObjectName(QStringLiteral("KeymapRestoreDefaults"));
    // Every shortcut the user set goes at once, so it asks first.
    connect(restore, &QPushButton::clicked, this, [this] {
        if (!keymapConfirm_) keymapConfirm_ = new ConfirmSheet(host());
        keymapConfirm_->ask(tr("Restore every shortcut to its default?"),
                            tr("Shortcuts you've changed go back to Rowan's own. This can't be undone."),
                            {tr("Cancel"), tr("Restore Defaults")}, [](int choice) {
            if (choice == 1) ActionRegistry::restoreDefaults();
        }, 1);
    });
    restore->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // The field's and button's bodies, not their focus rings, on the column's edges.
    auto* top = new uikit::ButtonRow;
    top->addWidget(search);
    top->addStretch();
    top->addWidget(restore);
    layout->addLayout(top);
    keymapNote_ = new QLabel(page);
    keymapNote_->setObjectName(QStringLiteral("KeymapNote"));
    keymapNote_->setProperty("role", "warning");
    keymapNote_->setWordWrap(true);
    keymapNote_->setMaximumWidth(kPageMaxWidth);
    keymapNote_->hide();
    layout->addWidget(keymapNote_);
    layout->addSpacing(metric::s12);

    auto* scroll = new QScrollArea(page);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    layout->addWidget(scroll, 1);

    // Rebuilt from the registry each time, filtered by the search; the scroll position stays.
    const auto fill = [this, scroll, search] {
        const int at = scroll->verticalScrollBar()->value();
        auto* list = new QWidget;
        list->setObjectName(QStringLiteral("ShortcutList"));
        auto* rows = new QVBoxLayout(list);
        rows->setContentsMargins(0, 0, metric::s16, 0);
        rows->setSpacing(metric::s4);
        const QString needle = search->text().trimmed();
        QString area;
        uikit::FormGroup* group = nullptr;
        int shown = 0;
        const auto heading = [&](const QString& title) {
            auto* label = new QLabel(title.toUpper(), list);
            label->setFont(uikit::font(FontRole::SectionLabel));
            label->setProperty("role", "secondary");
            if (group) rows->addSpacing(metric::s12);
            rows->addWidget(label);
            group = new uikit::FormGroup(list);
            group->setMaximumWidth(kPageMaxWidth);
            rows->addWidget(group);
        };
        for (const KeymapRow& row : keymapRows()) {
            if (!needle.isEmpty() && !row.name.contains(needle, Qt::CaseInsensitive) && !row.keys.contains(needle, Qt::CaseInsensitive))
                continue;
            if (row.area != area) {
                area = row.area;
                heading(area);
            }
            auto* controls = new QHBoxLayout;
            controls->setSpacing(metric::s8);
            if (row.id.isEmpty()) {
                // The editor's own: shown, not changed.
                auto* keys = new QLabel(row.keys, list);
                keys->setObjectName(QStringLiteral("ShortcutKeys"));
                keys->setProperty("role", "secondary");
                keys->setToolTip(tr("The SQL editor's own key"));
                controls->addWidget(keys);
            } else {
                if (ActionRegistry::isCustomized(row.id)) {
                    auto* reset = new QPushButton(tr("Reset"), list);
                    reset->setObjectName(QStringLiteral("KeymapReset"));
                    reset->setProperty("role", "link");
                    reset->setCursor(Qt::PointingHandCursor);
                    reset->setToolTip(tr("Back to %1").arg(row.defaults.isEmpty() ? tr("Not Set") : row.defaults));
                    connect(reset, &QPushButton::clicked, this, [id = row.id] { ActionRegistry::resetKeys(id); });
                    controls->addWidget(reset);
                }
                auto* recorder = new KeyRecorder(list);
                recorder->setObjectName(QStringLiteral("KeymapKeys"));
                recorder->setProperty("actionId", row.id);
                recorder->setAccessibleName(row.name);
                recorder->setShown(row.keys);
                recorder->recorded = [this, id = row.id](const QKeySequence& key) { bindKey(id, key); };
                controls->addWidget(recorder);
            }
            group->addSettingRow(row.name, controls);
            ++shown;
        }
        if (shown == 0) {
            auto* none = new QLabel(tr("No shortcuts match \"%1\".").arg(needle), list);
            none->setProperty("role", "secondary");
            rows->addWidget(none);
        }
        rows->addStretch();
        scroll->setWidget(list);  // the old list is deleted
        list->setAutoFillBackground(false);  // after setWidget, which turns it on: the page shows through
        scroll->verticalScrollBar()->setValue(at);
    };
    connect(search, &QLineEdit::textChanged, this, fill);
    connect(static_cast<const QObject*>(ActionRegistry::keymapNotifier()), SIGNAL(changed()), this, SLOT(refreshKeymap()));
    refillKeymap_ = fill;
    // The window adds its actions after Settings is built, so fill when shown.
    connect(pages_, &QStackedWidget::currentChanged, this, [this, page, fill] {
        if (pages_->currentWidget() == page) fill();
    });
    fill();
    return page;
}

// After the event that changed it: the button that recorded the key is still
// handling its key press, and the refill replaces it.
void SettingsSurface::refreshKeymap() {
    if (keymapRefillQueued_) return;
    keymapRefillQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        keymapRefillQueued_ = false;
        if (refillKeymap_) refillKeymap_();
    });
}

// Every action, by area, with its keys now, then the editor's own keys.
QList<SettingsSurface::KeymapRow> SettingsSurface::keymapRows() const {
    QList<KeymapRow> out;
    const auto text = [](const QList<QKeySequence>& keys) {
        QStringList parts;
        for (const QKeySequence& key : keys) parts.append(uikit::keyText(key));
        return parts.join(QStringLiteral(", "));
    };
    if (registry_) {
        for (QAction* action : registry_->actions()) {
            const QString area = action->property("area").toString();
            if (area.isEmpty()) continue;
            const QString id = action->property("actionId").toString();
            QString name = action->text().remove(u'&').remove(QChar(0x2026));
            if (const QString submenu = action->property("submenu").toString(); !submenu.isEmpty() && !action->property("titleStands").toBool())
                name = submenu + QStringLiteral(" › ") + name;
            out.append({area, id, name, text(action->shortcuts()), text(registry_->defaultKeys(id))});
        }
    }
    for (const auto& [name, key] : ActionRegistry::editorKeys())
        out.append({tr("SQL Editor"), QString(), name, uikit::keyText(key), {}});
    const QStringList order{tr("General"), tr("File"), tr("Edit"), tr("View"), tr("Connection"), tr("Navigate"), tr("Tools"), tr("SQL Editor")};
    std::stable_sort(out.begin(), out.end(), [&](const KeymapRow& a, const KeymapRow& b) {
        const auto rank = [&](const QString& area) { return order.contains(area) ? order.indexOf(area) : order.size(); };
        return rank(a.area) < rank(b.area);
    });
    return out;
}

// A new key for id. Another action that answers it in the same place is asked about;
// the SQL editor's own keys are never taken.
void SettingsSurface::bindKey(const QString& id, const QKeySequence& key) {
    keymapNote_->hide();
    if (key.isEmpty()) {
        ActionRegistry::setKeys(id, {});
        return;
    }
    const QString keyText = uikit::keyText(key);
    const QStringList clashes = registry_ ? registry_->clashes(id, key) : QStringList();
    QStringList actions;
    for (const QString& other : clashes) {
        if (other.startsWith(QStringLiteral("edit:"))) {
            const QString what = other.mid(5);
            if (what == ActionRegistry::tr("Typing"))
                keymapNote_->setText(tr("%1 types in text fields, so a shortcut needs Ctrl or Alt with it.").arg(keyText));
            else if (what == ActionRegistry::tr("Editing"))
                keymapNote_->setText(tr("%1 already works in text fields and grids, so a shortcut needs Ctrl or Alt with it.").arg(keyText));
            else
                keymapNote_->setText(tr("%1 is %2 in every text field and grid, so it can't be given to another action.").arg(keyText, what));
            keymapNote_->show();
            refreshKeymap();
            return;
        }
        if (other.startsWith(QStringLiteral("editor:"))) {
            keymapNote_->setText(tr("%1 is the SQL editor's %2, so it can't be given to another action.").arg(keyText, other.mid(7)));
            keymapNote_->show();
            refreshKeymap();
            return;
        }
        actions.append(other);
    }
    if (actions.isEmpty()) {
        ActionRegistry::setKeys(id, {key});
        return;
    }
    const auto title = [this](const QString& other) {
        QAction* action = registry_->action(other);
        return action ? action->text().remove(u'&').remove(QChar(0x2026)) : other;
    };
    QStringList names;
    for (const QString& other : actions) names.append(title(other));
    if (!keymapConfirm_) keymapConfirm_ = new ConfirmSheet(host());
    keymapConfirm_->ask(tr("%1 is already %2's shortcut").arg(keyText, names.join(tr(" and "))),
                        tr("Give it to %1 instead? %2 will have no shortcut until you give it one.").arg(title(id), names.join(tr(" and "))),
                        {tr("Cancel"), tr("Use for %1").arg(title(id))}, [this, id, key, actions](int choice) {
        if (choice != 1) {
            refreshKeymap();
            return;
        }
        for (const QString& other : actions) {
            QList<QKeySequence> left = registry_->action(other)->shortcuts();
            left.removeIf([&](const QKeySequence& k) { return ActionRegistry::normalized(k) == ActionRegistry::normalized(key); });
            QSettings().setValue(ActionRegistry::keymapKey(other), QKeySequence::listToString(left, QKeySequence::PortableText));
        }
        ActionRegistry::setKeys(id, {key});
    });
}

QString SettingsSurface::buildInfo() {
    const QString library = qApp->property("clientLibrary").toString();
    QStringList lines{tr("Rowan for Postgres %1 (built %2)").arg(QApplication::applicationVersion(),
                                                                 QStringLiteral(ROWAN_BUILD_DATE)),
                      QStringLiteral("Qt %1").arg(QString::fromLatin1(qVersion())),
                      QStringLiteral("%1 (%2)").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture())};
    if (!library.isEmpty()) lines.append(library);
    return lines.join(u'\n');
}

QString SettingsSurface::noticesPath() {
    return QDir(QApplication::applicationDirPath()).filePath(QStringLiteral("THIRD_PARTY_NOTICES.txt"));
}

QWidget* SettingsSurface::buildAboutPage() {
    QWidget* page = buildPage(tr("About"), tr("Rowan for Postgres. Fast, quiet, Postgres-first."));
    auto* layout = static_cast<QVBoxLayout*>(page->layout());

    // The app's own icon, as the Welcome window and the taskbar show it.
    auto* tile = new QLabel(page);
    tile->setObjectName(QStringLiteral("AboutIcon"));
    tile->setFixedSize(kAboutIcon, kAboutIcon);
    tile->setPixmap(appIcon().pixmap(QSize(kAboutIcon, kAboutIcon), tile->devicePixelRatioF()));

    auto* name = new QLabel(tr("Rowan for Postgres"), page);
    name->setFont(uikit::font(FontRole::Title));
    auto* version = new QLabel(tr("Version %1 · Built %2").arg(QApplication::applicationVersion(),
                                                              QStringLiteral(ROWAN_BUILD_DATE)), page);
    version->setObjectName(QStringLiteral("AboutVersion"));
    version->setProperty("role", "secondary");
    auto* author = new QLabel(tr("By Jeffrey Scott Frederick"), page);
    author->setObjectName(QStringLiteral("AboutAuthor"));
    author->setProperty("role", "secondary");
    auto* license = new QLabel(tr("Free and open source under the MIT or Apache 2.0 license."), page);
    license->setObjectName(QStringLiteral("AboutLicense"));
    license->setProperty("role", "secondary");
    auto* identity = new QVBoxLayout;
    identity->setSpacing(metric::s4);
    identity->addWidget(name);
    identity->addWidget(version);
    identity->addWidget(author);
    identity->addWidget(license);
    auto* header = new QHBoxLayout;
    header->setSpacing(metric::s16);
    header->addWidget(tile);
    header->addLayout(identity);
    header->addStretch();
    layout->addLayout(header);
    layout->addSpacing(metric::s16);

    auto* copy = new QPushButton(tr("Copy Build Info"), page);
    copy->setObjectName(QStringLiteral("CopyBuildInfo"));
    copy->setToolTip(tr("For bug reports: version, build date, Qt, Windows and libpq"));
    connect(copy, &QPushButton::clicked, this, [copy] {
        QApplication::clipboard()->setText(buildInfo());
        copy->setText(tr("Copied"));
        QTimer::singleShot(kCopiedMs, copy, [copy] { copy->setText(tr("Copy Build Info")); });
    });
    const auto link = [page](const char* object, const QString& text, const QUrl& url, bool available) {
        auto* button = new QPushButton(text, page);
        button->setObjectName(QString::fromLatin1(object));
        button->setProperty("link", url.toString());
        // Clear space after the glyph, on top of the button's own 4 px, so it doesn't crowd the label.
        const qreal dpr = page->devicePixelRatioF();
        const QSize iconSize(metric::iconSmall + metric::s4, metric::iconSmall);
        QPixmap padded(iconSize * dpr);
        padded.setDevicePixelRatio(dpr);
        padded.fill(Qt::transparent);
        QPainter(&padded).drawPixmap(0, 0, uikit::icons::pixmap(QStringLiteral("external-link"), metric::iconSmall,
                                                                uikit::color(uikit::Token::TextSecondary), dpr));
        button->setIcon(QIcon(padded));
        button->setIconSize(iconSize);
        button->setEnabled(available);
        if (!available) button->setToolTip(QObject::tr("Not found next to the app"));
        QObject::connect(button, &QPushButton::clicked, page, [url] { QDesktopServices::openUrl(url); });
        return button;
    };
    auto* website = link("AboutWebsite", tr("Website"), QUrl(QStringLiteral("https://jeffreyscottfrederick.com/rowan")), true);
    auto* licenses = link("AboutLicenses", tr("Third-Party Licenses"), QUrl::fromLocalFile(noticesPath()),
                          QFileInfo::exists(noticesPath()));
    auto* actions = new uikit::ButtonRow(Qt::LeftEdge);  // the first button's body on the column edge
    actions->setSpacing(metric::s8);
    actions->addWidget(copy);
    actions->addWidget(website);
    actions->addWidget(licenses);
    actions->addStretch();
    layout->addLayout(actions);

    auto* notices = new QLabel(tr("Rowan uses Qt under the LGPLv3 (with PDFium in Qt PDF), libpq, pg_dump and pg_restore, "
                                  "OpenSSL, libssh2, zlib, SQLite, KSyntaxHighlighting, QtKeychain, RapidJSON, ICU, the "
                                  "Mozilla CA bundle, Inter, JetBrains Mono and Lucide. Their licenses are in "
                                  "THIRD_PARTY_NOTICES.txt."),
                               page);
    notices->setProperty("role", "secondary");
    notices->setWordWrap(true);
    notices->setMaximumWidth(kPageMaxWidth);
    layout->addSpacing(metric::s12);
    layout->addWidget(notices);
    layout->addStretch();
    return page;
}

void SettingsSurface::updatePasscodeRows() {
    const bool on = PasscodeLock::instance().isEnabled();
    if (passcodeSwitch_ && passcodeSwitch_->isChecked() != on) {
        QSignalBlocker block(passcodeSwitch_);
        passcodeSwitch_->setChecked(on);
    }
    if (changePasscode_) changePasscode_->setEnabled(on);
    if (autoLock_) autoLock_->setCurrentIndex(autoLock_->findData(PasscodeLock::instance().autoLockSeconds()));
}

PromptSheet* SettingsSurface::passcodePrompt() {
    if (!passcodePrompt_) passcodePrompt_ = new PromptSheet(host());
    passcodePrompt_->raise();
    return passcodePrompt_;
}

// Typed twice, so a slip of the finger can't lock you out.
void SettingsSurface::askNewPasscode(std::function<void(const QString&)> done, const QString& note) {
    passcodePrompt()->ask(tr("New Passcode"),
                          note.isEmpty() ? tr("At least %1 characters. Rowan asks for it at launch and after it's been away.")
                                               .arg(PasscodeLock::kMinLength)
                                         : note,
                          tr("Passcode"), {}, true, tr("Next"), [this, done](bool accepted, const QString& first) {
        if (!accepted) {
            done({});
            return;
        }
        if (first.size() < PasscodeLock::kMinLength) {
            QTimer::singleShot(0, this, [this, done] {
                askNewPasscode(done, tr("That's too short. Use at least %1 characters.").arg(PasscodeLock::kMinLength));
            });
            return;
        }
        QTimer::singleShot(0, this, [this, done, first] {
            passcodePrompt()->ask(tr("Confirm Passcode"), tr("Type it again."), tr("Passcode"), {}, true, tr("Save"),
                                  [this, done, first](bool again, const QString& second) {
                if (!again) done({});
                else if (second != first)
                    QTimer::singleShot(0, this, [this, done] { askNewPasscode(done, tr("Those didn't match. Try again.")); });
                else done(first);
            });
        });
    });
}

void SettingsSurface::turnPasscodeOn() {
    askNewPasscode([this](const QString& passcode) {
        if (passcode.isEmpty()) {
            updatePasscodeRows();
            return;
        }
        PasscodeLock::instance().enable(passcode, [this](bool ok, const QString& error) {
            updatePasscodeRows();
            if (!ok) showPasscodeProblem(tr("Passcode Not Turned On"), error);
        });
    });
}

void SettingsSurface::showPasscodeProblem(const QString& title, const QString& error) {
    if (!passcodeNotice_) passcodeNotice_ = new ConfirmSheet(host());
    QTimer::singleShot(0, this, [this, title, error] {
        passcodeNotice_->raise();
        passcodeNotice_->ask(title, error, {tr("OK")}, [](int) {});
    });
}

void SettingsSurface::turnPasscodeOff(const QString& note) {
    passcodePrompt()->ask(tr("Turn Off Passcode"), note.isEmpty() ? tr("Enter the current passcode.") : note, tr("Passcode"), {},
                          true, tr("Turn Off"), [this](bool accepted, const QString& current) {
        if (!accepted) {
            updatePasscodeRows();
            return;
        }
        PasscodeLock::instance().disable(current, [this](bool ok, const QString& error) {
            updatePasscodeRows();
            if (ok) return;
            if (error == PasscodeLock::wrongPasscode())
                QTimer::singleShot(0, this, [this] { turnPasscodeOff(tr("That isn't the passcode. Try again.")); });
            else showPasscodeProblem(tr("Passcode Still On"), error);
        });
    });
}

void SettingsSurface::changePasscode(const QString& note) {
    passcodePrompt()->ask(tr("Change Passcode"), note.isEmpty() ? tr("Enter the current passcode.") : note, tr("Passcode"), {},
                          true, tr("Next"), [this](bool accepted, const QString& current) {
        if (!accepted) return;
        PasscodeLock::instance().check(current, [this, current](bool right) {
            QTimer::singleShot(0, this, [this, current, right] {
                if (!right && !PasscodeLock::instance().keychainError().isEmpty()) {
                    showPasscodeProblem(tr("Passcode Not Changed"), PasscodeLock::instance().keychainError());
                    return;
                }
                if (!right) {
                    changePasscode(tr("That isn't the passcode. Try again."));
                    return;
                }
                askNewPasscode([this, current](const QString& next) {
                    if (next.isEmpty()) return;
                    PasscodeLock::instance().change(current, next, [this](bool ok, const QString& error) {
                        if (!ok) showPasscodeProblem(tr("Passcode Not Changed"), error);
                    });
                });
            });
        });
    });
}
