#pragma once

#include <QHash>
#include <QPointer>

#include "Session.h"
#include "uikit/SlidePanel.h"

#include <functional>

class QCheckBox;
class QLabel;
class QPushButton;
class QSortFilterProxyModel;
class QTableView;
class ResultModel;

// The process list: what's running on the server now, from pg_stat_activity,
// on a connection of its own so it opens while the workspace is busy. Kill cancels
// the selected queries (pg_cancel_backend) and leaves their sessions connected;
// Terminate Session ends a session too.
class ProcessList : public uikit::SlidePanel {
    Q_OBJECT
public:
    ProcessList(rowan::Session::DriverFactory factory, uikit::FramelessWindow* host);

    // select: a server process to pick once the list is in, like the editor's own query.
    void present(const rowan::ConnectParams& params, int select = 0);
    void refresh();

    // Safe Mode's say before a kill goes; the statements, then go ahead.
    using Guard = std::function<void(const QStringList& statements, std::function<void()> proceed)>;
    void setGuard(Guard guard) { guard_ = std::move(guard); }
    // destructive: the index of the button that destroys something, or -1.
    using Confirm = std::function<void(const QString& title, const QString& text, const QStringList& buttons,
                                       std::function<void(int choice)>, int destructive)>;
    void setConfirm(Confirm confirm) { confirm_ = std::move(confirm); }

    QTableView* table() const { return table_; }
    QPushButton* killButton() const { return kill_; }
    QPushButton* terminateButton() const { return terminate_; }
    // The header shown for one of pg_stat_activity's columns.
    static QString columnTitle(const QString& column);
    QLabel* noticeLabel() const { return notice_; }
    QLabel* errorLabel() const { return error_; }
    QList<int> selectedPids() const;
    int rowCount() const;
    bool isLoading() const { return loading_; }
    void kill(bool terminate);

    // The query the server runs to list them.
    QString listSql() const;
    QCheckBox* showIdleBox() const { return showIdle_; }
    QLabel* emptyLabel() const { return empty_; }

signals:
    void quickLookRequested(const QString& column, const QString& value, const QRect& near);
    void killed(const QList<int>& pids);  // after the server answered

private:
    void showMenu(const QPoint& pos);
    void updateButtons();
    void showError(const QString& error);
    void ensureSession();
    void showKillResult(bool terminate);
    bool eventFilter(QObject* watched, QEvent* event) override;

    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    QPointer<rowan::Session> session_;
    Guard guard_;
    Confirm confirm_;
    QLabel* title_;
    QLabel* count_;
    QLabel* error_;
    QLabel* empty_;
    QCheckBox* showIdle_;
    QTableView* table_;
    ResultModel* model_;
public:
    // Export…: the list as it shows now, to CSV or JSON by the file's name.
    bool exportTo(const QString& path, QString* error = nullptr) const;
    static std::function<QString(const QString& suggested)>& exportChooser();
private:
    QSortFilterProxyModel* sorted_;
    QPushButton* refresh_;
    QPushButton* kill_;
    QPushButton* terminate_;
    int select_ = 0;
    int runs_ = 0;
    int listRun_ = -1;
    bool loading_ = false;
    QLabel* notice_;  // what a kill stopped
    QHash<int, QList<int>> killRuns_;  // run → the processes it signals, in statement order
    QHash<int, bool> killTerminates_;
    QList<int> killDone_;
    QList<int> killFailed_;
    QString killErrorText_;   // the server's first refusal in the last kill
    bool keepError_ = false;  // a kill's error, kept through the refresh after it
};
