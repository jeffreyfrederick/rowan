#include "CalendarView.h"

#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>

#include "uikit/IconButton.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kDays = 7;
constexpr int kWeeks = 6;  // every month fits in six rows
constexpr int kCell = metric::s24 + metric::s4;  // a day's square
constexpr int kHeader = metric::s24 + metric::s8;  // month title and arrows
constexpr int kWeekdays = metric::s24;  // the S M T W T F S row

}  // namespace

CalendarView::CalendarView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("DateCalendar"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    title_ = new QLabel(this);
    title_->setFont(uikit::font(FontRole::UiMedium));
    previous_ = new uikit::IconButton(QStringLiteral("chevron-left"), tr("Previous Month (Page Up)"), this);
    previous_->setObjectName(QStringLiteral("CalendarPrevious"));
    next_ = new uikit::IconButton(QStringLiteral("chevron-right"), tr("Next Month (Page Down)"), this);
    next_->setObjectName(QStringLiteral("CalendarNext"));
    for (uikit::IconButton* b : {previous_, next_}) b->setCompact(metric::s24, metric::iconSmall);
    connect(previous_, &uikit::IconButton::clicked, this, [this] { showMonth(month_.addMonths(-1)); });
    connect(next_, &uikit::IconButton::clicked, this, [this] { showMonth(month_.addMonths(1)); });
    setSelectedDate(QDate::currentDate());
}

QSize CalendarView::sizeHint() const { return {kDays * kCell, kHeader + kWeekdays + kWeeks * kCell}; }

void CalendarView::setSelectedDate(const QDate& date) {
    if (!date.isValid()) return;
    const bool changed = date != selected_;
    selected_ = date;
    showMonth(date);
    update();
    if (changed) emit selectedChanged(date);
}

void CalendarView::showMonth(const QDate& anyDay) {
    month_ = QDate(anyDay.year(), anyDay.month(), 1);
    updateTitle();
    update();
}

void CalendarView::updateTitle() {
    title_->setText(QLocale().toString(month_, QStringLiteral("MMMM yyyy")));
    title_->adjustSize();
    title_->move(metric::s4, (kHeader - title_->height()) / 2);
    previous_->move(width() - 2 * metric::s24, (kHeader - metric::s24) / 2);
    next_->move(width() - metric::s24, (kHeader - metric::s24) / 2);
}

int CalendarView::gridTop() const { return kHeader + kWeekdays; }

// The weeks start on the locale's first weekday, as the system calendar does.
QDate CalendarView::firstShown() const {
    const int first = int(QLocale().firstDayOfWeek());  // 1 Monday ... 7 Sunday
    const int back = (month_.dayOfWeek() - first + kDays) % kDays;
    return month_.addDays(-back);
}

QRect CalendarView::dayRect(const QDate& date) const {
    const qint64 index = firstShown().daysTo(date);
    if (index < 0 || index >= kDays * kWeeks) return {};
    const int left = (width() - kDays * kCell) / 2;
    return {left + int(index % kDays) * kCell, gridTop() + int(index / kDays) * kCell, kCell, kCell};
}

QDate CalendarView::dayAt(const QPoint& pos) const {
    const int left = (width() - kDays * kCell) / 2;
    if (pos.y() < gridTop() || pos.x() < left) return {};
    const int column = (pos.x() - left) / kCell;
    const int row = (pos.y() - gridTop()) / kCell;
    if (column >= kDays || row >= kWeeks) return {};
    return firstShown().addDays(row * kDays + column);
}

void CalendarView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (previous_->x() != width() - 2 * metric::s24) updateTitle();  // after a resize

    // S M T W T F S, faint.
    const QLocale locale;
    const int left = (width() - kDays * kCell) / 2;
    const QDate start = firstShown();
    p.setFont(uikit::font(FontRole::SectionLabel));
    p.setPen(uikit::color(Token::TextSecondary));
    for (int i = 0; i < kDays; ++i) {
        const QString letter = locale.dayName(start.addDays(i).dayOfWeek(), QLocale::NarrowFormat);
        p.drawText(QRect(left + i * kCell, kHeader, kCell, kWeekdays), Qt::AlignCenter, letter);
    }

    // The days: the picked one in an accent circle, today in the accent, others' months faint.
    const QDate today = QDate::currentDate();
    p.setFont(uikit::font(FontRole::Ui));
    for (int i = 0; i < kDays * kWeeks; ++i) {
        const QDate day = start.addDays(i);
        const QRect cell = dayRect(day);
        const QRectF dot = QRectF(cell).adjusted(metric::s4 / 2.0, metric::s4 / 2.0, -metric::s4 / 2.0, -metric::s4 / 2.0);
        const bool picked = day == selected_;
        if (picked) {
            p.setPen(Qt::NoPen);
            p.setBrush(uikit::color(Token::Accent));
            p.drawEllipse(dot);
        } else if (day == hovered_) {
            p.setPen(Qt::NoPen);
            p.setBrush(uikit::color(Token::HoverTint));
            p.drawEllipse(dot);
        }
        const Token ink = picked                         ? Token::OnAccent
                          : day == today                 ? Token::Accent
                          : day.month() != month_.month() ? Token::TextTertiary
                                                          : Token::TextPrimary;
        QFont font = uikit::font(day == today ? FontRole::UiMedium : FontRole::Ui);
        p.setFont(font);
        p.setPen(uikit::color(ink));
        p.drawText(cell, Qt::AlignCenter, QString::number(day.day()));
    }
    if (hasFocus()) {
        // The keyboard's place: a ring on the picked day.
        QColor ring = uikit::color(Token::Accent);
        ring.setAlphaF(metric::focusRingOpacity);
        p.setPen(QPen(ring, metric::focusRingWidth));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QRectF(dayRect(selected_)).adjusted(0.5, 0.5, -0.5, -0.5));
    }
}

void CalendarView::mousePressEvent(QMouseEvent* event) {
    const QDate day = dayAt(event->position().toPoint());
    if (day.isValid()) setSelectedDate(day);
    setFocus();
}

void CalendarView::mouseDoubleClickEvent(QMouseEvent* event) {
    const QDate day = dayAt(event->position().toPoint());
    if (day.isValid()) emit activated(day);
}

void CalendarView::mouseMoveEvent(QMouseEvent* event) {
    const QDate day = dayAt(event->position().toPoint());
    if (day == hovered_) return;
    hovered_ = day;
    update();
}

void CalendarView::leaveEvent(QEvent*) {
    hovered_ = {};
    update();
}

void CalendarView::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Left: setSelectedDate(selected_.addDays(-1)); return;
    case Qt::Key_Right: setSelectedDate(selected_.addDays(1)); return;
    case Qt::Key_Up: setSelectedDate(selected_.addDays(-kDays)); return;
    case Qt::Key_Down: setSelectedDate(selected_.addDays(kDays)); return;
    case Qt::Key_PageUp: setSelectedDate(selected_.addMonths(-1)); return;
    case Qt::Key_PageDown: setSelectedDate(selected_.addMonths(1)); return;
    case Qt::Key_Return:
    case Qt::Key_Enter: emit activated(selected_); return;
    default: QWidget::keyPressEvent(event);
    }
}
