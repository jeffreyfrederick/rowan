#include "WelcomeWindow.h"

#include "AppIcon.h"
#include "BackupWindow.h"
#include "QueryView.h"
#include "SqlViewer.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMetaMethod>
#include <QMouseEvent>
#include <QSet>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QShortcut>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <memory>

#include "ConnectionFile.h"
#include "ConnectionSheet.h"
#include "ConnectionUrl.h"
#include "LocalStore.h"
#include "PasswordSource.h"
#include "QuerySheets.h"
#include "SecretStore.h"
#include "uikit/EmptyState.h"
#include "uikit/IconButton.h"
#include "uikit/SearchField.h"
#include "uikit/Sidebar.h"
#include "uikit/StatusBar.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"

using rowan::ConnectionProfile;
using rowan::ConnectParams;
using uikit::FontRole;
namespace metric = uikit::metric;
namespace secrets = rowan::secrets;
namespace sidebar = uikit::sidebar;

namespace {

constexpr QSize kWelcomeMinimum(760, 480);
constexpr QSize kWelcomeSize(860, 600);  // room for the connection form without much scrolling
constexpr int kNoticeMs = 6000;          // long enough to read a line twice
constexpr int kActionsWidth = 240;
constexpr int kLogoSize = 64;  // the tree above the wordmark, like an About box
constexpr int kProfileRole = Qt::UserRole + 20;
constexpr int kGroupRole = Qt::UserRole + 21;
constexpr int kActionRole = Qt::UserRole + 22;
const QString kSortKey = QStringLiteral("welcome/sort");
const QString kFileFilter = QStringLiteral("Rowan Connections (*.rowanconnection)");

enum Action { NewConnection = 1, NewGroup, ImportUrl, ImportFile, OpenSql, Backup, Restore };

// A client key's password and the SSH secret sit in the keychain beside the login password.
QString keySecret(const QString& profileId) { return profileId + QStringLiteral("/client-key"); }
QString sshSecret(const QString& profileId) { return profileId + QStringLiteral("/ssh"); }

void readSecrets(const ConnectionProfile& profile, std::function<void(ConnectParams, QString)> done) {
    auto params = std::make_shared<ConnectParams>(ConnectParams{profile, {}, {}, {}});
    auto error = std::make_shared<QString>();
    // One after another: the password, the key's, then SSH's, each only when it's used.
    const auto readSsh = [params, error, done] {
        if (!params->profile.ssh.enabled) {
            done(*params, *error);
            return;
        }
        secrets::read(sshSecret(params->profile.id), [params, error, done](const QString& secret, const QString&) {
            params->sshSecret = secret;
            done(*params, *error);
        });
    };
    const auto readKey = [params, readSsh] {
        if (params->profile.sslCert.isEmpty()) {
            readSsh();
            return;
        }
        secrets::read(keySecret(params->profile.id), [params, readSsh](const QString& keyPassword, const QString&) {
            params->sslKeyPassword = keyPassword;
            readSsh();
        });
    };
    if (profile.passwordMode != rowan::PasswordMode::Keychain) {
        readKey();
        return;
    }
    secrets::read(profile.id, [params, error, readKey](const QString& password, const QString& failed) {
        params->password = password;
        *error = failed;
        readKey();
    });
}

// Hands one widget's events to a function: the window's own filter sees the whole
// app's events, from before its members exist.
class EventHook : public QObject {
public:
    EventHook(QObject* parent, std::function<bool(QEvent*)> handle) : QObject(parent), handle_(std::move(handle)) {}

protected:
    bool eventFilter(QObject*, QEvent* event) override { return handle_(event); }

private:
    std::function<bool(QEvent*)> handle_;
};

void writeOrRemove(const QString& key, const QString& value, secrets::Done done) {
    if (value.isEmpty()) secrets::remove(key, std::move(done));
    else secrets::write(key, value, std::move(done));
}

}  // namespace

WelcomeWindow::WelcomeWindow(rowan::Session::DriverFactory factory, QWidget* parent)
    : FramelessWindow(parent),
      factory_(factory),
      sheet_(new ConnectionSheet(std::move(factory), this)),
      prompt_(new PromptSheet(this)),
      confirm_(new ConfirmSheet(this)),
      search_(new uikit::SearchField(this)),
      list_(new uikit::SidebarTree(this)),
      empty_(new uikit::EmptyState(QStringLiteral("plug"), tr("Create a connection to get started"), this)),
      model_(new QStandardItemModel(this)) {
    setWindowTitle(tr("Welcome to Rowan"));
    setMinimumSize(kWelcomeMinimum);
    resize(kWelcomeSize);
    statusBar()->hide();
    titleBar()->setFixedHeight(metric::titleBarCompact);
    sort_ = Sort(QSettings().value(kSortKey, int(Sort::Recent)).toInt());

    // Left: Rowan, and ways to start.
    auto* left = new QWidget(this);
    left->setAttribute(Qt::WA_TranslucentBackground);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(metric::s16, metric::s16, metric::s8, metric::s16);
    leftLayout->setSpacing(metric::s4);
    auto* logo = new QLabel(left);
    logo->setObjectName(QStringLiteral("WelcomeLogo"));
    logo->setAccessibleName(tr("Rowan"));
    logo->setFixedSize(kLogoSize, kLogoSize);
    logo->setPixmap(appIcon().pixmap(QSize(kLogoSize, kLogoSize), devicePixelRatioF()));
    auto* wordmark = new QLabel(tr("Rowan"), left);
    wordmark->setFont(uikit::font(FontRole::Title));
    auto* tagline = new QLabel(tr("for Postgres"), left);
    tagline->setProperty("role", "secondary");
    auto* actions = new uikit::SidebarTree(left);
    actions->setObjectName(QStringLiteral("WelcomeActions"));
    auto* actionModel = new QStandardItemModel(actions);
    const auto addItem = [actionModel](int id, const QString& icon, const QString& text) {
        auto* item = new QStandardItem(text);
        item->setData(icon, sidebar::IconRole);
        item->setData(id, kActionRole);
        actionModel->appendRow(item);
    };
    addItem(NewConnection, QStringLiteral("plus"), tr("Create Connection"));
    addItem(NewGroup, QStringLiteral("folder"), tr("New Group"));
    addItem(ImportUrl, QStringLiteral("external-link"), tr("Import from URL…"));
    addItem(ImportFile, QStringLiteral("file-plus"), tr("Import from File…"));
    addItem(OpenSql, QStringLiteral("file-code"), tr("Open SQL File…"));
    addItem(Backup, QStringLiteral("database-backup"), tr("Backup Database…"));
    addItem(Restore, QStringLiteral("archive-restore"), tr("Restore Database…"));
    actions->setModel(actionModel);
    leftLayout->addWidget(logo);
    leftLayout->addSpacing(metric::s8);
    leftLayout->addWidget(wordmark);
    leftLayout->addWidget(tagline);
    leftLayout->addSpacing(metric::s16);
    leftLayout->addWidget(actions, 1);
    sidebar()->setFixedWidth(kActionsWidth);
    sidebar()->setContent(left);
    connect(actions, &QTreeView::clicked, this, [this, actions](const QModelIndex& index) {
        switch (index.data(kActionRole).toInt()) {
        case NewConnection: sheet_->present(); break;
        case NewGroup: newGroup(); break;
        case ImportUrl: askImportUrl(); break;
        case ImportFile: {
            const QString path = QFileDialog::getOpenFileName(this, tr("Import Connections"),
                                                              QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
                                                              tr("Rowan Connections (*.rowanconnection);;All Files (*)"));
            if (!path.isEmpty()) importFile(path);
            break;
        }
        case OpenSql: openSqlFile(); break;
        case Backup: BackupWindow::open(BackupWindow::Mode::Backup, factory_); break;
        case Restore: BackupWindow::open(BackupWindow::Mode::Restore, factory_); break;
        default: break;
        }
        actions->clearSelection();  // actions, not a choice that stays picked
    });

    auto* openSql = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_O), this);
    connect(openSql, &QShortcut::activated, this, &WelcomeWindow::openSqlFile);

    // Right: every connection, in its groups.
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::s16, metric::s12, metric::s16, metric::s12);
    layout->setSpacing(metric::s8);
    search_->setObjectName(QStringLiteral("ConnectionSearch"));
    search_->setPlaceholderText(tr("Search connections"));
    search_->setMinimumWidth(0);
    search_->setMaximumWidth(QWIDGETSIZE_MAX);
    auto* plus = new uikit::IconButton(QStringLiteral("plus"), tr("New Connection"), page);
    plus->setObjectName(QStringLiteral("WelcomeNewConnection"));
    connect(plus, &uikit::IconButton::clicked, this, [this] { sheet_->present(); });
    auto* more = new uikit::IconButton(QStringLiteral("ellipsis"), tr("New, Import, Export and Sort"), page);
    connect(more, &uikit::IconButton::clicked, this, [this, more] { showNewMenu(more); });
    auto* top = new QHBoxLayout;
    top->setSpacing(metric::s4);
    top->addWidget(search_, 1);
    top->addWidget(plus);
    top->addWidget(more);
    list_->setObjectName(QStringLiteral("ConnectionList"));
    list_->setModel(model_);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    // Long names lose their middle, as Finder does, so "Prod" and its copy "Prod 2" still differ.
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->viewport()->installEventFilter(new EventHook(list_, [this](QEvent* event) { return listEvent(event); }));
    layout->addLayout(top);
    layout->addWidget(list_, 1);
    layout->addWidget(empty_, 1);
    notice_ = new QLabel(page);
    notice_->setObjectName(QStringLiteral("WelcomeNotice"));
    notice_->setProperty("role", "secondary");
    notice_->setWordWrap(true);
    notice_->hide();
    layout->addWidget(notice_);
    noticeTimer_ = new QTimer(this);
    noticeTimer_->setSingleShot(true);
    noticeTimer_->setInterval(kNoticeMs);
    connect(noticeTimer_, &QTimer::timeout, notice_, &QWidget::hide);
    setContent(page);

    // Quits from here as from any window, before a connection is open too.
    auto* quit = new QAction(tr("Quit Rowan"), this);
    quit->setObjectName(QStringLiteral("QuitAction"));
    quit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q));
    connect(quit, &QAction::triggered, this, [this] {
        if (isSignalConnected(QMetaMethod::fromSignal(&WelcomeWindow::quitRequested))) emit quitRequested();
        else QApplication::quit();
    });
    addAction(quit);
    auto* create = new QAction(tr("New Connection"), this);
    create->setShortcut(QKeySequence::New);
    connect(create, &QAction::triggered, this, [this] { sheet_->present(); });
    addAction(create);
    auto* find = new QAction(this);
    find->setShortcut(QKeySequence::Find);
    connect(find, &QAction::triggered, this, [this] {
        search_->setFocus();
        search_->selectAll();
    });
    addAction(find);

    connect(search_, &QLineEdit::textChanged, this, &WelcomeWindow::reload);
    // Saved from the form, its commands are the user's own: they run without asking.
    const auto own = [](ConnectParams params) {
        if (params.profile.id.isEmpty()) params.profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        passwordsource::approve(params.profile);
        return params;
    };
    connect(sheet_, &ConnectionSheet::accepted, this, [this, own](const ConnectParams& params) { saveAndConnect(own(params)); });
    connect(sheet_, &ConnectionSheet::saved, this, [this, own](const ConnectParams& params) { save(own(params), false); });
    connect(list_, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        if (index.data(kProfileRole).isValid()) openProfile(profiles_[index.data(kProfileRole).toInt()]);
    });
    // Enter opens the one picked, as a double-click does.
    auto* open = new QAction(this);
    open->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
    open->setShortcutContext(Qt::WidgetShortcut);
    connect(open, &QAction::triggered, this, [this] {
        const QModelIndex index = list_->currentIndex();
        if (index.data(kProfileRole).isValid()) openProfile(profiles_[index.data(kProfileRole).toInt()]);
    });
    list_->addAction(open);
    connect(list_, &QWidget::customContextMenuRequested, this, &WelcomeWindow::showContextMenu);
    reload();
}

void WelcomeWindow::setSort(Sort sort) {
    sort_ = sort;
    QSettings().setValue(kSortKey, int(sort));
    reload();
}

QStandardItem* WelcomeWindow::groupItem(const QString& group, QHash<QString, QStandardItem*>& made) {
    if (group.isEmpty()) return nullptr;
    if (QStandardItem* found = made.value(group)) return found;
    auto* item = new QStandardItem(group.section(QLatin1Char('/'), -1));
    item->setData(QStringLiteral("folder"), sidebar::IconRole);
    item->setData(group, kGroupRole);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    QStandardItem* parent = groupItem(group.section(QLatin1Char('/'), 0, -2), made);
    if (parent) parent->appendRow(item);
    else model_->appendRow(item);
    made.insert(group, item);
    return item;
}

// Groups first, as folders, then connections; a search shows only what matches.
void WelcomeWindow::reload() {
    profiles_ = store_.load();
    const QString problems = store_.problems().join(QStringLiteral("\n\n"));
    if (!problems.isEmpty() && problems != shownProblems_) showMessage(tr("Some connections couldn't be loaded"), problems);
    shownProblems_ = problems;
    const QString text = search_->text().trimmed();
    switch (sort_) {
    case Sort::Recent: break;  // load() is most recent first
    case Sort::Name:
        std::stable_sort(profiles_.begin(), profiles_.end(),
                         [](const auto& a, const auto& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
        break;
    case Sort::Tag:
        std::stable_sort(profiles_.begin(), profiles_.end(), [](const auto& a, const auto& b) {
            if (a.label.isEmpty() != b.label.isEmpty()) return !a.label.isEmpty();
            return a.label.compare(b.label, Qt::CaseInsensitive) < 0;
        });
        break;
    }
    QSet<QString> open;
    for (int r = 0; r < model_->rowCount(); ++r) {
        std::function<void(const QModelIndex&)> visit = [&](const QModelIndex& index) {
            if (list_->isExpanded(index)) open.insert(index.data(kGroupRole).toString());
            for (int c = 0; c < model_->rowCount(index); ++c) visit(model_->index(c, 0, index));
        };
        visit(model_->index(r, 0));
    }
    const bool firstFill = model_->rowCount() == 0;
    model_->clear();
    QHash<QString, QStandardItem*> groups;
    if (text.isEmpty())
        for (const QString& group : store_.groups()) groupItem(group, groups);
    int shown = 0;
    for (int i = 0; i < profiles_.size(); ++i) {
        const ConnectionProfile& p = profiles_[i];
        if (!text.isEmpty() && !p.name.contains(text, Qt::CaseInsensitive) && !p.host.contains(text, Qt::CaseInsensitive) &&
            !p.label.contains(text, Qt::CaseInsensitive) && !p.database.contains(text, Qt::CaseInsensitive))
            continue;
        auto* item = new QStandardItem(p.name);
        item->setData(QStringLiteral("database"), sidebar::IconRole);
        item->setData(p.color, sidebar::TagRole);
        item->setData(p.label, sidebar::CountRole);  // the tag, on the right
        item->setData(i, kProfileRole);
        item->setToolTip(p.user.isEmpty() ? p.host + QLatin1Char('/') + p.database
                                          : p.user + QLatin1Char('@') + p.host + QLatin1Char('/') + p.database);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        if (QStandardItem* parent = groupItem(p.group, groups)) parent->appendRow(item);
        else model_->appendRow(item);
        ++shown;
    }
    // Groups stay as they were; a search or the first look opens them all.
    for (auto it = groups.begin(); it != groups.end(); ++it)
        if (firstFill || !text.isEmpty() || open.contains(it.key())) list_->expand(it.value()->index());
    const bool none = profiles_.isEmpty() && groups.isEmpty();
    empty_->setVisible(none);
    list_->setVisible(!none);
    if (!none && shown == 0 && !text.isEmpty()) {
        auto* item = new QStandardItem(tr("No connections match “%1”").arg(text));
        item->setFlags(Qt::NoItemFlags);
        model_->appendRow(item);
    }
}

void WelcomeWindow::loadSecrets(const ConnectionProfile& profile, std::function<void(ConnectParams, QString)> done) {
    readSecrets(profile, std::move(done));
}

void WelcomeWindow::prepare(const ConnectionProfile& profile, uikit::FramelessWindow* host,
                            std::function<void(std::optional<ConnectParams>, QString)> done) {
    // Commands someone else wrote are shown, and run only on a yes.
    if (passwordsource::needsApproval(profile)) {
        auto* confirm = new ConfirmSheet(host);
        confirm->setObjectName(QStringLiteral("CommandApproval"));
        confirm->ask(tr("Run the commands of %1?").arg(profile.name),
                     tr("This connection came from a file or a shared folder. Connecting runs:\n\n%1\n\n"
                        "Run them only if you trust where it came from.")
                         .arg(passwordsource::describeCommands(profile)),
                     {tr("Cancel"), tr("Run and Connect")}, [confirm, profile, host, done](int choice) {
            confirm->deleteLater();
            if (choice != 1) {
                done(std::nullopt, {});
                return;
            }
            passwordsource::approve(profile);
            prepare(profile, host, done);
        });
        return;
    }
    readSecrets(profile, [host, done](const ConnectParams& params, const QString& error) {
        askThenResolve(params, error, host, done);
    });
}

// Ask Every Time prompts here, for the database and the SSH password; then a command's
// password is fetched.
void WelcomeWindow::askThenResolve(ConnectParams params, const QString& error, uikit::FramelessWindow* host,
                                   std::function<void(std::optional<ConnectParams>, QString)> done) {
    const ConnectionProfile profile = params.profile;
    {
        const auto resolveAll = [host, done](const ConnectParams& ready) {
            passwordsource::resolve(ready, host, [done](const ConnectParams& resolved, const QString& failed) {
                if (failed.isEmpty()) done(resolved, {});
                else done(std::nullopt, failed);
            });
        };
        // The SSH password asked for too, when it's set to Ask Every Time.
        const auto finish = [profile, host, done, resolveAll](ConnectParams ready) {
            if (!profile.ssh.enabled || profile.ssh.useKey || profile.ssh.passwordMode != rowan::PasswordMode::Ask) {
                resolveAll(ready);
                return;
            }
            auto* prompt = new PromptSheet(host);
            prompt->setObjectName(QStringLiteral("SshPasswordPrompt"));
            prompt->ask(tr("SSH password for %1").arg(profile.name), tr("%1 on %2").arg(profile.ssh.user, profile.ssh.host), tr("Password"),
                        {}, true, tr("Connect"), [prompt, ready, resolveAll, done](bool ok, const QString& secret) mutable {
                prompt->deleteLater();
                if (!ok) {
                    done(std::nullopt, {});
                    return;
                }
                ready.sshSecret = secret;
                resolveAll(ready);
            }, true);
        };
        if (profile.passwordMode != rowan::PasswordMode::Ask) {
            if (!error.isEmpty()) {
                done(params, error);  // no keychain: open anyway and let the server say what's missing
                return;
            }
            finish(params);
            return;
        }
        auto* prompt = new PromptSheet(host);
        prompt->setObjectName(QStringLiteral("PasswordPrompt"));
        prompt->ask(tr("Password for %1").arg(profile.name),
                    profile.user.isEmpty() ? QString() : tr("%1 on %2").arg(profile.user, profile.host), tr("Password"), {}, true,
                    tr("Connect"), [prompt, params, finish, done](bool ok, const QString& password) mutable {
            prompt->deleteLater();
            if (!ok) {
                done(std::nullopt, {});
                return;
            }
            params.password = password;
            finish(params);
        }, true);
    }
}

void WelcomeWindow::openForm(const QString& profileId) {
    if (profileId.isEmpty()) {
        sheet_->present();
        return;
    }
    for (const ConnectionProfile& profile : store_.load())
        if (profile.id == profileId) {
            loadSecrets(profile, [this](const ConnectParams& params, const QString&) {
                sheet_->present(params.profile, params.password, params.sslKeyPassword, params.sshSecret);
            });
            return;
        }
}

void WelcomeWindow::openProfile(const ConnectionProfile& profile, bool newWindow) {
    prepare(profile, this, [this, profile, newWindow](std::optional<ConnectParams> params, const QString& error) {
        if (!params) {
            if (!error.isEmpty()) showMessage(tr("Couldn't open %1").arg(profile.name), error);
            return;
        }
        store_.touch(profile.id);
        if (newWindow) emit newWindowRequested(*params);
        else emit connectRequested(*params);
    });
}

void WelcomeWindow::saveAndConnect(ConnectParams params) { save(std::move(params), true); }

// The profile to the file, its secrets to the keychain: the password only when
// the keychain is where it comes from.
void WelcomeWindow::save(ConnectParams params, bool connectAfter) {
    if (!store_.upsert(params.profile)) {
        const QStringList problems = store_.problems();
        showMessage(tr("Couldn't save %1").arg(params.profile.name),
                    problems.isEmpty() ? tr("The connections file couldn't be written.") : problems.join(QStringLiteral("\n\n")));
        return;
    }
    if (connectAfter) store_.touch(params.profile.id);
    const ConnectParams copy = params;
    const QString password = copy.profile.passwordMode == rowan::PasswordMode::Keychain ? copy.password : QString();
    writeOrRemove(copy.profile.id, password, [this, copy, connectAfter](bool, const QString&) {
        writeOrRemove(keySecret(copy.profile.id), copy.sslKeyPassword, [this, copy, connectAfter](bool, const QString&) {
            const bool keepSsh = copy.profile.ssh.useKey || copy.profile.ssh.passwordMode == rowan::PasswordMode::Keychain;
            writeOrRemove(sshSecret(copy.profile.id), keepSsh ? copy.sshSecret : QString(), [this, copy, connectAfter](bool, const QString&) {
                // A keychain failure only costs re-entering the password next time.
                reload();
                emit profileSaved(copy);
                if (!connectAfter) return;
                // Connect from the form asks for an Ask Every Time password as opening it from the list does.
                askThenResolve(copy, {}, this, [this, copy](std::optional<ConnectParams> resolved, const QString& error) {
                    if (resolved) emit connectRequested(*resolved);
                    else if (!error.isEmpty()) showMessage(tr("Couldn't open %1").arg(copy.profile.name), error);
                });
            });
        });
    });
}

void WelcomeWindow::showMessage(const QString& title, const QString& text) {
    confirm_->ask(title, text, {tr("OK")}, [](int) {});
}

void WelcomeWindow::newGroup(const QString& parent) {
    prompt_->ask(parent.isEmpty() ? tr("New Group") : tr("New Group in %1").arg(parent), {}, tr("Name"), {}, false, tr("Create"),
                 [this, parent](bool ok, const QString& name) {
        if (!ok) return;
        QString clean = name.trimmed();
        clean.replace(QLatin1Char('/'), QLatin1Char('-'));  // a slash would nest it
        store_.addGroup(parent.isEmpty() ? clean : parent + QLatin1Char('/') + clean);
        reload();
    });
}

void WelcomeWindow::moveToGroup(const QString& profileId, const QString& group) {
    for (ConnectionProfile profile : store_.load()) {
        if (profile.id != profileId || profile.group == group) continue;
        profile.group = group;
        store_.upsert(profile);
    }
    reload();
}

void WelcomeWindow::duplicate(const ConnectionProfile& profile) {
    const bool unapproved = passwordsource::needsApproval(profile);
    loadSecrets(profile, [this, unapproved](ConnectParams params, const QString&) {
        params.profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (unapproved) passwordsource::markImported(params.profile.id);  // a copy doesn't skip the question
        params.profile.lastUsed = 0;
        params.profile.name = tr("%1 copy").arg(params.profile.name);
        save(params, false);
    });
}

void WelcomeWindow::remove(const ConnectionProfile& profile) {
    // Its passwords go only once it's really gone from the file.
    if (store_.remove(profile.id)) {
        for (const QString& key : {profile.id, keySecret(profile.id), sshSecret(profile.id)}) secrets::remove(key, nullptr);
    } else {
        // Every time, not only the first: the load notice may be long gone.
        const QStringList problems = store_.problems();
        showMessage(tr("Couldn't delete %1").arg(profile.name),
                    problems.isEmpty()
                        ? tr("The connections file couldn't be written.")
                        : tr("It may also be in a connections file Rowan can't read, so it and its passwords are kept "
                             "until that file is fixed.\n\n%1")
                              .arg(problems.join(QStringLiteral("\n\n"))));
    }
    reload();
}

void WelcomeWindow::removeGroup(const QString& group) {
    int count = 0;
    for (const ConnectionProfile& p : store_.load())
        if (p.group == group || p.group.startsWith(group + QLatin1Char('/'))) ++count;
    const auto drop = [this, group] {
        for (const QString& id : store_.removeGroup(group))
            for (const QString& key : {id, keySecret(id), sshSecret(id)}) secrets::remove(key, nullptr);
        reload();
    };
    if (count == 0) {
        drop();
        return;
    }
    confirm_->ask(tr("Delete %1?").arg(group.section(QLatin1Char('/'), -1)),
                  count == 1 ? tr("Its connection is deleted too, with its saved password.")
                             : tr("Its %1 connections are deleted too, with their saved passwords.").arg(count),
                  {tr("Cancel"), tr("Delete")}, [drop](int choice) {
        if (choice == 1) drop();
    }, 1);
}

// The URL fills in a new connection to check; nothing is saved until Save or Connect.
void WelcomeWindow::importUrl(const QString& url) {
    const rowan::connectionurl::Parsed parsed = rowan::connectionurl::parse(url);
    if (!parsed.ok()) {
        showMessage(tr("That URL didn't work"), parsed.error);
        return;
    }
    sheet_->present(parsed.params.profile, parsed.params.password, {}, parsed.params.sshSecret);
    // Importing a server that's already saved is usually a mistake; say which one it is.
    const ConnectionProfile& p = parsed.params.profile;
    for (const ConnectionProfile& known : store_.load())
        if (known.host.compare(p.host, Qt::CaseInsensitive) == 0 && known.port == p.port && known.user == p.user &&
            known.database == p.database && known.ssh.enabled == p.ssh.enabled) {
            sheet_->showNote(tr("%1 already connects to this server as %2. Saving makes a second connection.")
                                 .arg(known.name, p.user.isEmpty() ? tr("the same user") : p.user));
            break;
        }
}

// The clipboard fills the field only when it holds a connection URL.
QString WelcomeWindow::clipboardUrl() {
    const QString text = QGuiApplication::clipboard()->text().trimmed();
    static const QRegularExpression url(QStringLiteral(R"(^postgres(ql)?(\+ssh)?://\S+$)"),
                                        QRegularExpression::CaseInsensitiveOption);
    return url.match(text).hasMatch() ? text : QString();
}

void WelcomeWindow::askImportUrl() {
    prompt_->ask(tr("Import from URL"), tr("Paste a connection URL. You can check it before it's saved."),
                 QStringLiteral("postgresql://user@host:5432/database"), clipboardUrl(), false, tr("Import"),
                 [this](bool ok, const QString& url) {
        if (ok) importUrl(url);
    });
}

void WelcomeWindow::importFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        showMessage(tr("Couldn't open the file"), file.errorString());
        return;
    }
    const QByteArray data = file.readAll();
    const rowan::connectionfile::Contents contents = rowan::connectionfile::read(data);
    if (!contents.ok() && !contents.needsPassword) {
        showMessage(tr("Couldn't import"), contents.error);
        return;
    }
    if (!contents.needsPassword) {
        finishImport(contents);
        return;
    }
    askFilePassword(data, contents, tr("Type the password the connections were exported with, or leave it empty to "
                                       "import them without their passwords."));
}

// Its passwords are locked: the file's own password opens them; none imports the
// connections without them. A wrong one says so and asks again.
void WelcomeWindow::askFilePassword(const QByteArray& data, const rowan::connectionfile::Contents& locked,
                                    const QString& hint) {
    prompt_->ask(tr("This file's passwords are locked"), hint, tr("The password it was exported with"), {}, true,
                 tr("Import"), [this, data, locked](bool ok, const QString& password) {
        if (!ok) return;
        if (password.isEmpty()) {
            rowan::connectionfile::Contents without = locked;
            without.hasSecrets = false;
            finishImport(without);
            return;
        }
        // The key takes a moment to derive, so off the UI thread.
        auto* watcher = new QFutureWatcher<rowan::connectionfile::Contents>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, data, locked] {
            const rowan::connectionfile::Contents opened = watcher->result();
            watcher->deleteLater();
            if (opened.ok()) finishImport(opened);
            else if (!opened.needsPassword) showMessage(tr("Couldn't import"), opened.error);  // another password won't help
            else askFilePassword(data, locked, tr("That password doesn't open this file. Try again, or leave it empty "
                                                  "to import the connections without their passwords."));
        });
        watcher->setFuture(QtConcurrent::run([data, password] { return rowan::connectionfile::read(data, password); }));
    }, true);
}

// A name already in the list gets a number, as a copied file does: "Prod", "Prod 2".
QString WelcomeWindow::freeName(const QString& name, const QSet<QString>& taken) {
    if (!taken.contains(name)) return name;
    for (int n = 2;; ++n) {
        const QString numbered = tr("%1 %2").arg(name).arg(n);
        if (!taken.contains(numbered)) return numbered;
    }
}

void WelcomeWindow::finishImport(const rowan::connectionfile::Contents& contents) {
    for (const QString& group : contents.groups) store_.addGroup(group);
    QSet<QString> taken;
    for (const ConnectionProfile& known : store_.load()) taken.insert(known.name);
    for (const auto& entry : contents.connections) {
        ConnectParams params = entry.params;
        params.profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        params.profile.name = freeName(params.profile.name, taken);
        taken.insert(params.profile.name);
        // Its commands are the file's: they're shown and asked about before the first connect.
        if (passwordsource::hasCommands(params.profile)) passwordsource::markImported(params.profile.id);
        save(params, false);
    }
    const int count = int(contents.connections.size());
    const QString imported = count == 1 ? tr("Imported 1 connection.") : tr("Imported %1 connections.").arg(count);
    showNotice(contents.hasSecrets || count == 0
                   ? imported
                   : imported + QLatin1Char(' ') + tr("Rowan asks for their passwords on first connect."));
}

// Done, and nothing to decide: said quietly under the list, then gone.
void WelcomeWindow::showNotice(const QString& text, const QString& detail) {
    notice_->setText(text);
    notice_->setToolTip(detail);
    notice_->show();
    noticeTimer_->start();
}

void WelcomeWindow::askExport(const QList<ConnectionProfile>& profiles, const QString& name) {
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Export Connections"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(name + QStringLiteral(".rowanconnection")),
        kFileFilter);
    if (!path.isEmpty()) exportConnections(profiles, path);
}

// A password for the file takes the passwords along, encrypted; none leaves them out.
void WelcomeWindow::exportConnections(const QList<ConnectionProfile>& profiles, const QString& path) {
    prompt_->ask(tr("Export %1").arg(profiles.size() == 1 ? profiles.first().name : tr("%1 connections").arg(profiles.size())),
                 tr("To take the passwords along, give the file a password; they're encrypted with it. "
                    "Leave it empty to leave them out. Certificate and key files stay here either way."),
                 tr("File password (optional)"), {}, true, tr("Export"), [this, profiles, path](bool ok, const QString& password) {
        if (!ok) return;
        auto entries = std::make_shared<QList<rowan::connectionfile::Entry>>();
        auto left = std::make_shared<int>(int(profiles.size()));
        QStringList groups;
        for (const QString& group : store_.groups())
            for (const ConnectionProfile& p : profiles)
                if (!p.group.isEmpty() && (p.group == group || p.group.startsWith(group + QLatin1Char('/'))) &&
                    !groups.contains(group))
                    groups.append(group);
        const auto write = [this, entries, groups, password, path] {
            QFile file(path);
            const QByteArray data = rowan::connectionfile::write(*entries, groups, password);
            if (data.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
                showMessage(tr("Couldn't export"), file.errorString());
            else
                showNotice(tr("Exported to %1.").arg(QFileInfo(path).fileName()), QDir::toNativeSeparators(path));
        };
        if (profiles.isEmpty()) {
            write();
            return;
        }
        for (const ConnectionProfile& profile : profiles) {
            loadSecrets(profile, [entries, left, write, password](ConnectParams params, const QString&) {
                if (password.isEmpty()) params.password = params.sslKeyPassword = params.sshSecret = QString();
                entries->append({params});
                if (--*left == 0) write();
            });
        }
    }, true);
}

void WelcomeWindow::copyUrl(const ConnectionProfile& profile) {
    confirm_->ask(tr("Copy %1 as a URL?").arg(profile.name),
                  tr("With the password, anyone who sees the URL can sign in."),
                  {tr("Cancel"), tr("With Password"), tr("Without Password")}, [this, profile](int choice) {
        if (choice <= 0) return;
        loadSecrets(profile, [choice](const ConnectParams& params, const QString&) {
            QGuiApplication::clipboard()->setText(rowan::connectionurl::format(params, choice == 1));
        });
    });
}

void WelcomeWindow::showNewMenu(QWidget* anchor) {
    QMenu menu(this);
    addListActions(&menu);
    menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

// New, Import Connection, Export Connections and Sort By, in the list's menus.
void WelcomeWindow::addListActions(QMenu* into) {
    QMenu* added = into->addMenu(tr("New"));
    added->setObjectName(QStringLiteral("WelcomeNewMenu"));
    added->addAction(tr("Connection…"), this, [this] { sheet_->present(); });
    added->addAction(tr("Group…"), this, [this] { newGroup(); });
    QMenu* import = into->addMenu(tr("Import Connection"));
    import->addAction(tr("From URL…"), this, &WelcomeWindow::askImportUrl);
    import->addAction(tr("From File…"), this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Import Connections"), {},
                                                          tr("Rowan Connections (*.rowanconnection);;All Files (*)"));
        if (!path.isEmpty()) importFile(path);
    });
    QMenu* exporting = into->addMenu(tr("Export Connections"));
    exporting->setObjectName(QStringLiteral("ExportConnectionsMenu"));
    exporting->addAction(tr("Export All…"), this, [this] { askExport(store_.load(), tr("Connections")); })
        ->setEnabled(!profiles_.isEmpty());
    QMenu* sort = into->addMenu(tr("Sort By"));
    for (const auto& [option, title] : {std::pair{Sort::Recent, tr("Recently Used")}, std::pair{Sort::Name, tr("Name")},
                                        std::pair{Sort::Tag, tr("Tag")}}) {
        QAction* action = sort->addAction(title, this, [this, option] { setSort(option); });
        action->setCheckable(true);
        action->setChecked(sort_ == option);
    }
}

void WelcomeWindow::showContextMenu(const QPoint& pos) {
    const QModelIndex index = list_->indexAt(pos);
    QMenu menu(this);
    if (index.data(kProfileRole).isValid()) {
        const ConnectionProfile profile = profiles_[index.data(kProfileRole).toInt()];
        menu.addAction(tr("Connect"), this, [this, profile] { openProfile(profile); });
        menu.addAction(tr("Open in New Window"), this, [this, profile] { openProfile(profile, true); });
        menu.addSeparator();
        menu.addAction(tr("Edit…"), this, [this, profile] {
            loadSecrets(profile, [this](const ConnectParams& params, const QString&) {
                sheet_->present(params.profile, params.password, params.sslKeyPassword, params.sshSecret);
            });
        });
        menu.addAction(tr("Duplicate"), this, [this, profile] { duplicate(profile); });
        menu.addAction(tr("Copy as URL"), this, [this, profile] { copyUrl(profile); });
        QMenu* move = menu.addMenu(tr("Move to Group"));
        move->addAction(tr("No Group"), this, [this, profile] { moveToGroup(profile.id, {}); })->setEnabled(!profile.group.isEmpty());
        const QStringList groups = store_.groups();
        if (!groups.isEmpty()) move->addSeparator();
        for (const QString& group : groups)
            move->addAction(uikit::menuText(group), this, [this, profile, group] { moveToGroup(profile.id, group); })
                ->setEnabled(group != profile.group);
        menu.addSeparator();
        addListActions(&menu);
        if (QMenu* exporting = menu.findChild<QMenu*>(QStringLiteral("ExportConnectionsMenu")))
            exporting->addAction(tr("Export This Connection…"), this, [this, profile] { askExport({profile}, profile.name); });
        menu.addSeparator();
        menu.addAction(tr("Delete"), this, [this, profile] {
            confirm_->ask(tr("Delete %1?").arg(profile.name), tr("Its saved password goes too."), {tr("Cancel"), tr("Delete")},
                          [this, profile](int choice) {
                if (choice == 1) remove(profile);
            }, 1);
        });
    } else if (index.data(kGroupRole).isValid()) {
        const QString group = index.data(kGroupRole).toString();
        menu.addAction(tr("New Connection Here"), this, [this, group] {
            ConnectionProfile profile;
            profile.group = group;
            sheet_->present(profile);
        });
        menu.addAction(tr("New Group Inside"), this, [this, group] { newGroup(group); });
        menu.addAction(tr("Edit…"), this, [this, group] {
            prompt_->ask(tr("Rename Group"), {}, tr("Name"), group.section(QLatin1Char('/'), -1), false, tr("Rename"),
                         [this, group](bool ok, const QString& name) {
                if (!ok) return;
                const QString parent = group.section(QLatin1Char('/'), 0, -2);
                QString clean = name.trimmed();
                clean.replace(QLatin1Char('/'), QLatin1Char('-'));
                store_.renameGroup(group, parent.isEmpty() ? clean : parent + QLatin1Char('/') + clean);
                reload();
            });
        });
        menu.addSeparator();
        addListActions(&menu);
        if (QMenu* exporting = menu.findChild<QMenu*>(QStringLiteral("ExportConnectionsMenu")))
            exporting->addAction(tr("Export This Group…"), this, [this, group] {
                QList<ConnectionProfile> inside;
                for (const ConnectionProfile& p : store_.load())
                    if (p.group == group || p.group.startsWith(group + QLatin1Char('/'))) inside.append(p);
                askExport(inside, group.section(QLatin1Char('/'), -1));
            });
        menu.addSeparator();
        menu.addAction(tr("Delete"), this, [this, group] { removeGroup(group); });
    } else {
        showNewMenu(list_);
        return;
    }
    menu.exec(list_->viewport()->mapToGlobal(pos));
}

// A connection drags onto a group, or onto empty space for no group.
bool WelcomeWindow::listEvent(QEvent* event) {
    {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            const QModelIndex index = list_->indexAt(mouse->position().toPoint());
            dragging_.clear();
            if (mouse->button() == Qt::LeftButton && index.data(kProfileRole).isValid()) {
                dragging_ = profiles_[index.data(kProfileRole).toInt()].id;
                pressAt_ = mouse->position().toPoint();
            }
        } else if (event->type() == QEvent::MouseMove && !dragging_.isEmpty()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if ((mouse->position().toPoint() - pressAt_).manhattanLength() >= QApplication::startDragDistance()) {
                list_->viewport()->setCursor(Qt::DragMoveCursor);
                const QModelIndex over = list_->indexAt(mouse->position().toPoint());
                if (over.data(kGroupRole).isValid()) list_->setCurrentIndex(over);
                else list_->clearSelection();
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease && !dragging_.isEmpty()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            const QString id = std::exchange(dragging_, QString());
            const bool dragged = (mouse->position().toPoint() - pressAt_).manhattanLength() >= QApplication::startDragDistance();
            list_->viewport()->unsetCursor();
            if (dragged) {
                const QModelIndex over = list_->indexAt(mouse->position().toPoint());
                QString group = over.data(kGroupRole).toString();
                // Dropped on a connection: it joins that connection's group.
                if (over.data(kProfileRole).isValid()) group = profiles_[over.data(kProfileRole).toInt()].group;
                moveToGroup(id, group);
                return true;
            }
        }
    }
    return false;
}

// A .sql file in the SQL Viewer, without a connection (Ctrl+O here).
// Esc clears a search first; then it asks to be put away. Only the app knows whether
// there's a window behind it to go back to.
void WelcomeWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier) {
        if (!search_->text().isEmpty()) search_->clear();
        else emit dismissRequested();
        return;
    }
    FramelessWindow::keyPressEvent(event);
}
void WelcomeWindow::openSqlFile() {
    const QString start = QSettings().value(QStringLiteral("files/lastFolder"),
                                            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
    const QString path = QueryView::fileChooser()(false, start);
    if (path.isEmpty()) return;
    QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
    SqlViewer::open(path);
}
