#include "BackupWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QFontMetricsF>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include "ConnectionTags.h"
#include "HostKeyPrompt.h"
#include "Jobs.h"
#include "PgDriver.h"
#include "ProfileStore.h"
#include "QuerySheets.h"
#include "WelcomeWindow.h"
#include "tunnel/SshTunnel.h"
#include "uikit/Sidebar.h"
#include "uikit/StatusBar.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"
#include "uikit/Style.h"

using rowan::ConnectParams;
using rowan::ConnectionProfile;
using rowan::Session;
using uikit::FontRole;
using uikit::Token;
namespace backup = rowan::backup;
namespace metric = uikit::metric;

namespace {

// Rows as wide as the list, however long their text: a long name ends in an
// ellipsis inside the list instead of running under its edge.
class FitWidthDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        return {0, QStyledItemDelegate::sizeHint(option, index).height()};
    }
};

constexpr QSize kWindowSize(920, 640);
constexpr int kConnectionsWidth = metric::sidebarWidth;
constexpr int kDatabasesWidth = 220;
constexpr int kDotSize = 10;
constexpr int kIdRole = Qt::UserRole + 1;
constexpr int kLogLines = 5000;  // a long verbose run keeps its tail

struct ToolCache {
    bool known = false;
    bool finding = false;
    QList<backup::DumpTool> tools;
    QList<QPointer<BackupWindow>> waiting;
};

ToolCache& toolCache() {
    static ToolCache cache;
    return cache;
}

QList<QPointer<BackupWindow>>& windows() {
    static QList<QPointer<BackupWindow>> list;
    return list;
}

// A tag's dot in an icon-sized box, with room before the name. Lowered to the
// middle of the name's lowercase letters, not its line box, which reads as too high.
QIcon dot(const QString& tag, const QFont& font) {
    const QFontMetricsF fm(font);
    const qreal lift = (fm.ascent() - fm.xHeight() / 2) - (fm.ascent() + fm.descent()) / 2;
    const qreal dpr = qApp->devicePixelRatio();
    const QSize box(metric::icon, metric::icon);
    QPixmap pixmap(box * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(tag.isEmpty() ? uikit::color(Token::TextTertiary) : uikit::Theme::instance().tagColor(tag));
    p.drawEllipse(QRectF(0, (box.height() - kDotSize) / 2.0 + lift, kDotSize, kDotSize));
    return QIcon(pixmap);
}


}  // namespace

std::function<QString(BackupWindow::Mode, const QString&)>& BackupWindow::fileChooser() {
    static std::function<QString(Mode, const QString&)> chooser = [](Mode mode, const QString& suggested) {
        if (mode == Mode::Backup)
            return QFileDialog::getExistingDirectory(QApplication::activeWindow(), tr("Choose Where to Save the Backup"), suggested);
        return QFileDialog::getOpenFileName(QApplication::activeWindow(), tr("Choose a Backup to Restore"), suggested,
                                            tr("Backups (*.dump *.backup *.tar *.sql *.gz toc.dat);;All Files (*)"));
    };
    return chooser;
}

void BackupWindow::setTools(const QList<backup::DumpTool>& tools) {
    ToolCache& cache = toolCache();
    cache.tools = tools;
    cache.known = true;
    for (const QPointer<BackupWindow>& w : std::as_const(windows()))
        if (w) {
            w->tools_ = tools;
            w->toolsKnown_ = true;
            w->fillVersions();
        }
}

BackupWindow* BackupWindow::open(Mode mode, Session::DriverFactory factory, const QString& profileId, const QString& database) {
    BackupWindow* window = nullptr;
    for (const QPointer<BackupWindow>& w : std::as_const(windows()))
        if (w && w->mode_ == mode) window = w;
    if (!window) {
        window = new BackupWindow(mode, std::move(factory));
        windows().append(window);
    }
    if (!profileId.isEmpty() && !window->isRunning()) window->selectConnection(profileId, database);
    window->show();
    window->raise();
    window->activateWindow();
    return window;
}

BackupWindow::BackupWindow(Mode mode, Session::DriverFactory factory)
    : mode_(mode), factory_(std::move(factory)), run_(new backup::Run(this)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName(mode == Mode::Backup ? QStringLiteral("BackupWindow") : QStringLiteral("RestoreWindow"));
    setWindowTitle(mode == Mode::Backup ? tr("Backup") : tr("Restore"));
    statusBar()->hide();
    titleBar()->setFixedHeight(metric::titleBarCompact);  // no toolbar here, as in the welcome window
    resize(kWindowSize);
    confirm_ = new ConfirmSheet(this);
    prompt_ = new PromptSheet(this);

    // Left: the connections.
    auto* left = new QWidget(this);
    left->setAttribute(Qt::WA_TranslucentBackground);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(metric::s12, metric::s12, metric::s8, metric::s12);
    leftLayout->setSpacing(metric::s8);
    auto* connectionsLabel = new QLabel(tr("CONNECTIONS"), left);
    connectionsLabel->setFont(uikit::font(FontRole::SectionLabel));
    connectionsLabel->setProperty("role", "secondary");
    connections_ = new QListWidget(left);
    connections_->setObjectName(QStringLiteral("BackupConnections"));
    connections_->setAccessibleName(tr("Connections"));
    connections_->setProperty("pane", true);
    connections_->setFrameShape(QFrame::NoFrame);
    connections_->setAttribute(Qt::WA_TranslucentBackground);
    connections_->viewport()->setAutoFillBackground(false);
    connections_->setIconSize(QSize(metric::icon, metric::icon));
    // Long names end in an ellipsis inside the list, not under its edge.
    connections_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connections_->setTextElideMode(Qt::ElideRight);
    connections_->setItemDelegate(new FitWidthDelegate(connections_));
    leftLayout->addWidget(connectionsLabel);
    leftLayout->addWidget(connections_, 1);
    sidebar()->setFixedWidth(kConnectionsWidth);
    sidebar()->setContent(left);

    // Right: database, tool and options, then the tool's output.
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    title_ = new QLabel(page);
    title_->setFont(uikit::font(FontRole::Title));

    auto* databaseColumn = new QVBoxLayout;
    databaseColumn->setSpacing(metric::s8);
    auto* databaseLabel = new QLabel(tr("DATABASE"), page);
    databaseLabel->setFont(uikit::font(FontRole::SectionLabel));
    databaseLabel->setProperty("role", "secondary");
    databases_ = new QListWidget(page);
    databases_->setObjectName(QStringLiteral("BackupDatabases"));
    databases_->setAccessibleName(tr("Database"));
    databases_->setProperty("pane", true);
    databases_->setFixedWidth(kDatabasesWidth);
    databases_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    databases_->setTextElideMode(Qt::ElideRight);
    databases_->setItemDelegate(new FitWidthDelegate(databases_));
    databaseColumn->addWidget(databaseLabel);
    databaseColumn->addWidget(databases_, 1);
    if (mode == Mode::Restore) {
        newDatabase_ = new QPushButton(tr("New Database…"), page);
        newDatabase_->setObjectName(QStringLiteral("RestoreNewDatabase"));
        databaseColumn->addWidget(newDatabase_);
        connect(newDatabase_, &QPushButton::clicked, this, &BackupWindow::newDatabase);
    }

    version_ = new QComboBox(page);
    version_->setObjectName(QStringLiteral("BackupVersion"));
    version_->setAccessibleName(tr("Version"));
    options_ = new QLineEdit(page);
    options_->setObjectName(QStringLiteral("BackupOptions"));
    options_->setAccessibleName(tr("Options"));
    options_->setFont(uikit::font(FontRole::Data));
    auto* addOption = new QPushButton(tr("Add Option…"), page);
    addOption->setObjectName(QStringLiteral("BackupAddOption"));
    auto* optionRow = new QHBoxLayout;
    optionRow->setSpacing(metric::s8);
    optionRow->addWidget(options_, 1);
    optionRow->addWidget(addOption);
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(metric::s12);
    form->setVerticalSpacing(metric::s8);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->addRow(tr("Version"), version_);
    form->addRow(tr("Options"), optionRow);
    if (mode == Mode::Backup) {
        name_ = new QLineEdit(page);
        name_->setObjectName(QStringLiteral("BackupFileName"));
        name_->setAccessibleName(tr("File name"));
        auto* customize = new QPushButton(tr("Customize…"), page);
        customize->setObjectName(QStringLiteral("BackupCustomize"));
        auto* nameRow = new QHBoxLayout;
        nameRow->setSpacing(metric::s8);
        nameRow->addWidget(name_, 1);
        nameRow->addWidget(customize);
        gzip_ = new QCheckBox(tr("Compress file using Gzip"), page);
        gzip_->setObjectName(QStringLiteral("BackupGzip"));
        form->addRow(tr("File name"), nameRow);
        form->addRow(QString(), gzip_);
        connect(customize, &QPushButton::clicked, this, &BackupWindow::showCustomize);
        connect(name_, &QLineEdit::textChanged, this, &BackupWindow::updateState);
        connect(gzip_, &QCheckBox::toggled, this, &BackupWindow::updateState);
    }
    auto* formColumn = new QVBoxLayout;
    uikit::centerFormLabels(form);
    formColumn->addLayout(form);
    formColumn->addStretch();
    auto* top = new QHBoxLayout;
    top->setSpacing(metric::s24);
    top->addLayout(databaseColumn);
    top->addLayout(formColumn, 1);

    log_ = new QPlainTextEdit(page);
    log_->setObjectName(QStringLiteral("BackupLog"));
    log_->setAccessibleName(tr("Output"));
    log_->setReadOnly(true);
    log_->setProperty("pane", true);
    log_->setFont(uikit::font(FontRole::Data));
    log_->setMaximumBlockCount(kLogLines);
    log_->setPlaceholderText(mode == Mode::Backup ? tr("pg_dump's output shows here while it runs.")
                                                  : tr("pg_restore's output shows here while it runs."));
    status_ = new QLabel(page);
    status_->setObjectName(QStringLiteral("BackupStatus"));
    status_->setWordWrap(true);
    cancel_ = new QPushButton(tr("Cancel"), page);
    cancel_->setObjectName(QStringLiteral("BackupCancel"));
    cancel_->hide();
    background_ = new QPushButton(tr("Run in Background"), page);
    background_->setObjectName(QStringLiteral("BackupBackground"));
    background_->hide();
    start_ = new QPushButton(mode == Mode::Backup ? tr("Start Backup…") : tr("Start Restore…"), page);
    start_->setObjectName(QStringLiteral("BackupStart"));
    start_->setProperty("primary", true);
    start_->setDefault(true);
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(metric::s8);
    bottom->addWidget(status_, 1);
    bottom->addWidget(cancel_);
    bottom->addWidget(background_);
    bottom->addWidget(start_);

    layout->addWidget(title_);
    layout->addLayout(top, 3);
    layout->addWidget(log_, 2);
    layout->addLayout(bottom);
    setContent(page);

    connect(connections_, &QListWidget::currentRowChanged, this, &BackupWindow::connectionPicked);
    connect(databases_, &QListWidget::currentRowChanged, this, &BackupWindow::updateState);
    connect(version_, &QComboBox::currentIndexChanged, this, &BackupWindow::updateState);
    connect(options_, &QLineEdit::textChanged, this, &BackupWindow::updateState);
    connect(addOption, &QPushButton::clicked, this, &BackupWindow::showAddOption);
    connect(start_, &QPushButton::clicked, this, &BackupWindow::start);
    connect(cancel_, &QPushButton::clicked, this, &BackupWindow::cancel);
    connect(run_, &backup::Run::output, this, [this](const QString& line) {
        log_->appendPlainText(line);
        // pg_dump doesn't say how far along it is; its latest line does instead.
        if (job_) job_->setProgress(-1, line);
    });
    connect(background_, &QPushButton::clicked, this, &BackupWindow::runInBackground);
    connect(run_, &backup::Run::finished, this, &BackupWindow::ended);
    auto* close = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_W), this);
    connect(close, &QShortcut::activated, this, &QWidget::close);

    fillConnections();
    // The tools, found once off the UI thread, for every window after.
    ToolCache& cache = toolCache();
    if (cache.known) {
        tools_ = cache.tools;
        toolsKnown_ = true;
    } else {
        cache.waiting.append(this);
        if (!cache.finding) {
            cache.finding = true;
            auto* watcher = new QFutureWatcher<QList<backup::DumpTool>>(qApp);
            connect(watcher, &QFutureWatcherBase::finished, qApp, [watcher] {
                ToolCache& c = toolCache();
                c.finding = false;
                if (!c.known) BackupWindow::setTools(watcher->result());
                watcher->deleteLater();
            });
            watcher->setFuture(QtConcurrent::run(&backup::findTools));
        }
    }
    updateState();
}

void BackupWindow::fillConnections() {
    profiles_ = rowan::ProfileStore().load();
    std::sort(profiles_.begin(), profiles_.end(), [](const ConnectionProfile& a, const ConnectionProfile& b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    const QSignalBlocker block(connections_);
    connections_->clear();
    for (const ConnectionProfile& p : std::as_const(profiles_)) {
        auto* item = new QListWidgetItem(dot(p.color, connections_->font()), p.name, connections_);
        item->setData(kIdRole, p.id);
        item->setToolTip(p.ssh.enabled ? tr("%1 over SSH").arg(p.host) : p.host);
    }
}

void BackupWindow::selectConnection(const QString& profileId, const QString& database) {
    wantedDatabase_ = database;
    for (int i = 0; i < connections_->count(); ++i)
        if (connections_->item(i)->data(kIdRole).toString() == profileId) {
            if (connections_->currentRow() == i) connectionPicked();
            else connections_->setCurrentRow(i);
            return;
        }
}

// A connection picked: its secrets, then its server's version and databases.
void BackupWindow::connectionPicked() {
    const int row = connections_->currentRow();
    if (session_) session_->deleteLater();
    session_ = nullptr;
    serverMajor_ = 0;
    databases_->clear();
    version_->clear();
    if (row < 0 || row >= profiles_.size()) return;
    profile_ = profiles_[row];
    title_->setText(mode_ == Mode::Backup ? tr("Back up %1").arg(profile_.name) : tr("Restore to %1").arg(profile_.name));
    {
        const QSignalBlocker block(options_);
        options_->setText(QSettings().value(settingsKey(QStringLiteral("options")),
                                            mode_ == Mode::Backup ? backup::defaultBackupOptions() : backup::defaultRestoreOptions()).toString());
    }
    if (name_) {
        const QSignalBlocker block(name_);
        name_->setText(QSettings().value(QStringLiteral("backup/namePattern"), backup::defaultNamePattern()).toString());
        gzip_->setChecked(QSettings().value(settingsKey(QStringLiteral("gzip")), false).toBool());
    }
    setStatus(tr("Connecting to %1…").arg(profile_.name));
    const QString wanted = profile_.id;
    QPointer<BackupWindow> self(this);
    WelcomeWindow::prepare(profile_, this, [self, wanted](std::optional<ConnectParams> params, const QString& error) {
        if (!self || self->profile_.id != wanted) return;  // another was picked meanwhile
        if (!params) {
            self->setStatus(error.isEmpty() ? tr("Not connected.") : error, !error.isEmpty());
            return;
        }
        self->params_ = *params;
        auto* session = new Session(self->factory_, self);
        self->session_ = session;
        connect(session, &Session::opened, self, [self, session](const rowan::ServerInfo& info) {
            if (self->session_ != session) return;
            self->serverMajor_ = backup::serverMajor(info.version);
            session->loadDatabases();
            self->fillVersions();
        });
        connect(session, &Session::openFailed, self, [self, session](const QString& failed) {
            if (self->session_ != session) return;
            self->setStatus(failed, true);
            hostkey::askToTrust(self->confirm_, failed, [self] {
                if (self) self->connectionPicked();
            });
        });
        connect(session, &Session::databasesReady, self, [self, session](const QStringList& names, const QString& failed) {
            if (self->session_ != session) return;
            if (!failed.isEmpty()) {
                self->setStatus(failed, true);
                return;
            }
            const QString pick = !self->wantedDatabase_.isEmpty() ? self->wantedDatabase_ : self->databases_->currentItem()
                                     ? self->databases_->currentItem()->text() : self->profile_.database;
            const QSignalBlocker block(self->databases_);
            self->databases_->clear();
            self->databases_->addItems(names);
            const auto found = self->databases_->findItems(pick, Qt::MatchExactly);
            self->databases_->setCurrentItem(found.isEmpty() ? self->databases_->item(0) : found.first());
            self->wantedDatabase_.clear();
            self->setStatus({});
            self->updateState();
            emit self->ready();
        });
        connect(session, &Session::executed, self, [self, session](const QString&, const QString& failed) {
            if (self->session_ != session) return;
            if (!failed.isEmpty()) self->setStatus(failed, true);
            session->loadDatabases();
        });
        session->open(*params);
    });
}

// Every tool found, the server's own major picked, or what was used last.
void BackupWindow::fillVersions() {
    const QSignalBlocker block(version_);
    version_->clear();
    if (!toolsKnown_ || serverMajor_ == 0) {
        updateState();
        return;
    }
    for (const backup::DumpTool& tool : std::as_const(tools_))
        version_->addItem(tr("PostgreSQL %1").arg(tool.version), tool.major);
    int pick = backup::pickTool(tools_, serverMajor_);
    const int used = QSettings().value(settingsKey(QStringLiteral("version")), 0).toInt();
    for (int i = 0; i < tools_.size(); ++i)
        if (tools_[i].major == used && used >= serverMajor_) pick = i;
    version_->setCurrentIndex(pick >= 0 ? pick : 0);
    updateState();
    if (session_ && databases_->count() > 0) emit ready();
}

QString BackupWindow::settingsKey(const QString& name) const {
    return QStringLiteral("%1/%2/%3").arg(mode_ == Mode::Backup ? QStringLiteral("backup") : QStringLiteral("restore"), profile_.id, name);
}

void BackupWindow::remember() {
    QSettings settings;
    settings.setValue(settingsKey(QStringLiteral("options")), options_->text().trimmed());
    if (version_->currentIndex() >= 0) settings.setValue(settingsKey(QStringLiteral("version")), version_->currentData().toInt());
    if (name_) {
        settings.setValue(QStringLiteral("backup/namePattern"), name_->text().trimmed());
        settings.setValue(settingsKey(QStringLiteral("gzip")), gzip_->isChecked());
    }
}

void BackupWindow::setStatus(const QString& text, bool error) {
    reasonShown_ = false;
    status_->setText(text);
    status_->setProperty("role", error ? "danger" : "secondary");
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
}

QString BackupWindow::status() const { return status_->text(); }

bool BackupWindow::isRunning() const { return run_->isRunning(); }

// What Start can do now, and why not when it can't.
void BackupWindow::updateState() {
    const bool running = isRunning();
    const backup::Format format = backup::formatOf(backup::splitOptions(options_->text()));
    if (gzip_) {
        gzip_->setEnabled(!running && format == backup::Format::Plain);
        gzip_->setToolTip(format == backup::Format::Plain ? QString()
                                                          : tr("Only plain SQL dumps are gzipped; other formats are compressed already."));
    }
    QString why;
    const int tool = version_->currentIndex();
    if (!session_ || databases_->currentRow() < 0) why = QStringLiteral(" ");
    else if (toolsKnown_ && tools_.isEmpty())
        why = mode_ == Mode::Backup ? tr("Rowan couldn't find pg_dump.") : tr("Rowan couldn't find pg_restore.");
    else if (tool < 0) why = QStringLiteral(" ");
    else if (tools_.value(tool).major < serverMajor_)
        why = tr("%1 %2 can't read a PostgreSQL %3 server. Pick a newer version.")
                  .arg(mode_ == Mode::Backup ? QStringLiteral("pg_dump") : QStringLiteral("pg_restore"))
                  .arg(tools_.value(tool).major)
                  .arg(serverMajor_);
    else if (mode_ == Mode::Restore && profile_.readOnly())
        why = tr("%1 is read-only, so nothing can be restored to it.").arg(profile_.name);
    else if (name_ && name_->text().trimmed().isEmpty()) why = tr("Give the backup a file name.");
    start_->setEnabled(!running && why.isEmpty());
    // Why Start is off, and gone again once it isn't; other news stays.
    if (!running && !why.trimmed().isEmpty()) {
        setStatus(why, true);
        reasonShown_ = true;
    } else if (!running && reasonShown_) {
        setStatus({});
    }
    connections_->setEnabled(!running);
    databases_->setEnabled(!running);
    version_->setEnabled(!running && !tools_.isEmpty());
    options_->setEnabled(!running);
    if (name_) name_->setEnabled(!running);
    if (newDatabase_) newDatabase_->setEnabled(!running && session_ && !profile_.readOnly());
    cancel_->setVisible(running);
    background_->setVisible(running);
}

// The Add Option… menu: each option on or off; one format at a time.
void BackupWindow::showAddOption() {
    QMenu menu(this);
    QStringList words = backup::splitOptions(options_->text());
    for (const QString& option : mode_ == Mode::Backup ? backup::backupOptions() : backup::restoreOptions()) {
        QAction* action = menu.addAction(option);
        action->setCheckable(true);
        action->setChecked(words.contains(option));
        connect(action, &QAction::triggered, this, [this, option](bool on) {
            QStringList now = backup::splitOptions(options_->text());
            now.removeAll(option);
            if (on) {
                if (option.startsWith(QLatin1String("--format=")))
                    now.erase(std::remove_if(now.begin(), now.end(), [](const QString& w) { return w.startsWith(QLatin1String("--format=")); }),
                              now.end());
                now.append(option);
            }
            options_->setText(now.join(u' '));
        });
    }
    menu.exec(QCursor::pos());
}

// The name's patterns, put in at the cursor.
void BackupWindow::showCustomize() {
    QMenu menu(this);
    const QList<std::pair<QString, QString>> patterns{{tr("Connection Name"), QStringLiteral("{connection}")},
                                                      {tr("Database Name"), QStringLiteral("{database}")},
                                                      {tr("Date"), QStringLiteral("{date}")},
                                                      {tr("Time"), QStringLiteral("{time}")}};
    for (const auto& [title, token] : patterns)
        menu.addAction(QStringLiteral("%1   %2").arg(title, token), this, [this, token] { name_->insert(token); });
    menu.addSeparator();
    menu.addAction(tr("Reset to Default"), this, [this] { name_->setText(backup::defaultNamePattern()); });
    menu.exec(QCursor::pos());
}

rowan::backup::Job BackupWindow::job(const QString& file) const {
    const int tool = version_->currentIndex();
    if (tool < 0 || tool >= tools_.size() || !databases_->currentItem()) return {};
    backup::Target target;
    target.profile = profile_;
    target.password = params_.password;
    target.database = databases_->currentItem()->text();
    const QStringList options = backup::splitOptions(options_->text());
    if (mode_ == Mode::Backup) return backup::backupJob(tools_[tool], target, options, file, gzip_->isChecked());
    return backup::restoreJob(tools_[tool], target, options, file);
}

// Start: where it goes or comes from, then the confirm, then the tool.
void BackupWindow::start() {
    if (!start_->isEnabled() || isRunning()) return;
    remember();
    const QString database = databases_->currentItem()->text();
    if (mode_ == Mode::Backup) {
        const QString folder = fileChooser()(mode_, QSettings().value(QStringLiteral("backup/folder"),
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString());
        if (folder.isEmpty()) return;
        QSettings().setValue(QStringLiteral("backup/folder"), folder);
        const QStringList options = backup::splitOptions(options_->text());
        const backup::Format format = backup::formatOf(options);
        const QString name = backup::expandName(name_->text(), profile_.name, database, QDateTime::currentDateTime()) +
                             backup::extensionFor(format, gzip_->isChecked());
        const QString file = QDir(folder).filePath(name);
        if (QFileInfo::exists(file)) {
            if (format == backup::Format::Directory) {
                setStatus(tr("A folder named %1 is already there. Choose another name.").arg(name), true);
                return;
            }
            confirm_->ask(tr("Replace %1?").arg(name), tr("A file with that name is already in %1.").arg(QDir::toNativeSeparators(folder)),
                          {tr("Cancel"), tr("Replace")}, [this, file](int choice) {
                if (choice == 1) guarded([this, file] { run(file); });
            }, 1);
            return;
        }
        guarded([this, file] { run(file); });
        return;
    }
    const QString file = fileChooser()(mode_, QSettings().value(QStringLiteral("restore/folder"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString());
    if (file.isEmpty()) return;
    QSettings().setValue(QStringLiteral("restore/folder"), QFileInfo(file).absolutePath());
    switch (backup::archiveOf(file)) {
    case backup::Archive::Missing:
        setStatus(tr("%1 couldn't be read.").arg(QFileInfo(file).fileName()), true);
        return;
    case backup::Archive::PlainSql:
    case backup::Archive::GzipSql:
        // pg_restore reads only archives; a .sql file is a script.
        confirm_->ask(tr("%1 is a plain SQL file").arg(QFileInfo(file).fileName()),
                      backup::archiveOf(file) == backup::Archive::GzipSql
                          ? tr("pg_restore reads custom, tar and directory backups. Unzip this one, then load it with File > Import > From SQL Dump… in the database's workspace.")
                          : tr("pg_restore reads custom, tar and directory backups. Load a plain SQL dump with File > Import > From SQL Dump… in the database's workspace."),
                      {tr("OK")}, [](int) {});
        return;
    default: break;
    }
    guarded([this, file] { run(file); });
}

// Either asks before it starts on a Safe Mode connection; a restore always
// asks, as it writes to the database.
void BackupWindow::guarded(std::function<void()> proceed) {
    const rowan::SafeMode safe = profile_.safeMode;
    const QString database = databases_->currentItem()->text();
    const bool asks = rowan::safeModeAsks(safe, mode_ == Mode::Backup);
    if (!asks && mode_ == Mode::Backup) {
        proceed();
        return;
    }
    // The connection by name; its tag alongside, since that's what says how careful to be.
    const QString where = profile_.label.isEmpty() ? profile_.name : tr("%1 (%2)").arg(profile_.name, profile_.label);
    const QString title = mode_ == Mode::Backup ? tr("Back up %1 from %2?").arg(database, where)
                                                : tr("Restore into %1 on %2?").arg(database, where);
    QString text = mode_ == Mode::Backup ? tr("pg_dump will read every table in %1.").arg(database)
                                         : tr("pg_restore will write to %1 with the options %2.")
                                               .arg(database, options_->text().trimmed().isEmpty() ? tr("(none)") : options_->text().trimmed());
    const QStringList buttons{tr("Cancel"), mode_ == Mode::Backup ? tr("Back Up") : tr("Restore")};
    const auto done = [proceed = std::move(proceed)](int choice) {
        if (choice == 1) proceed();
    };
    if (!asks || !rowan::safeModeWantsPassword(safe)) {
        confirm_->ask(title, text, buttons, done);
        return;
    }
    confirm_->askSafeMode(title, text, profile_.name, safe, params_.password, tr("go on"), buttons, done);
}

// Over SSH the tool needs a tunnel of its own, opened off the UI thread first.
void BackupWindow::run(const QString& file) {
    file_ = file;
    log_->clear();
    if (!profile_.ssh.enabled) {
        begin(job(file), file);
        return;
    }
    setStatus(tr("Opening the SSH tunnel…"));
    start_->setEnabled(false);
    rowan::TunnelRequest request;
    request.ssh = profile_.ssh;
    request.secret = params_.sshSecret;
    request.targetHost = profile_.host.isEmpty() ? QStringLiteral("localhost") : profile_.host;
    request.targetPort = profile_.port;
    request.sshDirectory = qEnvironmentVariable("ROWAN_SSH_DIR");
    using Opened = std::pair<std::shared_ptr<rowan::SshTunnel>, QString>;
    auto* watcher = new QFutureWatcher<Opened>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, file] {
        const Opened opened = watcher->result();
        watcher->deleteLater();
        if (!opened.first) {
            setStatus(opened.second, true);
            hostkey::askToTrust(confirm_, opened.second, [this, file] { run(file); });
            updateState();
            return;
        }
        backup::Job j = job(file);
        // Through the tunnel: its port, the real name kept for verify-full.
        for (QString& a : j.arguments)
            if (a.startsWith(QLatin1String("--port="))) a = QStringLiteral("--port=%1").arg(opened.first->localPort());
        j.environment.insert(QStringLiteral("PGHOSTADDR"), QStringLiteral("127.0.0.1"));
        run_->keepAlive(opened.first);
        begin(j, file);
    });
    watcher->setFuture(QtConcurrent::run([request] {
        QString error;
        std::shared_ptr<rowan::SshTunnel> tunnel = rowan::SshTunnel::open(request, &error);
        return Opened{tunnel, error};
    }));
}

void BackupWindow::begin(const backup::Job& j, const QString& file) {
    if (j.program.isEmpty()) return;
    backup::Job sent = j;
    // Certificates the app trusts, for a verify mode with no CA chosen.
    if ((profile_.sslMode == QLatin1String("verify-ca") || profile_.sslMode == QLatin1String("verify-full")) &&
        profile_.sslRootCert.isEmpty())
        sent.environment.insert(QStringLiteral("PGSSLROOTCERT"), QDir::toNativeSeparators(rowan::PgDriver::trustedRoots()));
    log_->appendPlainText(backup::describe(sent));
    setStatus(mode_ == Mode::Backup ? tr("Backing up %1…").arg(databases_->currentItem()->text())
                                    : tr("Restoring %1…").arg(QFileInfo(file).fileName()));
    const QString database = databases_->currentItem()->text();
    job_ = JobCenter::instance().start(mode_ == Mode::Backup ? Job::Kind::Backup : Job::Kind::Restore,
                                       mode_ == Mode::Backup ? tr("Back up %1 to %2").arg(database, QFileInfo(file).fileName())
                                                             : tr("Restore %1 into %2").arg(QFileInfo(file).fileName(), database),
                                       profile_.name, this);
    job_->setStopper([this] { cancel(); });
    run_->start(sent);
    updateState();
}

void BackupWindow::ended(bool ok, const QString& error) {
    const QString database = databases_->currentItem() ? databases_->currentItem()->text() : QString();
    const QString name = QFileInfo(file_).fileName();
    if (ok) {
        QString text;
        if (mode_ == Mode::Backup) {
            const QFileInfo info(file_);
            text = info.isDir() ? tr("Backed up %1 to %2.").arg(database, name)
                                : tr("Backed up %1 to %2 · %3.").arg(database, name, QLocale().formattedDataSize(info.size(), 1, QLocale::DataSizeSIFormat));
        } else {
            text = tr("Restored %1 into %2.").arg(name, database);
        }
        setStatus(text);
        log_->appendPlainText(text);
        if (job_) job_->finish(Job::State::Done, text, mode_ == Mode::Backup ? QFileInfo(file_).absolutePath() : QString());
    } else {
        // A half-written backup is no backup: the tool wrote beside the file, and
        // what it wrote is gone; a file it would have replaced is untouched.
        const QStringList options = backup::splitOptions(options_->text());
        const bool oneTransaction = options.contains(QStringLiteral("--single-transaction")) || options.contains(QStringLiteral("-1"));
        const QString cancelled = mode_ == Mode::Backup ? tr("Backup cancelled.")
                                  : oneTransaction      ? tr("Restore cancelled. It ran in one transaction, so nothing was changed.")
                                                        : tr("Restore cancelled. What pg_restore wrote before it stopped stays in %1.").arg(database);
        const QString text = run_->wasCancelled() ? cancelled : error;
        setStatus(text, !run_->wasCancelled());
        if (job_) job_->finish(run_->wasCancelled() ? Job::State::Stopped : Job::State::Failed, text);
    }
    updateState();
    const QString file = file_;
    file_.clear();
    emit finished(ok, file);
    if (closeAfter_) close();
}

void BackupWindow::cancel() { run_->cancel(); }

void BackupWindow::runInBackground() {
    if (!isRunning()) return;
    if (job_) job_->setBackground(true);
    hide();
}

// New database: made first, then picked as the target.
void BackupWindow::newDatabase() {
    if (!session_) return;
    prompt_->ask(tr("New Database"), tr("Create a database on %1 to restore into.").arg(profile_.name), tr("Name"), {}, false,
                 tr("Create"), [this](bool ok, const QString& name) {
        if (!ok || name.trimmed().isEmpty() || !session_) return;
        const QString wanted = name.trimmed();
        QString quoted = wanted;
        quoted.replace(u'"', QStringLiteral("\"\""));
        const QString sql = QStringLiteral("CREATE DATABASE \"%1\"").arg(quoted);
        // Through Safe Mode, as the database sheet's Create is.
        const rowan::SafeMode safe = profile_.safeMode;
        const auto send = [this, wanted, sql] {
            if (!session_) return;
            wantedDatabase_ = wanted;
            session_->execute(sql);
        };
        if (!rowan::safeModeAsks(safe, false)) {
            send();
            return;
        }
        const QString where = profile_.name;
        const QString title = tr("Send this to %1?").arg(where);
        const QStringList buttons{tr("Cancel"), tr("Send")};
        const auto done = [send](int choice) {
            if (choice == 1) send();
        };
        if (!rowan::safeModeWantsPassword(safe)) {
            confirm_->ask(title, sql, buttons, done);
            return;
        }
        confirm_->askSafeMode(title, sql, profile_.name, safe, params_.password, tr("send"), buttons, done);
    });
}

void BackupWindow::closeEvent(QCloseEvent* event) {
    if (!isRunning()) {
        if (session_) session_->deleteLater();
        FramelessWindow::closeEvent(event);
        return;
    }
    event->ignore();
    confirm_->ask(mode_ == Mode::Backup ? tr("Stop the backup and close?") : tr("Stop the restore and close?"),
                  mode_ == Mode::Backup ? tr("The file written so far is removed.")
                                        : tr("What pg_restore has written stays unless it runs with --single-transaction."),
                  {tr("Keep Open"), tr("Stop and Close"), tr("Run in Background")}, [this](int choice) {
        if (choice == 2) {
            runInBackground();
            return;
        }
        if (choice != 1) {
            emit closeCancelled();
            return;
        }
        closeAfter_ = true;
        cancel();
    }, 1);
}
