#include "TableBar.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QMenu>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QStyle>

#include "uikit/IconButton.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Spinner.h"
#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kBarHeight = metric::barHeight;

// The table's info: as wide as its text when there's room, and down to nothing when
// there isn't. Short of room, whole parts go from the front, so the row range at its
// end stays as long as it can.
class InfoLabel : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const QRect r = contentsRect();
        const QString separator = QStringLiteral(" · ");
        QStringList parts = text().split(separator);
        while (parts.size() > 1 && fontMetrics().horizontalAdvance(parts.join(separator)) > r.width()) parts.removeFirst();
        const QString shown = fontMetrics().elidedText(parts.join(separator), Qt::ElideRight, r.width());
        style()->drawItemText(&p, r, Qt::AlignVCenter | Qt::AlignLeft, palette(), isEnabled(), shown, foregroundRole());
        const QString tip = shown == text() ? QString() : text();
        if (toolTip() != tip) setToolTip(tip);
    }
};

}  // namespace

TableBar::TableBar(QWidget* parent)
    : QWidget(parent),
      mode_(new uikit::SegmentedControl({tr("Data"), tr("Structure"), tr("Index"), tr("Triggers"), tr("DDL")}, this)),
      addRow_(new uikit::IconButton(QStringLiteral("plus"), tr("Add Row (Ctrl+I)"), this)),
      filters_(new uikit::IconButton(QStringLiteral("filter"), tr("Filters (Ctrl+F)"), this)),
      export_(new uikit::IconButton(QStringLiteral("download"), tr("Export (Ctrl+Shift+E)"), this)),
      spinner_(new uikit::Spinner(this)),
      info_(new InfoLabel(this)),
      count_(new QPushButton(this)),
      previous_(new uikit::IconButton(QStringLiteral("chevron-left"), tr("Previous Page (Ctrl+Left)"), this)),
      page_(new uikit::IconButton(QStringLiteral("settings"), tr("Limit and Offset (Ctrl+G)"), this)),
      next_(new uikit::IconButton(QStringLiteral("chevron-right"), tr("Next Page (Ctrl+Right)"), this)) {
    setObjectName(QStringLiteral("TableBar"));
    setFixedHeight(kBarHeight);
    mode_->setAccessibleName(tr("View"));
    mode_->setFitToLabels(true);
    mode_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    spinner_->setAccessibleName(tr("Exporting"));
    spinner_->hide();
    info_->setObjectName(QStringLiteral("TableInfo"));
    info_->setProperty("role", "secondary");
    info_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    count_->setObjectName(QStringLiteral("RowCount"));
    count_->setProperty("role", "link");
    count_->setFocusPolicy(Qt::TabFocus);
    count_->setCursor(Qt::ArrowCursor);
    count_->hide();
    previous_->setObjectName(QStringLiteral("PreviousPage"));
    page_->setObjectName(QStringLiteral("PageSettings"));
    next_->setObjectName(QStringLiteral("NextPage"));

    exportBox_ = new QWidget(this);
    auto* exportLayout = new QHBoxLayout(exportBox_);
    exportLayout->setContentsMargins(0, 0, 0, 0);
    exportLayout->addWidget(export_);
    tail_ = new QWidget(this);
    auto* tailLayout = new QHBoxLayout(tail_);
    tailLayout->setContentsMargins(0, 0, 0, 0);
    tailLayout->setSpacing(metric::s4);
    tailLayout->addWidget(count_);
    tailLayout->addWidget(info_);
    tailLayout->addSpacing(metric::s8);
    tailLayout->addWidget(previous_);
    tailLayout->addWidget(page_);
    tailLayout->addWidget(next_);
    more_ = new uikit::IconButton(QStringLiteral("ellipsis"), tr("More"), this);
    more_->setObjectName(QStringLiteral("TableBarMore"));
    more_->setProperty("noShortcut", true);  // a menu of what doesn't fit; each item has its own key
    more_->hide();
    connect(more_, &uikit::IconButton::clicked, this, &TableBar::showMore);
    // The switch's segment, as the view it stands for, folded or not.
    connect(mode_, &uikit::SegmentedControl::activated, this, [this](int index) {
        view_ = segmentsFolded_ && index == 1 ? 1 : index;
        emit viewActivated(view_);
    });

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(metric::s8, 0, metric::s12, 0);
    layout->setSpacing(metric::s4);
    layout->addWidget(mode_);
    layout->addSpacing(metric::s4);
    layout->addWidget(new uikit::ToolSeparator(this));
    layout->addWidget(addRow_);
    layout->addWidget(filters_);
    layout->addWidget(spinner_);
    layout->addWidget(exportBox_);
    layout->addStretch();
    layout->addWidget(tail_);
    layout->addWidget(more_);
}

bool TableBar::isFolded() const { return !more_->isHidden(); }

void TableBar::setView(int view) {
    view_ = view;
    mode_->setCurrentIndex(segmentsFolded_ ? qMin(view, 1) : view);
}

qint64 TableBar::shape() const {
    int showing = 0;
    for (const QWidget* w : {static_cast<const QWidget*>(count_), static_cast<const QWidget*>(export_),
                             static_cast<const QWidget*>(addRow_), static_cast<const QWidget*>(filters_),
                             static_cast<const QWidget*>(previous_), static_cast<const QWidget*>(next_),
                             static_cast<const QWidget*>(spinner_)})
        showing = showing * 2 + (w->isHidden() ? 0 : 1);
    return qint64(width()) * 1000 + showing;
}

// Everything out, then fold a group at a time until it fits: the count and paging,
// then Export, then tighter segments.
void TableBar::reflow() {
    if (reflowing_) return;
    reflowing_ = true;
    static const QStringList full{tr("Data"), tr("Structure"), tr("Index"), tr("Triggers"), tr("DDL")};
    if (segmentsFolded_) {
        segmentsFolded_ = false;
        mode_->setItems(full);
        mode_->setCurrentIndex(view_);
    }
    tail_->show();
    exportBox_->show();
    more_->hide();
    mode_->setLabelPadding(metric::s12);
    const auto fits = [this] { return layout()->minimumSize().width() <= width(); };
    if (!fits()) {
        tail_->hide();
        more_->show();
    }
    if (!fits()) exportBox_->hide();
    if (!fits()) mode_->setLabelPadding(metric::s8);
    if (!fits()) {  // the last fold: Index, Triggers and DDL go into More
        segmentsFolded_ = true;
        mode_->setItems({tr("Data"), tr("Structure")});
        mode_->setCurrentIndex(qMin(view_, 1));
    }
    lastShape_ = shape();
    reflowing_ = false;
}

void TableBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    reflow();
}

bool TableBar::event(QEvent* event) {
    // A child shown or hidden (the count, Export) is watched below; a font change too.
    // Only when something that decides the fit has changed, or it would chase its own changes.
    if (event->type() == QEvent::LayoutRequest && !reflowing_ && shape() != lastShape_)
        QMetaObject::invokeMethod(this, &TableBar::reflow, Qt::QueuedConnection);
    return QWidget::event(event);
}

// What's folded and showing: the count, the paging, Export.
void TableBar::showMore() {
    QMenu menu(this);
    if (segmentsFolded_) {
        for (const auto& [view, title] : {std::pair{2, tr("Index")}, std::pair{3, tr("Triggers")}, std::pair{4, tr("DDL")}}) {
            QAction* action = menu.addAction(title, this, [this, view] {
                view_ = view;
                mode_->setCurrentIndex(1);  // under Structure, which they're part of
                emit viewActivated(view);
            });
            action->setCheckable(true);
            action->setChecked(view_ == view);
        }
        menu.addSeparator();
    }
    if (exportBox_->isHidden() && !export_->isHidden())
        menu.addAction(tr("Export…"), this, [this] { export_->click(); })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    if (tail_->isHidden()) {
        if (!count_->isHidden()) menu.addAction(count_->text(), this, [this] { count_->click(); });
        QAction* previous = menu.addAction(tr("Previous Page"), this, [this] { previous_->click(); });
        previous->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Left));
        previous->setEnabled(previous_->isEnabled() && !previous_->isHidden());
        menu.addAction(tr("Limit and Offset…"), this, [this] { page_->click(); })->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
        QAction* next = menu.addAction(tr("Next Page"), this, [this] { next_->click(); });
        next->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Right));
        next->setEnabled(next_->isEnabled() && !next_->isHidden());
    }
    menu.exec(more_->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void TableBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), uikit::color(Token::BgWindow));
    p.fillRect(0, 0, width(), metric::hairline, uikit::color(Token::Separator));
}
