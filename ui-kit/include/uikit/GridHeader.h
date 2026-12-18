#pragma once

#include <QHeaderView>

namespace uikit {

// Column headers the way modern grids draw them: the sort chevron sits beside
// the label, never over it (after a left-aligned one, before a right-aligned one
// so numbers stay flush with their values), the sorted column's label is
// brighter, dividers show only on hover, and a double-click on a column's edge
// fits it to its contents. Pinned columns carry a small pin at their left.
class GridHeader : public QHeaderView {
    Q_OBJECT
public:
    explicit GridHeader(QWidget* parent = nullptr);
    QSize sizeHint() const override;

    // Where a section's label and chevron go, in viewport coordinates. The
    // chevron rect is empty when the section isn't sorted.
    QRect labelRect(int logical) const;
    QRect chevronRect(int logical) const;
    QString shownLabel(int logical) const;  // after eliding to fit
    // The width that shows the whole label with its padding, the chevron's room
    // and the pin's, so sorting never squeezes it.
    int labelWidth(int logical) const;
    QRect pinRect(int logical) const;       // empty unless the column is pinned

    void setPinnedSections(const QList<int>& logical);
    bool isPinnedSection(int logical) const { return pinned_.contains(logical); }

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logical) const override;
    bool viewportEvent(QEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    struct Layout {
        QRect label;
        QRect chevron;
        QRect pin;
        QString text;
    };
    Layout layoutFor(const QRect& section, int logical) const;
    QFont labelFont() const;
    void setHovered(int logical);

    int hovered_ = -1;
    QList<int> pinned_;
};

}  // namespace uikit
