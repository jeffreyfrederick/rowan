// Token, theme and icon checks. Plain exit-code test, no extra Qt modules.
#include "TestOrg.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QPlainTextEdit>
#include <QStandardItemModel>
#include <QTableView>
#include <QTreeView>
#include <QComboBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QTabBar>
#include <QToolButton>
#include <QStyleOption>
#include <QHeaderView>
#include <QTextCursor>
#include <QScrollBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QToolTip>
#include <QWidget>
#include <QProcess>

#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QGlyphRun>
#include <QRawFont>
#include <QTextLayout>
#include <QItemSelectionModel>
#include <QShortcut>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QSpinBox>
#include <QWheelEvent>
#include <QWindow>

#include <cmath>
#include <cstdio>
#include <functional>

#include "uikit/EdgeFade.h"
#include "uikit/FramelessWindow.h"
#include "uikit/Motion.h"
#include "uikit/GridHeader.h"
#include "uikit/JoinedButtons.h"
#include "uikit/Sidebar.h"
#include "uikit/Icons.h"
#include "uikit/SlidePanel.h"
#include "uikit/Spinner.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"
#include "uikit/WindowDots.h"

// Exported by Qt Gui for its own key simulation: tries shortcuts like a real press.
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
                                               const QString& text = QString(), bool autorep = false, ushort count = 1);

using namespace uikit;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAILED: %s\n", what);
}

bool same(const QColor& c, const char* hex) { return c == QColor(QString::fromLatin1(hex)); }

void testDesignTable(const Theme& t) {
    check(same(t.color(Token::BgWindow, true), "#1E1E1E"), "dark bg.window");
    check(same(t.color(Token::BgWindow, false), "#FFFFFF"), "light bg.window");
    check(same(t.color(Token::BgSidebar, true), "#252526"), "dark bg.sidebar");
    check(same(t.color(Token::BgSidebar, false), "#F5F5F7"), "light bg.sidebar");
    check(same(t.color(Token::BgElevated, true), "#2C2C2E"), "dark bg.elevated");
    check(same(t.color(Token::Accent, true), "#0A84FF"), "dark accent");
    check(same(t.color(Token::Accent, false), "#007AFF"), "light accent");
    check(same(t.color(Token::Success, true), "#30D158"), "dark success");
    check(same(t.color(Token::Success, false), "#28A745"), "light success");
    check(same(t.color(Token::Warning, true), "#FF9F0A"), "dark warning");
    check(same(t.color(Token::Warning, false), "#F5A623"), "light warning");
    check(same(t.color(Token::Danger, true), "#FF453A"), "dark danger");
    check(same(t.color(Token::Danger, false), "#FF3B30"), "light danger");
    check(same(t.color(Token::TextPrimary, false), "#1D1D1F"), "light text.primary");
    check(same(t.color(Token::TextSecondary, false), "#68686D"), "light text.secondary");
    check(qFuzzyCompare(t.color(Token::TextPrimary, true).alphaF(), 0.85f), "dark text.primary alpha");
    check(qAbs(t.color(Token::Separator, true).alphaF() - 0.08) < 0.005, "dark separator alpha");
    // Scrims and dark ink come from tokens too, not Qt::black in each widget.
    check(t.color(Token::Scrim, true) == t.color(Token::Scrim, false) && t.color(Token::Scrim, true).alpha() == 255,
          "scrim: one opaque base, each use sets its own opacity");
    check(t.color(Token::InkOnLight, false).lightness() < 40, "ink on light: dark");
}

// WCAG 2's relative luminance and contrast ratio, with a translucent token laid over
// what it sits on first.
qreal channel(qreal c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
qreal luminance(const QColor& c) {
    return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) + 0.0722 * channel(c.blueF());
}
QColor over(const QColor& top, const QColor& under) {
    const qreal a = top.alphaF();
    return QColor::fromRgbF(top.redF() * a + under.redF() * (1 - a), top.greenF() * a + under.greenF() * (1 - a),
                            top.blueF() * a + under.blueF() * (1 - a));
}
qreal contrast(const QColor& top, const QColor& under) {
    const QColor solid = over(under, Qt::white);  // backgrounds are opaque already
    const qreal a = luminance(over(top, solid)), b = luminance(solid);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

// Text tokens reach 4.5:1 on the surfaces they sit on; placeholders, NULL and
// the focus ring reach 3:1.
void testContrast(const Theme& t) {
    for (const bool dark : {true, false}) {
        const auto c = [&](Token token) { return t.color(token, dark); };
        const char* theme = dark ? "dark" : "light";
        const QColor window = c(Token::BgWindow), sidebar = c(Token::BgSidebar), elevated = c(Token::BgElevated);
        const QColor field = over(c(Token::ControlFill), window);
        const QColor nullPill = over(c(Token::HoverTint), window);
        // The grid's inserted-row tint (success at 12%), and the current row's accent over it.
        const auto faded = [](QColor color, qreal a) {
            color.setAlphaF(color.alphaF() * a);
            return color;
        };
        const QColor newRow = over(faded(c(Token::Success), 0.12), window);
        const QColor currentNewRow = over(faded(c(Token::AccentSoft), 0.4), newRow);
        struct Pair {
            const char* what;
            Token token;
            QColor under;
            qreal target;
        };
        const Pair pairs[] = {
            {"text.primary on window", Token::TextPrimary, window, 4.5},
            {"text.primary on sidebar", Token::TextPrimary, sidebar, 4.5},
            {"text.primary on elevated", Token::TextPrimary, elevated, 4.5},
            {"text.secondary on window", Token::TextSecondary, window, 4.5},
            {"text.secondary on sidebar", Token::TextSecondary, sidebar, 4.5},
            {"text.secondary on elevated", Token::TextSecondary, elevated, 4.5},
            {"danger.text on window", Token::DangerText, window, 4.5},
            {"warning.text on window", Token::WarningText, window, 4.5},
            {"warning.text on elevated", Token::WarningText, elevated, 4.5},
            {"success.text on window", Token::SuccessText, window, 4.5},
            {"success.text on elevated", Token::SuccessText, elevated, 4.5},
            // The status pill sits on a field, User Management's rows on the sidebar.
            {"warning.text in a field", Token::WarningText, field, 4.5},
            {"warning.text on sidebar", Token::WarningText, sidebar, 4.5},
            {"success.text in a field", Token::SuccessText, field, 4.5},
            {"success.text on sidebar", Token::SuccessText, sidebar, 4.5},
            // A new row's "required" note, on its tint and as the current row.
            {"text.secondary on a new row", Token::TextSecondary, newRow, 4.5},
            {"text.secondary on the current new row", Token::TextSecondary, currentNewRow, 4.5},
            {"text.tertiary on window", Token::TextTertiary, window, 3.0},
            {"text.tertiary in a field", Token::TextTertiary, field, 3.0},
            {"text.tertiary on elevated", Token::TextTertiary, elevated, 3.0},
            {"text.tertiary on sidebar", Token::TextTertiary, sidebar, 3.0},
            {"NULL pill text", Token::TextTertiary, nullPill, 3.0},
            {"focus ring on window", Token::Accent, window, 3.0},
            {"focus ring on elevated", Token::Accent, elevated, 3.0},
            {"focus ring on sidebar", Token::Accent, sidebar, 3.0},
        };
        for (const Pair& pair : pairs) {
            const qreal ratio = contrast(c(pair.token), pair.under);
            std::fprintf(stderr, "  contrast %s: %s %.2f:1\n", theme, pair.what, ratio);
            check(ratio >= pair.target, qPrintable(QStringLiteral("contrast %1: %2 reaches %3:1").arg(theme, pair.what).arg(pair.target)));
        }
        // Not targets, but printed so changes show: fields' edges, disabled text.
        std::fprintf(stderr, "  contrast %s: control border %.2f:1, disabled text %.2f:1, danger.text on elevated %.2f:1\n",
                     theme, contrast(c(Token::ControlBorder), window),
                     contrast(c(Token::TextDisabled), window), contrast(c(Token::DangerText), elevated));
        check(contrast(c(Token::ControlBorder), window) > contrast(c(Token::Separator), window) &&
                  contrast(c(Token::TextDisabled), window) < contrast(c(Token::TextTertiary), window),
              "contrast: fields' edges stand out from hairlines; disabled reads quieter than tertiary");
    }
    check(same(t.color(Token::DangerText, false), "#D70015") && t.color(Token::DangerText, true) == t.color(Token::Danger, true),
          "danger.text: #D70015 in light, the danger red in dark");
    check(same(t.color(Token::TextTertiary, false), "#8A8A8E") && qAbs(t.color(Token::TextTertiary, true).alphaF() - 0.40) < 0.005,
          "text.tertiary: white at 40% and #8A8A8E");
    check(qFuzzyCompare(metric::focusRingOpacity, 1.0), "focus ring: the full accent");
}

// A new native window (a screen change can make one) keeps the frameless frame. Here
// that's the handling's bookkeeping; the native-frame checks (ROWAN_TEST_NATIVE=1)
// look at the frame itself on a real window.
void testFrameFollowsNewWindow() {
    FramelessWindow window;
    window.resize(600, 400);
    window.show();
    QApplication::processEvents();
    const WId first = window.winId();
    check(window.framedWindow() == first, "frame: on the window once it shows");
    window.hide();
    window.windowHandle()->destroy();
    window.show();
    QApplication::processEvents();
    check(window.winId() != first && window.framedWindow() == window.winId(), "frame: moves to a new native window");
    window.close();
}

// Left to right the dots are yellow minimize, green maximize and red close,
// with −, + and × on hover.
void testWindowDots() {
    WindowDots dots;
    const QPoint maximize = dots.maximizeRect().center(), close = dots.closeRect().center();
    const QPoint minimize = 2 * maximize - close;
    const auto paint = [&] {
        QImage image(dots.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        dots.render(&image);
        return image;
    };
    const QImage idle = paint();
    const auto hue = [&](const QPoint& at) { return idle.pixelColor(at).hsvHue(); };
    std::fprintf(stderr, "  dots: hues %d, %d, %d\n", hue(minimize), hue(maximize), hue(close));
    check(hue(minimize) >= 30 && hue(minimize) <= 60, "dots: minimize is yellow");
    check(hue(maximize) >= 100 && hue(maximize) <= 150, "dots: maximize is green");
    check(hue(close) <= 15 || hue(close) >= 345, "dots: close is red");
    check(idle.pixelColor(minimize) == idle.pixelColor(minimize + QPoint(0, -3)) &&
              idle.pixelColor(close) == idle.pixelColor(close + QPoint(0, -3)),
          "dots: no glyphs until hovered");

    dots.setMaximizeHovered(true);
    const QImage hot = paint();
    dots.setMaximizeHovered(false);
    const auto inked = [&](const QPoint& at) {
        return hot.pixelColor(at).lightness() < idle.pixelColor(at).lightness() - 30;
    };
    const QPoint above(0, -2), beside(2, 0);
    check(inked(minimize) && inked(minimize + beside) && !inked(minimize + above), "dots: minimize shows −");
    check(inked(maximize) && inked(maximize + beside) && inked(maximize + above), "dots: maximize shows +");
    check(inked(close) && inked(close + QPoint(2, 2)) && !inked(close + QPoint(0, -3)) && !inked(close + QPoint(3, 0)),
          "dots: close shows ×");
}

// A checkable row keeps a checkbox's gap before its icon or label, and a
// small one between icon and label.
void testCheckableRowGaps() {
    QTreeView tree;
    QListWidget pane;  // a list in a box, styled by the style sheet's ::item rule
    pane.setProperty("pane", true);
    pane.ensurePolished();
    for (QAbstractItemView* view : {static_cast<QAbstractItemView*>(&tree), static_cast<QAbstractItemView*>(&pane)})
    for (const bool withIcon : {true, false}) {
        if (withIcon && view == &pane) continue;  // pane lists hold plain checkable rows
        QStyleOptionViewItem item;
        item.widget = view;
        item.rect = QRect(0, 0, 240, 24);
        item.direction = Qt::LeftToRight;
        item.text = QStringLiteral("orders");
        item.features = QStyleOptionViewItem::HasCheckIndicator | QStyleOptionViewItem::HasDisplay;
        if (withIcon) {
            item.features |= QStyleOptionViewItem::HasDecoration;
            item.decorationSize = QSize(metric::icon, metric::icon);
            item.icon = icons::icon(QStringLiteral("table"), Qt::black, metric::icon);
        }
        const QStyle* style = view->style();
        const QRect box = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &item, view);
        const QRect icon = style->subElementRect(QStyle::SE_ItemViewItemDecoration, &item, view);
        const QRect text = style->subElementRect(QStyle::SE_ItemViewItemText, &item, view);
        // Qt draws the label inset in its rect by the focus frame's margin plus 1.
        const int label = text.left() + style->pixelMetric(QStyle::PM_FocusFrameHMargin, &item, view) + 1;
        const int afterCheck = (withIcon ? icon.left() : label) - box.right() - 1;
        std::fprintf(stderr, "  checkable row in a %s%s: %d px after the box, %d before the label\n",
                     view == &tree ? "tree" : "pane", withIcon ? " with an icon" : "", afterCheck,
                     withIcon ? label - icon.right() - 1 : afterCheck);
        check(afterCheck >= style->pixelMetric(QStyle::PM_CheckBoxLabelSpacing), "checkable rows: a checkbox's gap after the box");
        if (withIcon) check(label - icon.right() - 1 >= metric::s4, "checkable rows: and room between icon and label");
        check(text.right() <= item.rect.right(), "checkable rows: the label stays in the row");
    }
    // A plain row with an icon, like a board or an overview in a list: the icon doesn't
    // touch its label.
    QListWidget list;
    QStyleOptionViewItem item;
    item.widget = &list;
    item.rect = QRect(0, 0, 240, 24);
    item.direction = Qt::LeftToRight;
    item.text = QStringLiteral("Board");
    item.features = QStyleOptionViewItem::HasDisplay | QStyleOptionViewItem::HasDecoration;
    item.decorationSize = QSize(metric::icon, metric::icon);
    item.icon = icons::icon(QStringLiteral("layout-dashboard"), Qt::black, metric::icon);
    const QStyle* style = list.style();
    const QRect icon = style->subElementRect(QStyle::SE_ItemViewItemDecoration, &item, &list);
    const QRect text = style->subElementRect(QStyle::SE_ItemViewItemText, &item, &list);
    const int label = text.left() + style->pixelMetric(QStyle::PM_FocusFrameHMargin, &item, &list) + 1;
    check(label - icon.right() - 1 >= metric::s8 - 1,
          qPrintable(QStringLiteral("icon rows: a gap between icon and label (%1 px)").arg(label - icon.right() - 1)));
}

// Settings in light mode is white cards on a gray page, as System Settings
// has it; dark stays as it was.
void testGroupedSurface(const Theme& t) {
    check(same(t.color(Token::BgGrouped, false), "#F5F5F7") && same(t.color(Token::GroupFill, false), "#FFFFFF"),
          "grouped: light page gray, cards white");
    check(t.color(Token::BgGrouped, true) == t.color(Token::BgWindow, true) &&
              t.color(Token::GroupFill, true) == t.color(Token::HoverTint, true),
          "grouped: dark unchanged");
}

void testMetrics() {
    static_assert(metric::s4 % 4 == 0 && metric::s12 % 4 == 0 && metric::s24 % 4 == 0);
    static_assert(metric::titleBarHeight == 52);
    static_assert(metric::rowGrid == 28 && metric::rowSidebar == 26);
    static_assert(metric::radiusControl == 6 && metric::radiusPopover == 10 && metric::radiusWindow == 12);
    static_assert(metric::focusRingWidth == 2 && metric::focusRingOffset == 1);
}

void testFonts(const Theme& t) {
    check(t.font(FontRole::Ui).family() == "Inter", "ui family");
    check(t.font(FontRole::Ui).weight() == QFont::Normal, "ui weight");
    check(t.font(FontRole::SectionLabel).weight() == QFont::DemiBold, "section weight");
    check(t.font(FontRole::Title).weight() == QFont::DemiBold, "title weight");
    check(t.font(FontRole::Data).family() == "JetBrains Mono", "data family");
    check(qAbs(t.font(FontRole::Data).pointSizeF() - 12.5 * 0.75) < 0.001, "data size");
    check(t.font(FontRole::Data).featureValue(QFont::Tag("tnum")) == 1, "data tabular figures");
}

// Data and SQL show >=, <> and != as typed, not as one joined glyph.
void testNoLigatures(const Theme& t) {
    for (const FontRole role : {FontRole::Data, FontRole::DataItalic, FontRole::Code}) {
        const QFont f = t.font(role);
        check(f.featureValue(QFont::Tag("calt")) == 0 && f.featureValue(QFont::Tag("liga")) == 0,
              "ligatures: calt and liga off in data and SQL fonts");
        const QRawFont raw = QRawFont::fromFont(f);
        for (const QString text : {QStringLiteral(">="), QStringLiteral("<>"), QStringLiteral("!=")}) {
            QTextLayout layout(text, f);
            layout.beginLayout();
            layout.createLine();
            layout.endLayout();
            QList<quint32> shaped;
            for (const QGlyphRun& run : layout.glyphRuns()) shaped += run.glyphIndexes();
            check(shaped == raw.glyphIndexesForString(text), "ligatures: each character keeps its own glyph");
        }
    }
}

// Rings for keyboard focus only; a list's selection is soft accent while it has
// focus and gray while it doesn't.
void testFocusAndSelection() {
    const auto spin = [](int ms) {
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < ms) QApplication::processEvents();
    };
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* first = new QPushButton(QStringLiteral("First"));
    auto* button = new QPushButton(QStringLiteral("Test"));
    auto* model = new QStandardItemModel(4, 2, &window);
    auto* table = new QTableView;
    table->setModel(model);
    layout->addWidget(first);
    layout->addWidget(button);
    layout->addWidget(table);
    window.resize(320, 240);
    window.show();
    window.activateWindow();
    spin(50);
    // Inside the button's focus-ring band, halfway down its left edge.
    const auto ringPixel = [&] {
        const QImage shot = button->grab().toImage();
        return shot.pixelColor(metric::focusRingWidth / 2, shot.height() / 2);
    };
    const QColor accent = color(Token::Accent);
    const auto isAccent = [&](const QColor& c) { return qAbs(c.red() - accent.red()) < 24 && qAbs(c.blue() - accent.blue()) < 24 && c.alpha() > 200; };
    button->setFocus(Qt::MouseFocusReason);
    spin(20);
    check(button->hasFocus() && !hasKeyboardFocus(button) && !isAccent(ringPixel()), "focus: a click leaves no ring");
    first->setFocus(Qt::MouseFocusReason);
    button->setFocus(Qt::TabFocusReason);
    spin(20);
    check(hasKeyboardFocus(button) && isAccent(ringPixel()), "focus: Tab rings it, in the full accent");
    first->setFocus(Qt::TabFocusReason);
    button->setFocus(Qt::ShortcutFocusReason);
    check(hasKeyboardFocus(button), "focus: so does a shortcut");

    table->selectRow(1);
    table->setFocus(Qt::MouseFocusReason);
    spin(20);
    QColor focused = selectionFill(table);
    check(focused.rgb() == accent.rgb() && qAbs(focused.alphaF() - 0.30) < 0.02, "selection: soft accent at 30% while focused");
    const QRect cell = table->visualRect(model->index(1, 0));
    const QColor selectedPixel = table->viewport()->grab().toImage().pixelColor(cell.center() + QPoint(cell.width() / 4, 0));
    button->setFocus(Qt::MouseFocusReason);
    spin(20);
    check(selectionFill(table) == color(Token::HoverTint), "selection: gray while the list doesn't have focus");
    const QColor unfocusedPixel = table->viewport()->grab().toImage().pixelColor(cell.center() + QPoint(cell.width() / 4, 0));
    check(selectedPixel.blue() - selectedPixel.red() > 20 && qAbs(unfocusedPixel.blue() - unfocusedPixel.red()) < 8,
          "selection: drawn blue with focus, gray without");
    check(QApplication::palette().color(QPalette::Highlight) == color(Token::AccentSoft) &&
              QApplication::palette().color(QPalette::HighlightedText) == color(Token::TextPrimary),
          "selection: the palette's highlight is the soft accent, not a solid block");

    // Nothing selected, tabbed in: the current cell wears a ring.
    table->clearSelection();
    table->selectionModel()->setCurrentIndex(model->index(2, 1), QItemSelectionModel::NoUpdate);
    table->setFocus(Qt::TabFocusReason);
    spin(20);
    const QRect current = table->visualRect(model->index(2, 1));
    const QImage ringShot = table->viewport()->grab().toImage();
    check(isAccent(ringShot.pixelColor(current.left() + 1, current.center().y())) &&
              !isAccent(ringShot.pixelColor(current.center())),
          "focus: the current cell's inset ring, under keyboard focus");
    first->setFocus(Qt::MouseFocusReason);  // a click from elsewhere
    table->setFocus(Qt::MouseFocusReason);
    spin(20);
    check(!isAccent(table->viewport()->grab().toImage().pixelColor(current.left() + 1, current.center().y())),
          "focus: and none after a click");

    // A disabled primary button is a plain one, not a faded blue.
    button->setProperty("primary", true);
    button->setEnabled(false);
    spin(20);
    const QImage disabled = button->grab().toImage();
    const QColor body = disabled.pixelColor(metric::focusInset + metric::s4, disabled.height() / 2);
    check(qAbs(body.blue() - body.red()) < 12, "disabled primary: no blue in its body");
    window.close();
}

// Lists the style sheet draws (History, panes) select by focus like the rest, and
// joined buttons take Tab one segment at a time, with a ring for the keyboard only.
void testListFocusAndJoinedButtons() {
    const auto spin = [](int ms) {
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < ms) QApplication::processEvents();
    };
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* first = new QPushButton(QStringLiteral("First"));
    auto* pane = new QListWidget;
    pane->setProperty("pane", true);
    pane->addItems({QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
    auto* history = new QListWidget;
    history->setObjectName(QStringLiteral("HistoryList"));
    history->addItems({QStringLiteral("SELECT 1"), QStringLiteral("SELECT 2")});
    auto* joined = new JoinedButtons({{QStringLiteral("Discard")}, {QStringLiteral("Preview")}, {QStringLiteral("Commit"), {}, {}, true}});
    auto* last = new QPushButton(QStringLiteral("Last"));
    layout->addWidget(first);
    layout->addWidget(pane);
    layout->addWidget(history);
    layout->addWidget(joined);
    layout->addWidget(last);
    window.resize(320, 360);
    window.show();
    window.activateWindow();
    spin(50);

    const QColor accent = color(Token::Accent);
    const auto bluish = [](const QColor& c) { return c.blue() - c.red() > 20; };
    for (QListWidget* list : {pane, history}) {
        list->setCurrentRow(1);
        const QRect row = list->visualItemRect(list->item(1));
        const auto pixel = [&] { return list->viewport()->grab().toImage().pixelColor(row.center() + QPoint(row.width() / 4, 0)); };
        list->setFocus(Qt::MouseFocusReason);
        spin(20);
        const QColor focused = pixel();
        first->setFocus(Qt::MouseFocusReason);
        spin(20);
        const QColor unfocused = pixel();
        const QString name = list == pane ? QStringLiteral("pane list") : QStringLiteral("History list");
        check(bluish(focused), qPrintable(name + ": selection in the soft accent while focused"));
        check(qAbs(unfocused.blue() - unfocused.red()) < 8, qPrintable(name + ": gray once focus leaves"));
    }

    // Tab walks Discard, Preview, Commit, then leaves; Shift+Tab comes back in on Commit.
    check(joined->focusPolicy() & Qt::TabFocus, "joined: a Tab stop");
    history->setFocus(Qt::TabFocusReason);
    const auto press = [&](QWidget* w, int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QKeyEvent down(QEvent::KeyPress, key, mods);
        QApplication::sendEvent(w, &down);
        spin(10);
    };
    press(history, Qt::Key_Tab);
    check(joined->hasFocus() && joined->focusedSegment() == 0 && hasKeyboardFocus(joined), "joined: Tab lands on the first segment");
    const auto ringAt = [&](int index) {
        const QImage shot = joined->grab().toImage();
        const QRect r = joined->segmentRect(index);
        const QColor c = shot.pixelColor(r.center().x(), metric::focusRingWidth / 2);
        const QColor want = index == 2 ? color(Token::OnAccent) : accent;
        return qAbs(c.red() - want.red()) < 24 && qAbs(c.green() - want.green()) < 24 && qAbs(c.blue() - want.blue()) < 24;
    };
    check(ringAt(0) && !ringAt(1), "joined: the ring is on the focused segment only");
    press(joined, Qt::Key_Tab);
    check(joined->hasFocus() && joined->focusedSegment() == 1 && ringAt(1), "joined: Tab moves to the next segment");
    int clicked = -1;
    QObject::connect(joined, &JoinedButtons::clicked, joined, [&](int i) { clicked = i; });
    press(joined, Qt::Key_Space);
    check(clicked == 1, "joined: Space presses the focused segment");
    press(joined, Qt::Key_Right);
    press(joined, Qt::Key_Return);
    check(clicked == 2 && ringAt(2), "joined: arrows move, Enter presses, ring shows on the primary too");
    press(joined, Qt::Key_Tab);
    check(last->hasFocus(), "joined: Tab past the last segment moves on");
    press(last, Qt::Key_Backtab, Qt::ShiftModifier);
    check(joined->hasFocus() && joined->focusedSegment() == 2, "joined: Shift+Tab comes back in on the last segment");
    first->setFocus(Qt::MouseFocusReason);
    joined->setFocus(Qt::MouseFocusReason);
    spin(10);
    check(joined->hasFocus() && !hasKeyboardFocus(joined) && !ringAt(joined->focusedSegment()), "joined: no ring from a click");
    window.close();
}

// Item text tinted from a token follows a theme switch, nested rows too.
void testItemTokens(Theme& t) {
    const Theme::Appearance was = t.appearance();
    QStandardItemModel model;
    auto* top = new QStandardItem(QStringLiteral("NULL"));
    auto* child = new QStandardItem(QStringLiteral("12"));
    auto* plain = new QStandardItem(QStringLiteral("plain"));
    top->appendRow(child);
    model.appendRow({top, plain});
    const auto tint = [](QStandardItem* item, Token token) {
        item->setForeground(color(token));
        item->setData(int(token), ItemTokenRole);
    };
    t.setAppearance(Theme::Appearance::Dark);
    tint(top, Token::TextTertiary);
    tint(child, Token::TextSecondary);
    followItemTokens(&model);
    t.setAppearance(Theme::Appearance::Light);
    check(top->foreground().color() == color(Token::TextTertiary) && child->foreground().color() == color(Token::TextSecondary) &&
              !plain->data(Qt::ForegroundRole).isValid(),
          "item tokens: tinted again in the new theme, untinted items left alone");
    t.setAppearance(was);
}

void testStyleSheet(const Theme& t) {
    const QString qss = t.styleSheet();
    check(!qss.contains(QLatin1Char('%')), "qss has no unresolved tokens");
    check(!qss.contains(QLatin1Char('#') + QStringLiteral("0")), "qss has no literal colors");
}

void testAppearance(Theme& t) {
    t.setAppearance(Theme::Appearance::Light);
    check(!t.isDark(), "light override applies");
    check(QSettings().value("ui/appearance").toInt() == int(Theme::Appearance::Light), "override persists");
    check(t.palette().color(QPalette::Window) == QColor("#FFFFFF"), "light palette");
    t.setAppearance(Theme::Appearance::Dark);
    check(t.isDark(), "dark override applies");
    check(t.palette().color(QPalette::Window) == QColor("#1E1E1E"), "dark palette");
    t.setAppearance(Theme::Appearance::System);
    check(t.sidebarTranslucent(), "translucent sidebar defaults on");
    t.setSidebarTranslucent(false);
    check(!QSettings().value("ui/sidebarTranslucent").toBool(), "sidebar choice persists");
    t.setSidebarTranslucent(true);
    check(QSettings().value("ui/appearance").toInt() == int(Theme::Appearance::System), "system persists");
}

void testIcons() {
    const QPixmap pm = icons::pixmap("search", 16, QColor("#FF0000"), 2.0);
    check(pm.size() == QSize(32, 32), "icon scales with dpr");
    const QImage image = pm.toImage();
    bool tinted = false;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) > 200 && qRed(image.pixel(x, y)) > 200 &&
                qGreen(image.pixel(x, y)) < 40)
                tinted = true;
    check(tinted, "icon takes the tint color");
}


// The fade marks each edge with more past it, and paints the background there.
void testEdgeFade() {
    QPlainTextEdit text;
    text.setLineWrapMode(QPlainTextEdit::NoWrap);
    text.setFrameShape(QFrame::NoFrame);
    text.setStyleSheet(QStringLiteral("QPlainTextEdit { background: %1; }").arg(color(Token::BgWindow).name()));
    // Solid blocks: without the fade, the edge pixel would be text.
    text.setPlainText(QString(400, QChar(0x2588)) + QString(QStringLiteral("\nline")).repeated(60));
    text.resize(300, 200);
    EdgeFade* fade = EdgeFade::install(&text, Token::BgWindow);
    text.show();
    QApplication::processEvents();
    check(fade->testAttribute(Qt::WA_TransparentForMouseEvents), "fade: clicks go through");
    check(fade->geometry() == text.viewport()->rect(), "fade: covers the viewport");
    check(fade->edges() == (EdgeFade::Right | EdgeFade::Bottom), "fade: at the start, the right and bottom have more");
    text.horizontalScrollBar()->setValue(text.horizontalScrollBar()->maximum());
    text.verticalScrollBar()->setValue(text.verticalScrollBar()->maximum() / 2);
    check(fade->edges() == (EdgeFade::Left | EdgeFade::Top | EdgeFade::Bottom), "fade: scrolled, the other edges too");
    QApplication::processEvents();
    check(fade->geometry() == text.viewport()->rect(), "fade: scrolling doesn't carry it off with the content");

    // Over the text at the very edge, only the background shows.
    text.horizontalScrollBar()->setValue(0);
    text.verticalScrollBar()->setValue(0);
    QApplication::processEvents();
    const QImage shot = text.viewport()->grab().toImage();
    const qreal dpr = shot.devicePixelRatio();
    const int y = int(text.cursorRect(QTextCursor(text.document())).center().y() * dpr);  // the first line
    const auto near = [](const QColor& a, const QColor& b) {
        return qAbs(a.red() - b.red()) < 8 && qAbs(a.green() - b.green()) < 8 && qAbs(a.blue() - b.blue()) < 8;
    };
    const QColor bg = color(Token::BgWindow);
    check(near(shot.pixelColor(shot.width() - 1, y), bg), "fade: the last pixel is the background");
    check(!near(shot.pixelColor(shot.width() - int((metric::fadeSize + 8) * dpr), y), bg),
          "fade: text before the fade is untouched");

    text.setPlainText(QStringLiteral("short"));
    QApplication::processEvents();
    check(fade->edges() == EdgeFade::None, "fade: nothing past the edges, no fade");
    QPlainTextEdit sideways;
    sideways.setLineWrapMode(QPlainTextEdit::NoWrap);
    sideways.setPlainText(QString(400, QLatin1Char('M')) + QString(QStringLiteral("\nline")).repeated(60));
    sideways.resize(300, 200);
    EdgeFade* horizontal = EdgeFade::install(&sideways, Token::BgWindow, Qt::Horizontal);
    sideways.show();
    QApplication::processEvents();
    check(horizontal->edges() == EdgeFade::Right, "fade: one direction only, when asked");
}


// A table: the fade switches sides with the scroll, and its header row fades the same.
void testTableFade() {
    QStandardItemModel model(30, 20);
    QTableView table;
    table.setModel(&model);
    table.resize(400, 300);
    EdgeFade* rows = EdgeFade::install(&table, Token::BgWindow, Qt::Horizontal);
    table.show();
    QApplication::processEvents();
    auto* header = table.horizontalHeader()->viewport()->findChild<EdgeFade*>("EdgeFade");
    check(header != nullptr, "table fade: the header row has one too");
    if (!header) return;
    check(rows->edges() == EdgeFade::Right && header->edges() == EdgeFade::Right, "table fade: at the start, the right");
    QScrollBar* bar = table.horizontalScrollBar();
    bar->setValue(bar->maximum() / 2);
    QApplication::processEvents();
    check(rows->edges() == (EdgeFade::Left | EdgeFade::Right) && header->edges() == (EdgeFade::Left | EdgeFade::Right),
          "table fade: in the middle, both sides");
    check(rows->geometry() == table.viewport()->rect() && header->geometry() == table.horizontalHeader()->viewport()->rect(),
          "table fade: both stay over their viewport while scrolling");
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    check(rows->edges() == EdgeFade::Left && header->edges() == EdgeFade::Left, "table fade: at the end, the left");
    check(rows->geometry() == table.viewport()->rect() && header->geometry() == table.horizontalHeader()->viewport()->rect(),
          "table fade: and still in place");
    // The left edge really is painted over the first visible cells' text.
    model.setHorizontalHeaderLabels(QStringList(20, QString(12, QChar(0x2588))));
    QApplication::processEvents();
    const QImage shot = table.horizontalHeader()->viewport()->grab().toImage();
    const QColor bg = color(Token::BgWindow);
    const QColor edge = shot.pixelColor(0, shot.height() / 2);
    check(qAbs(edge.red() - bg.red()) < 8 && qAbs(edge.green() - bg.green()) < 8 && qAbs(edge.blue() - bg.blue()) < 8,
          "table fade: the header's left edge is the background");
}

}  // namespace

// Tooltips appear as themselves at once: no fade or slide stand-in drawn first.
void testPopupsAppearAtOnce(bool effectsWereOn) {
    std::fprintf(stderr, "system tooltip effects were %s\n", effectsWereOn ? "on" : "off");
    check(!QApplication::isEffectEnabled(Qt::UI_FadeTooltip) && !QApplication::isEffectEnabled(Qt::UI_AnimateTooltip) &&
              !QApplication::isEffectEnabled(Qt::UI_FadeMenu) && !QApplication::isEffectEnabled(Qt::UI_AnimateMenu) &&
              !QApplication::isEffectEnabled(Qt::UI_AnimateCombo),
          "popups: Qt's fade and slide effects are off");
    QWidget anchor;
    anchor.resize(200, 100);
    anchor.move(2700, -650);
    anchor.show();
    QApplication::processEvents();
    QToolTip::showText(anchor.mapToGlobal(QPoint(20, 20)), QStringLiteral("Refresh Table"), &anchor);
    QApplication::processEvents();
    bool tip = false, standIn = false;
    for (QWidget* top : QApplication::topLevelWidgets()) {
        if (!top->isVisible()) continue;
        tip = tip || top->inherits("QTipLabel");
        standIn = standIn || top->inherits("QAlphaWidget") || top->inherits("QRollEffect");
    }
    check(tip && !standIn, "popups: the tooltip itself shows at once, not a fading snapshot");
    QToolTip::hideText();
    QApplication::processEvents();
}

// Popovers fade with a 4 px drop and panels ease their size; with Windows'
// animations off, both happen at once.
void testMotion() {
    QWidget host;
    host.resize(400, 300);
    auto* popover = new QWidget(&host);
    popover->setGeometry(0, 40, 400, 260);
    auto* panel = new QWidget(&host);
    panel->setGeometry(0, 0, 200, 40);
    panel->hide();
    host.show();
    QApplication::processEvents();
    const auto settle = [](const std::function<bool()>& done) {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < 2000) QApplication::processEvents(QEventLoop::AllEvents, 10);
    };

    setMotionOverride(1);
    check(motionEnabled() && motionMs(180) == 180, "motion: on, durations as given");
    QElapsedTimer timer;
    timer.start();
    popIn(popover);
    check(isPopping(popover) && popover->y() == 36 && popover->graphicsEffect(), "motion: a popover starts 4 px up, faded");
    settle([&] { return !isPopping(popover); });
    const qint64 took = timer.elapsed();
    check(popover->y() == 40 && !popover->graphicsEffect() && took >= 150 && took < 600,
          qPrintable(QStringLiteral("motion: it lands in about 180 ms (%1)").arg(took)));
    popOut(popover);
    check(popover->isVisible() && popover->testAttribute(Qt::WA_TransparentForMouseEvents), "motion: on the way out it takes no clicks");
    settle([&] { return !isPopping(popover); });
    check(popover->isHidden() && !popover->testAttribute(Qt::WA_TransparentForMouseEvents) && popover->y() == 40,
          "motion: then hides, back in place");

    int size = -1;
    slidePanel(panel, true, 200, [&](int s) { size = s; });
    check(panel->isVisible() && isSliding(panel) && isSlidingOpen(panel) && size == 0, "motion: a panel opens from nothing");
    settle([&] { return !isSliding(panel); });
    check(size == 200 && panel->isVisible(), "motion: to its full size");
    slidePanel(panel, false, 200, [&](int s) { size = s; });
    QElapsedTimer partWay;
    partWay.start();
    while (partWay.elapsed() < 90) QApplication::processEvents(QEventLoop::AllEvents, 10);
    slidePanel(panel, true, 200, [&](int s) { size = s; });  // turns back mid-way
    check(size > 0 && size < 200 && isSlidingOpen(panel), "motion: turned back mid-way, from where it was");
    settle([&] { return !isSliding(panel); });
    check(size == 200 && panel->isVisible(), "motion: and opens again");

    setMotionOverride(0);
    check(!motionEnabled() && motionMs(180) == 0, "motion: off, no durations");
    popIn(popover);
    check(!isPopping(popover) && popover->y() == 40 && !popover->graphicsEffect(), "motion: off, a popover is just there");
    popOut(popover);
    check(popover->isHidden(), "motion: and just goes");
    slidePanel(panel, false, 200, [&](int s) { size = s; });
    check(!isSliding(panel) && size == 0 && panel->isHidden(), "motion: off, a panel closes at once");
    setMotionOverride(-1);
}

// The spinner swirls only while shown: the head turns and the arc grows and shrinks.
void testSpinner() {
    Spinner spinner;
    check(!spinner.isSpinning(), "spinner: still until shown");
    spinner.move(2700, -650);
    spinner.show();
    QApplication::processEvents();
    check(spinner.isSpinning(), "spinner: turns once shown");
    const qreal head = spinner.headAngle(), span = spinner.arcSpan();
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 200) QApplication::processEvents();
    check(spinner.headAngle() != head && spinner.arcSpan() != span, "spinner: the arc moves and changes length");
    // The arc is drawn: a stroke stands out from the background, well past the faint ring.
    QImage frame = spinner.grab().toImage();
    const int background = qGray(frame.pixel(0, 0));
    int strong = 0;
    for (int y = 0; y < frame.height(); ++y)
        for (int x = 0; x < frame.width(); ++x)
            if (qAbs(qGray(frame.pixel(x, y)) - background) > 60) ++strong;
    check(strong > 10, "spinner: draws its arc");
    spinner.hide();
    check(!spinner.isSpinning(), "spinner: hidden, it stops ticking");
}

void spin(int ms) {
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < ms) QApplication::processEvents();
}

bool waitUntil(const std::function<bool()>& ready, int ms = 3000) {
    QElapsedTimer wait;
    wait.start();
    while (!ready() && wait.elapsed() < ms) QApplication::processEvents();
    return ready();
}

// Through Qt's shortcut map, as a real key press goes.
void pressKey(QWidget* target, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    if (qt_sendShortcutOverrideEvent(target, 0, key, modifiers)) return;
    QKeyEvent press(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(target, &press);
    QKeyEvent release(QEvent::KeyRelease, key, modifiers);
    QApplication::sendEvent(target, &release);
}

// A sheet with a title, a body of the given height and a button row.
struct TestSheet {
    SlidePanel* panel;
    QWidget* filler;
    SheetBody* body;
    QLabel* title;
    QPushButton* ok;

    TestSheet(FramelessWindow* host, int bodyHeight) : panel(new SlidePanel(SlidePanel::Mode::Sheet, host)) {
        auto* content = new QWidget;
        auto* layout = new QVBoxLayout(content);
        title = new QLabel(QStringLiteral("Title"), content);
        auto* inner = new QWidget;
        auto* innerLayout = new QVBoxLayout(inner);
        innerLayout->setContentsMargins(0, 0, 0, 0);
        filler = new QWidget(inner);
        filler->setMinimumHeight(bodyHeight);
        innerLayout->addWidget(filler);
        body = new SheetBody(inner, content);
        ok = new QPushButton(QStringLiteral("OK"), content);
        layout->addWidget(title);
        layout->addWidget(body, 1);
        layout->addWidget(ok);
        panel->setContent(content);
        QObject::connect(panel, &SlidePanel::dismissed, panel, &SlidePanel::slideClosed);
    }
    QWidget* frame() const { return title->parentWidget()->parentWidget(); }
    bool landed() const { return panel->isOpen() && frame()->isVisible(); }
};

// A sheet taller than its window keeps the window's size: the body scrolls, the
// title and buttons stay in view. Content that grows later eases the sheet taller.
void testSheetFitsWindow() {
    FramelessWindow window;
    window.resize(900, 460);
    window.move(2700, -650);
    window.show();
    spin(100);
    const QSize before = window.size();
    TestSheet tall(&window, 900);
    tall.panel->slideOpen();
    check(waitUntil([&] { return tall.landed(); }), "sheet fit: opens");
    spin(50);
    const QRect inPanel = QRect(QPoint(0, 0), tall.panel->size());
    const QRect okAt(tall.ok->mapTo(tall.panel, QPoint(0, 0)), tall.ok->size());
    const QRect titleAt(tall.title->mapTo(tall.panel, QPoint(0, 0)), tall.title->size());
    check(window.size() == before, "sheet fit: the window doesn't grow");
    check(tall.frame()->geometry().bottom() < tall.panel->height(), "sheet fit: no taller than the window");
    check(inPanel.contains(okAt) && inPanel.contains(titleAt), "sheet fit: title and buttons in view");
    check(tall.body->verticalScrollBar()->maximum() > 0, "sheet fit: the body scrolls instead");
    check(!tall.body->widget()->autoFillBackground() && !tall.body->viewport()->autoFillBackground(),
          "sheet fit: the body shows the sheet's surface, not a window-colored band");
    tall.panel->slideClosed();
    check(waitUntil([&] { return !tall.panel->isVisible(); }), "sheet fit: closes");

    TestSheet small(&window, 60);
    small.panel->slideOpen();
    check(waitUntil([&] { return small.landed(); }), "sheet grow: opens");
    spin(50);
    const int shortHeight = small.frame()->height();
    small.filler->setMinimumHeight(180);
    const bool grew = waitUntil([&] { return small.frame()->height() >= shortHeight + 110; }, 1000);
    spin(300);  // eased, not jumped
    check(grew && small.body->verticalScrollBar()->maximum() == 0 && small.title->mapTo(small.panel, QPoint(0, 0)).y() >= 0,
          "sheet grow: grows with its content, nothing scrolled or clipped");
    small.panel->slideClosed();
    waitUntil([&] { return !small.panel->isVisible(); });
    delete tall.panel;
    delete small.panel;
}

// One sheet at a time: the window's shortcuts and toolbar don't reach past an
// open sheet, Esc closes the one in front, and a sheet asked for while held
// waits until it's let go.
void testOneSheetAtATime() {
    FramelessWindow window;
    window.resize(900, 600);
    window.move(2700, -650);
    window.show();
    window.activateWindow();
    spin(100);
    TestSheet first(&window, 100);
    TestSheet second(&window, 100);
    auto* opener = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), &window);
    QObject::connect(opener, &QShortcut::activated, second.panel, &SlidePanel::slideOpen);
    first.panel->slideOpen();
    check(waitUntil([&] { return first.landed(); }), "one sheet: the first opens");
    check(waitUntil([&] { return first.panel->isLanded(); }, 2000), "one sheet: and says it has landed");
    check(SlidePanel::topOpen(&window) == first.panel, "one sheet: it's in front");
    pressKey(QApplication::focusWidget() ? QApplication::focusWidget() : first.panel, Qt::Key_K, Qt::ControlModifier);
    spin(50);
    check(!second.panel->isOpen(), "one sheet: a window shortcut can't open another over it");
    // Esc closes it, and nothing else is left in front.
    pressKey(QApplication::focusWidget() ? QApplication::focusWidget() : first.panel, Qt::Key_Escape);
    check(waitUntil([&] { return !first.panel->isVisible(); }) && !SlidePanel::topOpen(&window) && !first.panel->isLanded(),
          "one sheet: Esc closes it");
    pressKey(window.focusWidget() ? window.focusWidget() : &window, Qt::Key_K, Qt::ControlModifier);
    check(waitUntil([&] { return second.landed(); }), "one sheet: with none open, the shortcut works again");

    // A question the sheet asks itself goes over it; Esc then closes the front one, then the one below.
    QObject::connect(second.ok, &QPushButton::clicked, first.panel, &SlidePanel::slideOpen);
    second.ok->click();
    check(waitUntil([&] { return first.landed(); }) && SlidePanel::topOpen(&window) == first.panel,
          "one sheet: a sheet's own question goes over it");
    pressKey(QApplication::focusWidget(), Qt::Key_Escape);
    check(waitUntil([&] { return !first.panel->isVisible(); }) && SlidePanel::topOpen(&window) == second.panel,
          "one sheet: Esc closes the question");
    check(second.panel->isAncestorOf(QApplication::focusWidget()) || QApplication::focusWidget() == second.panel,
          "one sheet: the keyboard is back on the sheet below");
    pressKey(QApplication::focusWidget(), Qt::Key_Escape);
    check(waitUntil([&] { return !second.panel->isVisible(); }) && !SlidePanel::topOpen(&window),
          "one sheet: and Esc closes that one too");

    // A sheet that doesn't listen for dismissed still closes on Esc, like its Cancel.
    {
        TestSheet plain(&window, 100);
        QObject::disconnect(plain.panel, &SlidePanel::dismissed, nullptr, nullptr);
        plain.panel->slideOpen();
        check(waitUntil([&] { return plain.landed(); }), "one sheet: a plain sheet opens");
        pressKey(QApplication::focusWidget() ? QApplication::focusWidget() : plain.panel, Qt::Key_Escape);
        check(waitUntil([&] { return !plain.panel->isVisible(); }) && !SlidePanel::topOpen(&window),
              "one sheet: Esc closes a sheet with no dismissed handler");
        delete plain.panel;
    }

    // Held, a sheet waits and opens when let go.
    SlidePanel::setHeld(true);
    first.panel->slideOpen();
    spin(300);
    check(first.panel->isOpen() && !first.panel->isVisible(), "one sheet: held, it waits");
    SlidePanel::setHeld(false);
    check(waitUntil([&] { return first.landed(); }), "one sheet: let go, it opens");
    first.panel->slideClosed();
    waitUntil([&] { return !first.panel->isVisible(); });
    delete first.panel;
    delete second.panel;
}

// The translucent sidebar setting changes what the sidebar paints, live: a see-through
// tint over Mica when on (and the system allows it), the solid color when off.
void testSidebarEffectToggle(Theme& theme) {
    FramelessWindow window;
    window.resize(900, 500);
    window.move(2700, -650);
    Sidebar* bar = window.sidebar();
    window.show();
    spin(50);
    const auto alphaAt = [&] {
        const QImage image = bar->grab(QRect(bar->width() / 2, bar->height() - 4, 1, 1)).toImage();
        return qAlpha(image.pixel(0, 0));
    };
    const bool was = theme.sidebarTranslucent();
    theme.setSidebarTranslucent(false);
    spin(20);
    check(alphaAt() == 255, "sidebar effect: off, the sidebar is solid");
    check(!bar->isTranslucent(), "sidebar effect: off");
    theme.setSidebarTranslucent(true);
    spin(20);
    // Where Windows has Mica and transparency effects on, as on the machines this runs on.
    check(bar->isTranslucent() == (alphaAt() < 255), "sidebar effect: on, the tint lets the backdrop through");
    std::fprintf(stderr, "sidebar effect: on=%d alpha=%d\n", int(bar->isTranslucent()), alphaAt());
    theme.setSidebarTranslucent(was);
}

// Over a translucent sidebar the fade stays off: a solid band would show over Mica.
void testFadeOverTranslucentSidebar() {
    Sidebar bar;
    auto* text = new QPlainTextEdit;
    text->setPlainText(QString(QStringLiteral("line\n")).repeated(80));
    bar.setContent(text);
    bar.resize(240, 300);
    EdgeFade* fade = EdgeFade::install(text, Token::BgSidebar, Qt::Vertical);
    bar.show();
    QApplication::processEvents();
    check(fade->edges() == EdgeFade::Bottom, "sidebar fade: solid, the bottom fades");
    bar.setTranslucent(true);
    QApplication::processEvents();
    check(fade->edges() == EdgeFade::None, "sidebar fade: translucent, no fade to band over Mica");
    bar.setTranslucent(false);
    check(fade->edges() == EdgeFade::Bottom, "sidebar fade: and back");
}

// A group's rows fill it: no extra room above the first or below the last, so the
// end rows center their content in the same space the middle rows do.
void testFormGroupRows() {
    FormGroup group;
    QWidget* first = group.addSettingRow(QStringLiteral("Theme"), new QWidget);
    QWidget* middle = group.addSettingRow(QStringLiteral("Density"), new QWidget, QStringLiteral("A hint"));
    QWidget* last = group.addSettingRow(QStringLiteral("Translucent sidebar"), new QWidget);
    group.resize(500, group.sizeHint().height());
    group.move(2700, -650);
    group.show();
    QApplication::processEvents();
    check(first->y() == 0 && last->geometry().bottom() == group.height() - 1, "form rows: the rows fill the group, top to bottom");
    check(first->height() == last->height() && middle->height() == first->height(),
          "form rows: every row is the same height, with a hint or without");
    group.hide();

    // A hint that wraps grows its row, with the same room above and below as the others.
    FormGroup narrow;
    QWidget* wrapped = narrow.addSettingRow(QStringLiteral("Default Safe Mode"), new QWidget,
                                            QStringLiteral("Alert modes ask before a query is sent; Safe modes also want "
                                                           "the database password, and this hint runs on to a second line."));
    const int tall = narrow.heightForWidth(320);
    narrow.resize(320, tall > 0 ? tall : narrow.sizeHint().height());
    narrow.move(2700, -650);
    narrow.show();
    QApplication::processEvents();
    auto* label = wrapped->findChild<QLabel*>(QStringLiteral("SettingLabel"));
    auto* hint = wrapped->findChild<QLabel*>(QStringLiteral("SettingHint"));
    const bool wraps = hint && hint->height() > 2 * hint->fontMetrics().height() - 2;
    check(wraps && wrapped->height() > first->height(), "form rows: a wrapped hint grows its row");
    check(label && hint && label->y() >= metric::s8 && wrapped->height() - hint->geometry().bottom() - 1 >= metric::s8,
          "form rows: a wrapped hint keeps the row's room above and below");
    narrow.hide();
}

// A very long menu label, like a 63-character schema name, doesn't stretch the menu
// past a sane width; it shortens instead.
void testLongMenuLabel() {
    QWidget host;
    QStyleOptionMenuItem item;
    item.initFrom(&host);
    item.menuItemType = QStyleOptionMenuItem::Normal;
    item.text = QString(63, QLatin1Char('w'));
    const int wide = host.style()->sizeFromContents(QStyle::CT_MenuItem, &item, QSize(2000, metric::menuRow), &host).width();
    item.text = QStringLiteral("public");
    const int narrow = host.style()->sizeFromContents(QStyle::CT_MenuItem, &item, QSize(40, metric::menuRow), &host).width();
    check(narrow < wide && wide < metric::paletteWidth, "menus: a long label is capped and shortens");
}

// A name someone chose keeps its & in a menu.
void testMenuText() {
    check(menuText(QStringLiteral("R&D")) == QStringLiteral("R&&D") && menuText(QStringLiteral("a\tb")) == QStringLiteral("a b"),
          "menu text: & doubled, a tab made a space");
    QMenu menu;
    QAction* raw = menu.addAction(QStringLiteral("R&D"));
    QAction* named = menu.addAction(menuText(QStringLiteral("R&D")));
    check(raw->iconText() == QStringLiteral("RD") && named->iconText() == QStringLiteral("R&D"),
          "menu text: R&D reads R&D, not RD");

    // Shortcuts read the way Windows names the keys, the same in menus, tooltips and the keymap.
    check(keyText(QKeySequence(Qt::CTRL | Qt::Key_Return)) == QStringLiteral("Ctrl+Enter") &&
              keyText(QKeySequence(Qt::Key_Delete)) == QStringLiteral("Delete") &&
              keyText(QKeySequence(Qt::ALT | Qt::Key_Delete)) == QStringLiteral("Alt+Delete") &&
              keyText(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Delete)) == QStringLiteral("Ctrl+Shift+Delete") &&
              keyText(QKeySequence(Qt::Key_PageDown)) == QStringLiteral("Page Down"),
          qPrintable(QStringLiteral("key text: Enter and Delete, not Return and Del (%1, %2)")
                         .arg(keyText(QKeySequence(Qt::CTRL | Qt::Key_Return)), keyText(QKeySequence(Qt::Key_Delete)))));
    check(keyText(QKeySequence(Qt::CTRL | Qt::Key_D)) == QStringLiteral("Ctrl+D") &&
              keyText(QStringLiteral("Ctrl+Return, Del")) == QStringLiteral("Ctrl+Enter, Delete"),
          "key text: other keys and lists as they were");
}

// Overlays start under the real title bar, the compact one included.
void testTitleBarBottom() {
    FramelessWindow window;
    window.resize(600, 400);
    window.move(2700, -650);
    window.show();
    QApplication::processEvents();
    check(window.titleBarBottom() == metric::titleBarHeight, "title bar bottom: the toolbar's 52 px");
    window.titleBar()->setFixedHeight(metric::titleBarCompact);
    QApplication::processEvents();
    check(window.titleBarBottom() == metric::titleBarCompact, "title bar bottom: follows a compact title bar");
    window.close();
}

// A form label sits on its field's text line, not above it.
void testFormLabelsCentered() {
    QWidget host;
    auto* form = new QFormLayout(&host);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto* field = new QLineEdit(QStringLiteral("Delimiter"), &host);
    form->addRow(QStringLiteral("Delimiter"), field);
    centerFormLabels(form);
    host.resize(320, 60);
    host.move(2700, -650);
    host.show();
    QApplication::processEvents();
    const QImage image = host.grab().toImage();
    const qreal dpr = host.devicePixelRatioF();
    // The middle of the ink rows in a column band, in logical px.
    const auto inkMiddle = [&](int from, int to) {
        const QRgb fill = image.pixel(0, 0);
        int top = -1, bottom = -1;
        for (int y = 0; y < image.height(); ++y)
            for (int x = int(from * dpr); x < int(to * dpr); ++x)
                if (qAbs(qGray(image.pixel(x, y)) - qGray(fill)) > 90) {
                    if (top < 0) top = y;
                    bottom = y;
                    break;
                }
        return (top + bottom) / 2.0 / dpr;
    };
    auto* label = qobject_cast<QLabel*>(form->labelForField(field));
    const QRect l = label ? label->geometry() : QRect();
    const QRect f = field->geometry().adjusted(metric::focusInset + metric::s4, 0, -metric::focusInset - metric::s4, 0);
    const qreal labelY = inkMiddle(l.left(), l.right()), fieldY = inkMiddle(f.left(), f.left() + l.width());
    if (qAbs(labelY - fieldY) > 1) std::fprintf(stderr, "  label text at %.1f, field text at %.1f\n", labelY, fieldY);
    check(label && qAbs(labelY - fieldY) <= 1, "form labels: on the field's text line");
    host.hide();
}

// A pop-up button's text starts where a field's does, so stacked rows line up.
void testComboTextLinesUp() {
    QWidget host;
    auto* layout = new QVBoxLayout(&host);
    auto* field = new QLineEdit(QStringLiteral("Hello"), &host);
    auto* combo = new QComboBox(&host);
    combo->addItem(QStringLiteral("Hello"));
    layout->addWidget(field);
    layout->addWidget(combo);
    host.resize(240, 100);
    host.move(2700, -650);
    host.show();
    QApplication::processEvents();
    // The first column with ink, past the control's border.
    const auto firstInk = [](QWidget* w) {
        const QImage image = w->grab().toImage();
        const int y0 = image.height() / 2 - 4, y1 = image.height() / 2 + 4;
        const QRgb fill = image.pixel(metric::focusInset + 3, image.height() / 2);
        for (int x = metric::focusInset + 3; x < image.width() / 2; ++x)
            for (int y = y0; y <= y1; ++y)
                if (qAbs(qGray(image.pixel(x, y)) - qGray(fill)) > 60) return int(x / w->devicePixelRatioF());
        return -1;
    };
    const int fieldX = firstInk(field), comboX = firstInk(combo);
    if (fieldX != comboX) std::fprintf(stderr, "  field text at %d, pop-up text at %d\n", fieldX, comboX);
    check(fieldX > 0 && fieldX == comboX, "pop-up text: starts where a field's text does");
    host.hide();
}

// Tabs cut off at a scrolling tab bar's edges fade out, and the right fade sits before the
// scroll buttons rather than under them.
void testTabTearFade() {
    QTabBar bar;
    bar.setExpanding(false);
    for (int i = 0; i < 12; ++i) bar.addTab(QStringLiteral("Query %1").arg(i + 1));
    bar.resize(240, 32);
    bar.move(2700, -650);
    bar.show();
    QApplication::processEvents();
    int buttons = bar.width();
    for (QToolButton* b : bar.findChildren<QToolButton*>(Qt::FindDirectChildrenOnly))
        if (b->isVisible()) buttons = qMin(buttons, b->x());
    QStyleOptionTab opt;
    opt.initFrom(&bar);
    opt.rect = bar.rect();
    const QRect right = bar.style()->subElementRect(QStyle::SE_TabBarTearIndicatorRight, &opt, &bar);
    check(buttons < bar.width() && right.right() + 1 == buttons && right.width() == metric::fadeSize,
          "tab fade: the right fade ends where the scroll buttons start");
    QImage image(metric::fadeSize, 32, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        opt.rect = image.rect();
        bar.style()->drawPrimitive(QStyle::PE_IndicatorTabTear, &opt, &p, &bar);
    }
    check(qAlpha(image.pixel(0, 16)) >= 240 && qAlpha(image.pixel(metric::fadeSize - 1, 16)) < 32,
          "tab fade: the left tear is a fade from the edge, not a mark");
    bar.hide();
}

// The header is as tall as a grid row and pads its labels like the cells, at either density.
void testGridHeaderDensity(Theme& theme) {
    QStandardItemModel model(2, 2);
    model.setHorizontalHeaderLabels({QStringLiteral("id"), QStringLiteral("name")});
    QTableView view;
    view.setHorizontalHeader(new GridHeader(&view));
    view.setModel(&model);
    styleGrid(&view);
    view.resize(400, 200);
    view.move(2700, -650);
    view.show();
    QApplication::processEvents();
    auto* header = static_cast<GridHeader*>(view.horizontalHeader());
    const Theme::Density was = theme.density();
    const int padding = theme.gridPadding();
    for (auto density : {Theme::Density::Compact, Theme::Density::Comfortable}) {
        theme.setDensity(density);
        QApplication::processEvents();
        const char* name = density == Theme::Density::Compact ? "compact" : "comfortable";
        if (header->height() != theme.rowGrid())
            std::fprintf(stderr, "  %s: header %d, rows %d\n", name, header->height(), theme.rowGrid());
        check(header->height() == theme.rowGrid(), "grid header: as tall as a row");
    }
    theme.setGridPadding(padding == 12 ? 16 : 12);
    QApplication::processEvents();
    check(header->labelRect(0).left() == header->sectionViewportPosition(0) + theme.gridPadding(),
          "grid header: labels take the cells' padding");
    theme.setGridPadding(padding);
    theme.setDensity(was);
    view.hide();
}

#ifdef Q_OS_WIN
int testNativeFrame();  // uikit_native_win.cpp, apart since it needs windows.h
#endif

// The wheel over a pop-up button or spin box scrolls the view it sits in, unless the
// control has focus.
void testWheelOverPopups() {
    QScrollArea area;
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    auto* combo = new QComboBox;
    combo->addItems({QStringLiteral("Preferred"), QStringLiteral("Required"), QStringLiteral("Disabled")});
    auto* spinBox = new QSpinBox;
    spinBox->setRange(0, 100);
    spinBox->setValue(50);
    layout->addWidget(combo);
    layout->addWidget(spinBox);
    layout->addSpacing(2000);
    area.setWidget(content);
    area.resize(300, 200);
    area.show();
    area.activateWindow();
    QApplication::processEvents();
    const auto wheel = [](QWidget* over) {
        const QPointF at(over->width() / 2.0, over->height() / 2.0);
        QWheelEvent event(at, over->mapToGlobal(at), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(over, &event);
        QApplication::processEvents();
    };
    QScrollBar* bar = area.verticalScrollBar();
    area.setFocus();
    wheel(combo);
    check(combo->currentIndex() == 0 && !combo->hasFocus() && bar->value() > 0, "wheel: over an unfocused pop-up, the view scrolls and the value stays");
    bar->setValue(0);
    QApplication::processEvents();
    wheel(spinBox);
    check(spinBox->value() == 50 && !spinBox->hasFocus() && bar->value() > 0, "wheel: over an unfocused spin box, the view scrolls and the value stays");
    bar->setValue(0);
    combo->setFocus();
    wheel(combo);
    check(combo->currentIndex() == 1, "wheel: a focused pop-up still steps with the wheel");
    spinBox->setFocus();
    wheel(spinBox);
    check(spinBox->value() == 49, "wheel: a focused spin box still steps with the wheel");
}

// A pop-up's list is never narrower than its longest item, even for a button sized
// to its text.
void testComboPopupWidth() {
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* combo = new QComboBox;
    combo->addItems({QStringLiteral("Ascending"), QStringLiteral("Descending")});
    layout->addWidget(combo, 0, Qt::AlignLeft);
    window.resize(300, 120);
    window.show();
    QApplication::processEvents();
    combo->setFixedWidth(combo->sizeHint().width());
    combo->showPopup();
    QApplication::processEvents();
    QAbstractItemView* view = combo->view();
    const int needed = view->sizeHintForColumn(0);
    check(view->isVisible() && view->viewport()->width() >= needed,
          qPrintable(QStringLiteral("combo popup: the list fits its longest item (%1 of %2)").arg(view->viewport()->width()).arg(needed)));
    combo->hidePopup();
    QApplication::processEvents();
}

// A column as wide as its label's width keeps the whole label once sorted.
void testSortedHeaderFits() {
    QTableView view;
    auto* model = new QStandardItemModel(1, 2, &view);
    model->setHorizontalHeaderLabels({QStringLiteral("code"), QStringLiteral("live_note")});
    view.setModel(model);
    view.setHorizontalHeader(new GridHeader(&view));
    view.resize(400, 200);
    view.show();
    QApplication::processEvents();
    auto* header = static_cast<GridHeader*>(view.horizontalHeader());
    header->setSortIndicatorShown(true);
    for (const bool pinned : {false, true}) {
        header->setPinnedSections(pinned ? QList<int>{0} : QList<int>{});
        header->setSortIndicator(-1, Qt::AscendingOrder);
        header->resizeSection(0, header->labelWidth(0));
        header->setSortIndicator(0, Qt::DescendingOrder);
        QApplication::processEvents();
        check(header->shownLabel(0) == "code" && !header->chevronRect(0).isEmpty() &&
                  header->chevronRect(0).right() < header->sectionViewportPosition(0) + header->sectionSize(0),
              qPrintable(QStringLiteral("sorted header: the whole label and the chevron fit%1: %2").arg(pinned ? ", pinned" : "", header->shownLabel(0))));
    }
}

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName(testOrganization());
    QApplication::setApplicationName(QStringLiteral("uikit_tests"));

    QTemporaryDir settingsDir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    // As on a PC with Windows' fade and slide effects turned on.
    const bool effectsWereOn = QApplication::isEffectEnabled(Qt::UI_FadeTooltip) ||
                               QApplication::isEffectEnabled(Qt::UI_AnimateTooltip);
    QApplication::setEffectEnabled(Qt::UI_General, true);  // effects play only with this on
    QApplication::setEffectEnabled(Qt::UI_FadeTooltip, true);
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, true);
    Theme& theme = Theme::instance();
    theme.install(app);

#ifdef Q_OS_WIN
    if (QCoreApplication::arguments().contains(QStringLiteral("--native-frame"))) {
        const int failed = testNativeFrame();
        std::fprintf(stderr, failed ? "%d native failure(s)\n" : "native: all passed\n", failed);
        return failed ? 1 : 0;
    }
#endif

    testDesignTable(theme);
    testMetrics();
    testFonts(theme);
    testNoLigatures(theme);
    testContrast(theme);
    testGroupedSurface(theme);
    testWindowDots();
    testFrameFollowsNewWindow();
    testCheckableRowGaps();
    testStyleSheet(theme);
    testItemTokens(theme);
    testAppearance(theme);
    testIcons();
    testWheelOverPopups();
    testComboPopupWidth();
    testSortedHeaderFits();
    testEdgeFade();
    testTableFade();
    testPopupsAppearAtOnce(effectsWereOn);
    testMotion();
    testSpinner();
    testFormGroupRows();
    testGridHeaderDensity(theme);
    testTabTearFade();
    testComboTextLinesUp();
    testFormLabelsCentered();
    testTitleBarBottom();
    testLongMenuLabel();
    testMenuText();
    testSheetFitsWindow();
    testOneSheetAtATime();
    testSidebarEffectToggle(theme);
    testFadeOverTranslucentSidebar();
    testFocusAndSelection();
    testListFocusAndJoinedButtons();

#ifdef Q_OS_WIN
    // The frame needs real windows, so it runs in a copy of this test on Windows' own platform.
    // A second copy fakes Windows 10's build, so its frame runs too; that isn't a real Windows 10.
    // Those windows are see-through but real, and can take the focus from whatever is in
    // front, so they run only when asked for with ROWAN_TEST_NATIVE=1.
    const bool native = qEnvironmentVariableIntValue("ROWAN_TEST_NATIVE") == 1;
    if (QGuiApplication::platformName() != QLatin1String("windows") && !native) {
        std::fprintf(stderr, "native frame: skipped; set ROWAN_TEST_NATIVE=1 to run it on real windows\n");
    } else if (QGuiApplication::platformName() != QLatin1String("windows")) {
        for (const QString build : {QString(), QStringLiteral("19045")}) {
            QProcess native;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("windows"));
            env.remove(QStringLiteral("ROWAN_WINDOWS_BUILD"));
            if (!build.isEmpty()) env.insert(QStringLiteral("ROWAN_WINDOWS_BUILD"), build);
            native.setProcessEnvironment(env);
            native.setProcessChannelMode(QProcess::ForwardedChannels);
            native.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--native-frame")});
            const bool finished = native.waitForFinished(60000);
            if (!finished) native.kill();
            check(finished && native.exitStatus() == QProcess::NormalExit && native.exitCode() == 0,
                  build.isEmpty() ? "native frame: its checks pass" : "native frame as Windows 10: its checks pass");
        }
    } else {
        failures += testNativeFrame();
    }
#endif

    std::fprintf(stderr, failures ? "%d failure(s)\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
