#include "ResultChart.h"

#include <QPushButton>

#include <QActionGroup>
#include <QHBoxLayout>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QtMath>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "MenuChip.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kTickCount = 5;          // about this many steps up the y-axis
constexpr int kMaxPieSlices = 10;      // more than this, and the smallest join as Other
constexpr int kPointsShownUpTo = 60;   // a line marks its points while they're few enough to see
constexpr qreal kBarGroupFill = 0.7;   // the share of a category's width its bars take
constexpr qreal kLineWidth = 2.0;
constexpr qreal kPointRadius = 2.5;
constexpr qreal kSwatchRadius = metric::radiusSmall / 2.0;  // half the small radius: swatches are tiny
constexpr qreal kMinBarHeight = 2.0;  // the least a non-zero bar shows, however small beside the rest
constexpr int kLegendSwatch = 8;
constexpr qreal kPieHole = 0.55;       // a ring, so the total fits in the middle
constexpr qreal kSliceGap = 2.0;       // between slices, in the background color
constexpr qreal kPieLightShift = 0.55;  // the light sits up and left of the ring's center by this share of its radius
constexpr qreal kPieLightFade = 0.5;    // where the highlight has faded out and the shade begins, along the light

// Gradient stops, set apart per theme: on white a fill reads stronger than on charcoal,
// so light runs a touch lower on area and keeps the bar base a little denser.
struct Look {
    qreal barTip;       // a bar's alpha at its tip
    qreal barBase;      // and at its base
    qreal area;         // a line's area just under the line, one series
    qreal areaShared;   // each series' share of that when there are several, so overlaps stay clean
    qreal pieLight;     // OnAccent's white over the ring where the light falls, top left
    qreal pieShade;     // Shadow's black over its far side, bottom right
};
constexpr Look kDarkLook{0.90, 0.55, 0.34, 0.5, 0.30, 0.30};
constexpr Look kLightLook{0.90, 0.60, 0.28, 0.5, 0.40, 0.18};

const Look& look() { return uikit::Theme::instance().isDark() ? kDarkLook : kLightLook; }

QColor withAlpha(QColor c, qreal alpha) {
    c.setAlphaF(float(alpha));
    return c;
}

qreal devicePixel(qreal x, qreal dpr) { return std::round(x * dpr) / dpr; }

QString shortNumber(double value) {
    const QLocale locale;
    const double a = std::abs(value);
    if (a >= 1e9) return locale.toString(value / 1e9, 'g', 3) + QStringLiteral("B");
    if (a >= 1e6) return locale.toString(value / 1e6, 'g', 3) + QStringLiteral("M");
    if (a >= 1e4) return locale.toString(value / 1e3, 'g', 3) + QStringLiteral("K");
    return locale.toString(value, 'g', 6);
}

// One unit for a whole axis, from its largest tick, so 5K sits under 10K rather than
// 5,000 under 10K; below ten thousand every tick is written out in full.
QStringList axisLabels(const QList<double>& ticks) {
    const QLocale locale;
    double top = 0;
    for (double tick : ticks) top = std::max(top, std::abs(tick));
    struct Unit {
        double from, size;
        const char* suffix;
    };
    // The same steps as shortNumber's: thousands only from ten thousand.
    static constexpr Unit kUnits[]{{1e9, 1e9, "B"}, {1e6, 1e6, "M"}, {1e4, 1e3, "K"}};
    double unit = 1;
    QString suffix;
    for (const Unit& u : kUnits)
        if (top >= u.from) {
            unit = u.size;
            suffix = QLatin1String(u.suffix);
            break;
        }
    QStringList out;
    for (double tick : ticks) out.append(tick == 0 ? locale.toString(0) : locale.toString(tick / unit, 'g', 6) + suffix);
    return out;
}

struct Slice {
    QString label;
    double value = 0;
};

}  // namespace

// --- the controls -----------------------------------------------------------

ResultChart::ResultChart(QWidget* parent)
    : QWidget(parent),
      style_(new uikit::SegmentedControl({tr("Line Chart"), tr("Bar Chart"), tr("Pie Chart")}, this)),
      x_(new MenuChip(this)),
      y_(new MenuChip(this)),
      canvas_(new ChartCanvas(this)) {
    setObjectName(QStringLiteral("ResultChart"));
    style_->setObjectName(QStringLiteral("ChartStyle"));
    style_->setAccessibleName(tr("Chart style"));
    x_->setObjectName(QStringLiteral("ChartX"));
    y_->setObjectName(QStringLiteral("ChartY"));
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(metric::s12, metric::s8, metric::s12, 0);
    bar->setSpacing(metric::s8);
    bar->addWidget(style_);
    bar->addSpacing(metric::s8);
    bar->addWidget(x_);
    bar->addWidget(y_);
    bar->addStretch();
    addToBoard_ = new QPushButton(tr("Add to Metrics Board"), this);
    addToBoard_->setObjectName(QStringLiteral("ChartAddToBoard"));
    connect(addToBoard_, &QPushButton::clicked, this, [this] { emit addToBoardRequested(spec_); });
    bar->addWidget(addToBoard_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(bar);
    layout->addWidget(canvas_, 1);
    connect(style_, &uikit::SegmentedControl::currentChanged, this, [this](int index) {
        rowan::chart::Spec next = spec_;
        next.style = rowan::chart::Style(index);
        update(next, true);
    });
    connect(x_, &QAbstractButton::clicked, this, &ResultChart::showXMenu);
    connect(y_, &QAbstractButton::clicked, this, &ResultChart::showYMenu);
}

void ResultChart::setResult(const QList<rowan::ColumnInfo>& columns, const QList<rowan::Row>& rows) {
    columns_ = columns;
    canvas_->setData(columns, rows);
}

void ResultChart::setSpec(const rowan::chart::Spec& spec) { update(spec, false); }

void ResultChart::update(const rowan::chart::Spec& spec, bool announce) {
    spec_ = spec;
    {
        const QSignalBlocker block(style_);
        style_->setCurrentIndex(int(spec.style));
    }
    const bool pie = spec.style == rowan::chart::Style::Pie;
    x_->setText((pie ? tr("label: %1") : tr("x-axis: %1")).arg(spec.x.isEmpty() ? tr("None") : spec.x));
    const QString ys = pie ? spec.y.value(0) : spec.y.join(QStringLiteral(", "));
    y_->setText((pie ? tr("value: %1") : tr("y-axis: %1")).arg(ys.isEmpty() ? tr("None") : ys));
    x_->updateGeometry();
    y_->updateGeometry();
    canvas_->setSpec(spec_);
    if (announce) emit specChanged(spec_);
}

void ResultChart::showXMenu() {
    QMenu menu(this);
    auto* group = new QActionGroup(&menu);
    for (const rowan::ColumnInfo& column : std::as_const(columns_)) {
        QAction* action = menu.addAction(uikit::menuText(column.name));
        action->setCheckable(true);
        action->setChecked(column.name == spec_.x);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, name = column.name] {
            rowan::chart::Spec next = spec_;
            next.x = name;
            next.y.removeAll(name);
            update(next, true);
        });
    }
    menu.exec(x_->mapToGlobal(QPoint(0, x_->height())));
}

// A pie takes one value; bars and lines plot as many as are picked.
void ResultChart::showYMenu() {
    QMenu menu(this);
    const bool pie = spec_.style == rowan::chart::Style::Pie;
    auto* group = new QActionGroup(&menu);
    group->setExclusive(pie);
    for (const rowan::ColumnInfo& column : std::as_const(columns_)) {
        if (column.name == spec_.x) continue;
        QAction* action = menu.addAction(uikit::menuText(column.name));
        action->setCheckable(true);
        action->setChecked(pie ? spec_.y.value(0) == column.name : spec_.y.contains(column.name));
        if (!column.numeric) action->setToolTip(tr("Text that reads as a number is plotted; the rest is skipped"));
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, pie, name = column.name](bool on) {
            rowan::chart::Spec next = spec_;
            if (pie) {
                next.y = {name};
            } else if (on) {
                // In the result's own column order.
                next.y.append(name);
                QStringList ordered;
                for (const rowan::ColumnInfo& c : std::as_const(columns_))
                    if (next.y.contains(c.name)) ordered.append(c.name);
                next.y = ordered;
            } else {
                next.y.removeAll(name);
            }
            update(next, true);
        });
    }
    menu.setToolTipsVisible(true);
    menu.exec(y_->mapToGlobal(QPoint(0, y_->height())));
}

QImage ResultChart::image() const {
    const qreal dpr = canvas_->devicePixelRatioF();
    QImage out(canvas_->size() * dpr, QImage::Format_ARGB32_Premultiplied);
    out.setDevicePixelRatio(dpr);
    out.fill(uikit::color(Token::BgWindow));
    canvas_->render(&out);
    return out;
}

// --- the canvas -------------------------------------------------------------

ChartCanvas::ChartCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ChartCanvas"));
    setMouseTracking(true);
    setMinimumHeight(metric::s24 * 4);
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, qOverload<>(&QWidget::update));
}

void ChartCanvas::setData(const QList<rowan::ColumnInfo>& columns, const QList<rowan::Row>& rows) {
    columns_ = columns;
    rows_ = rows;
    rebuild();
}

void ChartCanvas::setSpec(const rowan::chart::Spec& spec) {
    spec_ = spec;
    rebuild();
}

// Labels and series from the rows, for the spec; or why there's nothing to draw.
void ChartCanvas::rebuild() {
    const QList<rowan::ColumnInfo>& columns = columns_;
    const QList<rowan::Row>& data = rows_;
    const rowan::chart::Spec& spec = spec_;
    style_ = spec.style;
    labels_.clear();
    series_.clear();
    message_.clear();
    const auto columnOf = [&columns](const QString& name) {
        for (int c = 0; c < columns.size(); ++c)
            if (columns[c].name == name) return c;
        return -1;
    };
    const int x = columnOf(spec.x);
    QList<int> ys;
    for (const QString& name : spec.y) {
        const int c = columnOf(name);
        if (c >= 0 && c != x) ys.append(c);
        if (spec.style == rowan::chart::Style::Pie && !ys.isEmpty()) break;
    }
    if (columns.isEmpty() || data.isEmpty()) message_ = tr("No rows to chart");
    else if (x < 0) message_ = tr("Pick a column for the %1").arg(spec.style == rowan::chart::Style::Pie ? tr("labels") : tr("x-axis"));
    else if (ys.isEmpty()) message_ = tr("Pick a column with numbers for the %1").arg(spec.style == rowan::chart::Style::Pie ? tr("values") : tr("y-axis"));
    if (message_.isEmpty()) {
        for (const rowan::Row& row : data) labels_.append(row.value(x).isNull() ? QStringLiteral("NULL") : row.value(x));
        bool anyNumber = false;
        for (int c : ys) {
            Series s;
            s.name = columns[c].name;
            for (const rowan::Row& row : data) {
                s.values.append(rowan::chart::number(row.value(c)));
                anyNumber = anyNumber || s.values.last().has_value();
            }
            series_.append(s);
        }
        if (!anyNumber) message_ = tr("%1 has no numbers to chart").arg(series_.value(0).name);
    }
    update();
}

// The current accent first, then the other macOS system colors from the theme.
QList<QColor> ChartCanvas::palette() const {
    const uikit::Theme& theme = uikit::Theme::instance();
    QList<QColor> out{uikit::color(Token::Accent)};
    for (auto accent : {uikit::Theme::Accent::Orange, uikit::Theme::Accent::Green, uikit::Theme::Accent::Purple,
                        uikit::Theme::Accent::Pink, uikit::Theme::Accent::Red, uikit::Theme::Accent::Blue,
                        uikit::Theme::Accent::Graphite})
        if (accent != theme.accent()) out.append(uikit::Theme::accentColor(accent, theme.isDark()));
    return out;
}

QRectF ChartCanvas::plotRect() const {
    const QFontMetrics fm(uikit::font(uikit::FontRole::Status));
    const qreal legend = series_.size() > 1 ? fm.height() + metric::s8 : 0;
    // Room on the left for the y labels, below for the x labels.
    int labelWidth = fm.horizontalAdvance(QStringLiteral("0000.0"));
    return QRectF(metric::s16 + labelWidth + metric::s8, metric::s16 + legend, 0, 0)
        .adjusted(0, 0, width() - metric::s16 * 2 - labelWidth - metric::s8, height() - metric::s16 * 2 - legend - fm.height() - metric::s8);
}

void ChartCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), uikit::color(Token::BgWindow));
    if (!message_.isEmpty()) {
        p.setFont(uikit::font(uikit::FontRole::Ui));
        p.setPen(uikit::color(Token::TextTertiary));
        p.drawText(rect(), Qt::AlignCenter, message_);
        return;
    }
    if (style_ == rowan::chart::Style::Pie) {
        paintPie(p);
        return;
    }
    const QRectF plot = plotRect();
    const QList<double> ticks = axisTicks();
    const double low = ticks.first();
    const double high = ticks.last();
    paintAxes(p, plot, ticks, low, high);
    if (style_ == rowan::chart::Style::Bar) paintBars(p, plot, low, high);
    else paintLines(p, plot, low, high);

    // A legend when there's more than one series.
    if (series_.size() > 1) {
        const QList<QColor> colors = palette();
        p.setFont(uikit::font(uikit::FontRole::Status));
        const QFontMetrics fm = p.fontMetrics();
        qreal x = plot.left();
        const qreal y = metric::s16 / 2.0 + fm.height() / 2.0;
        for (int i = 0; i < series_.size(); ++i) {
            p.setPen(Qt::NoPen);
            p.setBrush(colors[i % colors.size()]);
            p.drawRoundedRect(QRectF(x, y - kLegendSwatch / 2.0, kLegendSwatch, kLegendSwatch), kSwatchRadius, kSwatchRadius);
            x += kLegendSwatch + metric::s4;
            p.setPen(uikit::color(Token::TextSecondary));
            p.drawText(QPointF(x, y + fm.ascent() / 2.0 - 1), series_[i].name);
            x += fm.horizontalAdvance(series_[i].name) + metric::s16;
        }
    }
}

QList<double> ChartCanvas::axisTicks() const {
    double low = 0, high = 0;  // bars and lines start from zero
    for (const Series& s : std::as_const(series_))
        for (const auto& v : s.values)
            if (v) {
                low = std::min(low, *v);
                high = std::max(high, *v);
            }
    // Fewer steps when the plot is short, so the labels up the axis never touch.
    const int labelPitch = QFontMetrics(uikit::font(uikit::FontRole::Status)).height() + metric::s4;
    const int fits = int(plotRect().height() / labelPitch) - 1;  // ticks can run a step past the count
    return rowan::chart::ticks(low, high, std::clamp(fits, 1, kTickCount));
}

QStringList ChartCanvas::tickLabels(const QList<double>& ticks) { return axisLabels(ticks); }

void ChartCanvas::paintAxes(QPainter& p, const QRectF& plot, const QList<double>& ticks, double low, double high) const {
    p.setFont(uikit::font(uikit::FontRole::Status));
    const QFontMetrics fm = p.fontMetrics();
    const QStringList tickLabels = axisLabels(ticks);
    for (int i = 0; i < ticks.size(); ++i) {
        const qreal y = plot.bottom() - (ticks[i] - low) / (high - low) * plot.height();
        p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(uikit::color(Token::TextSecondary));
        p.drawText(QRectF(0, y - fm.height() / 2.0, plot.left() - metric::s8, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                   tickLabels[i]);
    }
    // Category labels, thinned so they never overlap.
    const int n = int(labels_.size());
    if (n == 0) return;
    const qreal step = plot.width() / n;
    int widest = 0;
    for (const QString& label : labels_) widest = std::max(widest, fm.horizontalAdvance(label));
    widest = std::min(widest, metric::s24 * 5);  // a long label is cut short rather than thinning the rest
    // Every so many, so each label has its own width and a gap; step can be under a pixel.
    const int every = std::max(1, int(std::ceil((widest + metric::s16) / step)));
    p.setPen(uikit::color(Token::TextSecondary));
    for (int i = 0; i < n; i += every) {
        const qreal center = plot.left() + step * (i + 0.5);
        const qreal width = std::max<qreal>(step * every - metric::s4, widest + 2);
        // Kept inside the canvas: the last label on a narrow chart moves in rather than being cut.
        QRectF box(center - width / 2, plot.bottom() + metric::s4, width, fm.height());
        if (box.right() > this->width()) box.moveRight(this->width());
        p.drawText(box, Qt::AlignHCenter | Qt::AlignTop, fm.elidedText(labels_[i], Qt::ElideRight, int(width)));
    }
}

QBrush ChartCanvas::barFill(const QColor& color, qreal tip, qreal base) {
    QLinearGradient g(0, tip, 0, base);
    g.setColorAt(0, withAlpha(color, look().barTip));
    g.setColorAt(1, withAlpha(color, look().barBase));
    return g;
}

QBrush ChartCanvas::areaFill(const QColor& color, qreal line, qreal base, int seriesCount) {
    const qreal alpha = look().area * (seriesCount > 1 ? look().areaShared : 1.0);
    QLinearGradient g(0, line, 0, base);
    g.setColorAt(0, withAlpha(color, alpha));
    g.setColorAt(1, withAlpha(color, 0));
    return g;
}

QBrush ChartCanvas::pieLight(const QRectF& ring) {
    // One light for the whole ring: it sits up and left of the center, so the top-left
    // arc catches it, the middle stays the slices' own colors, and the far bottom-right
    // rim falls into shade. Over opaque slices, so the pie stays opaque. Its colors are
    // the theme's ink on accent fills and its shadow, at the strengths set for the chart.
    const qreal outer = ring.width() / 2;
    const QPointF light = ring.center() - QPointF(outer, outer) * kPieLightShift;
    QRadialGradient g(light, outer * (1 + kPieLightShift * M_SQRT2), light);
    g.setColorAt(0, withAlpha(uikit::color(Token::OnAccent), look().pieLight));
    g.setColorAt(kPieLightFade, withAlpha(uikit::color(Token::OnAccent), 0));
    g.setColorAt(1, withAlpha(uikit::color(Token::Shadow), look().pieShade));
    return g;
}

void ChartCanvas::paintBars(QPainter& p, const QRectF& plot, double low, double high) const {
    const QList<QColor> colors = palette();
    const int n = int(labels_.size());
    const qreal step = plot.width() / n;
    const qreal group = step * kBarGroupFill;
    const qreal bar = group / series_.size();
    const qreal zero = plot.bottom() - (0 - low) / (high - low) * plot.height();
    const qreal dpr = p.device() ? p.device()->devicePixelRatioF() : 1.0;
    p.setPen(Qt::NoPen);
    for (int s = 0; s < series_.size(); ++s) {
        const QColor color = colors[s % colors.size()];
        for (int i = 0; i < n; ++i) {
            const auto v = series_[s].values.value(i);
            if (!v) continue;
            qreal tip = plot.bottom() - (*v - low) / (high - low) * plot.height();
            // A value far smaller than the others still gets a sliver, so no series vanishes
            // from its group and each label sits plainly under its bars.
            if (*v != 0 && std::abs(tip - zero) < kMinBarHeight) tip = zero + (*v > 0 ? -kMinBarHeight : kMinBarHeight);
            qreal left = plot.left() + step * i + (step - group) / 2 + bar * s;
            qreal right = left + std::max(bar - 1.0, 1.0);
            if (right - left > 2.0 / dpr) {  // sides on whole device pixels, so they stay sharp
                left = devicePixel(left, dpr);
                right = devicePixel(right, dpr);
            }
            p.fillRect(QRectF(QPointF(left, std::min(tip, zero)), QPointF(right, std::max(tip, zero))),
                       barFill(color, tip, zero));
        }
    }
}

void ChartCanvas::paintLines(QPainter& p, const QRectF& plot, double low, double high) const {
    const QList<QColor> colors = palette();
    const int n = int(labels_.size());
    const qreal step = plot.width() / n;
    const qreal zero = std::clamp(plot.bottom() - (0 - low) / (high - low) * plot.height(), plot.top(), plot.bottom());
    // Each series as runs of points, split where there's no number.
    QList<QList<QList<QPointF>>> runsOf;
    for (int s = 0; s < series_.size(); ++s) {
        QList<QList<QPointF>> runs;
        bool open = false;
        for (int i = 0; i < n; ++i) {
            const auto v = series_[s].values.value(i);
            if (!v) {
                open = false;
                continue;
            }
            if (!open) runs.append(QList<QPointF>());
            runs.last().append(QPointF(plot.left() + step * (i + 0.5), plot.bottom() - (*v - low) / (high - low) * plot.height()));
            open = true;
        }
        runsOf.append(runs);
    }
    // Every area first, then the lines over them, so no fill softens a line.
    p.setPen(Qt::NoPen);
    for (int s = 0; s < series_.size(); ++s) {
        const QColor color = colors[s % colors.size()];
        for (const QList<QPointF>& run : std::as_const(runsOf[s])) {
            if (run.size() < 2) continue;
            QPainterPath area(run.first());
            qreal highest = run.first().y(), lowest = highest;
            for (const QPointF& at : run) {
                area.lineTo(at);
                highest = std::min(highest, at.y());
                lowest = std::max(lowest, at.y());
            }
            area.lineTo(run.last().x(), zero);
            area.lineTo(run.first().x(), zero);
            area.closeSubpath();
            // From the line's peak down to the baseline; below zero, from its depth up.
            p.setBrush(areaFill(color, highest < zero ? highest : lowest, zero, int(series_.size())));
            p.drawPath(area);
        }
    }
    for (int s = 0; s < series_.size(); ++s) {
        const QColor color = colors[s % colors.size()];
        QPainterPath path;
        for (const QList<QPointF>& run : std::as_const(runsOf[s])) {
            path.moveTo(run.first());
            for (const QPointF& at : run) path.lineTo(at);
        }
        p.setPen(QPen(color, kLineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
        if (n <= kPointsShownUpTo) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            for (const QList<QPointF>& run : std::as_const(runsOf[s]))
                for (const QPointF& at : run) p.drawEllipse(at, kPointRadius, kPointRadius);
        }
    }
}

namespace {

// Positive values only, the largest kept and the rest as Other.
QList<Slice> slicesOf(const QStringList& labels, const QList<std::optional<double>>& values) {
    QList<Slice> slices;
    for (int i = 0; i < labels.size() && i < values.size(); ++i)
        if (values[i] && *values[i] > 0) slices.append({labels[i], *values[i]});
    if (slices.size() > kMaxPieSlices) {
        std::stable_sort(slices.begin(), slices.end(), [](const Slice& a, const Slice& b) { return a.value > b.value; });
        double rest = 0;
        for (int i = kMaxPieSlices - 1; i < slices.size(); ++i) rest += slices[i].value;
        slices.resize(kMaxPieSlices - 1);
        slices.append({QObject::tr("Other"), rest});
    }
    return slices;
}

}  // namespace

void ChartCanvas::paintPie(QPainter& p) const {
    const QList<Slice> slices = slicesOf(labels_, series_.value(0).values);
    if (slices.isEmpty()) {
        p.setPen(uikit::color(Token::TextTertiary));
        p.drawText(rect(), Qt::AlignCenter, tr("%1 has no positive numbers to chart").arg(series_.value(0).name));
        return;
    }
    double total = 0;
    for (const Slice& s : slices) total += s.value;
    const QList<QColor> colors = palette();
    p.setFont(uikit::font(uikit::FontRole::Status));
    const QFontMetrics fm = p.fontMetrics();
    // The ring on the left, its legend on the right.
    const qreal side = std::min(height() - metric::s16 * 2.0, width() * 0.55);
    const QRectF ring(metric::s24, (height() - side) / 2, side, side);
    const qreal hole = side * kPieHole;
    const QRectF inner(ring.center() - QPointF(hole / 2, hole / 2), QSizeF(hole, hole));
    qreal angle = 90;  // from twelve o'clock, clockwise
    p.setPen(Qt::NoPen);
    for (int i = 0; i < slices.size(); ++i) {
        const qreal span = -slices[i].value / total * 360;
        QPainterPath slice;
        slice.arcMoveTo(ring, angle);
        slice.arcTo(ring, angle, span);
        slice.arcTo(inner, angle + span, -span);
        slice.closeSubpath();
        p.setBrush(withAlpha(colors[i % colors.size()], 1));
        p.drawPath(slice);
        angle += span;
    }
    // The light over the whole ring at once, not slice by slice.
    QPainterPath band;
    band.addEllipse(ring);
    band.addEllipse(inner);  // odd-even fill leaves the hole out
    p.setBrush(pieLight(ring));
    p.drawPath(band);
    // Gaps between slices, in the background, from the hole to the rim.
    if (slices.size() > 1) {
        p.setPen(QPen(uikit::color(Token::BgWindow), kSliceGap, Qt::SolidLine, Qt::FlatCap));
        angle = 90;
        for (const Slice& s : slices) {
            const qreal radians = qDegreesToRadians(angle);
            const QPointF along(std::cos(radians), -std::sin(radians));
            // A little past both edges, so the antialiased rims don't bridge the gap.
            p.drawLine(ring.center() + along * (hole / 2 - metric::hairline), ring.center() + along * (side / 2 + metric::hairline));
            angle -= s.value / total * 360;
        }
    }
    p.setPen(uikit::color(Token::TextPrimary));
    p.setFont(uikit::font(uikit::FontRole::UiMedium));
    p.drawText(QRectF(ring.center().x() - hole / 2, ring.center().y() - hole / 2, hole, hole), Qt::AlignCenter, shortNumber(total));
    p.setFont(uikit::font(uikit::FontRole::Status));
    qreal y = ring.top() + metric::s4;
    const qreal x = ring.right() + metric::s24;
    for (int i = 0; i < slices.size() && y < height() - fm.height(); ++i) {
        p.setPen(Qt::NoPen);
        p.setBrush(colors[i % colors.size()]);
        p.drawRoundedRect(QRectF(x, y + (fm.height() - kLegendSwatch) / 2.0, kLegendSwatch, kLegendSwatch), kSwatchRadius, kSwatchRadius);
        p.setPen(uikit::color(Token::TextSecondary));
        const QString text = QStringLiteral("%1  %2%").arg(slices[i].label, QLocale().toString(slices[i].value / total * 100, 'f', 1));
        p.drawText(QPointF(x + kLegendSwatch + metric::s8, y + fm.ascent()),
                   fm.elidedText(text, Qt::ElideMiddle, int(width() - x - kLegendSwatch - metric::s16 * 2)));
        y += fm.height() + metric::s4;
    }
}

int ChartCanvas::categoryAt(const QPoint& pos) const {
    const QRectF plot = plotRect();
    if (labels_.isEmpty() || !plot.adjusted(0, 0, 0, metric::s24).contains(pos)) return -1;
    return std::clamp(int((pos.x() - plot.left()) / (plot.width() / labels_.size())), 0, int(labels_.size()) - 1);
}

QString ChartCanvas::tipAt(const QPoint& pos) const {
    if (!message_.isEmpty()) return {};
    if (style_ == rowan::chart::Style::Pie) {
        const QList<Slice> slices = slicesOf(labels_, series_.value(0).values);
        const qreal side = std::min(height() - metric::s16 * 2.0, width() * 0.55);
        const QRectF ring(metric::s24, (height() - side) / 2, side, side);
        const QPointF d = QPointF(pos) - ring.center();
        if (std::hypot(d.x(), d.y()) > side / 2 || std::hypot(d.x(), d.y()) < side * kPieHole / 2 || slices.isEmpty()) return {};
        // Clockwise from twelve o'clock, as drawn.
        double turn = std::atan2(d.x(), -d.y()) / (2 * M_PI);
        if (turn < 0) turn += 1;
        double total = 0;
        for (const Slice& s : slices) total += s.value;
        double at = 0;
        for (const Slice& s : slices) {
            at += s.value / total;
            if (turn <= at)
                return QStringLiteral("%1\n%2: %3").arg(s.label, series_[0].name, QLocale().toString(s.value, 'g', 12));
        }
        return {};
    }
    const int i = categoryAt(pos);
    if (i < 0) return {};
    QStringList lines{labels_[i]};
    for (const Series& s : series_) {
        const auto v = s.values.value(i);
        lines.append(QStringLiteral("%1: %2").arg(s.name, v ? QLocale().toString(*v, 'g', 12) : QStringLiteral("NULL")));
    }
    return lines.join(u'\n');
}

void ChartCanvas::mouseMoveEvent(QMouseEvent* event) {
    const QString tip = tipAt(event->position().toPoint());
    if (tip.isEmpty()) QToolTip::hideText();
    else QToolTip::showText(event->globalPosition().toPoint(), tip, this);
}
