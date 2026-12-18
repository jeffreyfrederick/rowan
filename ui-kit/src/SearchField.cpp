#include "uikit/SearchField.h"

#include <QAction>
#include <QEvent>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

namespace uikit {

SearchField::SearchField(QWidget* parent) : QLineEdit(parent) {
    iconAction_ = addAction(QIcon(), QLineEdit::LeadingPosition);
    refreshIcon();
    setPlaceholderText(tr("Search"));
    setClearButtonEnabled(false);
    setFixedWidth(metric::searchWidth);
    setAccessibleName(tr("Search"));
}

void SearchField::refreshIcon() {
    iconAction_->setIcon(icons::icon(QStringLiteral("search"), color(Token::TextSecondary)));
}

void SearchField::changeEvent(QEvent* event) {
    if (event->type() == QEvent::PaletteChange) refreshIcon();
    QLineEdit::changeEvent(event);
}

}  // namespace uikit
