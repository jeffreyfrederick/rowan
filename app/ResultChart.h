#pragma once

#include <QWidget>

#include "ChartSpec.h"
#include "Types.h"

class MenuChip;
class QPushButton;
class ChartCanvas;

namespace uikit {
class SegmentedControl;
}

// A result's Chart view: Line, Bar or Pie, an x column, and one
// or more y columns (a pie's label and value). Drawn from the rows already loaded.
class ResultChart : public QWidget {
    Q_OBJECT
public:
    explicit ResultChart(QWidget* parent = nullptr);

    void setResult(const QList<rowan::ColumnInfo>& columns, const QList<rowan::Row>& rows);
    void setSpec(const rowan::chart::Spec& spec);
    const rowan::chart::Spec& spec() const { return spec_; }
    QImage image() const;  // the chart alone, for Export
    ChartCanvas* canvas() const { return canvas_; }
    uikit::SegmentedControl* styleControl() const { return style_; }
    MenuChip* xChip() const { return x_; }
    MenuChip* yChip() const { return y_; }

    QPushButton* addToBoardButton() const { return addToBoard_; }

signals:
    void specChanged(const rowan::chart::Spec& spec);
    void addToBoardRequested(const rowan::chart::Spec& spec);  // Add to Metrics Board

private:
    void showXMenu();
    void showYMenu();
    void update(const rowan::chart::Spec& spec, bool announce);
    uikit::SegmentedControl* style_;
    MenuChip* x_;
    MenuChip* y_;
    ChartCanvas* canvas_;
    QPushButton* addToBoard_;
    QList<rowan::ColumnInfo> columns_;
    rowan::chart::Spec spec_;
};

// Where the chart is painted. Hovering a bar, point or slice shows its value.
class ChartCanvas : public QWidget {
    Q_OBJECT
public:
    explicit ChartCanvas(QWidget* parent = nullptr);
    void setData(const QList<rowan::ColumnInfo>& columns, const QList<rowan::Row>& rows);
    void setSpec(const rowan::chart::Spec& spec);
    QString message() const { return message_; }  // shown instead, when there's nothing to draw
    int categoryCount() const { return int(labels_.size()); }
    int seriesCount() const { return int(series_.size()); }
    QString tipAt(const QPoint& pos) const;  // what hovering there says
    // The y-axis: as many steps as fit the height, and their labels in one unit.
    QList<double> axisTicks() const;
    static QStringList tickLabels(const QList<double>& ticks);

    // The fills, for the current theme. A bar's runs from its tip to its base, a line's
    // area from the line's height down to the baseline. The pie's slices are flat colors
    // under one light for the whole ring, falling from the top left.
    static QBrush barFill(const QColor& color, qreal tip, qreal base);
    static QBrush areaFill(const QColor& color, qreal line, qreal base, int seriesCount);
    static QBrush pieLight(const QRectF& ring);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    struct Series {
        QString name;
        QList<std::optional<double>> values;
    };
    QRectF plotRect() const;
    int categoryAt(const QPoint& pos) const;
    void paintAxes(QPainter& p, const QRectF& plot, const QList<double>& ticks, double low, double high) const;
    void paintBars(QPainter& p, const QRectF& plot, double low, double high) const;
    void paintLines(QPainter& p, const QRectF& plot, double low, double high) const;
    void paintPie(QPainter& p) const;
    QList<QColor> palette() const;
    void rebuild();
    QList<rowan::ColumnInfo> columns_;
    QList<rowan::Row> rows_;
    rowan::chart::Spec spec_;
    rowan::chart::Style style_ = rowan::chart::Style::Bar;
    QStringList labels_;
    QList<Series> series_;
    QString message_;
};
