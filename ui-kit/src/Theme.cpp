#include "Accessible.h"
#include "uikit/Theme.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QScrollBar>
#include <QFontMetrics>
#include <QRegularExpression>
#include <QSettings>
#include <QHeaderView>
#include <QStyleHints>
#include <QTableView>
#include <QToolTip>

#include <algorithm>
#include <array>
#include <functional>

#include "uikit/Style.h"

namespace uikit {
namespace {

constexpr auto kAppearanceKey = "ui/appearance";
constexpr auto kSidebarEffectKey = "ui/sidebarTranslucent";
constexpr auto kDensityKey = "ui/density";
constexpr auto kAccentKey = "ui/accent";
constexpr auto kAlternatingKey = "ui/alternatingRows";
constexpr auto kAutoHideScrollKey = "ui/autoHideGridScrollbars";
constexpr auto kDataFamilyKey = "ui/dataFamily";
constexpr auto kDataPxKey = "ui/dataPx";
constexpr auto kGridPaddingKey = "ui/gridPadding";
constexpr auto kCodeFamilyKey = "ui/codeFamily";
constexpr auto kCodePxKey = "ui/codePx";
constexpr auto kSidebarFamilyKey = "ui/sidebarFamily";
constexpr auto kSidebarPxKey = "ui/sidebarPx";
constexpr auto kSidebarPaddingKey = "ui/sidebarPadding";
constexpr const char* kEditTintKeys[] = {"ui/tintEdited", "ui/tintInserted", "ui/tintDeleted"};
constexpr int kDefaultGridPadding = metric::s8;
constexpr int kAccentSoftDark = 41;  // alpha of the selection fill over dark
constexpr int kAccentSoftLight = 36;
constexpr auto kSansFamily = "Inter";
constexpr auto kMonoFamily = "JetBrains Mono";
constexpr qreal kUiPx = 13;
constexpr qreal kStatusPx = 12;
constexpr qreal kSectionPx = 11;
constexpr qreal kTitlePx = 15;
constexpr qreal kDataPx = 12.5;
// Point sizes keep fractional px; Qt's logical DPI is 96 on Windows.
constexpr qreal kPointsPerPx = 0.75;

QColor white(qreal alpha) { return QColor::fromRgbF(1, 1, 1, alpha); }
QColor black(qreal alpha) { return QColor::fromRgbF(0, 0, 0, alpha); }

struct Pair {
    QColor dark;
    QColor light;
};

// Indexed by Token. Colors follow the design table in the project guide.
const std::array<Pair, size_t(Token::Count_)>& table() {
    static const std::array<Pair, size_t(Token::Count_)> t = {{
        {QColor(0x1E1E1E), QColor(0xFFFFFF)},                 // BgWindow
        {QColor(0x252526), QColor(0xF5F5F7)},                 // BgSidebar
        {QColor(0x2C2C2E), QColor(0xFFFFFF)},                 // BgElevated
        {white(0.02), black(0.025)},                          // BgRowAlt
        {white(0.85), QColor(0x1D1D1F)},                      // TextPrimary
        {white(0.55), QColor(0x68686D)},                      // TextSecondary: a shade under #6E6E73, for tinted rows
        {white(0.40), QColor(0x8A8A8E)},                      // TextTertiary: 3:1 on the sidebar and NULL pill too
        {white(0.08), black(0.08)},                           // Separator
        {QColor(0x0A84FF), QColor(0x007AFF)},                 // Accent
        {QColor(0x30D158), QColor(0x28A745)},                 // Success
        {QColor(0xFF9F0A), QColor(0xF5A623)},                 // Warning
        {QColor(0xFF453A), QColor(0xFF3B30)},                 // Danger
        {QColor(0xFFFFFF), QColor(0xFFFFFF)},                 // OnAccent
        {QColor(10, 132, 255, 41), QColor(0, 122, 255, 36)},  // AccentSoft
        {white(0.06), black(0.05)},                           // HoverTint
        {white(0.10), black(0.09)},                           // PressTint
        {white(0.07), QColor(0xFFFFFF)},                      // ControlFill
        {white(0.11), QColor(0xF5F5F7)},                      // ControlFillHover
        {white(0.16), black(0.22)},                           // ControlBorder
        {white(0.14), black(0.12)},                           // SwitchOff
        {black(0.45), black(0.18)},                           // Shadow
        {QColor(37, 37, 38, 110), QColor(245, 245, 247, 130)},  // SidebarOverMica
        {QColor(0xFEBC2E), QColor(0xFEBC2E)},                 // DotMinimize: yellow, as on a Mac
        {QColor(0x28C840), QColor(0x28C840)},                 // DotMaximize: green
        {QColor(0xFF5F57), QColor(0xFF5F57)},                 // DotClose
        {black(0.55), black(0.55)},                           // DotGlyph
        {black(1.0), black(1.0)},                             // Scrim, at the opacity each use gives it
        {black(0.86), black(0.86)},                           // InkOnLight
        {white(0.25), black(0.25)},                           // TextDisabled
        {QColor(0xFF453A), QColor(0xD70015)},                 // DangerText
        {QColor(0x1E1E1E), QColor(0xF5F5F7)},                 // BgGrouped
        {white(0.06), QColor(0xFFFFFF)},                      // GroupFill
        {QColor(0xFF9F0A), QColor(0xC93400)},                 // WarningText
        {QColor(0x30D158), QColor(0x1A7F37)},                 // SuccessText
    }};
    return t;
}

QString css(const QColor& c) {
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(c.alpha());
}

// Data and SQL show the characters that are there: no >= drawn as one glyph.
void noLigatures(QFont& f) {
    f.setFeature(QFont::Tag("calt"), 0);
    f.setFeature(QFont::Tag("liga"), 0);
}

QFont makeFont(const char* family, qreal px, QFont::Weight weight) {
    QFont f(QString::fromLatin1(family));
    f.setPointSizeF(px * kPointsPerPx);
    f.setWeight(weight);
    f.setHintingPreference(QFont::PreferNoHinting);
    return f;
}

// Only controls the Style doesn't paint itself appear here.
const char kQss[] = R"(
QTableView, QTreeView, QListView {
    background: %BgWindow%;
    alternate-background-color: %BgRowAlt%;
    color: %TextPrimary%;
    border: none;
    outline: 0;
    selection-background-color: %AccentSoft%;
    selection-color: %TextPrimary%;
    gridline-color: transparent;
}
QListWidget#HistoryList::item {
    padding: 4px 8px;
    border-radius: %RadiusControl%px;
    color: %TextPrimary%;
}
QListWidget#HistoryList::item:hover {
    background: %HoverTint%;
}
QListWidget#HistoryList::item:selected {
    background: %HoverTint%;
    color: %TextPrimary%;
}
QListWidget#HistoryList[uikit_view_focus="true"]::item:selected {
    background: %SelectionFocused%;
}
QTableView::item {
    padding: 0 8px;
}
QPlainTextEdit[pane="true"] {
    background: %ControlFill%;
    border: 1px solid %ControlBorder%;
    border-radius: %RadiusControl%px;
    padding: 4px;
}
QListWidget[pane="true"] {
    background: %ControlFill%;
    border: 1px solid %ControlBorder%;
    border-radius: %RadiusControl%px;
    padding: 4px;
}
QTreeView[pane="true"], QTreeView[pane="true"] QHeaderView, QTreeView[pane="true"] QHeaderView::section {
    background: %ControlFill%;
}
QTreeView[pane="true"] {
    border: 1px solid %ControlBorder%;
    border-radius: %RadiusControl%px;
}
QListWidget[pane="true"]::item {
    padding: 4px 8px;
    border-radius: %RadiusControl%px;
}
QListWidget[pane="true"]::item:hover {
    background: %HoverTint%;
}
QListWidget[pane="true"]::item:selected {
    background: %HoverTint%;
    color: %TextPrimary%;
}
QListWidget[pane="true"][uikit_view_focus="true"]::item:selected {
    background: %SelectionFocused%;
}
QComboBoxPrivateContainer QAbstractItemView {
    background: transparent;
    border: none;
}
QTreeView#SidebarTree, QListWidget#SettingsRail, QListWidget#HistoryList, QTreeWidget#DatabaseSearchResults {
    background: transparent;
}
QScrollArea#NotificationsList, QScrollArea#NotificationsList > QWidget, QScrollArea#NotificationsList > QWidget > QWidget {
    background: transparent;
}
QHeaderView {
    background: %BgWindow%;
    border: none;
}
QHeaderView::section {
    background: %BgWindow%;
    color: %TextSecondary%;
    border: none;
    border-bottom: 1px solid %Separator%;
    padding: 0 8px;
    height: 28px;
    font-weight: 600;
}
QHeaderView::section:hover {
    border-right: 1px solid %Separator%;
}
QTableCornerButton::section {
    background: %BgWindow%;
    border: none;
}
QPlainTextEdit, QTextEdit {
    background: %BgWindow%;
    color: %TextPrimary%;
    border: none;
    selection-background-color: %AccentSoft%;
    selection-color: %TextPrimary%;
}
QSplitter::handle {
    background: %Separator%;
}
QSplitter::handle:horizontal {
    width: 1px;
}
QSplitter::handle:vertical {
    height: 1px;
}
QProgressBar {
    background: %HoverTint%;
    border: none;
    border-radius: 3px;  /* fully round: half its 6 px height */
    max-height: 6px;
    color: transparent;
}
QProgressBar::chunk {
    background: %Accent%;
    border-radius: 3px;  /* fully round: half its 6 px height */
}
QTabBar {
    background: transparent;
}
QTabBar::tab {
    background: transparent;
    color: %TextSecondary%;
    padding: 4px 12px;
    border-radius: %RadiusControl%px;
    margin-right: 4px;
}
QTabBar::tab:hover {
    background: %HoverTint%;
}
QTabBar#QueryTabs::tab {
    padding: 4px 0 4px 12px;
}
QTabBar::scroller {
    width: 56px;  /* shared by both buttons */
}
QTabBar QToolButton {
    background: %BgSidebar%;
    border: none;
    border-radius: %RadiusControl%px;
}
QTabBar QToolButton:hover {
    background: %ControlFillHover%;
}
QTabBar::tab:selected {
    background: %AccentSoft%;
    color: %TextPrimary%;
}
QTextEdit#ReviewList {
    background: transparent;
}
QFrame[codeField="true"] {
    background: %BgWindow%;
    border: 1px solid %ControlBorder%;
    border-radius: %RadiusControl%px;
}
QFrame[codeField="true"][focused="true"] {
    border: 1px solid %Accent%;
}
QPlainTextEdit#FieldEditor {
    background: %ControlFill%;
    border: 1px solid %ControlBorder%;
    border-radius: %RadiusControl%px;
}
QPlainTextEdit#FieldEditor:focus {
    border: 1px solid %Accent%;
}
QPlainTextEdit#FieldEditor[readOnly="true"] {
    background: transparent;
    border: 1px solid %Separator%;
}
QLineEdit#CellEditor {
    background: %BgElevatedSolid%;
    color: %TextPrimary%;
    border: 1px solid %Accent%;
    padding: 0;
    selection-background-color: %AccentSoft%;
    selection-color: %TextPrimary%;
}
QLineEdit#TabRename {
    background: %BgElevatedSolid%;
    color: %TextPrimary%;
    border: 1px solid %Accent%;
    border-radius: %RadiusControl%px;
    padding: 0 8px;
    selection-background-color: %AccentSoft%;
    selection-color: %TextPrimary%;
}
QLabel[role="secondary"] {
    color: %TextSecondary%;
}
QPushButton[role="link"] {
    color: %TextSecondary%;
    background: transparent;
    border: none;
    padding: 0 4px;
}
QPushButton[role="link"]:hover {
    color: %Accent%;
}
QLabel[role="danger"] {
    color: %DangerText%;
}
QLabel[role="warning"] {
    color: %WarningText%;
}
QLabel[role="success"] {
    color: %SuccessText%;
}
QLabel[role="notice"] {
    color: %TextPrimary%;
    background: %HoverTint%;
    border-bottom: 1px solid %Separator%;
}
QLabel[role="section"] {
    color: %TextSecondary%;
    font-size: 11px;
    font-weight: 600;
}
)";

}  // namespace

Theme& Theme::instance() {
    static Theme theme;
    return theme;
}

Theme::Theme() {
    const int stored = QSettings().value(kAppearanceKey, int(Appearance::System)).toInt();
    if (stored >= int(Appearance::System) && stored <= int(Appearance::Dark))
        appearance_ = Appearance(stored);
    QSettings settings;
    density_ = settings.value(kDensityKey).toInt() == int(Density::Compact) ? Density::Compact : Density::Comfortable;
    const int accent = settings.value(kAccentKey, int(Accent::Blue)).toInt();
    if (accent >= 0 && accent < int(Accent::Count_)) accent_ = Accent(accent);
    alternatingRows_ = settings.value(kAlternatingKey, true).toBool();
    autoHideGridScrollbars_ = settings.value(kAutoHideScrollKey, true).toBool();
    dataFamily_ = settings.value(kDataFamilyKey).toString();
    dataPx_ = settings.value(kDataPxKey, kDataPx).toReal();
    if (dataPx_ <= 0) dataPx_ = kDataPx;
    gridPadding_ = settings.value(kGridPaddingKey, kDefaultGridPadding).toInt();
    if (!gridPaddings().contains(gridPadding_)) gridPadding_ = kDefaultGridPadding;
    // Before the editor had its own, one font setting covered both; it carries over.
    codeFamily_ = settings.contains(kCodeFamilyKey) ? settings.value(kCodeFamilyKey).toString() : dataFamily_;
    codePx_ = settings.value(kCodePxKey, dataPx_).toReal();
    sidebarFamily_ = settings.value(kSidebarFamilyKey).toString();
    sidebarPx_ = settings.value(kSidebarPxKey, kUiPx).toReal();
    if (sidebarPx_ <= 0) sidebarPx_ = kUiPx;
    sidebarPadding_ = std::clamp(settings.value(kSidebarPaddingKey, 0).toInt(), 0, kMaxSidebarPadding);
    for (int i = 0; i < 3; ++i) {
        const QString tag = settings.value(kEditTintKeys[i]).toString();
        editTints_[i] = validTint(tag) ? tag : QString();
    }

    sidebarTranslucent_ = QSettings().value(kSidebarEffectKey, true).toBool();

    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this] { refresh(); });
    if (appearance_ != Appearance::System)
        QGuiApplication::styleHints()->setColorScheme(
            appearance_ == Appearance::Dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    dark_ = resolveDark();
}

// An explicit choice wins; not every platform honors a color scheme request.
bool Theme::resolveDark() const {
    if (appearance_ != Appearance::System) return appearance_ == Appearance::Dark;
    return QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light;
}

void Theme::install(QApplication& app) {
    const char* fonts[] = {
        ":/uikit/fonts/inter/Inter-Regular.ttf",
        ":/uikit/fonts/inter/Inter-Medium.ttf",
        ":/uikit/fonts/inter/Inter-SemiBold.ttf",
        ":/uikit/fonts/jetbrains-mono/JetBrainsMono-Regular.ttf",
        ":/uikit/fonts/jetbrains-mono/JetBrainsMono-Italic.ttf",
    };
    for (const char* f : fonts) QFontDatabase::addApplicationFont(QString::fromLatin1(f));

    app_ = &app;
    installAccessibility();
    QApplication::setStyle(new Style);
    QApplication::setFont(font(FontRole::Ui));
    // Windows gives these classes their own system font, which beats the app font.
    for (const char* cls : {"QMenu", "QMenuBar", "QToolTip", "QMessageBox", "QTipLabel", "QAbstractItemView"})
        QApplication::setFont(font(FontRole::Ui), cls);
    QToolTip::setFont(font(FontRole::Ui));
    // Qt's fade and slide effects (on when Windows' "fade or slide" settings are)
    // play a snapshot of the screen instead of the real popup, so a translucent
    // tooltip or menu shows its shadow over stale pixels first. Like macOS,
    // tooltips, menus and pop-ups simply appear.
    for (Qt::UIEffect effect : {Qt::UI_AnimateTooltip, Qt::UI_FadeTooltip, Qt::UI_AnimateMenu, Qt::UI_FadeMenu,
                                Qt::UI_AnimateCombo, Qt::UI_AnimateToolBox})
        QApplication::setEffectEnabled(effect, false);
    applyToApp();
}

void Theme::setAppearance(Appearance appearance) {
    if (appearance == appearance_) return;
    appearance_ = appearance;
    QSettings().setValue(kAppearanceKey, int(appearance));

    // Unknown hands control back to the OS setting.
    Qt::ColorScheme scheme = Qt::ColorScheme::Unknown;
    if (appearance == Appearance::Dark) scheme = Qt::ColorScheme::Dark;
    if (appearance == Appearance::Light) scheme = Qt::ColorScheme::Light;
    QGuiApplication::styleHints()->setColorScheme(scheme);
    refresh();
}

void Theme::setSidebarTranslucent(bool translucent) {
    if (translucent == sidebarTranslucent_) return;
    sidebarTranslucent_ = translucent;
    QSettings().setValue(kSidebarEffectKey, translucent);
    emit sidebarEffectChanged();
}

void Theme::refresh() {
    const bool dark = resolveDark();
    if (dark == dark_) return;
    dark_ = dark;
    applyToApp();
    emit changed();
}

void Theme::applyToApp() {
    if (!app_) return;
    QApplication::setPalette(palette());
    // Replacing a style sheet repolishes every widget once for itself and once more
    // for each of its ancestors: seconds, with a full window. Clearing it first and
    // then setting the new one makes two plain passes over the widgets instead.
    if (!app_->styleSheet().isEmpty()) app_->setStyleSheet(QString());
    app_->setStyleSheet(styleSheet());
}

QColor Theme::accentColor(Accent accent, bool dark) {
    switch (accent) {
    case Accent::Purple: return dark ? QColor(0xBF5AF2) : QColor(0xAF52DE);
    case Accent::Pink: return dark ? QColor(0xFF375F) : QColor(0xFF2D55);
    case Accent::Red: return dark ? QColor(0xFF453A) : QColor(0xFF3B30);
    case Accent::Orange: return dark ? QColor(0xFF9F0A) : QColor(0xFF9500);
    case Accent::Green: return dark ? QColor(0x30D158) : QColor(0x28CD41);
    case Accent::Graphite: return dark ? QColor(0x98989D) : QColor(0x8E8E93);
    case Accent::Blue:
    case Accent::Count_: break;
    }
    return dark ? QColor(0x0A84FF) : QColor(0x007AFF);
}

QStringList Theme::tagNames() {
    return {QStringLiteral("red"), QStringLiteral("orange"), QStringLiteral("yellow"),
            QStringLiteral("green"), QStringLiteral("blue"), QStringLiteral("purple")};
}

QColor Theme::tagColor(const QString& name, bool dark) {
    if (name == u"red") return accentColor(Accent::Red, dark);
    if (name == u"orange") return accentColor(Accent::Orange, dark);
    if (name == u"yellow") return dark ? QColor(0xFFD60A) : QColor(0xFFCC00);
    if (name == u"green") return accentColor(Accent::Green, dark);
    if (name == u"blue") return accentColor(Accent::Blue, dark);
    if (name == u"purple") return accentColor(Accent::Purple, dark);
    return {};
}

QColor Theme::color(Token token, bool dark) const {
    if (token == Token::Accent) return accentColor(accent_, dark);
    if (token == Token::AccentSoft) {
        QColor soft = accentColor(accent_, dark);
        soft.setAlpha(dark ? kAccentSoftDark : kAccentSoftLight);
        return soft;
    }
    const Pair& pair = table()[size_t(token)];
    return dark ? pair.dark : pair.light;
}

void Theme::setDensity(Density density) {
    if (density == density_) return;
    density_ = density;
    QSettings().setValue(kDensityKey, int(density));
    emit metricsChanged();
}

// The density's height, taller when a bigger font needs it: the font's own height
// with 4 px above and below (2 px when Compact).
int Theme::rowGrid() const {
    const bool compact = density_ == Density::Compact;
    const int base = metric::rowGrid - (compact ? metric::compactTrim : 0);
    return std::max(base, QFontMetrics(font(FontRole::Data)).height() + (compact ? metric::s4 : metric::s8));
}

int Theme::rowSidebar() const {
    const bool compact = density_ == Density::Compact;
    const int base = metric::rowSidebar - (compact ? metric::compactTrim : 0);
    return std::max(base, QFontMetrics(font(FontRole::Sidebar)).height() + (compact ? metric::s4 : metric::s8)) + 2 * sidebarPadding_;
}

void Theme::setAccent(Accent accent) {
    if (accent == accent_) return;
    accent_ = accent;
    QSettings().setValue(kAccentKey, int(accent));
    applyToApp();
    emit changed();
}

void Theme::setAutoHideGridScrollbars(bool on) {
    if (on == autoHideGridScrollbars_) return;
    autoHideGridScrollbars_ = on;
    QSettings().setValue(kAutoHideScrollKey, on);
    emit metricsChanged();
}

void setScrollbarsAlwaysShown(QWidget* area, bool shown) {
    area->setProperty("uikit_scrollbarsShown", shown);
    for (QScrollBar* bar : area->findChildren<QScrollBar*>()) bar->update();
}

void Theme::setAlternatingRows(bool on) {
    if (on == alternatingRows_) return;
    alternatingRows_ = on;
    QSettings().setValue(kAlternatingKey, on);
    emit metricsChanged();
}

QString Theme::defaultDataFamily() { return QString::fromLatin1(kMonoFamily); }
qreal Theme::defaultDataPx() { return kDataPx; }
QString Theme::dataFamily() const { return dataFamily_.isEmpty() ? defaultDataFamily() : dataFamily_; }

void Theme::setDataFont(const QString& family, qreal px) {
    const QString stored = family == defaultDataFamily() ? QString() : family;
    if (px <= 0) px = kDataPx;
    if (stored == dataFamily_ && px == dataPx_) return;
    dataFamily_ = stored;
    dataPx_ = px;
    QSettings().setValue(kDataFamilyKey, dataFamily_);
    QSettings().setValue(kDataPxKey, dataPx_);
    emit metricsChanged();
}

void Theme::setGridPadding(int px) {
    if (!gridPaddings().contains(px) || px == gridPadding_) return;
    gridPadding_ = px;
    QSettings().setValue(kGridPaddingKey, px);
    emit metricsChanged();
}

QString Theme::codeFamily() const { return codeFamily_.isEmpty() ? defaultDataFamily() : codeFamily_; }
qreal Theme::codePx() const { return codePx_ > 0 ? codePx_ : kDataPx; }

void Theme::setCodeFont(const QString& family, qreal px) {
    const QString stored = family == defaultDataFamily() ? QString() : family;
    if (px <= 0) px = kDataPx;
    if (stored == codeFamily_ && px == codePx_) return;
    codeFamily_ = stored;
    codePx_ = px;
    QSettings().setValue(kCodeFamilyKey, codeFamily_);
    QSettings().setValue(kCodePxKey, codePx_);
    emit metricsChanged();
}

QString Theme::defaultSidebarFamily() { return QString::fromLatin1(kSansFamily); }
qreal Theme::defaultSidebarPx() { return kUiPx; }
QString Theme::sidebarFamily() const { return sidebarFamily_.isEmpty() ? defaultSidebarFamily() : sidebarFamily_; }

void Theme::setSidebarFont(const QString& family, qreal px) {
    const QString stored = family == defaultSidebarFamily() ? QString() : family;
    if (px <= 0) px = kUiPx;
    if (stored == sidebarFamily_ && px == sidebarPx_) return;
    sidebarFamily_ = stored;
    sidebarPx_ = px;
    QSettings().setValue(kSidebarFamilyKey, sidebarFamily_);
    QSettings().setValue(kSidebarPxKey, sidebarPx_);
    emit metricsChanged();
}

void Theme::setSidebarPadding(int px) {
    px = std::clamp(px, 0, kMaxSidebarPadding);
    if (px == sidebarPadding_) return;
    sidebarPadding_ = px;
    QSettings().setValue(kSidebarPaddingKey, px);
    emit metricsChanged();
}

QString Theme::editTint(EditTint kind) const { return editTints_[int(kind)]; }

// A tag's name, or any color as #rrggbb, as color rows take a hex.
bool Theme::validTint(const QString& tint) {
    if (tagNames().contains(tint)) return true;
    static const QRegularExpression hex(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    return hex.match(tint).hasMatch();
}

void Theme::setEditTint(EditTint kind, const QString& tag) {
    const QString stored = validTint(tag) ? (tag.startsWith(u'#') ? tag.toLower() : tag) : QString();
    if (stored == editTints_[int(kind)]) return;
    editTints_[int(kind)] = stored;
    QSettings().setValue(kEditTintKeys[int(kind)], stored);
    emit metricsChanged();
}

QColor Theme::editColor(EditTint kind) const {
    if (const QString tag = editTints_[int(kind)]; !tag.isEmpty()) return tag.startsWith(u'#') ? QColor(tag) : tagColor(tag);
    return color(kind == EditTint::Edited ? Token::Warning : kind == EditTint::Inserted ? Token::Success : Token::Danger);
}

void Theme::restoreFontDefaults() {
    QSettings settings;
    for (const char* key : {kDataFamilyKey, kDataPxKey, kGridPaddingKey, kCodeFamilyKey, kCodePxKey,
                            kSidebarFamilyKey, kSidebarPxKey, kSidebarPaddingKey})
        settings.remove(QString::fromLatin1(key));
    for (const char* key : kEditTintKeys) settings.remove(QString::fromLatin1(key));
    dataFamily_.clear();
    dataPx_ = kDataPx;
    gridPadding_ = kDefaultGridPadding;
    codeFamily_.clear();
    codePx_ = kDataPx;
    sidebarFamily_.clear();
    sidebarPx_ = kUiPx;
    sidebarPadding_ = 0;
    for (QString& tint : editTints_) tint.clear();
    QSettings().setValue(kCodeFamilyKey, QString());  // so the editor doesn't take the grid's again
    emit metricsChanged();
}

void styleGrid(QTableView* grid) {
    const auto apply = [grid] {
        Theme& theme = Theme::instance();
        grid->verticalHeader()->setMinimumSectionSize(0);
        grid->verticalHeader()->setDefaultSectionSize(theme.rowGrid());
        grid->setAlternatingRowColors(theme.alternatingRows());
        grid->setFont(theme.font(FontRole::Data));
        setScrollbarsAlwaysShown(grid, !theme.autoHideGridScrollbars());
        grid->viewport()->update();
    };
    apply();
    QObject::connect(&Theme::instance(), &Theme::metricsChanged, grid, apply);
}

void followItemTokens(QAbstractItemModel* model) {
    const auto retint = [model] {
        std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
            for (int r = 0; r < model->rowCount(parent); ++r)
                for (int c = 0; c < model->columnCount(parent); ++c) {
                    const QModelIndex index = model->index(r, c, parent);
                    const QVariant token = index.data(ItemTokenRole);
                    if (token.isValid()) model->setData(index, color(Token(token.toInt())), Qt::ForegroundRole);
                    if (c == 0 && model->hasChildren(index)) walk(index);
                }
        };
        walk({});
    };
    QObject::connect(&Theme::instance(), &Theme::changed, model, retint);
}

QColor Theme::color(Token token) const { return color(token, dark_); }

QFont Theme::font(FontRole role) const {
    switch (role) {
    case FontRole::Ui:
        return makeFont(kSansFamily, kUiPx, QFont::Normal);
    case FontRole::UiMedium:
        return makeFont(kSansFamily, kUiPx, QFont::Medium);
    case FontRole::Status: {
        QFont f = makeFont(kSansFamily, kStatusPx, QFont::Normal);
        f.setFeature(QFont::Tag("tnum"), 1);
        return f;
    }
    case FontRole::SectionLabel:
        return makeFont(kSansFamily, kSectionPx, QFont::DemiBold);
    case FontRole::Title:
        return makeFont(kSansFamily, kTitlePx, QFont::DemiBold);
    case FontRole::Code: {
        QFont f = makeFont(kMonoFamily, codePx(), QFont::Normal);
        f.setFamily(codeFamily());
        noLigatures(f);
        return f;
    }
    case FontRole::Sidebar: {
        QFont f = makeFont(kSansFamily, sidebarPx_, QFont::Normal);
        f.setFamily(sidebarFamily());
        return f;
    }
    case FontRole::Data:
    case FontRole::DataItalic:
        break;
    }
    QFont f = makeFont(kMonoFamily, dataPx_, QFont::Normal);
    f.setFamily(dataFamily());
    f.setItalic(role == FontRole::DataItalic);
    f.setFeature(QFont::Tag("tnum"), 1);
    noLigatures(f);
    return f;
}

QPalette Theme::palette() const {
    QPalette p;
    p.setColor(QPalette::Window, color(Token::BgWindow));
    p.setColor(QPalette::WindowText, color(Token::TextPrimary));
    p.setColor(QPalette::Base, color(Token::BgWindow));
    p.setColor(QPalette::AlternateBase, color(Token::BgRowAlt));
    p.setColor(QPalette::Text, color(Token::TextPrimary));
    p.setColor(QPalette::PlaceholderText, color(Token::TextTertiary));
    p.setColor(QPalette::Button, color(Token::BgElevated));
    p.setColor(QPalette::ButtonText, color(Token::TextPrimary));
    p.setColor(QPalette::BrightText, color(Token::OnAccent));
    // Selections are the soft accent with ordinary text, as in macOS lists, never a solid block.
    p.setColor(QPalette::Highlight, color(Token::AccentSoft));
    p.setColor(QPalette::HighlightedText, color(Token::TextPrimary));
    p.setColor(QPalette::Link, color(Token::Accent));
    p.setColor(QPalette::LinkVisited, color(Token::Accent));
    p.setColor(QPalette::ToolTipBase, color(Token::BgElevated));
    p.setColor(QPalette::ToolTipText, color(Token::TextPrimary));
    p.setColor(QPalette::Accent, color(Token::Accent));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, color(Token::TextDisabled));
    return p;
}

QString Theme::styleSheet() const {
    QString qss = QString::fromLatin1(kQss);
    const auto put = [&](const char* name, Token token) {
        qss.replace(QLatin1Char('%') + QLatin1String(name) + QLatin1Char('%'), css(color(token)));
    };
    put("BgWindow", Token::BgWindow);
    put("BgRowAlt", Token::BgRowAlt);
    put("BgSidebar", Token::BgSidebar);
    put("BgElevatedSolid", Token::BgElevated);
    put("ControlFillHover", Token::ControlFillHover);
    put("ControlFill", Token::ControlFill);
    put("ControlBorder", Token::ControlBorder);
    put("TextPrimary", Token::TextPrimary);
    put("TextSecondary", Token::TextSecondary);
    put("AccentSoft", Token::AccentSoft);
    put("Accent", Token::Accent);
    put("Separator", Token::Separator);
    put("HoverTint", Token::HoverTint);
    QColor focused = color(Token::AccentSoft);
    focused.setAlpha(metric::focusedSelectionAlpha);
    qss.replace(QStringLiteral("%SelectionFocused%"), css(focused));
    put("DangerText", Token::DangerText);
    put("WarningText", Token::WarningText);
    put("SuccessText", Token::SuccessText);
    put("Danger", Token::Danger);
    put("Warning", Token::Warning);
    put("Success", Token::Success);
    qss.replace(QStringLiteral("%RadiusControl%"), QString::number(metric::radiusControl));
    return qss;
}

QString cssColor(Token token) { return css(color(token)); }

}  // namespace uikit
