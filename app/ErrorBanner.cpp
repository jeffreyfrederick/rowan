#include "ErrorBanner.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr qreal kTintAlpha = 0.12;  // enough to read as an error, not enough to shout

}  // namespace

ErrorBanner::ErrorBanner(QWidget* parent)
    : QWidget(parent), icon_(new QLabel(this)), title_(new QLabel(this)), body_(new QLabel(this)), code_(new QLabel(this)) {
    setObjectName(QStringLiteral("ErrorBanner"));
    setAccessibleName(tr("Error"));
    title_->setFont(uikit::font(FontRole::UiMedium));
    title_->setWordWrap(true);
    title_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body_->setProperty("role", "secondary");
    body_->setWordWrap(true);
    body_->setTextFormat(Qt::RichText);
    body_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    code_->setFont(uikit::font(FontRole::Status));
    code_->setProperty("role", "secondary");
    code_->setToolTip(tr("SQLSTATE"));
    code_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* text = new QVBoxLayout;
    text->setContentsMargins(0, 0, 0, 0);
    text->setSpacing(metric::s4 / 2);
    text->addWidget(title_);
    text->addWidget(body_);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s8);
    layout->setSpacing(metric::s8);
    layout->addWidget(icon_, 0, Qt::AlignTop);
    layout->addLayout(text, 1);
    layout->addWidget(code_, 0, Qt::AlignTop);

    refreshIcon();
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &ErrorBanner::refreshIcon);
    hide();
}

void ErrorBanner::refreshIcon() {
    // The icon sits on the title's first line, whatever its height.
    icon_->setPixmap(uikit::icons::pixmap(QStringLiteral("circle-alert"), metric::icon, uikit::color(Token::Danger),
                                          devicePixelRatioF()));
    icon_->setFixedHeight(QFontMetrics(title_->font()).height());
    update();
}

void ErrorBanner::showError(const QString& title, const QString& detail, const QString& hint, const QString& code) {
    title_->setText(title);
    setToolTip({});
    QStringList lines;
    if (!detail.isEmpty()) lines.append(QStringLiteral("<b>%1</b> %2").arg(tr("Detail"), detail.toHtmlEscaped()));
    if (!hint.isEmpty()) lines.append(QStringLiteral("<b>%1</b> %2").arg(tr("Hint"), hint.toHtmlEscaped()));
    body_->setText(lines.join(QStringLiteral("<br>")));
    body_->setVisible(!lines.isEmpty());
    code_->setText(code);
    code_->setVisible(!code.isEmpty());
    show();
}

void ErrorBanner::clear() {
    title_->clear();
    body_->clear();
    code_->clear();
    hide();
}

QString ErrorBanner::title() const { return isHidden() ? QString() : title_->text(); }
QString ErrorBanner::details() const { return isHidden() ? QString() : body_->text(); }

void ErrorBanner::paintEvent(QPaintEvent*) {
    QPainter p(this);
    QColor tint = uikit::color(Token::Danger);
    tint.setAlphaF(kTintAlpha);
    p.fillRect(rect(), tint);
    p.fillRect(QRect(0, height() - metric::hairline, width(), metric::hairline), uikit::color(Token::Separator));
}
