#pragma once

#include <QStyledItemDelegate>
#include <QTreeView>
#include <QWidget>

class QVBoxLayout;

namespace uikit {

// Item roles for the sidebar tree.
namespace sidebar {
inline constexpr int IconRole = Qt::UserRole + 1;   // QString, Lucide name
inline constexpr int CountRole = Qt::UserRole + 2;  // QString, shown right-aligned
inline constexpr int SectionRole = Qt::UserRole + 3;  // bool, small caps header
inline constexpr int TagRole = Qt::UserRole + 5;      // QString, a connection tag that tints the icon
inline constexpr int BadgeRole = Qt::UserRole + 4;    // bool, the count is a number of children, drawn in a pill
}  // namespace sidebar

class SidebarDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit SidebarDelegate(QObject* parent = nullptr);

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

// Filter-style tree: inset pills, chevrons, thin icons and counts.
class SidebarTree : public QTreeView {
    Q_OBJECT
public:
    explicit SidebarTree(QWidget* parent = nullptr);

protected:
    void drawBranches(QPainter*, const QRect&, const QModelIndex&) const override {}

private:
    void toggle(const QModelIndex& index);
};

// Sidebar surface. Translucent over Mica, solid otherwise.
class Sidebar : public QWidget {
    Q_OBJECT
public:
    explicit Sidebar(QWidget* parent = nullptr);

    void setContent(QWidget* widget);
    void setTranslucent(bool translucent);
    bool isTranslucent() const { return translucent_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVBoxLayout* layout_;
    bool translucent_ = false;
};

}  // namespace uikit
