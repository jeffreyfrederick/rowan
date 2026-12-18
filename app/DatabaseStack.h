#pragma once

#include <QColor>
#include <QList>
#include <QWidget>

// The strip at the window's left edge, shown once two workspaces are open. Each
// connection is a small header with its color; its open databases sit under it,
// one row each. A click brings a database's workspace to the front; right-click
// offers to close or move it. Rows drag to reorder within their connection, and a
// header drags its whole connection.
class DatabaseStack : public QWidget {
    Q_OBJECT
public:
    struct Item {
        QString connection;  // shown in the header
        QString database;
        QColor tag;          // invalid: none
        QString group;       // which connection it belongs to, like the profile id
        bool lost = false;   // its connection dropped or never came up
    };

    explicit DatabaseStack(QWidget* parent = nullptr);

    // In workspace order; connections show in the order their first database does.
    void setItems(const QList<Item>& items, int current);
    int count() const { return int(items_.size()); }
    int currentIndex() const { return current_; }
    bool isLost(int index) const { return index >= 0 && index < items_.size() && items_[index].lost; }
    QRect tileRect(int index) const;               // an item's row
    QRect headerRect(const QString& group) const;  // a connection's header
    QStringList groups() const;
    static QString title(const Item& item);  // the database, or the connection without one
    // Settings > General: off, the strip narrows to icons, names in their tooltips.
    bool showsNames() const { return names_; }
    void setShowNames(bool on);

    QSize sizeHint() const override;

signals:
    void activated(int index);
    void menuRequested(int index, const QPoint& global);
    // The items in their new order, as indexes into the old one.
    void reordered(const QList<int>& order);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Entry {
        bool header = false;
        QString group;
        int item = -1;  // for rows
        QRect rect;
    };
    void layoutEntries();
    int stripWidth() const;
    bool names_ = true;
    int entryAt(const QPoint& pos) const;
    // Where the dragged entry would land, and the order that makes.
    QList<int> dropOrder(int* lineY) const;

    QList<Item> items_;
    QList<Entry> entries_;
    int current_ = -1;
    int hovered_ = -1;     // entry
    int pressed_ = -1;     // entry
    QPoint pressAt_;
    bool dragging_ = false;
    QPoint dragAt_;
};
