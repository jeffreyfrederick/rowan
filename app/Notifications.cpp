#include "Notifications.h"

#include <QDesktopServices>
#include <QScrollBar>
#include <QDir>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

#include "Jobs.h"
#include "uikit/EdgeFade.h"
#include "uikit/EmptyState.h"
#include "uikit/FramelessWindow.h"
#include "uikit/Icons.h"
#include "uikit/Motion.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kCardWidth = 440;
constexpr int kBadgeSize = 14;
constexpr int kBadgeRight = 1;  // the badge sits on the bell's top-right corner,
constexpr int kBadgeTop = 2;    // just inside the button
constexpr int kProgressSteps = 1000;
constexpr qreal kBadgeFont = 0.75;  // of the status font, so a count fits the dot

QString kindIcon(Job::Kind kind) {
    switch (kind) {
    case Job::Kind::Import: return QStringLiteral("file-plus");
    case Job::Kind::Export: return QStringLiteral("download");
    case Job::Kind::Backup: return QStringLiteral("database-backup");
    case Job::Kind::Restore: return QStringLiteral("archive-restore");
    case Job::Kind::Notice: return QStringLiteral("info");
    }
    return QStringLiteral("bell");
}

}  // namespace

// --- The bell ----------------------------------------------------------------

NotificationsButton::NotificationsButton(QWidget* parent) : uikit::IconButton(QStringLiteral("bell"), tr("Notifications"), parent) {
    setObjectName(QStringLiteral("NotificationsButton"));
    setProperty("noShortcut", true);  // no default key
    connect(&JobCenter::instance(), &JobCenter::changed, this, [this] { update(); });
}

int NotificationsButton::badge() const { return JobCenter::instance().running() + JobCenter::instance().unseen(); }

void NotificationsButton::paintEvent(QPaintEvent* event) {
    uikit::IconButton::paintEvent(event);
    const int count = badge();
    if (count == 0) return;
    // A failure not yet looked at shows red; otherwise the accent.
    const QList<Job*> jobs = JobCenter::instance().jobs();
    const bool failed = std::any_of(jobs.begin(), jobs.end(), [](const Job* j) { return j->state() == Job::State::Failed && !j->seen(); });
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF dot(width() - kBadgeSize - kBadgeRight, kBadgeTop, kBadgeSize, kBadgeSize);
    p.setPen(Qt::NoPen);
    p.setBrush(uikit::color(failed ? Token::Danger : Token::Accent));
    p.drawEllipse(dot);
    QFont f = uikit::font(FontRole::Status);
    f.setPointSizeF(f.pointSizeF() * kBadgeFont);
    f.setBold(true);
    p.setFont(f);
    p.setPen(uikit::color(Token::OnAccent));
    p.drawText(dot, Qt::AlignCenter, count > 9 ? QStringLiteral("9+") : QString::number(count));
}

// --- A row -------------------------------------------------------------------

JobRow::JobRow(Job* job, QWidget* parent) : QWidget(parent), job_(job) {
    setObjectName(QStringLiteral("JobRow"));
    icon_ = new QLabel(this);
    icon_->setFixedSize(metric::icon, metric::icon);
    title_ = new QLabel(this);
    title_->setFont(uikit::font(FontRole::UiMedium));
    title_->setWordWrap(true);
    where_ = new QLabel(this);
    where_->setProperty("role", "secondary");
    where_->setFont(uikit::font(FontRole::Status));
    detail_ = new QLabel(this);
    detail_->setWordWrap(true);
    detail_->setFont(uikit::font(FontRole::Status));
    detail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    progress_ = new QProgressBar(this);
    progress_->setTextVisible(false);
    progress_->setRange(0, kProgressSteps);
    stop_ = new QPushButton(tr("Stop"), this);
    stop_->setObjectName(QStringLiteral("JobStop"));
    folder_ = new QPushButton(tr("Open Folder"), this);
    folder_->setObjectName(QStringLiteral("JobFolder"));
    open_ = new QPushButton(tr("Open"), this);
    open_->setObjectName(QStringLiteral("JobOpen"));
    // Long titles and errors wrap within the card instead of widening it.
    for (QLabel* label : {title_, where_, detail_}) label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    progress_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto* text = new QVBoxLayout;
    text->setSpacing(metric::hairline * 2);  // closer than the grid: title, place and detail read as one block
    text->addWidget(title_);
    text->addWidget(where_);
    text->addWidget(progress_);
    text->addWidget(detail_);
    auto* buttons = new QVBoxLayout;
    buttons->setSpacing(metric::s4);
    buttons->addWidget(stop_);
    buttons->addWidget(folder_);
    buttons->addWidget(open_);
    buttons->addStretch();
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s8);
    layout->setSpacing(metric::s12);
    layout->addWidget(icon_, 0, Qt::AlignTop);
    layout->addLayout(text, 1);
    layout->addLayout(buttons);
    connect(stop_, &QPushButton::clicked, this, [this] {
        if (job_) job_->stop();
    });
    connect(folder_, &QPushButton::clicked, this, [this] {
        if (job_ && !job_->folder().isEmpty()) NotificationsPopover::revealer()(job_->folder());
    });
    connect(open_, &QPushButton::clicked, this, [this] {
        if (job_) job_->open();
    });
    refresh();
}

void JobRow::refresh() {
    if (!job_) return;
    const Job::State state = job_->state();
    QString icon = kindIcon(job_->kind());
    Token tone = Token::TextSecondary;
    if (state == Job::State::Done) {
        icon = QStringLiteral("circle-check");
        tone = Token::SuccessText;  // the glyph reads like text, so it gets the text colour
    } else if (state == Job::State::Failed) {
        icon = QStringLiteral("circle-x");
        tone = Token::Danger;
    } else if (state == Job::State::Stopped) {
        icon = QStringLiteral("circle-stop");
    }
    icon_->setPixmap(uikit::icons::pixmap(icon, metric::icon, uikit::color(tone), devicePixelRatioF()));
    title_->setText(job_->title());
    QString where = job_->where();
    const QDateTime when = job_->isRunning() ? job_->started() : job_->endedAt();
    where += (where.isEmpty() ? QString() : QStringLiteral(" · ")) + QLocale().toString(when.time(), QLocale::ShortFormat);
    where_->setText(where);
    detail_->setText(job_->detail());
    detail_->setProperty("role", state == Job::State::Failed ? "danger" : "secondary");
    detail_->style()->unpolish(detail_);
    detail_->style()->polish(detail_);
    detail_->setVisible(!job_->detail().isEmpty());
    progress_->setVisible(job_->isRunning());
    // Unknown progress (a backup) is a moving bar.
    if (job_->progress() < 0) progress_->setRange(0, 0);
    else {
        progress_->setRange(0, kProgressSteps);
        progress_->setValue(int(job_->progress() * kProgressSteps));
    }
    stop_->setVisible(job_->isRunning());
    folder_->setVisible(state == Job::State::Done && !job_->folder().isEmpty());
    open_->setVisible(job_->canOpen());
}

// --- The popover ---------------------------------------------------------------

std::function<void(const QString&)>& NotificationsPopover::revealer() {
    static std::function<void(const QString&)> reveal = [](const QString& folder) {
#ifdef Q_OS_WIN
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QDir::toNativeSeparators(folder)});
#else
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
#endif
    };
    return reveal;
}

NotificationsPopover::NotificationsPopover(uikit::FramelessWindow* host) : QWidget(host), host_(host) {
    setObjectName(QStringLiteral("NotificationsPopover"));
    hide();
    host->installEventFilter(this);
    card_ = new QWidget(this);
    auto* title = new QLabel(tr("Notifications"), card_);
    title->setFont(uikit::font(FontRole::Title));
    clear_ = new QPushButton(tr("Clear"), card_);
    clear_->setObjectName(QStringLiteral("NotificationsClear"));
    clear_->setToolTip(tr("Remove the finished jobs from the list"));
    auto* head = new QHBoxLayout;
    head->addWidget(title, 1);
    head->addWidget(clear_);
    list_ = new QWidget(card_);
    list_->setAttribute(Qt::WA_TranslucentBackground);
    listLayout_ = new QVBoxLayout(list_);
    listLayout_->setContentsMargins(0, 0, 0, 0);
    listLayout_->setSpacing(0);
    listLayout_->addStretch();
    scroll_ = new QScrollArea(card_);
    scroll_->setObjectName(QStringLiteral("NotificationsList"));
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setWidget(list_);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->viewport()->setAutoFillBackground(false);
    scroll_->setAttribute(Qt::WA_TranslucentBackground);
    // More jobs than fit: the list scrolls, and fades at an edge with more past it.
    fade_ = uikit::EdgeFade::install(scroll_, Token::BgElevated, Qt::Vertical);
    empty_ = new uikit::EmptyState(QStringLiteral("bell"), tr("Imports, exports, backups and restores show here while they run"), card_);
    auto* layout = cardLayout_ = new QVBoxLayout(card_);
    layout->setContentsMargins(metric::s16, metric::s12, metric::s8, metric::s12);
    layout->setSpacing(metric::s8);
    layout->addLayout(head);
    layout->addWidget(scroll_, 1);
    layout->addWidget(empty_, 1);
    connect(clear_, &QPushButton::clicked, this, [] { JobCenter::instance().clearFinished(); });
    connect(&JobCenter::instance(), &JobCenter::changed, this, &NotificationsPopover::rebuild);
}

// Rows kept as they are, so a button isn't pulled from under the pointer; new
// ones added, cleared ones gone, all in the center's order.
void NotificationsPopover::rebuild() {
    const QList<Job*> jobs = JobCenter::instance().jobs();
    for (auto it = rows_.begin(); it != rows_.end();) {
        if (!jobs.contains(const_cast<Job*>(it.key()))) {
            it.value()->deleteLater();
            it = rows_.erase(it);
        } else {
            ++it;
        }
    }
    for (int i = 0; i < jobs.size(); ++i) {
        JobRow*& row = rows_[jobs[i]];
        if (!row) row = new JobRow(jobs[i], list_);
        listLayout_->removeWidget(row);
        listLayout_->insertWidget(i, row);
        row->refresh();
    }
    scroll_->setVisible(!jobs.isEmpty());
    empty_->setVisible(jobs.isEmpty());
    clear_->setEnabled(std::any_of(jobs.begin(), jobs.end(), [](const Job* j) { return !j->isRunning(); }));
    if (open_) place();  // the card grows and shrinks with its jobs
    // Looking at them while open counts as seeing them.
    if (open_ && JobCenter::instance().unseen() > 0) JobCenter::instance().markSeen();
}

JobRow* NotificationsPopover::rowFor(const Job* job) const { return rows_.value(job); }

QList<JobRow*> NotificationsPopover::rows() const {
    QList<JobRow*> out;
    for (Job* job : JobCenter::instance().jobs())
        if (JobRow* row = rows_.value(job)) out.append(row);
    return out;
}

void NotificationsPopover::present(const QRect& anchor) {
    anchor_ = anchor;
    open_ = true;
    rebuild();
    place();
    show();
    raise();
    uikit::popIn(this);
    setFocus();
    JobCenter::instance().markSeen();
}

void NotificationsPopover::close() {
    if (!open_) return;
    open_ = false;
    uikit::popOut(this);
    if (QWidget* parent = parentWidget()) parent->setFocus();
}

// Under the bell, its right edge on the bell's, kept inside the window; as tall as
// its jobs need, down to the window's bottom, past which the list scrolls.
QRect NotificationsPopover::cardRect() const {
    const QMargins m = cardLayout_->contentsMargins();
    const int cardWidth = qMin(kCardWidth, width() - 2 * metric::s12);
    // The list measured at the width it gets, so wrapped titles and errors count.
    const int listWidth = cardWidth - m.left() - m.right();
    const int head = clear_->sizeHint().height() + cardLayout_->spacing();
    const int body = JobCenter::instance().jobs().isEmpty()     ? empty_->sizeHint().height()
                     : listLayout_->hasHeightForWidth() ? listLayout_->heightForWidth(listWidth)
                                                        : list_->sizeHint().height();
    const int wanted = m.top() + head + body + m.bottom();
    QPoint at(anchor_.right() - cardWidth, anchor_.bottom() - host_->titleBarBottom() + metric::s4);
    at.setX(qBound(metric::s12, at.x(), width() - cardWidth - metric::s12));
    at.setY(qMax(metric::s4, at.y()));
    // As much of the window below the bell as the jobs need; the list scrolls past that.
    const int room = height() - at.y() - metric::s12;
    const QSize size(cardWidth, qMin(wanted, room));
    return {at, size};
}

void NotificationsPopover::place() {
    setGeometry(host_->rect().adjusted(0, host_->titleBarBottom(), 0, 0));
    card_->setGeometry(cardRect());
}

void NotificationsPopover::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(cardRect()).adjusted(0.5, 0.5, -0.5, -0.5);
    uikit::paintSoftShadow(&p, body, metric::radiusPopover);
    p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
    p.setBrush(uikit::color(Token::BgElevated));
    p.drawRoundedRect(body, metric::radiusPopover, metric::radiusPopover);
}

void NotificationsPopover::mousePressEvent(QMouseEvent* event) {
    if (!cardRect().contains(event->position().toPoint())) close();
}

void NotificationsPopover::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool NotificationsPopover::eventFilter(QObject* watched, QEvent* event) {
    if (watched == host_ && event->type() == QEvent::Resize && open_) place();
    return QWidget::eventFilter(watched, event);
}
