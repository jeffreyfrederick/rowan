#include "AppController.h"

#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTimer>
#include <memory>
#include <utility>

#include "ConnectionUrl.h"
#include "LocalStore.h"
#include "QueryLibrary.h"
#include "ProfileStore.h"

#include "BackupWindow.h"
#include "MainWindow.h"
#include "QueryView.h"
#include "QuerySheets.h"
#include "SqlViewer.h"
#include "WelcomeWindow.h"

namespace {

constexpr int kSaveDelayMs = 1000;  // after the last change, so a drag or a burst of tabs saves once
constexpr int kCascade = 28;  // a new window sits a little down and right of the one before
const QString kSessionKey = QStringLiteral("session/windows");
const QString kReopenKey = QStringLiteral("session/reopen");

}  // namespace

AppController::AppController(rowan::Session::DriverFactory factory, QObject* parent)
    : QObject(parent), factory_(std::move(factory)), welcome_(new WelcomeWindow(factory_)) {
    connect(welcome_, &WelcomeWindow::connectRequested, this,
            [this](const rowan::ConnectParams& params) { open(params, target_); });
    connect(welcome_, &WelcomeWindow::newWindowRequested, this,
            [this](const rowan::ConnectParams& params) { open(params, nullptr); });
    // The saved connections, with their passwords from the keychain.
    resolver_ = [welcome = welcome_](const QString& id, const QString& name,
                                     std::function<void(std::optional<rowan::ConnectParams>)> found) {
        for (const rowan::ConnectionProfile& profile : rowan::ProfileStore().load()) {
            if (profile.id != id && (!id.isEmpty() || profile.name != name)) continue;
            if (profile.passwordMode == rowan::PasswordMode::Ask) welcome->show();  // its prompt shows there
            WelcomeWindow::prepare(profile, welcome, [found](std::optional<rowan::ConnectParams> params, const QString&) {
                found(params);  // a keychain miss still opens, and says why it can't connect
            });
            return;
        }
        found(std::nullopt);
    };
    connect(welcome_, &WelcomeWindow::quitRequested, this, &AppController::quit);
    // Saved from the form: workspaces open on it take the new settings.
    connect(welcome_, &WelcomeWindow::profileSaved, this, &Workspace::profileSaved);
    // Opened over a window (Ctrl+Shift+K), Esc puts it away; alone, it's the app, so it stays.
    connect(welcome_, &WelcomeWindow::dismissRequested, this, [this] {
        if (windows().isEmpty()) return;
        target_ = nullptr;
        welcome_->hide();
    });
    // Saved as it changes too, so a crash or a killed process still reopens what was open.
    saveTimer_ = new QTimer(this);
    saveTimer_->setSingleShot(true);
    saveTimer_->setInterval(kSaveDelayMs);
    connect(saveTimer_, &QTimer::timeout, this, [this] {
        if (!quitting_ && !windows().isEmpty()) saveSession(windows());
    });
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (!quitting_ && !windows().isEmpty()) saveSession(windows());
    });
    // History and tabs: a damaged file was set aside and a new one started. Said in
    // whichever window is showing, since restored workspaces keep the welcome window hidden.
    welcome_->installEventFilter(this);
    rowan::LocalStore& local = rowan::LocalStore::instance();
    connect(&local, &rowan::LocalStore::problemFound, this,
            [this](const QString& message) { notify(tr("History couldn't be read"), message); });
    if (!local.problem().isEmpty()) notify(tr("History couldn't be read"), local.problem());
}

// In the window in front: the active one, else any showing. With none showing yet,
// it waits for the first to appear.
void AppController::notify(const QString& title, const QString& text) {
    MainWindow* front = nullptr;
    if (!welcome_->isVisible()) {
        for (MainWindow* window : windows()) {
            if (!window->isVisible() || !window->current()) continue;
            if (!front || window->isActiveWindow()) front = window;
        }
    }
    if (front) {
        front->current()->confirmSheet()->ask(title, text, {tr("OK")}, [](int) {});
    } else if (welcome_->isVisible()) {
        welcome_->showError(title, text);
    } else {
        pendingNotices_.append({title, text});
    }
}

void AppController::flushNotices() {
    const QList<std::pair<QString, QString>> pending = std::exchange(pendingNotices_, {});
    for (const auto& [title, text] : pending) notify(title, text);
}

bool AppController::eventFilter(QObject* watched, QEvent* event) {
    // Closed, or a backup sent to the background: either way it's out of quit's way.
    if (watched == otherAsking_ && event->type() == QEvent::Hide && !event->spontaneous())
        QMetaObject::invokeMethod(this, [this, turn = otherTurn_] { otherAnswered(turn, true); }, Qt::QueuedConnection);
    if (watched == welcome_ && event->type() == QEvent::Show && !pendingNotices_.isEmpty())
        QTimer::singleShot(0, this, &AppController::flushNotices);
    return QObject::eventFilter(watched, event);
}

std::function<void()>& AppController::quitter() {
    static std::function<void()> quit = [] { QCoreApplication::quit(); };
    return quit;
}

// Qt's own quit stops at the first window that ignores its close, and every window
// here does, to ask first. So each window asks in turn: SQL viewers, backups and other
// windows of their own first, then the workspaces' windows. Once all say yes, the
// session is saved with every window in it, and they close for good. A Cancel
// anywhere leaves the rest as they were, ready for the next quit.
void AppController::quit() {
    if (quitting_ || asking_) return;
    asking_ = true;
    QList<QPointer<QWidget>> others;
    for (QWidget* window : QApplication::topLevelWidgets())
        if (window->isVisible() && window->windowType() == Qt::Window && window != welcome_ && !qobject_cast<MainWindow*>(window))
            others.append(window);
    closeOthers(others, [this](bool ok) {
        if (ok) askWindows();
        else asking_ = false;
    });
}

// One at a time, in front while it asks. One that asks is waited for, and its
// Cancel stops the quit.
void AppController::closeOthers(QList<QPointer<QWidget>> others, std::function<void(bool)> done) {
    while (!others.isEmpty()) {
        const QPointer<QWidget> window = others.takeFirst();
        if (!window || !window->isVisible()) continue;
        window->raise();
        window->activateWindow();
        if (window->close() || !window) continue;
        // Only these say when they're kept open; any other window that refuses stops it here.
        auto* viewer = qobject_cast<SqlViewer*>(window);
        auto* backup = qobject_cast<BackupWindow*>(window);
        if ((!viewer && !backup) || !window->isVisible()) {
            done(false);
            return;
        }
        otherAsking_ = window;
        const int turn = ++otherTurn_;
        otherDone_ = [this, others, done](bool closed) {
            if (closed) closeOthers(others, done);
            else done(false);
        };
        window->installEventFilter(this);
        const auto kept = [this, turn] { otherAnswered(turn, false); };
        if (viewer) otherWatch_.append(connect(viewer, &SqlViewer::closeCancelled, this, kept));
        if (backup) otherWatch_.append(connect(backup, &BackupWindow::closeCancelled, this, kept));
        otherWatch_.append(connect(window, &QObject::destroyed, this, [this, turn] { otherAnswered(turn, true); }));
        return;
    }
    done(true);
}

void AppController::otherAnswered(int turn, bool closed) {
    if (turn != otherTurn_ || !otherDone_) return;  // answered already
    const std::function<void(bool)> done = std::exchange(otherDone_, {});
    for (const QMetaObject::Connection& c : std::exchange(otherWatch_, {})) disconnect(c);
    if (otherAsking_) otherAsking_->removeEventFilter(this);
    otherAsking_ = nullptr;
    done(closed);
}

void AppController::askWindows() {
    const QList<MainWindow*> open = windows();
    QList<QPointer<MainWindow>> all(open.begin(), open.end());
    auto next = std::make_shared<std::function<void(int)>>();
    const std::weak_ptr<std::function<void(int)>> self = next;
    *next = [this, all, self](int at) {
        const auto next = self.lock();
        if (!next) return;
        if (at >= all.size()) {
            asking_ = false;
            quitting_ = true;
            QList<MainWindow*> windows;
            for (const QPointer<MainWindow>& window : all)
                if (window) windows.append(window);
            if (!windows.isEmpty()) saveSession(windows);
            for (MainWindow* window : std::as_const(windows)) {
                window->approveClose();
                window->close();
            }
            welcome_->hide();
            quitter()();
            return;
        }
        MainWindow* window = all[at];
        if (!window) {
            (*next)(at + 1);
            return;
        }
        window->raise();
        window->activateWindow();
        window->requestClose([this, all, at, next](bool ok) {
            if (ok) {
                (*next)(at + 1);
                return;
            }
            asking_ = false;
            for (int i = 0; i < at; ++i)  // the ones that said yes ask again next time
                if (all[i]) all[i]->cancelClose();
        });
    };
    (*next)(0);
}

void AppController::scheduleSave() {
    if (!quitting_) saveTimer_->start();
}

bool AppController::reopensWorkspaces() { return QSettings().value(kReopenKey, true).toBool(); }
void AppController::setReopensWorkspaces(bool on) { QSettings().setValue(kReopenKey, on); }

// One value, written whole, so a crash leaves the old session or the new one.
void AppController::saveSession(const QList<MainWindow*>& windows) {
    if (restoring_) return;
    QJsonArray out;
    for (const MainWindow* window : windows) out.append(window->sessionState());
    QSettings().setValue(kSessionKey, QJsonDocument(out).toJson(QJsonDocument::Compact));
}

// One workspace at a time, as each connection's password comes back.
void AppController::restoreSession(std::function<void(bool)> done) {
    struct Step {
        QJsonObject window;
        QJsonObject workspace;
        bool first = false;
        bool last = false;
    };
    auto steps = std::make_shared<QList<Step>>();
    const QJsonArray saved = QJsonDocument::fromJson(QSettings().value(kSessionKey).toByteArray()).array();
    // Editor tabs from before they were kept per database go to the one each window had in front.
    for (const QJsonValue& window : saved) {
        const QJsonArray workspaces = window.toObject()["workspaces"].toArray();
        const QJsonObject front = workspaces.at(window.toObject()["current"].toInt()).toObject();
        const QString key = QueryView::tabsHomeSetting(front["profile"].toString());
        if (!front["profile"].toString().isEmpty() && !QSettings().contains(key)) QSettings().setValue(key, front["database"].toString());
    }
    for (const QJsonValue& window : saved) {
        const QJsonArray workspaces = window.toObject()["workspaces"].toArray();
        for (int i = 0; i < workspaces.size(); ++i)
            steps->append({window.toObject(), workspaces[i].toObject(), i == 0, i == workspaces.size() - 1});
    }
    auto opened = std::make_shared<bool>(false);
    auto into = std::make_shared<QPointer<MainWindow>>();
    auto next = std::make_shared<std::function<void(int)>>();
    // It holds itself only weakly; each waiting lookup keeps it alive.
    const std::weak_ptr<std::function<void(int)>> self = next;
    restoring_ = true;
    *next = [this, steps, opened, into, self, done](int at) {
        const auto next = self.lock();
        if (!next) return;
        if (at >= steps->size()) {
            restoring_ = false;
            if (*opened) scheduleSave();  // now what's open is all of it
            done(*opened);
            return;
        }
        const Step step = steps->at(at);
        if (step.first) *into = nullptr;
        resolver_(step.workspace["profile"].toString(), step.workspace["name"].toString(),
                  [this, step, at, opened, into, next](std::optional<rowan::ConnectParams> params) {
            if (params) params->profile.database = step.workspace["database"].toString(params->profile.database);
            // Saved twice, from before one database had one workspace: the first one stands.
            if (params && MainWindow::focusOpen(*params)) params.reset();
            if (params) {
                if (!*into) {
                    nextGeometry_ = QByteArray::fromBase64(step.window["geometry"].toString().toLatin1());
                    const QJsonArray r = step.window["rect"].toArray();
                    nextRect_ = r.size() == 4 ? QRect(r[0].toInt(), r[1].toInt(), r[2].toInt(), r[3].toInt()) : QRect();
                }
                MainWindow* window = *into ? open(*params, *into) : open(*params);
                nextGeometry_.clear();
                nextRect_ = {};
                *into = window;
                window->current()->restorePages(step.workspace["pages"].toArray(), step.workspace["current"].toString(),
                                                step.workspace["order"].toVariant().toStringList(),
                                                step.workspace["panes"].toArray());
                *opened = true;
                if (step.last) {
                    const QList<Workspace*> all = window->workspaces();
                    window->setCurrent(all.value(step.window["current"].toInt(), all.value(0)));
                }
            }
            (*next)(at + 1);
        });
    };
    (*next)(0);
}

AppController::~AppController() {
    for (const QPointer<MainWindow>& window : std::as_const(windows_)) delete window.data();
    delete welcome_;
}

QList<MainWindow*> AppController::windows() const {
    QList<MainWindow*> out;
    for (const QPointer<MainWindow>& window : windows_)
        if (window) out.append(window);
    return out;
}

// Saved queries kept in SQLite before they were files move over once; tabs linked
// to them link to the files. Closed tabs follow files that move, open ones do it
// themselves.
void AppController::moveSavedQueries() {
    rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
    connect(&library, &rowan::QueryLibrary::moved, this,
            [](const QString& from, const QString& to) { rowan::LocalStore::instance().relinkTabs(from, to); });
    if (QSettings().value(QStringLiteral("queries/migrated")).toBool()) return;
    rowan::LocalStore::instance().legacySavedQueries(this, [this](const QList<rowan::LegacyQuery>& legacy) {
        if (legacy.isEmpty()) {
            QSettings().setValue(QStringLiteral("queries/migrated"), true);
            return;
        }
        QHash<QString, QString> names;
        for (const rowan::ConnectionProfile& profile : rowan::ProfileStore().load()) names.insert(profile.id, profile.name);
        rowan::QueryLibrary::instance().migrate(legacy, names, this, [](const QHash<qint64, QString>& paths) {
            rowan::LocalStore::instance().linkTabsToFiles(paths);
            QSettings().setValue(QStringLiteral("queries/migrated"), true);
        });
    });
}

void AppController::start(const QString& url) {
    moveSavedQueries();
    if (!url.isEmpty()) {
        if (!openUrl(url)) welcome_->show();
        return;
    }
    if (!reopensWorkspaces()) {
        welcome_->show();
        return;
    }
    restoreSession([this](bool opened) {
        if (!opened) welcome_->show();
    });
}

void AppController::activate(const QStringList& args) {
    QString url;
    QStringList sqlFiles;
    for (const QString& arg : args) {
        if (arg.startsWith(QLatin1String("postgres"), Qt::CaseInsensitive)) url = arg;
        else if (arg.endsWith(QLatin1String(".sql"), Qt::CaseInsensitive)) sqlFiles.append(arg);
    }
    if (!url.isEmpty()) {
        openUrl(url);  // an open workspace on it comes forward rather than a second one
        return;
    }
    if (!sqlFiles.isEmpty()) {
        for (const QString& file : std::as_const(sqlFiles)) SqlViewer::open(file);
        return;
    }
    QWidget* front = nullptr;
    for (MainWindow* window : windows()) {
        if (!window->isVisible()) continue;
        if (!front || window->isActiveWindow()) front = window;
    }
    if (!front) front = welcome_;
    if (front->isMinimized()) front->showNormal();
    else front->show();
    front->raise();
    front->activateWindow();
}

bool AppController::openUrl(const QString& url) {
    const rowan::connectionurl::Parsed parsed = rowan::connectionurl::parse(url);
    if (!parsed.ok()) {
        welcome_->show();
        welcome_->showError(tr("That URL didn't work"), parsed.error);
        return false;
    }
    const rowan::TableRef table{parsed.schema.isEmpty() ? QStringLiteral("public") : parsed.schema, parsed.table};
    // condition is Raw SQL; column, operation and value are one filter row.
    rowan::TableFilter filter;
    if (!parsed.condition.isEmpty()) {
        rowan::FilterCondition c;
        c.target = rowan::FilterCondition::Target::RawSql;
        c.value = parsed.condition;
        filter.conditions.append(c);
    } else if (!parsed.column.isEmpty()) {
        rowan::FilterCondition c;
        c.column = parsed.column;
        c.op = rowan::FilterOp::Equal;
        for (rowan::FilterOp op : rowan::filterop::all())
            if (parsed.operation.compare(rowan::filterop::label(op), Qt::CaseInsensitive) == 0 ||
                parsed.operation.compare(rowan::filterop::key(op), Qt::CaseInsensitive) == 0)
                c.op = op;
        c.value = parsed.value;
        filter.conditions.append(c);
    }
    const auto go = [this, table, filter](const rowan::ConnectParams& params) {
        MainWindow* window = open(params);
        if (table.name.isEmpty()) return;
        if (filter.conditions.isEmpty()) window->openTable(table);
        else window->openTableFiltered(table, filter, MainWindow::OpenHow::Reuse);
    };
    // The same server, user and database as a saved one: that one, with its passwords.
    const rowan::ConnectionProfile& p = parsed.params.profile;
    for (const rowan::ConnectionProfile& saved : rowan::ProfileStore().load()) {
        if (saved.host.compare(p.host, Qt::CaseInsensitive) != 0 || saved.port != p.port || saved.user != p.user ||
            saved.database != p.database || saved.ssh.enabled != p.ssh.enabled ||
            (p.ssh.enabled && saved.ssh.host.compare(p.ssh.host, Qt::CaseInsensitive) != 0))
            continue;
        const QString password = parsed.params.password;
        WelcomeWindow::prepare(saved, welcome_, [go, password](std::optional<rowan::ConnectParams> params, const QString&) {
            if (!params) return;
            if (!password.isEmpty()) params->password = password;  // the URL's own wins
            go(*params);
        });
        return true;
    }
    rowan::ConnectParams params = parsed.params;
    if (params.profile.name.isEmpty())
        params.profile.name = p.database.isEmpty() ? p.host : p.host + QLatin1Char('/') + p.database;
    go(params);
    return true;
}

MainWindow* AppController::open(const rowan::ConnectParams& params, MainWindow* into) {
    target_ = nullptr;
    welcome_->hide();
    // Already open: that workspace comes forward, wherever it is, rather than a second copy.
    if (Workspace* open = MainWindow::focusOpen(params)) return qobject_cast<MainWindow*>(open->window());
    if (into) {
        into->addWorkspace(params);
        into->raise();
        into->activateWindow();
        return into;
    }
    return newWindow(params);
}

void AppController::chooseConnection(MainWindow* into) {
    target_ = into;
    welcome_->show();
    welcome_->raise();
    welcome_->activateWindow();
}

MainWindow* AppController::newWindow(const rowan::ConnectParams& params) {
    auto* window = new MainWindow(factory_, params);
    window->setAttribute(Qt::WA_DeleteOnClose);
    if (!nextGeometry_.isEmpty()) window->restoreSavedGeometry(nextGeometry_, nextRect_);  // before it shows, so it opens there
    else if (const QList<MainWindow*> open = windows(); !open.isEmpty())
        window->move(open.last()->pos() + QPoint(kCascade, kCascade));
    connect(window, &MainWindow::sessionChanged, this, &AppController::scheduleSave);
    windows_.append(window);
    connect(window, &MainWindow::connectionsRequested, this, &AppController::chooseConnection);
    connect(window, &MainWindow::connectionFormRequested, this, [this](MainWindow* into, const QString& id) {
        chooseConnection(into);
        welcome_->openForm(id);
    });
    connect(window, &MainWindow::newWindowRequested, this, [this] { chooseConnection(nullptr); });
    connect(window, &MainWindow::detachRequested, this, [this](const rowan::ConnectParams& detached, const QJsonObject& state) {
        newWindow(detached)->current()->restorePages(state["pages"].toArray(), state["current"].toString(),
                                                     state["order"].toVariant().toStringList(), state["panes"].toArray());
    });
    connect(window, &MainWindow::quitRequested, this, &AppController::quit);
    connect(window, &MainWindow::closed, this, [this, window] {
        if (quitting_) {  // the session is saved with every window; nothing reopens
            windows_.removeAll(window);
            return;
        }
        // The last window out is what the next launch reopens.
        if (windows().size() == 1 && windows().first() == window) saveSession({window});
        windows_.removeAll(window);
        if (target_ == window) target_ = nullptr;
        if (windows().isEmpty()) welcome_->show();
    });
    window->show();
    if (!pendingNotices_.isEmpty()) QTimer::singleShot(0, this, &AppController::flushNotices);
    return window;
}
