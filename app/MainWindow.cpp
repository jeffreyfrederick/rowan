#include "MainWindow.h"

#include "Jobs.h"
#include "QuerySheets.h"

#include <QApplication>
#include <QCloseEvent>
#include <QJsonArray>
#include <QGuiApplication>
#include <QMenu>
#include <QScreen>
#include <QMetaMethod>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>

#include <functional>
#include <memory>

#include "CommandPalette.h"
#include "DatabaseStack.h"
#include "WorkspaceSidebar.h"
#include "uikit/EdgeGrip.h"
#include "uikit/Sidebar.h"
#include "uikit/StatusBar.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"

namespace {

constexpr QSize kInitialSize(1180, 740);
const QString kSidebarKey = QStringLiteral("sidebar/visible");
const QString kSidebarWidthKey = QStringLiteral("sidebar/width");
constexpr int kSidebarMinWidth = 180;  // room for a table name and its count
constexpr int kSidebarMaxWidth = 420;

}  // namespace

MainWindow::MainWindow(rowan::Session::DriverFactory factory, rowan::ConnectParams params, QWidget* parent)
    : FramelessWindow(parent),
      factory_(std::move(factory)),
      stack_(new DatabaseStack(this)),
      pages_(new QStackedWidget(this)),
      sidebars_(new QStackedWidget) {
    // The kit's narrowest; toolbar items that don't fit beside the status pill go
    // into its » menu.
    resize(kInitialSize);
    statusBar()->hide();  // the pill and each tab's bar carry what it said
    setRail(stack_);
    sidebars_->setAttribute(Qt::WA_TranslucentBackground);
    sidebar()->setContent(sidebars_);
    sidebar()->setVisible(QSettings().value(kSidebarKey, true).toBool());
    // Dragged wider or narrower by its edge, as in Finder, and kept.
    auto* grip = new uikit::EdgeGrip(sidebar(), Qt::RightEdge, kSidebarMinWidth, kSidebarMaxWidth);
    grip->setObjectName(QStringLiteral("SidebarGrip"));
    grip->setWidth(QSettings().value(kSidebarWidthKey, uikit::metric::sidebarWidth).toInt());
    connect(grip, &uikit::EdgeGrip::finished, this, [](int width) { QSettings().setValue(kSidebarWidthKey, width); });
    setContent(pages_);

    connect(stack_, &DatabaseStack::activated, this, [this](int index) { setCurrent(workspaces_.value(index)); });
    // Dragged into a new order: the workspaces follow, so stepping and the session keep it.
    connect(stack_, &DatabaseStack::reordered, this, [this](const QList<int>& order) {
        QList<Workspace*> moved;
        for (int index : order)
            if (Workspace* workspace = workspaces_.value(index)) moved.append(workspace);
        if (moved.size() != workspaces_.size()) return;
        workspaces_ = moved;
        updateStack();
    });
    connect(stack_, &DatabaseStack::menuRequested, this, [this](int index, const QPoint& at) {
        Workspace* workspace = workspaces_.value(index);
        if (!workspace) return;
        QMenu menu(this);
        menu.addAction(tr("Close Connection"), this, [this, workspace] { closeWorkspace(workspace); });
        QAction* others = menu.addAction(tr("Close Other Connections"), this, [this, workspace] {
            QList<Workspace*> rest = workspaces_;
            rest.removeAll(workspace);
            closeWorkspaces(rest, workspace);
        });
        others->setEnabled(workspaces_.size() > 1);
        menu.addSeparator();
        menu.addAction(tr("Move Tab to New Window"), this, [this, workspace] { moveToNewWindow(workspace); });
        menu.exec(at);
    });
    addWorkspace(params);
}

Workspace* MainWindow::addWorkspace(const rowan::ConnectParams& params) {
    auto* workspace = new Workspace(factory_, params, this);
    workspaces_.append(workspace);
    pages_->addWidget(workspace);
    sidebars_->addWidget(workspace->sidebarPanel());
    connect(workspace, &Workspace::connectionsRequested, this, [this] { emit connectionsRequested(this); });
    connect(workspace, &Workspace::newWindowRequested, this, &MainWindow::newWindowRequested);
    connect(workspace, &Workspace::connectionFormRequested, this,
            [this](const QString& id) { emit connectionFormRequested(this, id); });
    // Disconnect: the workspace closes; with it the last, the connection list comes back,
    // once its questions are answered.
    connect(workspace, &Workspace::disconnectRequested, this, [this, workspace] {
        closeWorkspace(workspace, [this](bool last) {
            if (last) emit connectionsRequested(nullptr);
        });
    });
    connect(workspace, &Workspace::quitRequested, this, [this] {
        if (isSignalConnected(QMetaMethod::fromSignal(&MainWindow::quitRequested))) emit quitRequested();
        else close();  // no app around it, as in tests: the window is all there is
    });
    connect(workspace, &Workspace::workspaceStep, this, &MainWindow::step);
    connect(workspace, &Workspace::workspacesRequested, this, &MainWindow::showWorkspaces);
    connect(workspace, &Workspace::titleChanged, this, [this, workspace] {
        if (workspace == current_) setWindowTitle(workspace->title());
        updateStack();
    });
    connect(workspace, &Workspace::lostChanged, this, &MainWindow::updateStack);
    connect(workspace, &Workspace::sessionChanged, this, &MainWindow::sessionChanged);
    connect(workspace, &Workspace::databaseRequested, this, [this, workspace](const QString& database) {
        rowan::ConnectParams other = workspace->params();
        other.profile.database = database;
        // One workspace per database: go to it if it's open already, here or in another window.
        if (!focusOpen(other)) addWorkspace(other);
    });
    setCurrent(workspace);
    emit sessionChanged();
    return workspace;
}

void MainWindow::setCurrent(Workspace* workspace) {
    if (!workspace || workspace == current_) return;
    if (current_) current_->setActive(false);
    current_ = workspace;
    pages_->setCurrentWidget(workspace);
    sidebars_->setCurrentWidget(workspace->sidebarPanel());
    workspace->setActive(true);
    setWindowTitle(workspace->title());
    updateStack();
    // Hiding the old one passed its focus to whatever came next, like the menu button.
    if (QWidget* focus = focusWidget(); focus && focus != this && !workspace->isAncestorOf(focus)) setFocus();
}

void MainWindow::step(int delta) {
    const int count = int(workspaces_.size());
    if (count < 2) return;
    const int at = int(workspaces_.indexOf(current_));
    setCurrent(workspaces_[((at + delta) % count + count) % count]);
}

void MainWindow::updateStack() {
    // The stack groups databases under their connection; keep the list in that order
    // so stepping through workspaces goes the way it reads.
    const auto groupOf = [](const Workspace* workspace) {
        const rowan::ConnectionProfile& p = workspace->params().profile;
        return p.id.isEmpty() ? p.name : p.id;
    };
    QStringList groups;
    for (const Workspace* workspace : std::as_const(workspaces_))
        if (!groups.contains(groupOf(workspace))) groups.append(groupOf(workspace));
    QList<Workspace*> grouped;
    for (const QString& group : std::as_const(groups))
        for (Workspace* workspace : std::as_const(workspaces_))
            if (groupOf(workspace) == group) grouped.append(workspace);
    workspaces_ = grouped;
    QList<DatabaseStack::Item> items;
    for (Workspace* workspace : std::as_const(workspaces_)) {
        const rowan::ConnectionProfile& p = workspace->params().profile;
        items.append({p.name, p.database, uikit::Theme::instance().tagColor(p.color), p.id.isEmpty() ? p.name : p.id,
                      workspace->isLost()});
    }
    stack_->setItems(items, int(workspaces_.indexOf(current_)));
    stack_->setVisible(workspaces_.size() > 1);
}

void MainWindow::closeWorkspace(Workspace* workspace, std::function<void(bool last)> closed) {
    if (!workspaces_.contains(workspace)) return;
    QPointer<Workspace> guard(workspace);
    workspace->requestClose([this, guard, closed](bool ok) {
        if (!ok || !guard) return;
        const bool last = workspaces_.size() == 1;
        finishClose(guard);
        if (closed) closed(last);
    });
}

// One after another, each in front while it asks; a no stops there, keep back in front.
void MainWindow::closeWorkspaces(const QList<Workspace*>& doomed, Workspace* keep) {
    auto queue = std::make_shared<QList<QPointer<Workspace>>>();
    for (Workspace* workspace : doomed) queue->append(workspace);
    auto next = std::make_shared<std::function<void()>>();
    const std::weak_ptr<std::function<void()>> self = next;
    const QPointer<Workspace> front = keep;
    *next = [this, queue, self, front] {
        const auto next = self.lock();
        if (!next) return;
        while (!queue->isEmpty() && (!queue->first() || !workspaces_.contains(queue->first()))) queue->removeFirst();
        if (queue->isEmpty()) {
            if (front) setCurrent(front);
            return;
        }
        const QPointer<Workspace> workspace = queue->takeFirst();
        setCurrent(workspace);  // so its question shows over it
        workspace->requestClose([this, workspace, next, front](bool ok) {
            if (!ok) {
                if (front) setCurrent(front);
                return;
            }
            if (workspace) finishClose(workspace);
            (*next)();
        });
    };
    (*next)();
}

void MainWindow::finishClose(Workspace* workspace) {
    if (workspaces_.size() == 1) {  // the last one: the window goes with it
        closeApproved_ = true;
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
        return;
    }
    if (workspace == current_) {
        const int at = int(workspaces_.indexOf(workspace));
        setCurrent(workspaces_.value(at + 1, workspaces_.value(at - 1)));
    }
    workspaces_.removeAll(workspace);
    workspace->setActive(false);
    sidebars_->removeWidget(workspace->sidebarPanel());
    pages_->removeWidget(workspace);
    workspace->sidebarPanel()->deleteLater();
    workspace->deleteLater();
    updateStack();
    emit sessionChanged();
}

// Its editor tabs are saved by connection, so they come back in the new window.
void MainWindow::moveToNewWindow(Workspace* workspace) {
    if (!workspaces_.contains(workspace) || workspaces_.size() < 2) return;
    QPointer<Workspace> guard(workspace);
    workspace->requestClose([this, guard](bool ok) {
        if (!ok || !guard) return;
        const rowan::ConnectParams params = guard->params();
        const QJsonObject state = guard->sessionState();  // its table tabs go along
        finishClose(guard);
        emit detachRequested(params, state);
    });
}

Workspace* MainWindow::focusOpen(const rowan::ConnectParams& params) {
    const rowan::ConnectionProfile& p = params.profile;
    for (QWidget* top : QApplication::topLevelWidgets()) {
        auto* window = qobject_cast<MainWindow*>(top);
        if (!window || window->closeApproved_) continue;  // on its way out
        for (Workspace* open : window->workspaces_) {
            const rowan::ConnectionProfile& o = open->params().profile;
            const bool same = p.id.isEmpty() ? o.id.isEmpty() && o.name == p.name : o.id == p.id;
            if (!same || o.database != p.database) continue;
            window->setCurrent(open);
            if (window->isMinimized()) window->showNormal();
            window->raise();
            window->activateWindow();
            return open;
        }
    }
    return nullptr;
}

// Ctrl+Shift+\: every workspace in this window, to jump to by name.
void MainWindow::showWorkspaces() {
    QList<CommandPalette::Item> items;
    for (Workspace* workspace : std::as_const(workspaces_)) {
        const rowan::ConnectionProfile& p = workspace->params().profile;
        QPointer<Workspace> guard(workspace);
        items.append({QStringLiteral("database"), p.database, p.name,
                      workspace == current_ ? tr("Current") : QString(),
                      [this, guard] {
                          if (guard) setCurrent(guard);
                      },
                      workspace == current_ ? 0 : 1});
    }
    current_->palette()->open(items, true);
}

// Each workspace says yes before the window goes; one no keeps it open.
void MainWindow::closeEvent(QCloseEvent* event) {
    if (closeApproved_) {
        if (std::exchange(stopJobs_, false))
            for (Job* job : JobCenter::instance().jobs())
                if (job->isRunning() && job->owner() == this) job->stop();
        for (Workspace* workspace : std::as_const(workspaces_)) workspace->flush();
        emit closed();
        FramelessWindow::closeEvent(event);
        return;
    }
    event->ignore();
    requestClose([this](bool ok) {
        if (!ok) return;
        closeApproved_ = true;
        // Not from inside this close: Qt ignores a close() made during one.
        QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
    });
}

void MainWindow::cancelClose() {
    closing_ = false;
    closeApproved_ = false;
    stopJobs_ = false;
    for (Workspace* workspace : std::as_const(workspaces_)) workspace->cancelClose();
}

void MainWindow::requestClose(std::function<void(bool)> done) {
    if (closeApproved_) {
        done(true);
        return;
    }
    if (closing_) {  // already asking; that answer decides
        done(false);
        return;
    }
    closing_ = true;
    auto ask = std::make_shared<std::function<void(int)>>();
    const std::weak_ptr<std::function<void(int)>> self = ask;  // each pending answer holds it
    // Asking brings each to the front; the one that was in front is what gets saved.
    const QPointer<Workspace> front = current_;
    const auto refuse = [this, front, done] {
        cancelClose();
        if (front) setCurrent(front);
        done(false);
    };
    *ask = [this, self, front, done, refuse](int index) {
        const auto ask = self.lock();
        if (!ask) return;
        if (index >= workspaces_.size()) {
            closing_ = false;
            if (front) setCurrent(front);
            done(true);
            return;
        }
        Workspace* workspace = workspaces_[index];
        setCurrent(workspace);  // so its question shows over it
        workspace->requestClose([ask, index, refuse](bool ok) {
            if (!ok) {
                refuse();
                return;
            }
            (*ask)(index + 1);
        });
    };
    // Imports and exports running in this window stop with it: ask first.
    const int running = JobCenter::instance().running(this);
    if (running > 0 && current_) {
        const QString title = running == 1 ? tr("Stop the job that's running and close?") : tr("Stop %1 running jobs and close?").arg(running);
        current_->confirmSheet()->ask(title, tr("What hasn't finished is rolled back or removed, as Stop does."),
                                      {tr("Keep Open"), tr("Stop and Close")}, [this, ask, refuse](int choice) {
            if (choice != 1) {
                refuse();
                return;
            }
            // Not yet: a Cancel at a later question keeps the window, and its jobs running.
            stopJobs_ = true;
            (*ask)(0);
        }, 1);
        return;
    }
    (*ask)(0);
}

QJsonObject MainWindow::sessionState() const {
    QJsonArray workspaces;
    for (const Workspace* workspace : workspaces_) workspaces.append(workspace->sessionState());
    QJsonObject state{{"workspaces", workspaces},
                      {"current", int(workspaces_.indexOf(current_))},
                      {"geometry", QString::fromLatin1(saveGeometry().toBase64())}};
    // The window's own rect as well, its normal one when maximized: Qt puts a window
    // back by its frame, which it can only estimate for this one, so a window against
    // the screen's top, as one snapped to a side is, came back a title bar lower and
    // shorter, and a maximized one's restore was off by the border.
    if (!isFullScreen()) {
        const QRect r = isMaximized() ? lastNormal_ : geometry();
        if (r.isValid()) state["rect"] = QJsonArray{r.x(), r.y(), r.width(), r.height()};
    }
    return state;
}

// Later, not in the move or resize itself: Windows sends the maximized size before it
// says the window is maximized.
void MainWindow::noteNormal() {
    if (!isMaximized() && !isFullScreen() && !isMinimized()) lastNormal_ = geometry();
}

void MainWindow::moveEvent(QMoveEvent* event) {
    FramelessWindow::moveEvent(event);
    QTimer::singleShot(0, this, &MainWindow::noteNormal);  // once a maximize has said so
    emit sessionChanged();
}

// Saved geometry back, kept on a screen that's there now: a monitor unplugged since,
// or one with another size or scale, mustn't leave the window off it or too big for it.
void MainWindow::restoreSavedGeometry(const QByteArray& saved, const QRect& exact) {
    if (saved.isEmpty() || !restoreGeometry(saved)) return;
    if (isFullScreen()) return;
    if (isMaximized()) {
        // Where Restore takes it, when that's on a screen that's still there.
        if (exact.isValid() && QGuiApplication::screenAt(exact.center())) {
            setWindowState(windowState() & ~Qt::WindowMaximized);
            setGeometry(exact);
            lastNormal_ = exact;
            setWindowState(windowState() | Qt::WindowMaximized);
        }
        return;
    }
    if (exact.isValid()) setGeometry(exact);
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) screen = QGuiApplication::screenAt(geometry().topLeft());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect room = screen->availableGeometry();
    QRect rect = geometry();
    rect.setSize(rect.size().boundedTo(room.size()).expandedTo(minimumSize()));
    if (rect.right() > room.right()) rect.moveRight(room.right());
    if (rect.bottom() > room.bottom()) rect.moveBottom(room.bottom());
    if (rect.left() < room.left()) rect.moveLeft(room.left());
    if (rect.top() < room.top()) rect.moveTop(room.top());
    setGeometry(rect);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    FramelessWindow::resizeEvent(event);
    QTimer::singleShot(0, this, &MainWindow::noteNormal);
    emit sessionChanged();
    if (current_) current_->placeTagStrip();
}
