#include "uikit/Sidebar.h"

#include <QAbstractItemView>
#include <QPainter>
#include <QVBoxLayout>

#include "uikit/Icons.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr int kPillInsetX = metric::s8;
constexpr int kPillInsetY = metric::hairline;  // so stacked selected rows stay separate pills
constexpr int kDepthIndent = metric::s16;
constexpr int kSectionTop = metric::s12;
constexpr int kChevronRotation = 90;
constexpr int kBadgeHeight = 16;
constexpr int kBadgeMinWidth = 20;  // a single digit still reads as a pill, not a dot
constexpr int kBadgePadX = 6;

int depthOf(QModelIndex index) {
    int depth = 0;
    while ((index = index.parent()).isValid()) ++depth;
    return depth;
}

}  // namespace

SidebarDelegate::SidebarDelegate(QObject* parent) : QStyledItemDelegate(parent) {
    // Density changes row heights; the view asks again.
    connect(&Theme::instance(), &Theme::metricsChanged, this, [this] {
        if (auto* view = qobject_cast<QAbstractItemView*>(this->parent())) view->doItemsLayout();
    });
}

QSize SidebarDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const int extra = index.data(sidebar::SectionRole).toBool() ? kSectionTop : 0;
    return {option.rect.width(), rowSidebar() + extra};
}

void SidebarDelegate::paint(QPainter* p, const QStyleOptionViewItem& option,
                            const QModelIndex& index) const {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const qreal dpr = p->device()->devicePixelRatioF();
    const QString label = index.data(Qt::DisplayRole).toString();

    if (index.data(sidebar::SectionRole).toBool()) {
        p->setFont(font(FontRole::SectionLabel));
        p->setPen(color(Token::TextSecondary));
        const QRect text = option.rect.adjusted(kPillInsetX + metric::s8, kSectionTop, -metric::s8, 0);
        p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft, label.toUpper());
        p->restore();
        return;
    }

    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;
    const QRect pill = option.rect.adjusted(kPillInsetX, kPillInsetY, -kPillInsetX, -kPillInsetY);
    if (selected || hovered) {
        p->setPen(Qt::NoPen);
        p->setBrush(selected ? selectionFill(option.widget) : color(Token::HoverTint));
        p->drawRoundedRect(pill, metric::radiusControl, metric::radiusControl);
    }
    // Tabbed in with nothing picked: a ring shows where the arrow keys start.
    const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
    if (view && (option.state & QStyle::State_HasFocus) && hasKeyboardFocus(view) && view->selectionModel() &&
        !view->selectionModel()->hasSelection())
        paintCurrentRing(p, pill);

    int x = pill.left() + metric::s8 + depthOf(index) * kDepthIndent;
    const int iconY = option.rect.center().y() - metric::icon / 2 + 1;

    const QAbstractItemModel* model = index.model();
    if (model->hasChildren(index)) {
        const QPixmap chevron = icons::pixmap(QStringLiteral("chevron-right"), metric::icon,
                                              color(Token::TextTertiary), dpr);
        p->save();
        p->translate(x + metric::icon / 2.0, iconY + metric::icon / 2.0);
        if (option.state & QStyle::State_Open) p->rotate(kChevronRotation);
        p->drawPixmap(-metric::icon / 2, -metric::icon / 2, chevron);
        p->restore();
        x += metric::icon + metric::s4;
    }

    const QString iconName = index.data(sidebar::IconRole).toString();
    if (!iconName.isEmpty()) {
        const QColor tag = Theme::instance().tagColor(index.data(sidebar::TagRole).toString());
        const QColor tint = tag.isValid() ? tag : color(selected ? Token::Accent : Token::TextSecondary);
        p->drawPixmap(x, iconY, icons::pixmap(iconName, metric::icon, tint, dpr));
        x += metric::icon + metric::s8;
    }

    int right = pill.right() - metric::s8;
    const QString count = index.data(sidebar::CountRole).toString();
    if (!count.isEmpty() && index.data(sidebar::BadgeRole).toBool()) {
        // How many items a group holds: a small pill, so it can't be read as a row count.
        QFont f = font(FontRole::Status);
        f.setFeature(QFont::Tag("tnum"), 1);
        p->setFont(f);
        const int w = qMax(p->fontMetrics().horizontalAdvance(count) + 2 * kBadgePadX, kBadgeMinWidth);
        const QRect badge(right - w + 1, option.rect.center().y() - kBadgeHeight / 2 + 1, w, kBadgeHeight);
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(Qt::NoPen);
        p->setBrush(color(Token::HoverTint));
        p->drawRoundedRect(badge, kBadgeHeight / 2.0, kBadgeHeight / 2.0);
        p->setPen(color(Token::TextSecondary));
        p->drawText(badge, Qt::AlignCenter, count);
        right -= w + metric::s8;
    } else if (!count.isEmpty()) {
        QFont f = font(FontRole::Sidebar);
        f.setFeature(QFont::Tag("tnum"), 1);
        p->setFont(f);
        p->setPen(color(Token::TextTertiary));
        const int w = p->fontMetrics().horizontalAdvance(count);
        p->drawText(QRect(right - w + 1, option.rect.top(), w, option.rect.height()),
                    Qt::AlignVCenter | Qt::AlignRight, count);
        right -= w + metric::s8;
    }

    p->setFont(font(FontRole::Sidebar));
    p->setPen(color(selected ? Token::TextPrimary : Token::TextSecondary));
    const QRect text(x, option.rect.top(), right - x + 1, option.rect.height());
    p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                p->fontMetrics().elidedText(label, view ? view->textElideMode() : Qt::ElideRight, text.width()));
    p->restore();
}

SidebarTree::SidebarTree(QWidget* parent) : QTreeView(parent) {
    setObjectName(QStringLiteral("SidebarTree"));
    setItemDelegate(new SidebarDelegate(this));
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setExpandsOnDoubleClick(false);
    setAnimated(true);
    setMouseTracking(true);
    setFrameShape(QFrame::NoFrame);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setAttribute(Qt::WA_TranslucentBackground);
    viewport()->setAttribute(Qt::WA_TranslucentBackground);
    viewport()->setAutoFillBackground(false);
    connect(this, &QTreeView::clicked, this, &SidebarTree::toggle);
}

void SidebarTree::toggle(const QModelIndex& index) {
    if (model()->hasChildren(index)) setExpanded(index, !isExpanded(index));
}

Sidebar::Sidebar(QWidget* parent) : QWidget(parent), layout_(new QVBoxLayout(this)) {
    setFixedWidth(metric::sidebarWidth);
    layout_->setContentsMargins(0, metric::s4, metric::hairline, metric::s8);
    layout_->setSpacing(0);
}

void Sidebar::setContent(QWidget* widget) { layout_->addWidget(widget); }

void Sidebar::setTranslucent(bool translucent) {
    translucent_ = translucent;
    update();
}

void Sidebar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), color(translucent_ ? Token::SidebarOverMica : Token::BgSidebar));
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.fillRect(width() - metric::hairline, 0, metric::hairline, height(), color(Token::Separator));
}

}  // namespace uikit
