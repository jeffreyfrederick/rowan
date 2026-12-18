#pragma once

#include <limits>

#include <QPersistentModelIndex>
#include <QPointer>
#include <QStyledItemDelegate>

#include "uikit/Theme.h"

class QAbstractItemView;
class QKeyEvent;
class QScrollBar;
class QTableView;

// How the grids show values, from Settings. Changes apply live.
class GridOptions : public QObject {
    Q_OBJECT
public:
    static GridOptions& instance();
    // Off: timestamps to the second, without fractions or offset. On: as stored.
    bool fullTimestamps() const { return fullTimestamps_; }
    void setFullTimestamps(bool full);
    // On: a table's primary key stays put while the rest scrolls sideways.
    bool pinPrimaryKey() const { return pinPrimaryKey_; }
    void setPinPrimaryKey(bool pin);

    // Rows fetched per table page and query batch.
    static QList<int> pageSizes() { return {300, 500, 1000, 2000, 5000}; }
    int rowsPerPage() const { return rowsPerPage_; }
    void setRowsPerPage(int rows);

    // Server: timestamps as the server sends them. Local: converted to this computer's zone.
    enum class TimeZone { Server, Local };
    TimeZone timeZone() const { return timeZone_; }
    void setTimeZone(TimeZone zone);

    bool thousandsSeparators() const { return thousands_; }
    void setThousandsSeparators(bool on);

    // Booleans as checkboxes, or as true/false text.
    bool booleansAsText() const { return booleansAsText_; }
    void setBooleansAsText(bool text);

    // Cells cut long text after this many characters; 0 never cuts.
    static QList<int> truncateLengths() { return {0, 100, 250, 1000}; }
    int truncateAt() const { return truncateAt_; }
    void setTruncateAt(int characters);

    // The row detail's search: fuzzy (ordli finds order_lines) or plain contains.
    bool fuzzyFieldSearch() const { return fuzzyFields_; }
    void setFuzzyFieldSearch(bool on);
    // JSON shows indented in the row detail and Quick Look.
    bool autoPrettyJson() const { return prettyJson_; }
    void setAutoPrettyJson(bool on);
    // How a table no one has sorted comes in: by its key, either way, or as stored
    // (no ORDER BY, so pages go by offset and can shift while others write).
    enum class DefaultOrder { KeyAscending, KeyDescending, None };
    DefaultOrder defaultOrder() const { return defaultOrder_; }
    void setDefaultOrder(DefaultOrder order);
    // PostGIS geometry and geography read as WKT text instead of hex.
    bool geometryAsWkt() const { return wkt_; }
    void setGeometryAsWkt(bool on);

    // Tables estimated under this many rows are counted exactly; 0 always estimates.
    static constexpr int kCountAlways = std::numeric_limits<int>::max();  // every table counted exactly
    static QList<int> countThresholds() { return {0, 10000, 100000, 1000000, kCountAlways}; }
    int countThreshold() const { return countThreshold_; }
    void setCountThreshold(int rows);

signals:
    void changed();

private:
    GridOptions();
    bool fullTimestamps_ = false;
    bool pinPrimaryKey_ = true;
    int rowsPerPage_ = 1000;
    TimeZone timeZone_ = TimeZone::Server;
    bool thousands_ = false;
    bool booleansAsText_ = false;
    int truncateAt_ = 0;
    int countThreshold_ = 100000;
    bool fuzzyFields_ = true;
    bool prettyJson_ = true;
    bool wkt_ = true;
    DefaultOrder defaultOrder_ = DefaultOrder::KeyAscending;
};

// Data cells: NULL as a small grey pill, booleans as checkboxes, the rest as text.
class GridDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    // On a view, it watches clicks so a checkbox only toggles in a cell already picked.
    explicit GridDelegate(QObject* parent = nullptr);

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void destroyEditor(QWidget* editor, const QModelIndex& index) const override;

    // Where a foreign key cell's arrow sits, at its right edge.
    static QRect arrowRect(const QStyleOptionViewItem& option);
    // Where a boolean cell's checkbox sits, for painting and hit testing.
    static QRect checkboxRect(const QStyleOptionViewItem& option);
    // A cell's text as the grid draws it, after the Data settings: time zone,
    // short timestamps, thousands separators, boolean text and long-text cuts.
    // Copying, editing, export and the inspector keep the value as stored.
    static QString shownText(const QModelIndex& index);
    // NULL as the grid draws it: a small grey italic pill, placed in cell by align.
    // The row detail draws its NULLs with it too.
    static QRect paintNullPill(QPainter* painter, const QRect& cell, Qt::Alignment align);
    // A new row's unset cell: "required" in secondary text, danger once a commit failed for it.
    static uikit::Token placeholderColor(const QModelIndex& index);
    // The current row gets a faint tint; this keeps it repainted as the row moves.
    static void followCurrentRow(QAbstractItemView* view);
    // Shift+wheel over the viewport scrolls the bar sideways, as on every other grid.
    static void scrollSidewaysOnShift(QWidget* viewport, QScrollBar* horizontal);
    // Tab and Shift+Tab step along the current row, as spreadsheets do. Past the row's
    // last cell (or before its first) focus leaves the grid for the window's next (or
    // previous) stop; it never wraps to another row. Takes the grid or its pinned
    // columns. True when the key was a plain Tab or Shift+Tab press, now handled.
    static bool tabAlongRow(QTableView* view, const QKeyEvent* key);
    // The same Tab for a grid with no key handling of its own. A read-only list that
    // picks whole rows has no cells to step through, so there Tab just moves on.
    static void installRowTab(QTableView* view);
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    // A cell's tooltip, cut to what fits on a screen.
    static QString cappedTip(const QString& text);
    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                   const QModelIndex& index) override;

signals:
    // The arrow in a foreign key cell: open the row it points at.
    void foreignKeyClicked(const QModelIndex& index);
    // Alt+click: the Set Value menu for this cell.
    void setValueRequested(const QModelIndex& index);
    // Middle-click: Quick Look.
    void quickLookRequested(const QModelIndex& index);

protected:
    // An icon at the cell's right edge, the text kept clear of it: a foreign key's
    // arrow here; a subclass can add its own, like Structure's menu chevron.
    virtual QString trailingIcon(const QStyleOptionViewItem& option, const QModelIndex& index) const;
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                     const QModelIndex& index) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QPointer<QWidget> viewport_;
    QPersistentModelIndex armed_;  // the picked cell the last press landed on
};
