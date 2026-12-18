#include "uikit/StatusBar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr int kDot = 8;

Token stateToken(StatusBar::State state) {
    switch (state) {
    case StatusBar::State::Good:
        return Token::Success;
    case StatusBar::State::Warning:
        return Token::Warning;
    case StatusBar::State::Bad:
        return Token::Danger;
    case StatusBar::State::Idle:
        break;
    }
    return Token::TextTertiary;
}

class Dot : public QWidget {
public:
    Dot(StatusBar::State* state, QWidget* parent) : QWidget(parent), state_(state) {
        setFixedSize(kDot, kDot);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(color(stateToken(*state_)));
        p.drawEllipse(rect());
    }

private:
    StatusBar::State* state_;
};

}  // namespace

StatusBar::StatusBar(QWidget* parent)
    : QWidget(parent), title_(new QLabel(this)), info_(new QLabel(this)), stateIcon_(new QLabel(this)),
      stateText_(new QLabel(this)) {
    dot_ = new Dot(&state_, this);
    stateIcon_->setFixedSize(metric::iconSmall, metric::iconSmall);
    stateIcon_->hide();
    connect(&Theme::instance(), &Theme::changed, this, &StatusBar::paintStateIcon);
    setFixedHeight(metric::statusBarHeight);

    for (QLabel* label : {info_, stateText_}) {
        label->setFont(uikit::font(FontRole::Status));
        label->setProperty("role", "secondary");
    }

    QFont titleFont = uikit::font(FontRole::Status);
    titleFont.setWeight(QFont::DemiBold);
    title_->setFont(titleFont);
    title_->hide();

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(metric::s16, metric::hairline, metric::s16, 0);
    layout->setSpacing(metric::s8);
    layout->addWidget(title_);
    layout->addWidget(info_);
    layout->addStretch();
    // The icon sits closer to its text than the dot does.
    auto* state = new QHBoxLayout;
    state->setSpacing(metric::s4);
    state->addWidget(stateIcon_);
    state->addWidget(stateText_);
    layout->addLayout(state);
    layout->addWidget(dot_);
}

void StatusBar::setTitle(const QString& text) {
    title_->setText(text);
    title_->setVisible(!text.isEmpty());
}

void StatusBar::setInfo(const QString& text) { info_->setText(text); }

void StatusBar::setState(const QString& text, State state) {
    stateText_->setText(text);
    state_ = state;
    dot_->update();
}

void StatusBar::setStateIcon(const QString& icon, Token token, const QString& toolTip) {
    iconName_ = icon;
    iconToken_ = token;
    stateIcon_->setToolTip(toolTip);
    stateIcon_->setAccessibleName(toolTip);
    paintStateIcon();
}

void StatusBar::paintStateIcon() {
    stateIcon_->setVisible(!iconName_.isEmpty());
    if (iconName_.isEmpty()) return;
    stateIcon_->setPixmap(icons::pixmap(iconName_, metric::iconSmall, color(iconToken_), devicePixelRatioF()));
}

void StatusBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), color(Token::BgSidebar));
    p.fillRect(0, 0, width(), metric::hairline, color(Token::Separator));
}

}  // namespace uikit
