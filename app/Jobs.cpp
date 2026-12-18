#include "Jobs.h"

#include <QApplication>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>

namespace {

constexpr int kNotifyHideMs = 10000;

QString endedTitle(const Job* job) {
    switch (job->state()) {
    case Job::State::Done:
        switch (job->kind()) {
        case Job::Kind::Import: return QObject::tr("Import finished");
        case Job::Kind::Export: return QObject::tr("Export finished");
        case Job::Kind::Backup: return QObject::tr("Backup finished");
        case Job::Kind::Restore: return QObject::tr("Restore finished");
        case Job::Kind::Notice: return QObject::tr("Server notice");
        }
        break;
    case Job::State::Failed:
        switch (job->kind()) {
        case Job::Kind::Import: return QObject::tr("Import failed");
        case Job::Kind::Export: return QObject::tr("Export failed");
        case Job::Kind::Notice: return QObject::tr("Server notice");
        case Job::Kind::Backup: return QObject::tr("Backup failed");
        case Job::Kind::Restore: return QObject::tr("Restore failed");
        }
        break;
    default: break;
    }
    return {};
}

}  // namespace

Job::Job(Kind kind, const QString& title, const QString& where, QWidget* owner, QObject* parent)
    : QObject(parent), kind_(kind), title_(title), where_(where), owner_(owner), started_(QDateTime::currentDateTime()) {}

void Job::setProgress(double fraction, const QString& detail) {
    if (state_ != State::Running) return;
    progress_ = fraction;
    detail_ = detail;
    emit changed();
}

void Job::finish(State state, const QString& message, const QString& folder) {
    if (state_ != State::Running) return;
    state_ = state;
    detail_ = message;
    folder_ = folder;
    ended_ = QDateTime::currentDateTime();
    progress_ = state == State::Done ? 1.0 : progress_;
    stopper_ = nullptr;
    emit changed();
    emit ended(this);
}

void Job::stop() {
    if (state_ == State::Running && stopper_) stopper_();
}

void Job::open() {
    if (canOpen()) opener_();
}

void Job::setBackground(bool on) {
    if (background_ == on) return;
    background_ = on;
    emit changed();
}

void Job::markSeen() { seen_ = true; }

JobCenter& JobCenter::instance() {
    static JobCenter* center = new JobCenter;  // lives as long as the app
    return *center;
}

Job* JobCenter::start(Job::Kind kind, const QString& title, const QString& where, QWidget* owner) {
    auto* job = new Job(kind, title, where, owner, this);
    jobs_.prepend(job);
    connect(job, &Job::changed, this, &JobCenter::changed);
    connect(job, &Job::ended, this, [this](Job* j) {
        // Rowan in the background, or the job sent there: say it's done.
        const QString title = endedTitle(j);
        if (!title.isEmpty() && (QApplication::applicationState() != Qt::ApplicationActive || j->inBackground()))
            notifier()(j->owner(), title, j->title() + QStringLiteral(" · ") + j->detail());
        emit ended(j);
    });
    emit changed();
    return job;
}

int JobCenter::running() const {
    return int(std::count_if(jobs_.begin(), jobs_.end(), [](const Job* j) { return j->isRunning(); }));
}

int JobCenter::running(const QWidget* owner) const {
    return int(std::count_if(jobs_.begin(), jobs_.end(), [owner](const Job* j) { return j->isRunning() && j->owner() == owner; }));
}

int JobCenter::unseen() const {
    return int(std::count_if(jobs_.begin(), jobs_.end(), [](const Job* j) { return !j->isRunning() && !j->seen(); }));
}

void JobCenter::markSeen() {
    for (Job* j : std::as_const(jobs_))
        if (!j->isRunning()) j->markSeen();
    emit changed();
}

void JobCenter::clearFinished() {
    for (int i = int(jobs_.size()) - 1; i >= 0; --i)
        if (!jobs_[i]->isRunning()) jobs_.takeAt(i)->deleteLater();
    emit changed();
}

std::function<void(QWidget*, const QString&, const QString&)>& JobCenter::notifier() {
    static std::function<void(QWidget*, const QString&, const QString&)> notify = [](QWidget* window, const QString& title, const QString& text) {
        // Only with Rowan behind another app: in front, the bell and the pill say it.
        if (QApplication::applicationState() == Qt::ApplicationActive) return;
        if (window) QApplication::alert(window);
        if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
        static QSystemTrayIcon* tray = nullptr;
        if (!tray) tray = new QSystemTrayIcon(qApp->windowIcon(), qApp);
        tray->show();
        tray->showMessage(title, text, QSystemTrayIcon::Information);
        QTimer::singleShot(kNotifyHideMs, tray, [] { tray->hide(); });
    };
    return notify;
}
