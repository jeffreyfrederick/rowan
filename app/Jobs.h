#pragma once

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QWidget>

#include <functional>

// The long jobs Rowan runs for you, listed under Notifications:
// imports, exports, backups and restores. Each tool reports into one Job while it
// runs; the list lives as long as Rowan does.
class Job : public QObject {
    Q_OBJECT
public:
    // Notice: what the server said while a query ran (RAISE NOTICE), finished at once.
    enum class Kind { Import, Export, Backup, Restore, Notice };
    enum class State { Running, Done, Failed, Stopped };

    Job(Kind kind, const QString& title, const QString& where, QWidget* owner, QObject* parent = nullptr);

    Kind kind() const { return kind_; }
    QString title() const { return title_; }
    QString where() const { return where_; }  // the connection and database
    State state() const { return state_; }
    bool isRunning() const { return state_ == State::Running; }
    // 0..1, or below 0 when it can't be told (a backup: pg_dump doesn't say).
    double progress() const { return progress_; }
    QString detail() const { return detail_; }   // "12,345 rows…", or the result
    QString folder() const { return folder_; }   // Show in Folder
    QWidget* owner() const { return owner_; }    // the window it runs in
    QDateTime started() const { return started_; }
    QDateTime endedAt() const { return ended_; }
    bool seen() const { return seen_; }
    bool inBackground() const { return background_; }

    void setProgress(double fraction, const QString& detail);
    void finish(State state, const QString& message, const QString& folder = {});
    // What Stop does, and Open on a finished import.
    void setStopper(std::function<void()> stop) { stopper_ = std::move(stop); }
    void setOpener(std::function<void()> open) { opener_ = std::move(open); }
    bool canOpen() const { return bool(opener_) && state_ == State::Done; }
    void stop();
    void open();
    void setBackground(bool on);
    void markSeen();

signals:
    void changed();
    void ended(Job* job);

private:
    Kind kind_;
    QString title_;
    QString where_;
    QPointer<QWidget> owner_;
    State state_ = State::Running;
    double progress_ = -1;
    QString detail_;
    QString folder_;
    QDateTime started_;
    QDateTime ended_;
    bool seen_ = false;
    bool background_ = false;
    std::function<void()> stopper_;
    std::function<void()> opener_;
};

class JobCenter : public QObject {
    Q_OBJECT
public:
    static JobCenter& instance();

    Job* start(Job::Kind kind, const QString& title, const QString& where, QWidget* owner);
    QList<Job*> jobs() const { return jobs_; }  // newest first
    int running() const;
    int running(const QWidget* owner) const;  // the jobs a window would cut off by closing
    int unseen() const;                        // finished, not looked at yet
    void markSeen();
    void clearFinished();
    // How a finished job says so with Rowan in the background: a tray note and a
    // taskbar flash. Tests put their own in.
    static std::function<void(QWidget* window, const QString& title, const QString& text)>& notifier();

signals:
    void changed();
    void ended(Job* job);

private:
    QList<Job*> jobs_;
};
