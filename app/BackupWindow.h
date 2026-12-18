#pragma once

#include <QPointer>

#include <functional>

#include "Jobs.h"
#include "Session.h"
#include "tools/Backup.h"
#include "uikit/FramelessWindow.h"

class ConfirmSheet;
class PromptSheet;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

// The Backup and Restore windows: a connection on the left, then its
// database, the tool's version and options, and Start. pg_dump and pg_restore run
// as their own processes, their output shown as it comes; the app never waits.
class BackupWindow : public uikit::FramelessWindow {
    Q_OBJECT
public:
    enum class Mode { Backup, Restore };

    // The window for that mode, raised, or a new one; profileId and database pick
    // where it starts, as a workspace's File menu does.
    static BackupWindow* open(Mode mode, rowan::Session::DriverFactory factory, const QString& profileId = {},
                              const QString& database = {});
    // Where a backup goes, or the archive a restore reads; tests put their own in.
    static std::function<QString(Mode mode, const QString& suggested)>& fileChooser();
    // Tests find the tools once, then hand them to every window.
    static void setTools(const QList<rowan::backup::DumpTool>& tools);

    Mode mode() const { return mode_; }
    void selectConnection(const QString& profileId, const QString& database = {});
    void start();
    void cancel();
    // The window goes, the run carries on, and Notifications follows it.
    void runInBackground();
    Job* job() const { return job_; }
    QPushButton* backgroundButton() const { return background_; }
    bool isRunning() const;
    // The command Start would run, for the file given; empty when it can't yet.
    rowan::backup::Job job(const QString& file) const;
    QString status() const;

    QListWidget* connections() const { return connections_; }
    QListWidget* databases() const { return databases_; }
    QComboBox* version() const { return version_; }
    QLineEdit* options() const { return options_; }
    QLineEdit* fileName() const { return name_; }
    QCheckBox* gzip() const { return gzip_; }
    QPlainTextEdit* log() const { return log_; }
    QPushButton* startButton() const { return start_; }
    ConfirmSheet* confirm() const { return confirm_; }
    PromptSheet* prompt() const { return prompt_; }

signals:
    void ready();  // a connection's databases and tools are in
    void finished(bool ok, const QString& file);
    // Asked to stop a run and close, the user kept it open.
    void closeCancelled();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    BackupWindow(Mode mode, rowan::Session::DriverFactory factory);
    void fillConnections();
    void connectionPicked();
    void fillVersions();
    void updateState();
    void showAddOption();
    void showCustomize();
    void remember();
    void guarded(std::function<void()> proceed);
    void run(const QString& file);
    void begin(const rowan::backup::Job& job, const QString& file);
    void ended(bool ok, const QString& error);
    void newDatabase();
    void setStatus(const QString& text, bool error = false);
    QString settingsKey(const QString& name) const;

    Mode mode_;
    rowan::Session::DriverFactory factory_;
    QList<rowan::ConnectionProfile> profiles_;
    rowan::ConnectionProfile profile_;
    rowan::ConnectParams params_;
    QPointer<rowan::Session> session_;
    int serverMajor_ = 0;
    bool toolsKnown_ = false;
    QList<rowan::backup::DumpTool> tools_;
    QString wantedDatabase_;
    QString file_;
    bool closeAfter_ = false;
    bool reasonShown_ = false;  // the status says why Start is off
    rowan::backup::Run* run_;

    QListWidget* connections_;
    QLabel* title_;
    QListWidget* databases_;
    QPushButton* newDatabase_ = nullptr;
    QComboBox* version_;
    QLineEdit* options_;
    QLineEdit* name_ = nullptr;
    QCheckBox* gzip_ = nullptr;
    QPlainTextEdit* log_;
    QLabel* status_;
    QPushButton* cancel_;
    QPushButton* background_;
    QPushButton* start_;
    QPointer<Job> job_;
    ConfirmSheet* confirm_;
    PromptSheet* prompt_;
};
