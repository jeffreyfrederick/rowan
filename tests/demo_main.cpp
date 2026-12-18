// Dev-only: the real windows against the simulated server, never shipped.
//   rowan-demo [--theme light|dark] [--open welcome|sheet|main|settings]
#include <QCheckBox>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QTabBar>
#include <QApplication>
#include <QCommandLineParser>
#include <QHeaderView>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QTableView>
#include <QTextBlock>
#include <QFile>
#include <QDir>
#include <QScrollArea>
#include <QSettings>
#include <QLineEdit>
#include <QFileInfo>
#include <QTextCursor>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <functional>
#include <tuple>
#include <QAbstractAnimation>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QPlainTextEdit>
#include <QItemSelection>
#include <QToolTip>
#include <QWidget>

#include "QuerySheets.h"
#include "SqlFormat.h"
#include "CommandPalette.h"
#include "ConsoleLog.h"
#include "FilterBar.h"
#include "FindBar.h"
#include "Workspace.h"
#include "WorkspaceSidebar.h"
#include "ResultChart.h"
#include "SqlViewer.h"
#include "QueryLibrary.h"
#include "ActionRegistry.h"
#include "StatementLog.h"
#include "Completer.h"
#include "ConnectionSheet.h"
#include "Inspector.h"
#include "PinnedColumns.h"
#include "uikit/IconButton.h"
#include "uikit/SearchField.h"
#include "CodePreview.h"
#include "PasscodeLock.h"
#include "UserManagement.h"
#include "DatabaseSearch.h"
#include "BackupWindow.h"
#include "ExportSheet.h"
#include "Jobs.h"
#include "MetricsBoard.h"
#include "ImportSheet.h"
#include "ActionRegistry.h"
#include <QTreeWidget>
#include "uikit/SegmentedControl.h"
#include "DiagramView.h"
#include "uikit/SearchField.h"
#include "uikit/SegmentedControl.h"
#include "FakeDriver.h"
#include "PgSql.h"
#include "MainWindow.h"
#include "ToolbarLayout.h"
#include "ResultSearch.h"
#include "PgDriver.h"
#include "QueryTab.h"
#include "QueryView.h"
#include "SqlEditor.h"
#include "VimMode.h"
#include "SettingsSurface.h"
#include "StructureView.h"
#include "TableBar.h"
#include "TableGridModel.h"
#include "ProfileStore.h"
#include "AppController.h"
#include "WelcomeWindow.h"
#include "uikit/Theme.h"
#include "uikit/SlidePanel.h"
#include "LocalStore.h"
#include "Version.h"

namespace {
class DemoDriver : public FakeDriver {
public:
    QList<rowan::ParamStatement> changeStatements(const QList<rowan::TableChanges>& changes) const override {
        return rowan::pgsql::changeStatements(changes);
    }
};

// Scripted steps run on timers. --grab waits for every one of them to have run,
// so a slow Debug build still catches a sheet a script opens late.
int pendingSteps = 0;

void later(int ms, QObject* context, std::function<void()> step) {
    ++pendingSteps;
    QTimer::singleShot(ms, context, [step = std::move(step)] {
        --pendingSteps;  // first, so a step that schedules another is still waited for
        step();
    });
}
void later(int ms, std::function<void()> step) { later(ms, qApp, std::move(step)); }

// What's still to wait for: a scripted step, the table, a sheet sliding. Empty when settled.
QString busy(MainWindow* window, bool table) {
    if (pendingSteps > 0) return QStringLiteral("%1 scripted steps").arg(pendingSteps);
    if (table) {  // in whichever pane it opened
        const QList<TableGridModel*> models = window->findChildren<TableGridModel*>();
        if (std::none_of(models.cbegin(), models.cend(), [](const TableGridModel* m) { return !m->columns().isEmpty() && !m->isLoading(); }))
            return QStringLiteral("the table");
    }
    for (const auto* panel : window->findChildren<uikit::SlidePanel*>())
        for (const auto* slide : panel->findChildren<QAbstractAnimation*>(Qt::FindDirectChildrenOnly))
            if (slide->state() == QAbstractAnimation::Running) return QStringLiteral("a sliding %1").arg(panel->metaObject()->className());
    return {};
}

// A grab shows this run's script, not the tabs and split panes a run before left
// behind (a script that splits a pane and quits leaves the split for the next run).
void forgetDemoTabs(const QString& connection, const QString& database) {
    for (const char* group : {"panes/", "paneSizes/"}) QSettings().remove(QLatin1String(group) + connection);
    // Editor tabs are kept per database now; older runs kept them by the connection alone.
    for (const QString& key : {connection, connection + u'/' + database})
        for (int pane = 0; pane < 4; ++pane) {
            QEventLoop wait;
            rowan::LocalStore::instance().loadTabs(key, &wait, [&wait](const QList<rowan::TabRecord>& tabs) {
                for (const rowan::TabRecord& tab : tabs) rowan::LocalStore::instance().forgetTab(tab.id);
                wait.quit();
            }, pane);
            wait.exec();
        }
    rowan::LocalStore::instance().flush();
}
}  // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("RowanDemo"));
    QApplication::setApplicationName(QStringLiteral("rowan-demo"));
    app.setProperty("clientLibrary", QStringLiteral("libpq ") + rowan::PgDriver::clientVersion());
    QApplication::setApplicationVersion(QStringLiteral(ROWAN_VERSION));  // as About shows it in the app

    QCommandLineParser parser;
    parser.addOption({"theme", "light or dark", "name", "dark"});
    parser.addOption({"open", "welcome, sheet, main, settings, or app (the whole app, sessions and all)", "name", "main"});
    parser.addOption({"sample", "fill the welcome list with sample connections and groups"});
    parser.addOption({"recreate", "with --open welcome: give its window a new native handle 1 s in, as a screen change can"});
    parser.addOption({"pick", "pick this many rows from the third, for the row detail", "rows"});
    parser.addOption({"quicklook", "open Quick Look on the third row's note"});
    parser.addOption({"ssh", "the sheet's connection goes over SSH"});
    parser.addOption({"script", "toggle or settings, replayed after launch", "name"});
    parser.addOption({"live", "use a real server on this local port", "port"});
    parser.addOption({"table", "public table to open", "name", "orders"});
    parser.addOption({"database", "with --live: the database to open", "name", "rowan_test"});
    parser.addOption({"name", "the connection's name", "text"});
    parser.addOption({"sql", "the query --open query and the chart and result scripts run, \\n for a line break", "text"});
    parser.addOption({"view", "the table's view: 0 Data, 1 Structure, 2 Index, 3 Triggers, 4 DDL", "n"});
    parser.addOption({"action", "trigger these registry actions, comma-separated, 1.5 s in", "ids"});
    parser.addOption({"grab-window", "with --grab: save this class's top-level window instead, like BackupWindow", "class"});
    parser.addOption({"cell", "with --quicklook: the third row's column to open", "column", "note"});
    parser.addOption({"value", "with --script result-edit and --sql: the second column's new value in the first row", "text"});
    parser.addOption({"ssl", "sslmode for the live sheet", "mode", "disable"});
    parser.addOption({"ca", "CA certificate for the live sheet", "path"});
    parser.addOption({"inspector", "open the inspector on the third row"});
    parser.addOption({"console", "show the console with a few statements"});
    parser.addOption({"edit", "stage one edit, so the commit control shows"});
    parser.addOption({"size", "main window size", "WxH"});
    parser.addOption({"hscroll", "scroll the grid this far across, 0 to 1", "part"});
    parser.addOption({"export", "export the open table to this file, 3 s in", "path"});
    parser.addOption({"tooltip", "show this tooltip near the window's top-left, 2.5 s in", "text"});
    parser.addOption({"backdrop", "a plain gray (0-255) behind the window, to judge its shadow", "level"});
    parser.addOption({"tag", "tag the connection with this color, like red", "color"});
    parser.addOption({"label", "label the connection, like Local", "text"});
    parser.addOption({"editing", "with --open sheet: edit an existing connection"});
    parser.addOption({"workspaces", "open this many more workspaces, on other databases", "n"});
    parser.addOption({"read-only", "open the connection read-only"});
    parser.addOption({"safe-mode", "the connection's Safe Mode: silent, alert1, alert2, safe1 or safe2", "level"});
    parser.addOption({"pin", "pin these grid columns, in order, comma-separated", "columns"});
    parser.addOption({"sort", "sort the grid by this column, name or name:desc", "column"});
    parser.addOption({"grab", "save the main window to this PNG after a moment, then quit", "file"});
    parser.addOption({"grab-delay", "how long --grab waits at least, in ms; then until scripts and sheets settle", "ms", "2200"});
    parser.addOption({"keep-tabs", "with --grab: keep the tabs earlier runs left open"});
    parser.addOption({"page", "with --open settings: the page, from 0", "n", "0"});
    parser.addOption({"complete", "query text with | for the cursor; shows suggestions there", "text"});
    parser.addOption({"pick", "with --inspector in Structure: column, index or constraint, then :row", "list:row", "column:0"});
    parser.addOption({"palette", "open the command palette with this text", "text"});
    parser.addOption({"filter", "show the filter bar, status = this", "text"});
    parser.process(app);

    auto& theme = uikit::Theme::instance();
    theme.install(app);
    theme.setAppearance(parser.value("theme") == "light" ? uikit::Theme::Appearance::Light
                                                         : uikit::Theme::Appearance::Dark);

    const bool live = parser.isSet("live");
    const rowan::Session::DriverFactory driver = [live]() -> std::shared_ptr<rowan::IDriver> {
        if (live) return std::make_shared<rowan::PgDriver>();
        return std::make_shared<DemoDriver>();
    };
    const QString open = parser.value("open");

    // The app as it ships, over the simulated server, with the demo's own settings.
    if (open == "app") {
        AppController controller(driver);
        controller.start();
        return app.exec();
    }

    if (open == "welcome" || open == "sheet") {
        auto* welcome = new WelcomeWindow(driver);
        if (parser.isSet("sample")) {
            QFile::remove(rowan::ProfileStore::defaultPath());
            const auto add = [welcome](const char* name, const char* host, const char* group, const char* tag, const char* color) {
                rowan::ConnectionProfile p;
                p.name = QString::fromUtf8(name);
                p.host = QString::fromUtf8(host);
                p.group = QString::fromUtf8(group);
                p.label = QString::fromUtf8(tag);
                p.color = QString::fromUtf8(color);
                welcome->store().upsert(p);
            };
            add("analytics", "warehouse.internal", "Acme", "Staging", "orange");
            add("acme-prod", "db.acme.com", "Acme", "Production", "red");
            add("billing", "billing.internal", "Clients/Northwind", "Development", "blue");
            add("local-dev", "127.0.0.1", "", "Local", "green");
            add("scratch", "localhost", "", "", "");
            welcome->reload();
        }
        if (parser.isSet("size"))
            welcome->resize(parser.value("size").section('x', 0, 0).toInt(), parser.value("size").section('x', 1).toInt());
        welcome->show();
        if (parser.isSet("recreate"))
            QTimer::singleShot(1000, welcome, [welcome] {
                welcome->hide();
                welcome->windowHandle()->destroy();
                welcome->show();
            });
        rowan::ConnectionProfile profile;
        if (live) {
            profile.name = parser.isSet("name") ? parser.value("name") : QStringLiteral("local-dev");
            profile.host = QStringLiteral("127.0.0.1");
            profile.port = parser.value("live").toInt();
            profile.user = QStringLiteral("postgres");
            profile.database = parser.value("database");
            profile.sslMode = parser.value("ssl");
            profile.sslRootCert = parser.value("ca");
        }
        if (parser.isSet("editing")) {  // an existing connection, as Edit opens it
            profile.id = QStringLiteral("demo");
            profile.name = QStringLiteral("Local Dev Server");
            profile.user = QStringLiteral("postgres");
            profile.color = parser.value("tag");
            profile.label = parser.value("label");
        }
        if (parser.isSet("ssh")) {
            profile.host = QStringLiteral("db.internal");
            profile.ssh.enabled = true;
            profile.ssh.host = QStringLiteral("bastion.acme.com");
            profile.ssh.user = QStringLiteral("deploy");
            profile.ssh.useKey = true;
            profile.bootstrap = QStringLiteral("SET search_path TO app, public;");
        }
        if (open == "sheet")
            QTimer::singleShot(300, welcome, [welcome, profile] { welcome->sheet()->present(profile, QStringLiteral("secret")); });
        if (parser.value("script") == "tags")
            QTimer::singleShot(900, welcome, [welcome] {
                auto* tag = welcome->sheet()->findChild<QComboBox*>(QStringLiteral("connectionTag"));
                if (!tag) return;
                tag->setCurrentIndex(tag->count() - 1);
                emit tag->activated(tag->count() - 1);
            });
        if (parser.value("script") == "ssh-ask")
            QTimer::singleShot(900, welcome, [welcome] {
                welcome->sheet()->findChild<QComboBox*>(QStringLiteral("sshAuth"))->setCurrentIndex(0);
                auto* mode = welcome->sheet()->findChild<QComboBox*>(QStringLiteral("sshPasswordMode"));
                if (mode) mode->setCurrentIndex(1);
            });
        if (parser.value("script") == "test")
            QTimer::singleShot(800, welcome, [welcome] {
                if (auto* test = welcome->sheet()->findChild<QPushButton*>(QStringLiteral("testButton"))) test->click();
            });
        // The welcome window (and its sheet, a child of it) rendered to a file, as the main window's --grab does.
        if (parser.isSet("grab"))
            QTimer::singleShot(parser.value("grab-delay").toInt(), welcome, [welcome, file = parser.value("grab")] {
                welcome->grab().save(file);
                QApplication::quit();
            });
        return app.exec();
    }

    rowan::ConnectParams params;
    params.profile.name = QStringLiteral("demo-db");
    if (live) {
        params.profile.name = QStringLiteral("local-dev");
        params.profile.host = QStringLiteral("127.0.0.1");
        params.profile.port = parser.value("live").toInt();
        params.profile.user = QStringLiteral("rowan_dev");
        params.password = QStringLiteral("rowan_dev");
        params.profile.database = parser.value("database");
        params.profile.sslMode = parser.value("ssl");
        params.profile.sslRootCert = parser.value("ca");
    }
    if (parser.isSet("name")) params.profile.name = parser.value("name");
    params.profile.color = parser.value("tag");
    params.profile.label = parser.value("label");
    if (parser.isSet("read-only")) params.profile.readOnlyConnection = true;
    if (parser.isSet("safe-mode")) {
        params.profile.safeMode = rowan::safeModeFromKey(parser.value("safe-mode"));
        if (!live) params.password = QStringLiteral("demo");  // a live server keeps its own
    }
    if (parser.isSet("grab") && !parser.isSet("keep-tabs")) forgetDemoTabs(params.profile.name, params.profile.database);
    auto* window = new MainWindow(driver, params);
    for (int i = 0; i < parser.value("workspaces").toInt(); ++i) {
        rowan::ConnectParams other = params;
        other.profile.database = i == 0 ? QStringLiteral("analytics") : QStringLiteral("billing_%1").arg(i);
        other.profile.label.clear();
        if (i == 1) {  // another connection, to show the stack's groups
            other.profile.id = QStringLiteral("staging");
            other.profile.name = QStringLiteral("staging-db");
            other.profile.color = QStringLiteral("orange");
            other.profile.database = QStringLiteral("billing");
        }
        window->addWorkspace(other);
    }
    if (parser.isSet("workspaces")) window->setCurrent(window->workspaces().first());
    if (parser.isSet("size"))
        window->resize(parser.value("size").section('x', 0, 0).toInt(), parser.value("size").section('x', 1).toInt());
    if (parser.isSet("export"))
        later(3000, window, [window, path = parser.value("export")] { window->exportTo(path); });
    if (parser.isSet("tooltip"))
        later(2500, window, [window, text = parser.value("tooltip")] {
            QToolTip::showText(window->mapToGlobal(QPoint(120, 120)), text, window);
            // Then on to a neighbour, the way the pointer moves along a toolbar.
            later(1200, window, [window] {
                QToolTip::showText(window->mapToGlobal(QPoint(170, 120)), QStringLiteral("Command Palette"), window);
            });
        });
    if (parser.isSet("backdrop")) later(1500, window, [window, level = parser.value("backdrop").toInt()] {
        // A flat field under the window that follows it, so the shadow shows against a known color.
        // Made late, so tools looking for the app's window find the real one first.
        auto* field = new QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                                               Qt::WindowDoesNotAcceptFocus);
        field->setAttribute(Qt::WA_ShowWithoutActivating);
        field->setStyleSheet(QStringLiteral("background: rgb(%1,%1,%1);").arg(level));
        field->show();
        auto* follow = new QTimer(field);
        QObject::connect(follow, &QTimer::timeout, field, [field, window] {
            constexpr int kRoom = 120;
            field->setGeometry(window->frameGeometry().adjusted(-kRoom, -kRoom, kRoom, kRoom));
        });
        follow->start(50);
        window->raise();
    });
    window->show();
    if (parser.value("table") != "none")
        later(150, window, [window, table = parser.value("table")] { window->openTable({"public", table}); });
    if (open == "settings")
        later(500, window, [window, page = parser.value("page").toInt()] {
            if (auto* rail = window->settings()->findChild<QListWidget*>("SettingsRail")) rail->setCurrentRow(page);
            window->settings()->slideOpen();
        });
    if (open == "structure") later(400, window, [window] { window->showStructure(); });
    if (parser.isSet("pin"))
        later(1100, window, [window, names = parser.value("pin").split(u',')] {
            QList<int> columns;
            for (const QString& name : names)
                for (int c = 0; c < window->model()->columns().size(); ++c)
                    if (window->model()->columns()[c].name == name) columns.append(c);
            window->pinned()->setPinned(columns);
        });
    if (parser.isSet("sort"))
        later(1200, window, [window, spec = parser.value("sort")] {
            const QStringList parts = spec.split(u':');
            const auto& columns = window->model()->columns();
            for (int c = 0; c < columns.size(); ++c)
                if (columns[c].name == parts[0])
                    window->grid()->horizontalHeader()->setSortIndicator(
                        c, parts.value(1) == "desc" ? Qt::DescendingOrder : Qt::AscendingOrder);
        });
    if (parser.isSet("hscroll"))
        later(1500, window, [window, part = parser.value("hscroll").toDouble()] {
            QScrollBar* bar = window->grid()->horizontalScrollBar();
            bar->setValue(int(bar->maximum() * part));
        });
    if (parser.isSet("complete"))
        later(900, window, [window, marked = parser.value("complete")] {
            window->showQuery();
            QueryTab* tab = window->queryView()->currentTab();
            const int at = int(marked.indexOf(u'|'));
            QString text = marked;
            text.remove(at, 1);
            tab->editor()->setPlainText(text);
            QTextCursor cursor = tab->editor()->textCursor();
            cursor.setPosition(at);
            tab->editor()->setTextCursor(cursor);
            // Typed text opens it by itself; with nothing typed, Ctrl+Space would.
            if (!text.mid(0, at).endsWith(u'(')) tab->completer()->open();  // inside a call: just the hint
        });
    if (parser.isSet("inspector"))
        later(700, window, [window, pick = parser.value("pick")] {
            if (!window->inspector()->isShown()) window->toggleInspector();
            window->grid()->setCurrentIndex(window->model()->index(2, 1));
            // --pick constraint:1 picks that row of that list in Structure.
            StructureView* view = window->structureView();
            const QString list = pick.section(QLatin1Char(':'), 0, 0);
            QTableView* table = list == "index" ? view->indexesTable() : list == "constraint" ? view->constraintsTable()
                                                                                               : view->columnsTable();
            if (view->hasStructure()) table->setCurrentIndex(table->model()->index(pick.section(QLatin1Char(':'), 1).toInt(), 0));
        });
    if (parser.isSet("palette"))
        later(900, window, [window, text = parser.value("palette")] {
            window->openPalette();
            window->palette()->field()->setText(text);
        });
    if (parser.isSet("filter"))
        later(700, window, [window, text = parser.value("filter")] {
            // Two rows, the first applied, as a sample of the bar.
            rowan::TableFilter filter;
            rowan::FilterCondition status;
            status.column = QStringLiteral("status");
            status.value = text;
            rowan::FilterCondition total;
            total.column = QStringLiteral("total");
            total.op = rowan::FilterOp::Between;
            total.value = QStringLiteral("10");
            total.value2 = QStringLiteral("50");
            total.enabled = false;
            filter.conditions = {status, total};
            window->filterBar()->setFilter(filter, {});
            window->showFilter();
            window->filterBar()->applyAll();
        });
    if (parser.isSet("pick"))
        later(900, window, [window, rows = parser.value("pick").toInt()] {
            if (!window->inspector()->isShown()) window->toggleInspector();
            auto* model = window->model();
            window->grid()->setCurrentIndex(model->index(2, 4));
            window->grid()->selectionModel()->select(QItemSelection(model->index(2, 0), model->index(2 + qMax(1, rows) - 1, 4)),
                                                     QItemSelectionModel::ClearAndSelect);
        });
    if (parser.isSet("quicklook"))
        later(900, window, [window, column = parser.value("cell")] {
            window->grid()->setCurrentIndex(window->model()->index(2, qMax(0, window->model()->columnIndex(column))));
            window->current()->registry()->action(QStringLiteral("grid.quickLook"))->trigger();
        });
    if (parser.isSet("console"))
        later(600, window, [window, params] {
            if (window->console()->isHidden()) window->toggleConsole();
            // The fake server sends nothing through libpq, so say what it would have.
            const QString source = rowan::StatementLog::sourceFor(params.profile.id.isEmpty() ? params.profile.name : params.profile.id,
                                                                  params.profile.database);
            for (const char* sql : {"SELECT n.nspname, c.relname, c.reltuples::bigint FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace",
                                    "SELECT * FROM \"public\".\"orders\" ORDER BY \"id\" LIMIT 1000",
                                    "SELECT to_json(current_schemas(true))::text"}) {
                // The page of rows is Data; the catalog reads around it are Meta.
                const bool data = QByteArray(sql).contains("\"orders\"");
                const rowan::StatementLog::As kind(data ? rowan::StatementLog::Kind::Data : rowan::StatementLog::Kind::Meta);
                rowan::StatementLog::instance().record(source, QString::fromLatin1(sql));
            }
        });
    if (parser.isSet("edit"))
        later(900, window, [window] {
            window->model()->setData(window->model()->index(2, 1), QStringLiteral("refunded"), Qt::EditRole);
        });
    // Renders the window itself, so screenshots work with no screen to put it on. After
    // the delay it waits until things have settled for a moment, at most kGrabWaitMs more.
    if (parser.isSet("grab"))
        QTimer::singleShot(parser.value("grab-delay").toInt(), window,
                           [window, file = parser.value("grab"), table = parser.value("table") != "none",
                            topClass = parser.value("grab-window")] {
            constexpr int kGrabPollMs = 100;
            constexpr int kGrabQuietPolls = 3;
            constexpr int kGrabWaitMs = 20000;
            auto* poll = new QTimer(window);
            auto* waited = new QElapsedTimer;
            waited->start();
            QObject::connect(poll, &QTimer::timeout, window, [window, file, table, topClass, poll, waited, quiet = 0]() mutable {
                const QString still = busy(window, table);
                quiet = still.isEmpty() ? quiet + 1 : 0;
                if (quiet < kGrabQuietPolls && waited->elapsed() < kGrabWaitMs) return;
                if (quiet < kGrabQuietPolls)
                    std::fprintf(stderr, "grab: still waiting on %s after %d ms, grabbing anyway\n", qPrintable(still), kGrabWaitMs);
                poll->stop();
                delete waited;
                QWidget* shown = window;
                for (QWidget* top : QApplication::topLevelWidgets())
                    if (!topClass.isEmpty() && top->isVisible() && top->inherits(qPrintable(topClass))) shown = top;
                shown->grab().save(file);
                QApplication::quit();
            });
            poll->start(kGrabPollMs);
        });
    if (parser.isSet("view"))
        later(1300, window, [window, view = parser.value("view").toInt()] {
            window->tableBar()->setView(view);
            emit window->tableBar()->viewActivated(view);
        });
    if (parser.isSet("action"))
        later(1500, window, [window, ids = parser.value("action").split(u',')] {
            for (int i = 0; i < ids.size(); ++i)
                later(i * 500, window, [window, id = ids[i]] {
                    if (QAction* action = window->current()->registry()->action(id)) action->trigger();
                });
        });
    const QString script = parser.value("script");
    const QString sql = parser.isSet("sql") ? parser.value("sql").replace(QStringLiteral("\\n"), QStringLiteral("\n")) : QString();
    // Three edits, then the preview: its popover, or its window.
    if (script == "preview" || script == "preview-window")
        later(2800, window, [window, script] {
            // The table is in whichever pane had focus at launch.
            TableGridModel* model = window->current()->modelOf(window->current()->activeView());
            if (!model || model->rowCount() == 0) model = window->model();
            model->setData(model->index(2, 1), QStringLiteral("refunded"), Qt::EditRole);
            model->setData(model->index(4, 2), QStringLiteral("249.00"), Qt::EditRole);
            model->setData(model->index(6, 4), QStringLiteral("called back Tuesday"), Qt::EditRole);
            window->openReview();
            if (script == "preview-window")
                if (QPushButton* open = window->codePreview()->content()->findChild<QPushButton*>("CodePreviewOpenWindow"))
                    open->click();
        });
    if (open == "query" || open == "query-error" || open == "query-mixed" || open == "query-limit") {
        const bool bad = open == "query-error";
        const bool mixed = open == "query-mixed";
        const bool limit = open == "query-limit";  // more rows than the row limit lets through
        later(500, window, [window, bad, mixed, limit, sql] {
            window->showQuery();
            QueryTab* tab = window->queryView()->newTab();
            tab->editor()->setPlainText(!sql.isEmpty() ? sql : limit ? QStringLiteral("SELECT n, n / 2 AS half FROM generate_series(0, 2499) n")
                                        : mixed ?QStringLiteral("SELECT id, status FROM orders LIMIT 50;\nSELECT stauts FROM orders;")
                                        : bad ?QStringLiteral("-- Top customers\nSELECT customer_id, count(*)\nFROM orders\nWHERE stauts = 'paid'\nGROUP BY 1;")
                                            : QStringLiteral("-- name: Latest paid orders\nSELECT id, status, total, paid, 'it''s' AS note\nFROM orders\nWHERE status = 'paid' AND total > 100\nORDER BY id DESC;\n\nSELECT status, count(*) FROM orders GROUP BY 1;"));
            tab->runAll();
        });
    }
    if (script == "saved") {
        later(900, window, [window] {
            QueryView* view = window->queryView();
            view->renameTab(view->tabCount() - 1, QStringLiteral("A long tab name that needs shortening in the middle"));
            view->newTab(QStringLiteral("SELECT status, count(*)\nFROM orders\nGROUP BY 1;"));
            view->saveCurrentAs(QStringLiteral("Orders by status"), QStringLiteral("Reports"), {}, false);
            view->newTab(QStringLiteral("SELECT * FROM customers;"));
            view->saveCurrentAs(QStringLiteral("All customers"), {}, {}, false);
        });
        later(1500, window, [window] {
            window->queryView()->currentTab()->editor()->insertPlainText(QStringLiteral("-- edited\n"));
        });
    }
    // A cell editor open on the third row's note (or its total), to check its text stays put.
    if (script == "edit-cell" || script == "edit-number") {
        later(3000, window, [window] { window->openTable({"public", "orders"}); });
        later(4200, window, [window, script] {
            // The table is in whichever pane had focus at launch.
            Workspace* workspace = window->current();
            TableGridModel* model = workspace->modelOf(workspace->activeView());
            QTableView* grid = workspace->gridOf(workspace->activeView());
            if (!model || !grid) return;
            const int column = model->columnIndex(script == "edit-cell" ? QStringLiteral("note") : QStringLiteral("total"));
            if (column < 0) return;
            const QModelIndex cell = model->index(2, column);
            grid->setFocus();
            grid->setCurrentIndex(cell);
            grid->edit(cell);
        });
    }
    if (script == "edits") {
        // One of each staged state: a new row, an edited cell and a deleted row.
        later(1500, window, [window] {
            TableGridModel* model = window->model();
            const int note = model->columnIndex(QStringLiteral("note"));
            if (note >= 0) model->setData(model->index(3, note), QStringLiteral("edited note"), Qt::EditRole);
            model->deleteRows({5});
            model->addRow();
        });
    }
    if (script == "history") {
        // A few days of runs, one failed, in the History tab.
        later(1500, window, [window] {
            const QDateTime now = QDateTime::currentDateTime();
            const QList<std::tuple<int, int, QString, QString>> runs{
                {0, -5, QStringLiteral("SELECT id, status, total FROM orders WHERE status = 'paid' ORDER BY id DESC LIMIT 50"), {}},
                {0, -40, QStringLiteral("UPDATE orders SET paid = true WHERE id = 1042"), {}},
                {1, 0, QStringLiteral("SELECT custmer_id FROM orders"), QStringLiteral("column \"custmer_id\" does not exist")},
                {1, -90, QStringLiteral("SELECT c.name, count(*) AS orders FROM customers c JOIN orders o ON o.customer_id = c.id "
                                        "GROUP BY c.name ORDER BY 2 DESC"), {}},
                {3, 0, QStringLiteral("SELECT * FROM audit_log WHERE created_at > now() - interval '1 day'"), {}},
                {12, 0, QStringLiteral("VACUUM ANALYZE orders"), {}}};
            for (const auto& [days, minutes, sql, error] : runs) {
                rowan::HistoryEntry entry;
                entry.connection = window->queryView()->connectionId();
                entry.sql = sql;
                entry.error = error;
                entry.ranAt = now.addDays(-days).addSecs(minutes * 60).toMSecsSinceEpoch();
                rowan::LocalStore::instance().addHistory(entry);
            }
            window->workspaceSidebar()->setTab(WorkspaceSidebar::History);
            window->workspaceSidebar()->search()->setText(QStringLiteral(" "));
            window->workspaceSidebar()->search()->clear();
        });
    }
    if (script == "filter-bar") {
        later(1400, window, [window] { window->showFilter(); });
    }
    if (script == "columns") {
        later(1400, window, [window] { window->showStructure(); });
        later(2400, window, [window] {
            StructureView* view = window->structureView();
            QTableView* columns = view->columnsTable();
            auto* model = columns->model();
            columns->setFocus();
            columns->setCurrentIndex(model->index(1, 1));
            columns->selectionModel()->select(QItemSelection(model->index(1, 0), model->index(2, model->columnCount() - 1)),
                                              QItemSelectionModel::ClearAndSelect);
            if (!window->inspector()->isShown()) window->inspector()->setShown(true, false);
        });
    }
    if (script == "fold") {
        later(1400, window, [window] {
            window->showQuery();
            QueryTab* tab = window->queryView()->currentTab();
            if (!tab) return;
            SqlEditor* editor = tab->editor();
            editor->setPlainText(QStringLiteral("-- Paid orders this month\nSELECT o.id,\n       c.name,\n       o.total\nFROM orders o\n"
                                                "JOIN customers c ON c.id = o.customer\nWHERE o.status = 'paid';\n\n"
                                                "SELECT status,\n       count(*)\nFROM orders\nGROUP BY status;\n\nSELECT 1;"));
            editor->toggleFold(8);
            editor->setFocus();
        });
    }
    if (script == "find" || script == "carets") {
        later(1400, window, [window, script] {
            QueryTab* tab = window->queryView()->currentTab();
            if (!tab) return;
            if (script == "find") {
                tab->findBar()->regexButton()->setChecked(true);
                tab->findBar()->openReplace(QStringLiteral("orders\\nWHERE"));
                tab->findBar()->replaceField()->setText(QStringLiteral("orders o\\nWHERE"));
                tab->findBar()->findNext();
                return;
            }
            // Every "status" picked, a caret at each.
            SqlEditor* editor = tab->editor();
            QTextCursor at = editor->document()->find(QStringLiteral("status"));
            editor->setTextCursor(at);
            editor->selectAllOccurrences();
            editor->setFocus();
        });
    }
    if (script == "split") {
        // The orders table in the own pane, a SQL editor beside it with its own result.
        later(1400, window, [window] {
            QueryView* pane = window->current()->splitPane(Qt::Horizontal);
            if (!pane) return;
            later(600, pane, [pane] {
                if (QueryTab* tab = pane->currentTab()) {
                    tab->editor()->setPlainText(QStringLiteral("-- name: Paid this week\nSELECT id, total\nFROM orders\nWHERE paid;"));
                    tab->runAll();
                }
            });
        });
    }
    if (script == "split-tables") {
        // Orders in the own pane, the audit log in a pane beside it, an edit staged in each.
        later(1400, window, [window] {
            Workspace* ws = window->current();
            // A pane kept from an earlier run does; else a new one.
            QueryView* pane = ws->splitPanes().isEmpty() ? ws->splitPane(Qt::Horizontal) : ws->splitPanes().front();
            if (!pane) return;
            later(600, window, [window, ws, pane] {
                if (QueryTab* tab = pane->currentTab()) tab->editor()->setFocus();
                if (ws->activeView() != pane) ws->focusPane(1);  // to the pane, focused window or not
                window->openTable({"public", "audit_log"});
                later(900, window, [window, ws, pane] {
                    if (TableGridModel* model = ws->modelOf(pane)) model->setData(model->index(1, 1), "checked by hand", Qt::EditRole);
                    window->model()->setData(window->model()->index(2, 1), "refunded", Qt::EditRole);
                    if (QTableView* grid = ws->gridOf(pane)) grid->setFocus();
                });
            });
        });
    }
    if (script == "safe-send") {
        // An UPDATE run on a Safe Mode connection: the statement listed, the password asked for.
        later(1500, window, [window] {
            QueryTab* tab = window->queryView()->newTab(QStringLiteral("UPDATE orders\nSET status = 'shipped'\nWHERE id = 1042;"));
            window->showQuery();
            later(300, tab, [tab] { tab->runAll(); });
        });
    }
    if (script == "messages" || script == "result-search") {
        // A query tab with two statements: the second's Message view, or the first's
        // rows searched for "ship".
        later(1500, window, [window, script] {
            QueryTab* tab = window->queryView()->newTab(QStringLiteral(
                "SELECT id, status, total FROM orders ORDER BY id LIMIT 200;\n"
                "DO $$ BEGIN RAISE NOTICE 'checked % orders', 200; RAISE WARNING 'two are missing a customer' "
                "USING HINT = 'See orders 1042 and 1043.'; END $$;"));
            window->showQuery();
            tab->runAll();
            later(2500, tab, [tab, script] {
                if (script == "messages") {
                    tab->resultTabs()->setCurrentIndex(1);
                    emit tab->viewSwitch()->activated(1);
                } else {
                    tab->resultTabs()->setCurrentIndex(0);
                    tab->openResultSearch();
                    tab->resultSearch()->findField()->setText(QStringLiteral("ship"));
                    tab->resultSearch()->columnBox()->setCurrentIndex(tab->resultSearch()->columnBox()->findText(QStringLiteral("status")));
                    tab->resultSearch()->replaceField()->setText(QStringLiteral("dispatched"));
                }
            });
        });
    }
    if (script == "customize-restore") {
        // Items taken out, then Restore Defaults clicked, as a person would.
        later(900, window, [window] {
            ToolbarLayout::instance().setItems({"left", "status", "reload"});
            window->registry()->action("view.customizeToolbar")->trigger();
            later(1500, window, [window] {
                if (auto* restore = window->findChild<QPushButton*>("ToolbarRestoreDefaults")) restore->click();
            });
        });
    }
    if (script == "customize") {
        // Customize Toolbar, with User and Workspaces added, as the sheet shows them.
        later(900, window, [window] {
            ToolbarLayout::instance().setItems(ToolbarLayout::defaults() + QStringList{"user", "workspaces"});
            window->registry()->action("view.customizeToolbar")->trigger();
            later(4000, [] { ToolbarLayout::instance().restoreDefaults(); });
        });
    }
    if (script == "metrics" || script == "metrics-settings") {
        // A sample board on whatever the demo connects to: catalog counts, a series,
        // an input feeding a scoreboard. metrics-settings opens a chart's settings.
        later(1800, window, [window, script] {
            namespace mt = rowan::metrics;
            QFile::remove(BoardStore::path());
            BoardStore::instance().reload();
            Workspace* ws = window->current();
            ws->showMetricsBoard();
            MetricsBoard* board = ws->metricsBoard();
            if (!board) return;
            board->newBoard(QStringLiteral("Database overview"));
            const auto place = [board](mt::Kind kind, const QRect& rect, const QString& label, const QString& sql) {
                const QString id = board->addObject(kind, rect.topLeft());
                mt::Object* o = board->board()->find(id);
                o->rect = mt::snapped(rect);
                o->label = label;
                o->sql = sql;
                board->objectChanged(id);
                return id;
            };
            const QString pattern = place(mt::Kind::Input, {16, 16, 240, 88}, QStringLiteral("Table name like"), {});
            board->board()->find(pattern)->name = QStringLiteral("pattern");
            board->board()->find(pattern)->value = QStringLiteral("pg_%");
            board->objectChanged(pattern);
            const QString tables = place(mt::Kind::Score, {16, 120, 240, 136}, QStringLiteral("Matching tables"),
                                         QStringLiteral("SELECT count(*) AS tables, 'named like ' || $pattern AS detail FROM pg_class WHERE relname LIKE $pattern"));
            board->board()->find(tables)->refresh = mt::Refresh::OnEvent;
            board->link(pattern, tables);
            place(mt::Kind::Bar, {272, 16, 440, 240}, QStringLiteral("Objects by kind"),
                  QStringLiteral("SELECT CASE relkind WHEN 'r' THEN 'tables' WHEN 'i' THEN 'indexes' WHEN 'v' THEN 'views' WHEN 'S' THEN 'sequences' "
                                 "WHEN 't' THEN 'toast' ELSE 'other' END AS kind, count(*) AS objects FROM pg_class GROUP BY 1 ORDER BY 2 DESC"));
            place(mt::Kind::Pie, {728, 16, 360, 240}, QStringLiteral("Columns by schema"),
                  QStringLiteral("SELECT table_schema AS schema, count(*) AS columns FROM information_schema.columns GROUP BY 1 ORDER BY 2 DESC LIMIT 5"));
            place(mt::Kind::Line, {16, 272, 640, 240}, QStringLiteral("Signups, last 30 days"),
                  QStringLiteral("SELECT to_char(current_date - n, 'MM-DD') AS day, (120 + 40 * sin(n / 4.0))::int AS signups "
                                 "FROM generate_series(29, 0, -1) n"));
            place(mt::Kind::Table, {672, 272, 416, 240}, QStringLiteral("Largest tables"),
                  QStringLiteral("SELECT relname AS table, pg_size_pretty(pg_total_relation_size(oid)) AS size FROM pg_class "
                                 "WHERE relkind = 'r' ORDER BY pg_total_relation_size(oid) DESC LIMIT 8"));
            board->showBoard(board->currentId());
            board->submit(pattern);
            if (script == "metrics-settings") {
                for (const mt::Object& o : board->board()->objects)
                    if (o.kind == mt::Kind::Bar) later(800, board, [board, id = o.id] { board->edit(id); });
            }
        });
    }
    if (script == "notifications") {
        // The bell's list with a job of each kind and state: running, done, failed, stopped.
        later(1500, window, [window] {
            JobCenter& center = JobCenter::instance();
            const QString where = QStringLiteral("demo-db · postgres");
            Job* failed = center.start(Job::Kind::Restore, QStringLiteral("Restore orders_2026-11-01.dump into staging"), where, window);
            failed->finish(Job::State::Failed, QStringLiteral("pg_restore: error: could not execute query: ERROR:  relation \"orders\" already exists"));
            Job* stopped = center.start(Job::Kind::Import, QStringLiteral("Import events.json into events"), where, window);
            stopped->finish(Job::State::Stopped, QStringLiteral("Stopped. Nothing was imported."));
            Job* done = center.start(Job::Kind::Export, QStringLiteral("Export 3 items to Exports"), where, window);
            done->finish(Job::State::Done, QStringLiteral("Exported 3 items, 1,204,331 rows, to Exports."), QDir::tempPath());
            Job* backup = center.start(Job::Kind::Backup, QStringLiteral("Back up postgres to postgres_2026-11-06.dump"), where, window);
            backup->setProgress(-1, QStringLiteral("pg_dump: dumping contents of table \"public.orders\""));
            Job* running = center.start(Job::Kind::Import, QStringLiteral("Import orders_march.csv into orders"), where, window);
            running->setProgress(0.62, QStringLiteral("742,118 rows…"));
            window->current()->showNotifications();
        });
    }
    if (script == "export" || script == "export-sql" || script == "export-excel") {
        // The export wizard on orders; or as SQL with a second schema's table checked too.
        later(1800, window, [window, script] {
            QSettings().remove(QStringLiteral("export"));
            window->registry()->action(QStringLiteral("file.export"))->trigger();
            ExportSheet* sheet = window->current()->exportSheet();
            if (sheet && script == "export-excel") sheet->format()->setCurrentIndex(3);
            if (!sheet || script != "export-sql") return;
            sheet->setChecked({QStringLiteral("billing"), QStringLiteral("invoices")}, true);
            sheet->format()->setCurrentIndex(2);
            if (QTreeWidgetItem* item = sheet->itemFor({QStringLiteral("billing"), QStringLiteral("invoices")})) item->setCheckState(2, Qt::Checked);
            sheet->gzip()->setChecked(true);
        });
    }
    if (script == "import-csv" || script == "import-new" || script == "import-sql") {
        // The import wizard on a sample file: into orders, into a new table, or an SQL dump.
        later(1500, window, [window, script] {
            const QString folder = QDir::temp().filePath(QStringLiteral("rowan-demo-import"));
            QDir().mkpath(folder);
            QString path;
            if (script == "import-sql") {
                path = QDir(folder).filePath(QStringLiteral("seed_orders.sql"));
                QFile f(path);
                if (!f.open(QIODevice::WriteOnly)) return;
                f.write("-- Seed data for the demo\nSET client_encoding = 'UTF8';\n\n"
                        "INSERT INTO orders (customer, status, total, paid) VALUES\n"
                        "    ('Ana Ruiz', 'paid', 89.50, true),\n    ('Tom Ng', 'shipped', 249.00, true),\n"
                        "    ('Lee Park', 'pending', 12.00, false);\n\n"
                        "UPDATE orders SET status = 'shipped' WHERE paid AND status = 'paid';\n");
            } else {
                path = QDir(folder).filePath(script == "import-new" ? QStringLiteral("Customer Signups.csv") : QStringLiteral("orders_march.csv"));
                QFile f(path);
                if (!f.open(QIODevice::WriteOnly)) return;
                if (script == "import-new")
                    f.write("id,email,signed_up,plan,trial\n1,ana@example.com,2026-03-01,pro,true\n2,tom@example.com,2026-03-02,free,false\n"
                            "3,lee@example.com,2026-03-04,team,true\n4,mia@example.com,2026-03-09,pro,false\n");
                else
                    f.write("ID,Status,Total,Paid,Note\n1041,paid,89.50,true,\n1042,shipped,249.00,true,\"Gift, wrapped\"\n"
                            "1043,paid,12.00,false,\n1044,pending,35.00,false,Call first\n");
            }
            ImportSheet::fileChooser() = [path](ImportSheet::Kind, const QString&) { return path; };
            const auto kind = script == "import-sql" ? rowan::import::Kind::Sql : rowan::import::Kind::Csv;
            window->current()->showImport(kind, script == "import-csv" ? rowan::TableRef{QStringLiteral("public"), QStringLiteral("orders")}
                                                                       : rowan::TableRef{});
        });
    }
    if (script == "backup" || script == "backup-run" || script == "restore") {
        // The Backup or Restore window on this connection; backup-run backs up into a temp folder.
        later(1500, window, [driver, params, script] {
            rowan::ProfileStore store;
            rowan::ConnectionProfile saved = params.profile;
            saved.user = QStringLiteral("postgres");  // the dev server trusts it; rowan_dev's password isn't in this keychain
            for (const rowan::ConnectionProfile& p : store.load())
                if (p.name == saved.name) saved.id = p.id;
            store.upsert(saved);
            QSettings().remove(QStringLiteral("backup"));
            QSettings().remove(QStringLiteral("restore"));
            BackupWindow* w = BackupWindow::open(script == "restore" ? BackupWindow::Mode::Restore : BackupWindow::Mode::Backup,
                                                 driver, saved.id, saved.database);
            if (script != "backup-run") return;
            BackupWindow::fileChooser() = [](BackupWindow::Mode, const QString&) {
                const QString folder = QDir::temp().filePath(QStringLiteral("rowan-demo-backups"));
                QDir().mkpath(folder);
                return folder;
            };
            QObject::connect(w, &BackupWindow::ready, w, [w] {
                if (!w->isRunning() && w->log()->toPlainText().isEmpty()) later(300, w, [w] { w->start(); });
            });
        });
    }
    if (script == "diagram" || script == "diagram-settings" || script == "diagram-key" || script == "diagram-fit") {
        // The public schema's diagram, laid out fresh; or a table's settings; or a key being drawn;
        // or zoomed to fit.
        later(2000, window, [window, script] {
            QSettings().remove(QStringLiteral("diagram"));
            window->current()->showDiagram(QStringLiteral("public"));
            later(600, window, [window, script] {
                DiagramView* diagram = window->current()->diagram();
                if (!diagram) return;
                diagram->arrange(rowan::diagram::Order::Groups);
                if (script == "diagram-fit") diagram->zoomToFit();
                if (script == "diagram-settings" && diagram->box(QStringLiteral("orders"))) diagram->showSettings(diagram->box(QStringLiteral("orders")));
                if (script == "diagram-key" && diagram->box(QStringLiteral("audit_log")) && diagram->box(QStringLiteral("orders")))
                    diagram->askForeignKey(diagram->box(QStringLiteral("audit_log")), diagram->box(QStringLiteral("orders")));
            });
        });
    }
    if (script == "search") {
        // Search in Database for "paid": two tables turn it up.
        later(1800, window, [window] {
            window->current()->showDatabaseSearch();
            DatabaseSearch* search = window->current()->databaseSearch();
            search->valueField()->setText(QStringLiteral("paid"));
            search->start();
        });
    }
    if (script == "users" || script == "users-grants") {
        // User Management on app: CREATEDB ticked; or its Table Privileges on orders.
        later(1800, window, [window, script] {
            window->current()->showUserManagement();
            later(900, window, [window, script] {
                UserManagement* users = window->current()->userManagement();
                users->privilegeBox("CREATEDB")->setChecked(true);
                if (script == "users-grants") {
                    users->tabs()->setCurrentIndex(2);
                    users->schemaBox()->setCurrentText(QStringLiteral("public"));
                    users->tableBox()->setCurrentText(QStringLiteral("orders"));
                }
            });
        });
    }
    if (script == "processes") {
        // Ctrl+., the second process picked.
        later(1500, window, [window] {
            window->current()->showProcessList(4102);
        });
    }
    if (script == "lock") {
        // The demo's own passcode, then locked: every window covered.
        later(1500, window, [] {
            PasscodeLock::instance().enable(QStringLiteral("demo"), [](bool ok, const QString&) {
                if (ok) PasscodeLock::instance().lock();
            });
        });
    }
    if (script == "safe-menu") {
        later(1500, window, [window] { window->current()->showSafeModeMenu(); });
    }
    if (script == "move-tab") {
        // The pane's tab held over the own pane's strip, between its tabs: the drop mark shows.
        // Late enough for a pane kept from an earlier run to be back.
        later(2600, window, [window] {
            Workspace* ws = window->current();
            QueryView* pane = ws->splitPanes().isEmpty() ? ws->splitPane(Qt::Horizontal) : ws->splitPanes().front();
            if (!pane) return;
            later(600, window, [window, pane] {
                QTabBar* strip = window->queryView()->tabBar();
                if (strip->count() < 2) return;
                static QMimeData mime;
                mime.setData(QLatin1String(QueryView::tabMimeType()), QByteArray());
                QueryView::setDraggedTab(pane, pane->tabObject(0));
                // Just inside the front tab, which is in view however many tabs the strip holds.
                const QPoint at(strip->tabRect(strip->currentIndex()).left() + 4, strip->height() / 2);
                QDragEnterEvent enter(at, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(strip, &enter);
                QDragMoveEvent move(at, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(strip, &move);
            });
        });
    }
    if (script == "queries" || script == "query-edit") {
        // Saved queries on disk, fresh each time: folders, keywords and a team folder.
        rowan::QueryLibrary& library = rowan::QueryLibrary::instance();
        const QString place = library.placeFor(window->queryView()->connectionId(), QStringLiteral("demo-db"));
        QDir(place).removeRecursively();
        const QString team = QFileInfo(library.root()).absolutePath() + QStringLiteral("/Team Queries");
        QDir(team).removeRecursively();
        QDir().mkpath(team);
        library.write(team + QStringLiteral("/Weekly signups.sql"), QStringLiteral("SELECT date_trunc('week', created_at), count(*)\nFROM users\nGROUP BY 1;\n"));
        library.addSharedFolder(team);
        const QString own = library.placeFor(window->queryView()->connectionId(), QStringLiteral("demo-db"));
        library.create(own, QStringLiteral("Reports"), QStringLiteral("Monthly revenue"),
                       QStringLiteral("SELECT date_trunc('month', paid_at) AS month, sum(total)\nFROM orders\nWHERE paid\nGROUP BY 1\nORDER BY 1 DESC;\n"),
                       {QStringLiteral("rev")}, window, {});
        library.create(own, QStringLiteral("Reports"), QStringLiteral("Top customers"),
                       QStringLiteral("SELECT customer_id, sum(total)\nFROM orders\nGROUP BY 1\nORDER BY 2 DESC\nLIMIT 10;\n"),
                       {QStringLiteral("top"), QStringLiteral("cust")}, window, {});
        library.create(own, QStringLiteral("Cleanup"), QStringLiteral("Stale sessions"),
                       QStringLiteral("DELETE FROM sessions WHERE seen_at < now() - interval '30 days';\n"), {}, window, {});
        library.create(own, {}, QStringLiteral("Active users"), QStringLiteral("SELECT * FROM users WHERE active;\n"), {}, window, {});
        later(1500, window, [window, script, own] {
            window->workspaceSidebar()->setTab(WorkspaceSidebar::Queries);
            const QString path = own + QStringLiteral("/Reports/Monthly revenue.sql");
            window->queryView()->openFile(path, false);
            if (script == "query-edit")
                window->current()->queryEditSheet()->present(
                    QObject::tr("Edit Query"), QStringLiteral("Monthly revenue"), QStringLiteral("Reports"),
                    {QStringLiteral("Cleanup"), QStringLiteral("Reports")}, {QStringLiteral("rev")},
                    rowan::QueryLibrary::readSql(path), [](const QString&, const QString&, const QStringList&, const QString&) {});
        });
    }
    if (script == "chart-bar" || script == "chart-line" || script == "chart-pie" || script == "result-edit" || script == "result-dup" || script == "chart-more") {
        // A query's result as a chart, with a year of figures to draw; or a result being edited.
        auto* wait = new QTimer(window);
        wait->start(200);
        QObject::connect(wait, &QTimer::timeout, window, [window, wait, script, sql, value = parser.value("value")] {
            QueryTab* tab = window->queryView()->currentTab();
            if (!tab || tab->isRunning() || tab->resultCount() == 0) return;
            wait->deleteLater();
            if (!sql.isEmpty() && script == "result-edit") {  // a real query on a real table, one cell changed
                later(900, window, [tab, value] {
                    if (ResultModel* model = tab->currentModel()) {
                        model->setData(model->index(0, 1), value, Qt::EditRole);
                        tab->table()->setCurrentIndex(model->index(1, 1));
                    }
                });
                return;
            }
            // --open query already ran it; a chart comment above the query opens the chart.
            if (!sql.isEmpty() && script.startsWith(QStringLiteral("chart"))) return;
            if (script == "result-dup") {
                tab->editor()->setPlainText(QStringLiteral("SELECT id, paid FROM orders"));
                tab->runAll();
                later(900, window, [tab] {
                    if (ResultModel* model = tab->currentModel()) {
                        model->toggleBooleans({model->index(1, 1)});
                        tab->table()->selectRow(0);
                        tab->duplicateSelectedRows();
                    }
                });
                return;
            }
            if (script == "chart-more") {
                tab->editor()->setPlainText(QStringLiteral("-- linechart x: n, y: half\nSELECT n, n / 2 AS half\nFROM generate_series(0, 2499) n;"));
                tab->runAll();
                return;
            }
            if (script == "result-edit") {
                tab->editor()->setPlainText(QStringLiteral("SELECT id, name\nFROM orders\nORDER BY id;"));
                tab->runAll();
                later(900, window, [tab] {
                    if (ResultModel* model = tab->currentModel()) {
                        model->setData(model->index(0, 0), QStringLiteral("41"), Qt::EditRole);
                        tab->table()->setCurrentIndex(model->index(1, 1));
                    }
                });
                return;
            }
            const QString kind = script == "chart-line" ? QStringLiteral("linechart")
                                 : script == "chart-pie" ? QStringLiteral("piechart")
                                                         : QStringLiteral("barchart");
            const QString axes = script == "chart-pie" ? QStringLiteral("label: month, value: revenue")
                                                       : QStringLiteral("x: month, y: revenue, y: costs");
            tab->editor()->setPlainText(QStringLiteral("-- %1 %2\nSELECT to_char(paid_at, 'Mon') AS month,\n       sum(total) AS revenue,\n       sum(cost) AS costs\nFROM orders\nGROUP BY 1;").arg(kind, axes));
            tab->runAll();
            later(900, window, [tab, script] {
                QList<rowan::ColumnInfo> columns{{QStringLiteral("month"), QStringLiteral("text")},
                                                 {QStringLiteral("revenue"), QStringLiteral("numeric")},
                                                 {QStringLiteral("costs"), QStringLiteral("numeric")}};
                columns[1].numeric = columns[2].numeric = true;
                const QStringList months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
                const QList<int> revenue{42, 48, 51, 47, 58, 63, 61, 70, 74, 69, 82, 95};
                const QList<int> costs{30, 31, 35, 33, 37, 40, 41, 44, 45, 47, 50, 55};
                QList<rowan::Row> rows;
                const int count = script == "chart-pie" ? 6 : 12;
                for (int i = 0; i < count; ++i)
                    rows.append({months[i], QString::number(revenue[i] * 1000), QString::number(costs[i] * 1000)});
                tab->chart()->setResult(columns, rows);
            });
        });
    }
    if (script == "viewer") {
        const QString path = QDir::tempPath() + QStringLiteral("/Rowan demo/monthly revenue.sql");
        QDir().mkpath(QFileInfo(path).absolutePath());
        rowan::QueryLibrary::instance().write(path,
            QStringLiteral("-- Revenue by month, paid orders only\nSELECT date_trunc('month', paid_at) AS month,\n       sum(total) AS revenue\nFROM orders\nWHERE paid\nGROUP BY 1\nORDER BY 1 DESC;\n"));
        rowan::QueryLibrary::instance().flush();
        later(800, window, [window, path] {
            window->hide();  // the viewer alone, for its picture
            SqlViewer* viewer = SqlViewer::open(path);
            viewer->resize(900, 560);
            viewer->editor()->moveCursor(QTextCursor::End);
            viewer->editor()->insertPlainText(QStringLiteral("-- draft"));
        });
    }
    if (script == "params") {
        // Query parameters on, and a run that asks for its values.
        EditorOptions::instance().setQueryParams(true);
        EditorOptions::instance().setParamFormat(rowan::queryparams::Format::Colon);
        // Once --open query's own sample run has finished, so this run isn't ignored.
        auto* wait = new QTimer(window);
        wait->start(200);
        QObject::connect(wait, &QTimer::timeout, window, [window, wait] {
            QueryTab* tab = window->queryView()->currentTab();
            if (!tab || tab->isRunning() || tab->resultCount() == 0) return;
            wait->deleteLater();
            tab->editor()->setPlainText(QStringLiteral(
                "SELECT id, status, total\nFROM orders\nWHERE status = :status\n  AND total > :min_total\nORDER BY total DESC;"));
            tab->run();
            later(700, window, [window] {
                const QList<QLineEdit*> fields = window->current()->variablesSheet()->fields();
                if (fields.size() == 2) {
                    fields[0]->setText(QStringLiteral("'shipped'"));
                    fields[1]->setText(QStringLiteral("100"));
                }
            });
        });
    }
    if (script == "params-off") {
        EditorOptions::instance().setQueryParams(false);
        QSettings().remove(QStringLiteral("editor/paramValues"));
    }
    if (script == "scroll-end") {
        later(1800, window, [window] {
            for (auto* scroll : window->settings()->findChildren<QScrollArea*>("SettingsPageScroll"))
                scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        });
    }
    if (script == "split-down") {
        // A pane below the table, with a Tabular Right statement in it.
        later(1400, window, [window] {
            QueryView* pane = window->current()->splitPane(Qt::Vertical);
            if (!pane) return;
            later(600, pane, [pane] {
                if (QueryTab* tab = pane->currentTab()) {
                    rowan::sqlformat::Options options;
                    options.layout = rowan::sqlformat::Layout::TabularRight;
                    tab->editor()->setPlainText(rowan::sqlformat::format(
                        QStringLiteral("select id, total from orders where paid and total > 10 order by total desc"), options));
                }
            });
        });
    }
    if (script == "vim-options") {
        EditorOptions::instance().setVimMode(true);
        VimConfig::instance().load(QStringLiteral("set relativenumber hlsearch ignorecase smartcase"));
        later(1400, window, [window] {
            QueryTab* tab = window->queryView()->currentTab();
            if (!tab) return;
            SqlEditor* editor = tab->editor();
            editor->setFocus();
            // /status, Enter: every match lit, the caret on the first, numbers counted from it.
            for (const QChar c : QStringLiteral("/status\r")) {
                QKeyEvent press(QEvent::KeyPress, c == u'\r' ? Qt::Key_Return : c == u'/' ? Qt::Key_Slash : c.toUpper().unicode(),
                                Qt::NoModifier, QString(c));
                QApplication::sendEvent(editor, &press);
            }
        });
    }
    if (script == "vim" || script == "vim-off") {
        EditorOptions::instance().setVimMode(script == "vim");
        if (script == "vim")
            later(1400, window, [window] {
                QueryTab* tab = window->queryView()->currentTab();
                if (!tab) return;
                SqlEditor* editor = tab->editor();
                editor->setFocus();
                QTextCursor at = editor->textCursor();
                at.setPosition(editor->document()->findBlockByNumber(1).position());
                editor->setTextCursor(at);
                // Visual Line over two lines, the way a Vim user would: V j
                for (const auto& [key, text] : {std::pair{Qt::Key_V, QStringLiteral("V")}, std::pair{Qt::Key_J, QStringLiteral("j")}}) {
                    QKeyEvent press(QEvent::KeyPress, key, text == u"V" ? Qt::ShiftModifier : Qt::NoModifier, text);
                    QApplication::sendEvent(editor, &press);
                }
            });
    }
    if (script == "tabs") {
        for (int i = 0; i < 14; ++i)
            later(900 + i * 60, window, [window] { window->queryView()->newTab(); });
    }
    if (script == "toggle") {
        later(400, [&theme] { theme.setSidebarTranslucent(false); });
        later(700, [&theme] { theme.setSidebarTranslucent(true); });
    } else if (script == "settings") {
        later(400, window, [window] { window->settings()->slideOpen(); });
        later(900, window, [window] { window->settings()->slideClosed(); });
    }
    return app.exec();
}
