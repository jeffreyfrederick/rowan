#pragma once

#include <QHash>
#include <QPointer>
#include <QWidget>

#include "uikit/IconButton.h"

class Job;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace uikit {
class EdgeFade;
class EmptyState;
class FramelessWindow;
}

// The toolbar's bell: a badge with how many jobs are running or finished unseen.
class NotificationsButton : public uikit::IconButton {
    Q_OBJECT
public:
    explicit NotificationsButton(QWidget* parent = nullptr);
    int badge() const;

protected:
    void paintEvent(QPaintEvent* event) override;
};

// One job in the list: what it is, where, how far, and what can be done with it.
class JobRow : public QWidget {
    Q_OBJECT
public:
    JobRow(Job* job, QWidget* parent = nullptr);
    void refresh();
    Job* job() const { return job_; }
    QPushButton* stopButton() const { return stop_; }
    QPushButton* folderButton() const { return folder_; }
    QPushButton* openButton() const { return open_; }
    QLabel* detail() const { return detail_; }

private:
    QPointer<Job> job_;
    QLabel* icon_;
    QLabel* title_;
    QLabel* where_;
    QLabel* detail_;
    QProgressBar* progress_;
    QPushButton* stop_;
    QPushButton* folder_;
    QPushButton* open_;
};

// Notifications, as a popover under the bell: every job, newest first,
// running ones with progress and Stop, finished ones with their result.
class NotificationsPopover : public QWidget {
    Q_OBJECT
public:
    explicit NotificationsPopover(uikit::FramelessWindow* host);

    void present(const QRect& anchor);  // in the host's coordinates
    void close();
    bool isOpen() const { return open_; }
    JobRow* rowFor(const Job* job) const;
    QList<JobRow*> rows() const;
    QPushButton* clearButton() const { return clear_; }
    QScrollArea* scrollArea() const { return scroll_; }
    uikit::EdgeFade* fade() const { return fade_; }
    QRect cardGeometry() const { return cardRect(); }
    // Show in Folder; tests put their own in.
    static std::function<void(const QString& folder)>& revealer();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QRect cardRect() const;
    void place();
    void rebuild();

    uikit::FramelessWindow* host_;
    QWidget* card_;
    QScrollArea* scroll_;
    QWidget* list_;
    QVBoxLayout* listLayout_;
    uikit::EmptyState* empty_;
    uikit::EdgeFade* fade_;
    QVBoxLayout* cardLayout_;
    QPushButton* clear_;
    QHash<const Job*, JobRow*> rows_;
    QRect anchor_;
    bool open_ = false;
};
