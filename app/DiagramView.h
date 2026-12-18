#pragma once

#include <QGraphicsObject>
#include <QGraphicsPathItem>
#include <QGraphicsView>
#include <QHash>
#include <QPointer>
#include <QWidget>

#include <functional>

#include "Diagram.h"

class QComboBox;
class QLabel;
class QTimer;
class MenuChip;

namespace uikit {
class IconButton;
class SearchField;
}

class DiagramView;

// One table on the diagram: its name in a band of its group's color, then its
// columns with their types, the primary key's marked. Dragged by its body; dragged
// from the middle of an edge, it draws a foreign key to the table it's let go on.
class TableBox : public QGraphicsObject {
    Q_OBJECT
public:
    TableBox(const rowan::diagram::Table& table, QColor color, DiagramView* view);
    QRectF boundingRect() const override;
    void paint(QPainter* p, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

    const rowan::diagram::Table& table() const { return table_; }
    QString key() const { return rowan::diagram::keyOf(table_.ref); }
    QColor color() const { return color_; }
    void setColor(QColor color);
    void setMatched(bool matched, bool current);
    // Where a link meets this box: beside a column, on the side facing toward.
    QPointF anchor(const QString& column, qreal toward) const;
    int columnAt(const QPointF& scenePos) const;  // -1 off the columns
    QSizeF size() const { return size_; }

signals:
    void moved();
    void clicked(TableBox* box);

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
    void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

private:
    bool onEdge(const QPointF& local) const;  // the middle of the left or right edge

    rowan::diagram::Table table_;
    QColor color_;
    DiagramView* view_;
    QSizeF size_;
    bool matched_ = false;
    bool current_ = false;
    bool linking_ = false;
    QPointF pressedAt_;
    bool dragged_ = false;
};

// A foreign key, from its columns to the columns it references.
class LinkItem : public QGraphicsPathItem {
public:
    LinkItem(const rowan::diagram::Link& link, TableBox* from, TableBox* to, QColor color, DiagramView* view);
    void route();
    const rowan::diagram::Link& link() const { return link_; }
    QPainterPath shape() const override;

protected:
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
    void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
    void paint(QPainter* p, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

private:
    rowan::diagram::Link link_;
    TableBox* from_;
    TableBox* to_;
    QColor color_;
    DiagramView* view_;
    bool hovered_ = false;
};

// The diagram: one schema's tables and the foreign keys between them, with
// zoom, sort, rearrange and search; edits go into the staged changes like any other.
class DiagramView : public QWidget {
    Q_OBJECT
public:
    explicit DiagramView(QWidget* parent = nullptr);

    // The schema to show, with what's staged drawn in. layoutKey keeps its positions
    // and colors apart from other databases' and schemas'.
    void setModel(const rowan::diagram::Model& model, const QString& schema, const QStringList& schemas,
                  const QString& layoutKey);
    QString schema() const { return schema_; }

    void zoomBy(qreal factor);
    void resetZoom();
    void zoomToFit();
    qreal zoom() const;
    QString zoomText() const;  // "125%", as the toolbar shows it
    void arrange(rowan::diagram::Order order);
    void focusSearch();
    void findNext(int step);
    void reveal(const QString& key);  // centered and picked

    // Export as PNG or SVG; tests put their own chooser in so nothing waits on a dialog.
    static std::function<QString(const QString& suggested, const QString& filter)>& fileChooser();
    bool exportTo(const QString& path);

    TableBox* box(const QString& name) const;  // by table name, in this schema
    QList<LinkItem*> links() const { return links_; }
    QGraphicsView* canvas() const { return canvas_; }
    uikit::SearchField* searchField() const { return search_; }
    QStringList matches() const { return matches_; }
    int currentMatch() const { return currentMatch_; }

    // From the boxes and lines.
    void boxMoved();
    void showSettings(TableBox* box);
    void startLink(TableBox* from, const QPointF& scenePos);
    void moveLink(const QPointF& scenePos);
    void finishLink(const QPointF& scenePos);
    void showBoxMenu(TableBox* box, const QPointF& scenePos, const QPoint& screenPos);
    void showLinkMenu(LinkItem* link, const QPoint& screenPos);
    // The foreign key form, between two tables; the test fills it in by calling these.
    void askForeignKey(TableBox* from, TableBox* to);
    QWidget* foreignKeyForm() const { return keyForm_; }
    QWidget* settingsForm() const { return settings_; }

signals:
    void schemaChosen(const QString& schema);
    void renameRequested(const rowan::TableRef& table, const QString& name);
    void structureRequested(const rowan::TableRef& table);
    void indexRequested(const rowan::TableRef& table);
    void dropRequested(const rowan::TableRef& table);
    void addTableRequested(const QString& schema);
    // Workspace: back to the tab before.
    void backRequested();
    void foreignKeyRequested(const rowan::TableRef& from, const QStringList& columns, const rowan::TableRef& to,
                             const QStringList& referenced, const QString& onUpdate, const QString& onDelete);
    void foreignKeyDropRequested(const rowan::TableRef& from, const rowan::TableRef& to);
    void undoRequested();
    void redoRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void fitToolbar();
    class QHBoxLayout* toolbar_ = nullptr;
    QList<QWidget*> spare_;    // toolbar buttons that go into the overflow menu first, in order
    QWidget* more_ = nullptr;  // the overflow menu's button, shown only when something went in
    void rebuild();
    void showZoom();
    void followScene();
    bool fitted_ = false;  // the canvas shows just what Zoom to Fit framed
    class QPushButton* zoomLevel_ = nullptr;
    void saveLayout();
    void searchChanged(const QString& text);
    void showSortMenu();
    void showExportMenu();
    void showCanvasMenu(const QPoint& pos);
    QColor groupColor(int group) const;

    rowan::diagram::Model model_;
    QString schema_;
    QString layoutKey_;
    QGraphicsScene* scene_;
    QGraphicsView* canvas_;
    QHash<QString, TableBox*> boxes_;
    QList<LinkItem*> links_;
    QHash<QString, QPointF> positions_;  // by table key, as left
    QHash<QString, QString> colors_;     // by table key, a Theme tag name chosen in settings
    QComboBox* schemaBox_;
    uikit::SearchField* search_;
    QLabel* count_;
    QStringList matches_;
    int currentMatch_ = -1;
    QTimer* saveTimer_;
    QGraphicsPathItem* drawing_ = nullptr;  // a foreign key being drawn
    TableBox* drawingFrom_ = nullptr;
    QPointer<QWidget> keyForm_;
    QPointer<QWidget> settings_;
    bool filling_ = false;
};
