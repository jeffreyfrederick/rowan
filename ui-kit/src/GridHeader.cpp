#include "uikit/GridHeader.h"

#include <QTableView>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

namespace uikit {

GridHeader::GridHeader(QWidget* parent) : QHeaderView(Qt::Horizontal, parent) {
    setObjectName(QStringLiteral("GridHeader"));
    setMouseTracking(true);  // hover needs moves without a button down
    setHighlightSections(false);
    setSectionsClickable(true);
    setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    setFont(uikit::font(FontRole::Ui));
    // Excel and Numbers: double-click a column's edge to fit it.
    connect(this, &QHeaderView::sectionHandleDoubleClicked, this, [this](int logical) {
        if (auto* view = qobject_cast<QTableView*>(parentWidget())) {
            const int before = sectionSize(logical);
            view->resizeColumnToContents(logical);
            // The label, its padding and the chevron's room must fit too.
            const int label = labelWidth(logical);
            if (sectionSize(logical) < label) resizeSection(logical, label);
            if (sectionSize(logical) == before) update();
        }
    });
    connect(&Theme::instance(), &Theme::changed, viewport(), qOverload<>(&QWidget::update));
    // Density and cell padding move the header with the rows below it.
    connect(&Theme::instance(), &Theme::metricsChanged, this, [this] {
        updateGeometry();
        emit geometriesChanged();  // the view lays out again around the new height
        viewport()->update();
    });
}

// As tall as a grid row, and taller only if its own label needs it.
QSize GridHeader::sizeHint() const {
    QSize size = QHeaderView::sizeHint();
    size.setHeight(qMax(rowGrid(), QFontMetrics(labelFont()).height() + 2 * metric::s4));
    return size;
}

int GridHeader::labelWidth(int logical) const {
    const QFontMetrics fm(labelFont());
    // A pixel over the rounded advance, so the text never elides by a fraction.
    return fm.horizontalAdvance(model()->headerData(logical, orientation()).toString()) + 1 +
           2 * Theme::instance().gridPadding() + metric::iconSmall + metric::s4 +
           (isPinnedSection(logical) ? metric::iconSmall + metric::s4 : 0);
}

QFont GridHeader::labelFont() const {
    QFont f = font();
    f.setWeight(QFont::DemiBold);
    return f;
}

GridHeader::Layout GridHeader::layoutFor(const QRect& section, int logical) const {
    Layout out;
    if (!model()) return out;
    // The same padding as the cells, so labels line up with the values below.
    const int pad = Theme::instance().gridPadding();
    const QRect area = section.adjusted(pad, 0, -pad, -metric::hairline);
    const int iconTop = area.top() + (area.height() - metric::iconSmall + 1) / 2;
    const bool pinned = isPinnedSection(logical);
    const int pin = pinned ? metric::iconSmall + metric::s4 : 0;  // the pin leads its label
    const bool sorted = isSortIndicatorShown() && sortIndicatorSection() == logical;
    const int chevron = sorted ? metric::iconSmall + metric::s4 : 0;  // its room, gap included
    const QFontMetrics fm(labelFont());
    out.text = fm.elidedText(model()->headerData(logical, orientation()).toString(), Qt::ElideRight,
                             qMax(0, area.width() - chevron - pin));
    const int width = fm.horizontalAdvance(out.text);
    QVariant aligned = model()->headerData(logical, orientation(), Qt::TextAlignmentRole);
    const Qt::Alignment align = aligned.isValid() ? Qt::Alignment(aligned.toInt()) : defaultAlignment();

    int x = area.left() + pin;
    if (align & Qt::AlignRight) x = area.right() + 1 - width;
    else if (align & Qt::AlignHCenter) x = area.left() + pin + (area.width() - width - chevron - pin) / 2;
    out.label = QRect(x, area.top(), width, area.height());
    if (sorted) {
        const int cy = iconTop;
        // Right-aligned labels keep their edge with the numbers below; the chevron goes in front.
        const int cx = (align & Qt::AlignRight) ? x - metric::s4 - metric::iconSmall : x + width + metric::s4;
        out.chevron = QRect(cx, cy, metric::iconSmall, metric::iconSmall);
    }
    if (pinned) {
        // Just ahead of the label, or of the chevron when that comes first.
        const int lead = (sorted && (align & Qt::AlignRight)) ? out.chevron.left() : x;
        out.pin = QRect(lead - pin, iconTop, metric::iconSmall, metric::iconSmall);
    }
    return out;
}

QRect GridHeader::labelRect(int logical) const {
    return layoutFor(QRect(sectionViewportPosition(logical), 0, sectionSize(logical), height()), logical).label;
}

QRect GridHeader::chevronRect(int logical) const {
    return layoutFor(QRect(sectionViewportPosition(logical), 0, sectionSize(logical), height()), logical).chevron;
}

QRect GridHeader::pinRect(int logical) const {
    return layoutFor(QRect(sectionViewportPosition(logical), 0, sectionSize(logical), height()), logical).pin;
}

void GridHeader::setPinnedSections(const QList<int>& logical) {
    if (logical == pinned_) return;
    pinned_ = logical;
    viewport()->update();
}

QString GridHeader::shownLabel(int logical) const {
    return layoutFor(QRect(sectionViewportPosition(logical), 0, sectionSize(logical), height()), logical).text;
}

void GridHeader::paintSection(QPainter* p, const QRect& rect, int logical) const {
    p->save();
    p->fillRect(rect, color(Token::BgWindow));
    const bool hovered = logical == hovered_;
    if (hovered) {
        p->fillRect(rect, color(Token::HoverTint));
        // Dividers only where the pointer is, so the header reads as one quiet strip.
        p->fillRect(QRect(rect.right() + 1 - metric::hairline, rect.top() + metric::s4, metric::hairline,
                          rect.height() - 2 * metric::s4), color(Token::Separator));
    }
    p->fillRect(QRect(rect.left(), rect.bottom() + 1 - metric::hairline, rect.width(), metric::hairline),
                color(Token::Separator));

    const Layout layout = layoutFor(rect, logical);
    const bool sorted = !layout.chevron.isNull();
    if (!layout.pin.isNull())
        p->drawPixmap(layout.pin.topLeft(), icons::pixmap(QStringLiteral("pin"), metric::iconSmall,
                                                          color(Token::TextTertiary), p->device()->devicePixelRatioF()));
    p->setFont(labelFont());
    p->setPen(color(sorted ? Token::TextPrimary : Token::TextSecondary));
    p->drawText(layout.label, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, layout.text);
    if (sorted) {
        const bool ascending = sortIndicatorOrder() == Qt::AscendingOrder;
        p->drawPixmap(layout.chevron.topLeft(),
                      icons::pixmap(ascending ? QStringLiteral("chevron-up") : QStringLiteral("chevron-down"),
                                    metric::iconSmall, color(Token::TextPrimary), p->device()->devicePixelRatioF()));
    }
    p->restore();
}

void GridHeader::setHovered(int logical) {
    if (logical == hovered_) return;
    hovered_ = logical;
    viewport()->update();
}

void GridHeader::mouseMoveEvent(QMouseEvent* event) {
    setHovered(logicalIndexAt(event->position().toPoint()));
    QHeaderView::mouseMoveEvent(event);
}

bool GridHeader::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::Leave) setHovered(-1);
    // A shortened label shows in full on hover.
    if (event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        const int logical = logicalIndexAt(help->pos());
        if (logical >= 0 && model()) {
            const QString full = model()->headerData(logical, orientation()).toString();
            const QString tip = model()->headerData(logical, orientation(), Qt::ToolTipRole).toString();
            if (!tip.isEmpty()) QToolTip::showText(help->globalPos(), tip, this);
            else if (shownLabel(logical) != full) QToolTip::showText(help->globalPos(), full, this);
            else QToolTip::hideText();
            return true;
        }
    }
    return QHeaderView::viewportEvent(event);
}

}  // namespace uikit
