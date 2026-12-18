#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>

class QAbstractItemModel;
class QApplication;
class QTableView;

namespace uikit {

enum class Token {
    // Design table
    BgWindow,
    BgSidebar,
    BgElevated,
    BgRowAlt,
    TextPrimary,
    TextSecondary,
    TextTertiary,  // placeholders, NULL, tertiary labels
    Separator,
    Accent,
    Success,
    Warning,
    Danger,
    // Derived for controls and chrome
    OnAccent,
    AccentSoft,
    HoverTint,
    PressTint,
    ControlFill,
    ControlFillHover,
    ControlBorder,
    SwitchOff,
    Shadow,
    SidebarOverMica,
    DotMinimize,
    DotMaximize,
    DotClose,
    DotGlyph,
    Scrim,       // behind a sheet; also darkens a pressed window dot
    InkOnLight,  // text on a light fill, like a yellow tag
    TextDisabled,  // disabled controls only
    DangerText,    // danger as text; Danger stays for fills and icons
    BgGrouped,     // Settings' page, under its grouped cards
    GroupFill,     // a grouped card on that page
    WarningText,   // warning as text; Warning stays for fills and icons
    SuccessText,   // success as text; Success stays for fills and icons
    Count_
};

// Data is the grid's; Code the SQL editor's; Sidebar the sidebars' rows. Each has its
// own face and size in Settings > Fonts & Colors.
enum class FontRole { Ui, UiMedium, Status, SectionLabel, Title, Data, DataItalic, Code, Sidebar };

// Sizes in logical px. Spacing stays on the 4 px grid.
namespace metric {
inline constexpr int s4 = 4;
inline constexpr int s8 = 8;
inline constexpr int s12 = 12;
inline constexpr int s16 = 16;
inline constexpr int s24 = 24;
inline constexpr int s32 = 32;

// Row heights for Comfortable density; Compact takes 4 px off each. Read the
// live values from Theme::rowGrid() and rowSidebar().
inline constexpr int rowGrid = 28;
inline constexpr int rowSidebar = 26;
inline constexpr int compactTrim = 4;
inline constexpr int radiusSmall = 4;  // pills, badges, tags, check boxes
inline constexpr int radiusControl = 6;
inline constexpr int radiusPopover = 10;
inline constexpr int radiusWindow = 12;
inline constexpr int hairline = 1;

inline constexpr int icon = 16;
inline constexpr int iconSmall = 12;  // inline with status text
inline constexpr int iconLarge = 32;
inline constexpr int controlHeight = 28;
inline constexpr int toolButton = 30;
inline constexpr int titleBarHeight = 52;
inline constexpr int titleBarCompact = 40;  // windows without a toolbar: welcome, backup, restore
inline constexpr int statusBarHeight = 28;
// Bars stacked under the tabs or over a pane: the tab strip, the editor's
// controls, the table bar and the console's header.
inline constexpr int barHeight = 36;
// One set of margins for every sheet, so titles, fields and buttons line up
// from one sheet to the next.
inline constexpr int sheetMarginX = s24;
inline constexpr int sheetMarginY = s16;
inline constexpr int sheetSpacing = s12;  // between a sheet's blocks
// Between buttons in a row; their focus-ring room on each side makes the visible gap 10 px.
inline constexpr int buttonSpacing = s4;
// Popovers are smaller and sit closer to what opened them, so they pad less.
inline constexpr int popoverPadding = s12;
inline constexpr int sidebarWidth = 232;
inline constexpr int listColumn = 220;  // a sheet's list beside its form, like users or boards
inline constexpr int formLabel = 96;    // a form's label column at least; a longer label widens it
inline constexpr int inspectorWidth = 280;
inline constexpr int paletteWidth = 560;
inline constexpr int paletteRow = 36;
inline constexpr int searchWidth = 240;
inline constexpr int toolSeparatorHeight = 20;
inline constexpr int menuRow = 26;

inline constexpr int focusRingWidth = 2;
inline constexpr qreal focusRingOpacity = 1.0;  // full accent, 3:1 or more on every background
inline constexpr int focusRingOffset = 1;
// The soft accent a list's selection wears while the list has focus: about 30%.
inline constexpr int focusedSelectionAlpha = 77;
// Controls keep this much room around their body for the focus ring.
inline constexpr int focusInset = focusRingWidth + focusRingOffset;
// Room around popups for the soft shadow.
inline constexpr int popupShadow = 12;
// How far content fades out at an edge with more past it.
inline constexpr int fadeSize = 24;
// How far a pinned column's shadow falls on what scrolls under it.
inline constexpr int pinShadow = 10;
// In light mode it falls further and fades more gently, so it reads as depth on white.
inline constexpr int pinShadowLight = 18;
// The connection color strip under the title bar.
inline constexpr int tagStrip = 3;

inline constexpr int motionHover = 150;
inline constexpr int motionPanel = 220;
inline constexpr int scrollbarHoldMs = 900;
}  // namespace metric

class Theme : public QObject {
    Q_OBJECT
public:
    enum class Appearance { System, Light, Dark };
    Q_ENUM(Appearance)
    enum class Density { Comfortable, Compact };
    // macOS's accent choices, in its order.
    enum class Accent { Blue, Purple, Pink, Red, Orange, Green, Graphite, Count_ };

    static Theme& instance();

    // Registers fonts and installs style, palette and QSS on the app.
    void install(QApplication& app);

    Appearance appearance() const { return appearance_; }
    void setAppearance(Appearance appearance);
    bool isDark() const { return dark_; }

    // The user's choice; the OS can still force a solid sidebar.
    bool sidebarTranslucent() const { return sidebarTranslucent_; }
    void setSidebarTranslucent(bool translucent);

    Density density() const { return density_; }
    void setDensity(Density density);
    int rowGrid() const;
    int rowSidebar() const;

    Accent accent() const { return accent_; }
    void setAccent(Accent accent);
    static QColor accentColor(Accent accent, bool dark);
    // Connection tags: red, orange, yellow, green, blue, purple. Invalid for none.
    static QStringList tagNames();
    static QColor tagColor(const QString& name, bool dark);
    QColor tagColor(const QString& name) const { return tagColor(name, dark_); }

    // Zebra striping in grids.
    bool alternatingRows() const { return alternatingRows_; }
    void setAlternatingRows(bool on);
    // Grids' scroll bars fade out when idle; off, they stay. Other scroll bars always fade.
    bool autoHideGridScrollbars() const { return autoHideGridScrollbars_; }
    void setAutoHideGridScrollbars(bool on);

    // The monospace face for the data grid.
    QString dataFamily() const;
    qreal dataPx() const { return dataPx_; }
    void setDataFont(const QString& family, qreal px);
    static QString defaultDataFamily();
    static qreal defaultDataPx();
    // Space at each side of a grid cell's value.
    int gridPadding() const { return gridPadding_; }
    void setGridPadding(int px);
    static QList<int> gridPaddings() { return {4, 6, 8, 10, 12, 16}; }

    // The SQL editor's face and size.
    QString codeFamily() const;
    qreal codePx() const;
    void setCodeFont(const QString& family, qreal px);

    // The sidebars' rows: face, size, and extra room above and below each, 0 to 5 px.
    QString sidebarFamily() const;
    qreal sidebarPx() const { return sidebarPx_; }
    void setSidebarFont(const QString& family, qreal px);
    static QString defaultSidebarFamily();
    static qreal defaultSidebarPx();
    int sidebarPadding() const { return sidebarPadding_; }
    void setSidebarPadding(int px);
    static constexpr int kMaxSidebarPadding = 5;

    // Staged edits' row tints: a tag color's name, or empty for the token
    // (warning, success, danger).
    enum class EditTint { Edited, Inserted, Deleted };
    QString editTint(EditTint kind) const;
    void setEditTint(EditTint kind, const QString& tag);  // a tag's name or #rrggbb; empty is the default
    static bool validTint(const QString& tint);
    QColor editColor(EditTint kind) const;

    // Fonts & Colors' Restore Defaults: every face, size, padding and tint.
    void restoreFontDefaults();

    QColor color(Token token) const;
    QColor color(Token token, bool dark) const;
    QFont font(FontRole role) const;
    QPalette palette() const;
    QString styleSheet() const;

signals:
    void changed();
    void sidebarEffectChanged();
    // Row heights, striping or the data font moved: lay out again.
    void metricsChanged();

private:
    Theme();
    bool resolveDark() const;
    void refresh();
    void applyToApp();

    Appearance appearance_ = Appearance::System;
    bool dark_ = true;
    bool sidebarTranslucent_ = true;
    Density density_ = Density::Comfortable;
    Accent accent_ = Accent::Blue;
    bool alternatingRows_ = true;
    bool autoHideGridScrollbars_ = true;
    QString dataFamily_;  // empty: the bundled face
    qreal dataPx_ = 0;
    int gridPadding_ = 8;
    QString codeFamily_;  // empty: the bundled face
    qreal codePx_ = 0;    // 0: the grid's size, as one setting used to cover both
    QString sidebarFamily_;  // empty: the UI face
    qreal sidebarPx_ = 0;
    int sidebarPadding_ = 0;
    QString editTints_[3];
    QApplication* app_ = nullptr;
};

inline QColor color(Token token) { return Theme::instance().color(token); }
// A token as CSS for rich text, alpha kept (QColor::name() drops it).
QString cssColor(Token token);
inline QFont font(FontRole role) { return Theme::instance().font(role); }
inline int rowGrid() { return Theme::instance().rowGrid(); }
inline int rowSidebar() { return Theme::instance().rowSidebar(); }

// Row height, striping, data font and scroll bars from the theme, now and whenever they change.
void styleGrid(QTableView* grid);
// Keeps a scroll area's bars showing instead of fading them out.
void setScrollbarsAlwaysShown(QWidget* area, bool shown);
// An item's text color is fixed once set, so one from a token goes stale on a theme
// switch. Items that also hold their token in ItemTokenRole are tinted again on every
// switch once their model is passed to followItemTokens.
inline constexpr int ItemTokenRole = Qt::UserRole + 0x7e00;
void followItemTokens(QAbstractItemModel* model);

}  // namespace uikit
