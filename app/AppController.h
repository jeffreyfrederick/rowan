#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QRect>

#include <functional>
#include <optional>

#include "Session.h"

class MainWindow;
class QWidget;
class WelcomeWindow;

// Where connections go: the welcome window picks one; it opens as a workspace in
// the window that asked (Ctrl+Shift+K), or in a window of its own (Ctrl+N, first
// launch, Move to New Window). With every window closed, the welcome window is back.
class AppController : public QObject {
    Q_OBJECT
public:
    explicit AppController(rowan::Session::DriverFactory factory, QObject* parent = nullptr);
    ~AppController() override;

    WelcomeWindow* welcome() const { return welcome_; }
    QList<MainWindow*> windows() const;
    // Reopens last time's workspaces when the setting says so; otherwise the welcome window.
    // A connection URL from the command line opens instead.
    void start(const QString& url = {});
    // Opens a postgresql:// URL, with the saved connection it matches (and its
    // passwords) or as a one-off; then its table, if it names one. False when
    // the URL doesn't parse; the welcome window says why.
    bool openUrl(const QString& url);
    // A later launch's command line, handed over by it: its URL or .sql files open here,
    // and with neither the window in front (or the welcome window) comes forward.
    void activate(const QStringList& args);

    // Finds a saved connection, with its password, by profile id (or name).
    using Resolver = std::function<void(const QString& profileId, const QString& name,
                                        std::function<void(std::optional<rowan::ConnectParams>)> found)>;
    void setResolver(Resolver resolver) { resolver_ = std::move(resolver); }
    static bool reopensWorkspaces();
    static void setReopensWorkspaces(bool on);
    void saveSession(const QList<MainWindow*>& windows);
    // Opens what saveSession saved; done(false) when there was nothing to open.
    // Until it's done, nothing is saved over it, so a crash part way through
    // still reopens everything next time.
    void restoreSession(std::function<void(bool)> done);
    bool isRestoring() const { return restoring_; }

    // Opens params as a workspace in into, or in a new window when into is null.
    MainWindow* open(const rowan::ConnectParams& params, MainWindow* into = nullptr);
    // The welcome window, picking for into (null: a new window).
    void chooseConnection(MainWindow* into);
    // Ctrl+Q: every window asks its questions in turn; all yes and the app quits.
    void quit();
    bool isQuitting() const { return quitting_; }
    // What quitting ends with; tests put their own in so the run goes on.
    static std::function<void()>& quitter();

    // A notice for the user, in the window in front (the welcome window when it's showing).
    void notify(const QString& title, const QString& text);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void flushNotices();
    void askWindows();
    void closeOthers(QList<QPointer<QWidget>> others, std::function<void(bool)> done);
    void otherAnswered(int turn, bool closed);
    // The viewer or backup window quit is waiting on, and what it does with the answer.
    // A late answer from an earlier one carries an older turn and is dropped.
    QPointer<QWidget> otherAsking_;
    int otherTurn_ = 0;
    std::function<void(bool)> otherDone_;
    QList<QMetaObject::Connection> otherWatch_;
    QList<std::pair<QString, QString>> pendingNotices_;  // title and text, until a window shows
    void moveSavedQueries();
    MainWindow* newWindow(const rowan::ConnectParams& params);

    rowan::Session::DriverFactory factory_;
    WelcomeWindow* welcome_;
    QList<QPointer<MainWindow>> windows_;
    QPointer<MainWindow> target_;
    Resolver resolver_;
    void scheduleSave();
    class QTimer* saveTimer_ = nullptr;
    QByteArray nextGeometry_;  // for the window restoreSession opens next
    QRect nextRect_;           // and its own rect
    bool asking_ = false;    // quit's questions are up
    bool quitting_ = false;  // every window said yes
    bool restoring_ = false;  // restoreSession is still opening what was saved
};
