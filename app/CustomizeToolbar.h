#pragma once

#include <QStringList>
#include <QWidget>

#include "uikit/SlidePanel.h"

class QMimeData;

// The toolbar's items as tiles: the bar as it is now, or the palette of everything
// it can hold. Tiles drag between them; the palette's tiles already in the bar are
// dimmed, except spaces and separators, which can be used again.
class ToolbarTiles : public QWidget {
    Q_OBJECT
public:
    enum class Role { Bar, Palette };
    ToolbarTiles(Role role, QWidget* parent = nullptr);

    void setItems(const QStringList& items);
    QStringList items() const { return items_; }
    void setInBar(const QStringList& inBar);  // for the palette's dimming
    int selected() const { return selected_; }
    void select(int index);
    QRect tileRect(int index) const;
    int indexAt(const QPoint& pos) const;
    // Where a drop at pos would go in the bar.
    int insertionAt(const QPoint& pos) const;
    // Letting go of a bar tile at this screen point takes it out of the bar.
    bool releaseRemoves(const QPoint& global) const;
    void setRemoveArea(QWidget* area) { removeArea_ = area; }

    static const char* mimeType();
    static QMimeData* mime(const QString& source, int index, const QString& id);

    QSize sizeHint() const override;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;

signals:
    // The bar's items after a drop, a move or a removal.
    void edited(const QStringList& items);
    // The palette: a tile double-clicked, to add at the bar's end.
    void picked(const QString& id);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    bool available(int index) const;
    // Each tile as wide as its label, rows flowing to the width given.
    QList<QRect> layoutTiles(int width) const;

    Role role_;
    QStringList items_;
    QStringList inBar_;
    int selected_ = -1;
    int pressed_ = -1;
    QPoint pressAt_;
    int dropAt_ = -1;  // the insertion line while dragging over the bar
    QWidget* removeArea_ = nullptr;  // the sheet: let go here, off the bar, removes
};

// The Customize Toolbar sheet: the bar, the items and the default set.
// Every change applies to the toolbar at once; Done closes it.
class CustomizeToolbar : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit CustomizeToolbar(uikit::FramelessWindow* host);
    void present();
    ToolbarTiles* bar() const { return bar_; }
    ToolbarTiles* palette() const { return palette_; }
    QWidget* defaultSet() const { return defaultSet_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();
    ToolbarTiles* bar_;
    ToolbarTiles* palette_;
    QWidget* defaultSet_;
    QPoint defaultPress_;
};
