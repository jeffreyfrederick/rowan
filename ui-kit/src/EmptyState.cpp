#include "uikit/EmptyState.h"

#include <QEvent>
#include <QLabel>
#include <QVBoxLayout>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

namespace uikit {

EmptyState::EmptyState(const QString& iconName, const QString& text, QWidget* parent)
    : QWidget(parent), iconName_(iconName), icon_(new QLabel(this)), text_(new QLabel(text, this)) {
    text_->setProperty("role", "secondary");
    text_->setAlignment(Qt::AlignCenter);
    text_->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::s24, metric::s24, metric::s24, metric::s24);
    layout->setSpacing(metric::s12);
    layout->addStretch();
    layout->addWidget(icon_, 0, Qt::AlignHCenter);
    layout->addWidget(text_);
    layout->addStretch();
    refreshIcon();
}

void EmptyState::setText(const QString& text) { text_->setText(text); }

void EmptyState::setIcon(const QString& iconName) {
    iconName_ = iconName;
    refreshIcon();
}

void EmptyState::refreshIcon() {
    icon_->setPixmap(
        icons::pixmap(iconName_, metric::iconLarge, color(Token::TextTertiary), devicePixelRatioF()));
}

void EmptyState::changeEvent(QEvent* event) {
    if (event->type() == QEvent::PaletteChange) refreshIcon();
    QWidget::changeEvent(event);
}

}  // namespace uikit
