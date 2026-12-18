#include "uikit/TitleBar.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>

#include "uikit/Breadcrumb.h"
#include "uikit/IconButton.h"
#include "uikit/SearchField.h"
#include "uikit/Theme.h"
#include "uikit/WindowDots.h"

namespace uikit {
namespace {

constexpr int kMinPathWidth = 120;  // room for at least the last part, like a table name

}  // namespace

TitleBar::TitleBar(QWidget* parent)
    : QWidget(parent),
      layout_(new QHBoxLayout(this)),
      actions_(new QHBoxLayout),
      menuButton_(new IconButton(QStringLiteral("menu"), tr("Menu (Alt)"), this)),
      wordmark_(new QLabel(this)),
      breadcrumb_(new Breadcrumb(this)),
      actionsHost_(new QWidget(this)),
      leading_(new QHBoxLayout),
      leadingHost_(new QWidget(this)),
      dots_(new WindowDots(this)) {
    setFixedHeight(metric::titleBarHeight);

    wordmark_->setFont(uikit::font(FontRole::Title));
    wordmark_->setTextFormat(Qt::PlainText);
    wordmark_->hide();
    // Transparent to the mouse so the wordmark stays a drag surface.
    wordmark_->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(breadcrumb_, &Breadcrumb::clicked, this, &TitleBar::breadcrumbClicked);

    menuButton_->hide();
    connect(menuButton_, &IconButton::clicked, this, &TitleBar::showAppMenu);

    actions_->setSpacing(metric::s4);
    actions_->setContentsMargins(0, 0, 0, 0);
    actionsHost_->setLayout(actions_);
    leading_->setSpacing(metric::s4);
    leading_->setContentsMargins(0, 0, 0, 0);
    leadingHost_->setLayout(leading_);
    leadingHost_->hide();

    layout_->setContentsMargins(metric::s12, 0, metric::s16, metric::hairline);
    layout_->setSpacing(metric::s8);
    layout_->addWidget(menuButton_);
    layout_->addWidget(wordmark_);
    layout_->addWidget(leadingHost_);
    layout_->addSpacing(metric::s4);
    layout_->addWidget(breadcrumb_, 1);
    layout_->addStretch();  // keeps the dots at the right while the breadcrumb is hidden
    layout_->addWidget(actionsHost_);
    layout_->addSpacing(metric::s8);
    layout_->addWidget(dots_);
}

void TitleBar::setQuiet(bool quiet) {
    if (quiet == quiet_) return;
    quiet_ = quiet;
    breadcrumb_->setVisible(!quiet);
    actionsHost_->setVisible(!quiet);
    leadingHost_->setVisible(!quiet && leading_->count() > 0);
    placeCenter();
}

void TitleBar::setWordmark(const QString& name) {
    wordmark_->setText(name);
    wordmark_->setVisible(!name.isEmpty());
}

void TitleBar::setBreadcrumb(const QStringList& parts, const QList<bool>& links) {
    breadcrumb_->setParts(parts, links);
    placeCenter();
}

void TitleBar::setAppMenu(QMenu* menu) {
    menu_ = menu;
    menuButton_->setVisible(menu != nullptr);
}

void TitleBar::showAppMenu() {
    if (!menu_ || menu_->isVisible()) return;
    menu_->popup(menuButton_->mapToGlobal(QPoint(0, menuButton_->height() + metric::s4)));
}

void TitleBar::setCenterWidget(QWidget* widget) {
    center_ = widget;
    widget->setParent(this);
    widget->show();
    placeCenter();
}

// Kept out of the layout: there it would slide as the text beside it changes.
// Centered while it fits. Short of room it moves left of the actions, and if it
// still doesn't fit the filter field narrows. The path gives way either way.
// The actions first, so their host reports its new size; then the bar places the
// host; then the actions again inside it. Positions read back are then current.
void TitleBar::relayout() {
    actions_->activate();
    layout_->activate();
    actions_->activate();
}

void TitleBar::placeCenter() {
    if (!center_ || placing_) return;
    if (center_->isHidden()) {  // taken out of the toolbar: the path has the room
        breadcrumb_->setAvailableWidth(qMax(0, width() - breadcrumb_->x() - metric::s12));
        return;
    }
    placing_ = true;
    center_->resize(center_->sizeHint());
    QList<SearchField*> fields;
    for (int i = 0; i < actions_->count(); ++i)
        if (auto* field = qobject_cast<SearchField*>(actions_->itemAt(i)->widget())) fields.append(field);
    for (SearchField* field : fields) field->setFixedWidth(metric::searchWidth);
    relayout();

    const int w = center_->width();
    // The path keeps enough room to name where you are; past that, the filter gives way.
    const int path = quiet_ ? 0 : qMin(breadcrumb_->fullWidth(), kMinPathWidth);
    int leftBound = breadcrumb_->x() + path + metric::s12;
    if (leadingHost_->isVisible()) leftBound = qMax(leftBound, leadingHost_->geometry().right() + 1 + metric::s12);
    const auto rightBound = [this] {
        int bound = dots_->x();
        for (int i = 0; i < actions_->count(); ++i)
            if (QWidget* action = actions_->itemAt(i)->widget(); action && action->isVisible())
                bound = qMin(bound, action->mapTo(this, QPoint()).x());  // actions sit in their host
        return bound - metric::s12;
    };
    // A center that can narrow, like a status pill, gives up width before it gives
    // up the middle.
    const int minWidth = center_->minimumSizeHint().width();
    if (minWidth > 0 && minWidth < w) {
        const int mid = width() / 2;
        const int fit = 2 * qMin(mid - leftBound, rightBound() - mid);
        if (fit < w && fit >= minWidth) {
            center_->resize(fit, center_->height());
            center_->move(mid - fit / 2, (height() - metric::hairline - center_->height()) / 2);
            breadcrumb_->setAvailableWidth(qMax(0, center_->x() - breadcrumb_->x() - metric::s12));
            placing_ = false;
            return;
        }
    }
    const int centered = (width() - w) / 2;
    int x = qMin(centered, rightBound() - w);
    if (x < leftBound) {
        const int missing = leftBound - x;
        for (SearchField* field : fields)
            if (field->isVisible()) field->setFixedWidth(qMax(metric::searchWidth / 2, field->width() - missing));
        relayout();
        x = qMax(leftBound, qMin(centered, rightBound() - w));
        // A center that can narrow, like a status pill, takes what's left.
        const int room = rightBound() - leftBound;
        if (room < w && center_->minimumSizeHint().width() < w) {
            center_->resize(qMax(center_->minimumSizeHint().width(), room), center_->height());
            x = leftBound;
        }
    }
    center_->move(x, (height() - metric::hairline - center_->height()) / 2);
    breadcrumb_->setAvailableWidth(qMax(0, x - breadcrumb_->x() - metric::s12));
    placing_ = false;
}

// Actions showing or hiding change the room: the switcher looks again.
bool TitleBar::event(QEvent* event) {
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::LayoutRequest) placeCenter();
    return handled;
}

void TitleBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    placeCenter();
}

void TitleBar::addAction(QWidget* widget) { actions_->addWidget(widget); }

void TitleBar::addLeadingAction(QWidget* widget) {
    leading_->addWidget(widget);
    leadingHost_->setVisible(!quiet_);
}

// Links in the breadcrumb take clicks; the rest of it drags the window like the bar.
bool TitleBar::isCaption(const QPoint& pos) const {
    if (!rect().contains(pos)) return false;
    QWidget* child = childAt(pos);
    if (child == leadingHost_ || child == actionsHost_) return true;  // the gaps between buttons
    if (child == breadcrumb_) return breadcrumb_->linkAt(breadcrumb_->mapFrom(this, pos)) < 0;
    return !child;
}

void TitleBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), color(Token::BgSidebar));
    p.fillRect(0, height() - metric::hairline, width(), metric::hairline, color(Token::Separator));
}

}  // namespace uikit
