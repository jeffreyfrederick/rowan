#pragma once

#include <functional>

#include <QList>
#include <QObject>
#include <QPointer>

class QAbstractItemModel;
class QModelIndex;
class QPoint;
class QMenu;
class QTableView;
class QWidget;

// Columns that stay put while the rest of a grid scrolls sideways, like the key
// column of a spreadsheet. A second view over the grid's left edge shows only
// them; it shares the grid's model, selection and vertical scroll, so the rows
// line up and a pick in either is a pick in both.
class PinnedColumns : public QObject {
    Q_OBJECT
public:
    explicit PinnedColumns(QTableView* table);

    // Pinned columns move to the front in the order they were pinned; unpinned,
    // they go back to their place. Logical columns.
    void setPinned(const QList<int>& columns);
    void pin(int column);
    void unpin(int column);
    const QList<int>& pinned() const { return pinned_; }
    bool isPinned(int column) const { return pinned_.contains(column); }

    // After the grid's setModel: the pinned view follows, and pins are let go.
    void modelChanged();
    QTableView* view() const { return frozen_; }
    int width() const;  // of the pinned area; 0 when nothing is pinned or it's paused
    // Pinned columns too wide for the grid stay first but scroll with the rest
    // until there's room again.
    bool paused() const;
    // The cell under a point in the grid's viewport, the pinned area first.
    QModelIndex indexAt(const QPoint& viewportPos) const;
    // More header menu items, after Pin: Filter With Column, Hide This Column.
    void setHeaderMenuExtra(std::function<void(QMenu*, int column)> extra) { headerExtra_ = std::move(extra); }

signals:
    void pinnedChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void sync();
    int pinnedWidth() const;
    void place();
    void showHeaderMenu(QWidget* header, const QPoint& pos);
    void sortFromPinned(int column);

    QTableView* table_;
    QTableView* frozen_;
    QWidget* edge_;  // the shadow at the pinned area's right, once rows scroll under it
    QPointer<QAbstractItemModel> model_;
    QList<int> pinned_;
    bool syncing_ = false;
    bool followingRows_ = false;  // the pinned view is catching up to the grid's scroll
    std::function<void(QMenu*, int)> headerExtra_;
};
