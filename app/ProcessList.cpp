#include "ProcessList.h"

#include <QApplication>
#include <QFileDialog>
#include <QSaveFile>
#include <QStandardPaths>
#include <QToolTip>
#include <QDir>
#include "Export.h"
#include "GeneralOptions.h"

#include <QCheckBox>
#include <QClipboard>
#include <QSettings>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QVBoxLayout>

#include "DateText.h"
#include "GridClipboard.h"
#include "GridDelegate.h"
#include "ResultModel.h"
#include "ServerTools.h"
#include "SqlScript.h"
#include "TableGridModel.h"
#include "uikit/GridHeader.h"
#include "uikit/Theme.h"

using rowan::Session;
using uikit::FontRole;
namespace metric = uikit::metric;

namespace {

constexpr int kTableHeight = 320;
constexpr int kTableMinHeight = 120;  // a few rows, when the window is short
constexpr int kSheetWidth = 960;
constexpr int kMaxColumnWidth = 220;  // a long application name doesn't squeeze the query out
constexpr int kTooltipChars = 2000;   // a huge statement's start; Quick Look has the rest

// Asks for its usual height but gives it up first when the window is short, so
// the buttons below stay in view.
class ProcessTable : public QTableView {
public:
    using QTableView::QTableView;
    QSize sizeHint() const override { return {QTableView::sizeHint().width(), kTableHeight}; }
    QSize minimumSizeHint() const override { return {QTableView::minimumSizeHint().width(), kTableMinHeight}; }
};

// pg_stat_activity's names as headers people read, the raw name on hover, and
// start times in the app's date format. Sorting still uses the raw values.
class ProcessModel : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        const QVariant raw = QSortFilterProxyModel::headerData(section, orientation, Qt::DisplayRole);
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole) return ProcessList::columnTitle(raw.toString());
        if (orientation == Qt::Horizontal && role == Qt::ToolTipRole) return raw;
        return QSortFilterProxyModel::headerData(section, orientation, role);
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (isStarted(index.column())) {
            if (role == Qt::DisplayRole) {
                const QVariant value = QSortFilterProxyModel::data(index, role);
                return value.isNull() ? value : QVariant(datetext::shortFromServer(value.toString()));
            }
            if (role == TableGridModel::TimestampRole) return false;  // already in its final form
        }
        return QSortFilterProxyModel::data(index, role);
    }

private:
    bool isStarted(int column) const {
        return QSortFilterProxyModel::headerData(column, Qt::Horizontal, Qt::DisplayRole).toString() == u"query_start";
    }
};

}  // namespace

QString ProcessList::columnTitle(const QString& column) {
    static const QHash<QString, QString> titles{
        {QStringLiteral("pid"), tr("PID")},
        {QStringLiteral("datname"), tr("Database")},
        {QStringLiteral("usename"), tr("User")},
        {QStringLiteral("application_name"), tr("Application")},
        {QStringLiteral("client_addr"), tr("Client")},
        {QStringLiteral("query_start"), tr("Started")},
        {QStringLiteral("state"), tr("State")},
        {QStringLiteral("query"), tr("Query")},
    };
    return titles.value(column, column);
}

QString ProcessList::listSql() const { return rowan::servertools::processListSql(showIdle_->isChecked()); }

ProcessList::ProcessList(Session::DriverFactory factory, uikit::FramelessWindow* host)
    : SlidePanel(Mode::Sheet, host), factory_(std::move(factory)) {
    setObjectName(QStringLiteral("ProcessList"));
    setSheetWidth(kSheetWidth);  // room for the query, the column that matters
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);

    title_ = new QLabel(tr("Process List"), content);
    title_->setFont(uikit::font(FontRole::Title));
    count_ = new QLabel(content);
    count_->setProperty("role", "secondary");
    // Every session is listed; idle ones can be left out.
    showIdle_ = new QCheckBox(tr("Show idle"), content);
    showIdle_->setObjectName(QStringLiteral("ProcessShowIdle"));
    showIdle_->setChecked(QSettings().value(QStringLiteral("processList/showIdle"), true).toBool());
    auto* header = new QHBoxLayout;
    header->setSpacing(metric::s12);
    header->addWidget(title_);
    header->addStretch();
    header->addWidget(showIdle_);
    header->addWidget(count_);

    model_ = new ResultModel(this);
    sorted_ = new ProcessModel(this);
    sorted_->setSourceModel(model_);
    sorted_->setSortRole(Qt::EditRole);
    table_ = new ProcessTable(content);
    table_->setObjectName(QStringLiteral("ProcessTable"));
    table_->setModel(sorted_);
    table_->setItemDelegate(new GridDelegate(table_));
    // Drawn like every other grid: its header, row height, striping and no cell lines.
    table_->setHorizontalHeader(new uikit::GridHeader(table_));
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setHighlightSections(false);
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->setTextElideMode(Qt::ElideRight);
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    uikit::styleGrid(table_);
    GridDelegate::installRowTab(table_);
    table_->viewport()->installEventFilter(this);  // full text of a cut-off cell as a tooltip
    table_->installEventFilter(this);              // Esc closes the sheet from the table too
    table_->setSortingEnabled(true);
    // Newest first, as the server sends them, until a header is clicked.
    table_->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    sorted_->sort(-1);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);
    gridclipboard::installCopy(table_);
    // In the table's place when nothing's listed, so the sheet doesn't jump.
    empty_ = new QLabel(content);
    empty_->setObjectName(QStringLiteral("ProcessEmpty"));
    empty_->setProperty("role", "secondary");
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setWordWrap(true);
    empty_->setMinimumHeight(kTableMinHeight);  // the table's room, shrinking with it
    empty_->hide();
    notice_ = new QLabel(content);
    notice_->setObjectName(QStringLiteral("ProcessNotice"));
    notice_->setProperty("role", "secondary");
    notice_->setWordWrap(true);
    notice_->hide();

    error_ = new QLabel(content);
    error_->setProperty("role", "danger");
    error_->setWordWrap(true);
    error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_->hide();

    refresh_ = new QPushButton(tr("Refresh"), content);
    refresh_->setObjectName(QStringLiteral("ProcessRefresh"));
    auto* done = new QPushButton(tr("Done"), content);
    done->setObjectName(QStringLiteral("ProcessDone"));
    // Both stop someone's work, so neither is the default: Enter never runs them.
    kill_ = new QPushButton(tr("Kill"), content);
    kill_->setObjectName(QStringLiteral("ProcessKill"));
    kill_->setToolTip(tr("Cancel the selected queries. Their sessions stay connected."));
    terminate_ = new QPushButton(tr("Terminate Session…"), content);
    terminate_->setObjectName(QStringLiteral("ProcessTerminate"));
    terminate_->setToolTip(tr("End the selected sessions and roll back what they haven't committed."));
    for (QPushButton* button : {done, kill_, terminate_}) {
        button->setAutoDefault(false);
        button->setDefault(false);
    }
    // A destructive button: the usual body, its label in the danger color.
    const auto tintTerminate = [this] {
        QPalette palette = terminate_->palette();
        palette.setColor(QPalette::ButtonText, uikit::color(uikit::Token::DangerText));
        terminate_->setPalette(palette);
    };
    tintTerminate();
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, terminate_, tintTerminate);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(refresh_);
    buttons->addStretch();
    buttons->addWidget(kill_);
    buttons->addWidget(terminate_);
    buttons->addSpacing(metric::s12);
    buttons->addWidget(done);

    layout->addLayout(header);
    layout->addWidget(table_, 1);
    layout->addWidget(empty_, 1);
    layout->addWidget(error_);
    layout->addWidget(notice_);
    layout->addLayout(buttons);
    setContent(content);

    // Refreshing by hand starts clean; the refresh after a kill keeps what it said.
    connect(refresh_, &QPushButton::clicked, this, [this] {
        keepError_ = false;
        refresh();
    });
    connect(showIdle_, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("processList/showIdle"), on);
        refresh();
    });
    connect(kill_, &QPushButton::clicked, this, [this] { kill(false); });
    connect(terminate_, &QPushButton::clicked, this, [this] { kill(true); });
    connect(done, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
    connect(table_, &QWidget::customContextMenuRequested, this, &ProcessList::showMenu);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, &ProcessList::updateButtons);
    connect(table_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        const QString column = sorted_->headerData(index.column(), Qt::Horizontal).toString();
        const QRect rect = table_->visualRect(index);
        emit quickLookRequested(column, index.data(Qt::EditRole).toString(),
                                QRect(table_->viewport()->mapTo(window(), rect.topLeft()), rect.size()));
    });
    // Its connection goes when it closes; the next open makes a fresh one.
    connect(this, &SlidePanel::openChanged, this, [this](bool open) {
        if (open || !session_) return;
        session_->deleteLater();
        session_ = nullptr;
    });
    updateButtons();
}

void ProcessList::present(const rowan::ConnectParams& params, int select) {
    params_ = params;
    select_ = select;
    error_->hide();
    notice_->hide();
    keepError_ = false;
    slideOpen();
    refresh();
    table_->setFocus();
}

void ProcessList::ensureSession() {
    if (session_) return;
    auto* session = new Session(factory_, this);
    session_ = session;
    connect(session, &Session::opened, this, [this] { refresh(); });
    connect(session, &Session::openFailed, this, &ProcessList::showError);
    connect(session, &Session::statementFinished, this, [this](const rowan::QueryResult& result) {
        if (!result.error.isEmpty()) {
            const QString error = result.errorMessage.isEmpty() ? result.error : result.errorMessage;
            if (killRuns_.contains(result.runId)) {
                // Permission denied and the like: the server's words are said after the run.
                killFailed_.append(killRuns_.value(result.runId).value(result.index));
                if (killErrorText_.isEmpty()) killErrorText_ = error;
                return;
            }
            showError(error);
            if (result.runId == listRun_) loading_ = false;
            return;
        }
        if (killRuns_.contains(result.runId)) {
            // pg_cancel_backend and pg_terminate_backend answer false when there was nothing to stop.
            const int pid = killRuns_.value(result.runId).value(result.index);
            if (result.rows.value(0).value(0) != u"t") killFailed_.append(pid);
            else killDone_.append(pid);
            return;
        }
        if (result.runId != listRun_) return;
        loading_ = false;
        // The list that follows a kill keeps what the kill said went wrong.
        if (!keepError_) error_->hide();
        const QList<int> picked = selectedPids();  // still picked after the refresh, while they're listed
        model_->setResult(result.columns, result.rows);
        table_->resizeColumnsToContents();
        // The query takes what's left and cuts off with an ellipsis; its tooltip has all of it.
        const int query = int(result.columns.size()) - 1;
        if (query >= 0) {
            for (int c = 0; c < query; ++c) table_->setColumnWidth(c, qMin(table_->columnWidth(c), kMaxColumnWidth));
            table_->horizontalHeader()->setSectionResizeMode(query, QHeaderView::Stretch);
        }
        const int rows = model_->rowCount();
        count_->setText(rows == 1 ? tr("1 process") : tr("%1 processes").arg(rows));
        empty_->setText(showIdle_->isChecked() ? tr("No other sessions are connected to the server")
                                               : tr("No other session is running a query. Turn on Show idle to see every session."));
        empty_->setVisible(rows == 0);
        table_->setVisible(rows > 0);
        // The one asked for, like the editor's own query, picked and in view.
        if (select_ > 0) {
            for (int r = 0; r < sorted_->rowCount(); ++r)
                if (sorted_->index(r, 0).data(Qt::EditRole).toInt() == select_) {
                    table_->selectRow(r);
                    table_->scrollTo(sorted_->index(r, 0));
                }
            select_ = 0;
        } else if (!picked.isEmpty()) {
            for (int r = 0; r < sorted_->rowCount(); ++r)
                if (picked.contains(sorted_->index(r, 0).data(Qt::EditRole).toInt()))
                    table_->selectionModel()->select(sorted_->index(r, 0),
                                                     QItemSelectionModel::Select | QItemSelectionModel::Rows);
        }
        updateButtons();
    });
    connect(session, &Session::runFinished, this, [this](int runId) {
        if (!killRuns_.contains(runId)) return;
        const bool terminate = killTerminates_.take(runId);
        killRuns_.remove(runId);
        showKillResult(terminate);
        refresh();  // after a kill, what's left
    });
    session->open(params_);
}

void ProcessList::refresh() {
    if (!session_) {
        loading_ = true;
        ensureSession();  // lists once it's open
        return;
    }
    loading_ = true;
    listRun_ = ++runs_;
    session_->runInBackground(listRun_, {rowan::SqlStatement{listSql()}});  // a catalog read: Meta in the console
}

int ProcessList::rowCount() const { return model_->rowCount(); }

QList<int> ProcessList::selectedPids() const {
    QList<int> pids;
    for (int row : gridclipboard::selectedRows(table_)) {
        bool ok = false;
        const int pid = sorted_->index(row, 0).data(Qt::EditRole).toInt(&ok);
        if (ok && pid > 0) pids.append(pid);
    }
    return pids;
}

// pg_cancel_backend stops the query and keeps the session (Kill);
// pg_terminate_backend ends the session as well. Safe Mode sees them first.
void ProcessList::kill(bool terminate) {
    const QList<int> pids = selectedPids();
    if (pids.isEmpty() || !session_) return;
    QStringList statements;
    for (int pid : pids)
        statements.append(rowan::servertools::stopProcessSql(pid, terminate));
    const auto send = [this, statements, pids, terminate, self = QPointer<ProcessList>(this)] {
        if (!self || !session_) return;
        QList<rowan::SqlStatement> run;
        for (const QString& sql : statements) run.append({sql});
        const int runId = ++runs_;
        killRuns_.insert(runId, pids);
        killTerminates_.insert(runId, terminate);
        killDone_.clear();
        killFailed_.clear();
        killErrorText_.clear();
        keepError_ = false;
        error_->hide();
        notice_->hide();
        session_->runScript(runId, run);
        emit killed(pids);
    };
    const auto guarded = [this, statements, send] {
        if (guard_) guard_(statements, send);
        else send();
    };
    if (!confirm_) {
        guarded();
        return;
    }
    // Both are asked about first: a mis-click on Kill stops someone's work.
    if (terminate)
        confirm_(pids.size() == 1 ? tr("Terminate session %1?").arg(pids[0]) : tr("Terminate %1 sessions?").arg(pids.size()),
                 tr("This ends the session as well as its query, and rolls back what it hasn't committed."),
                 {tr("Cancel"), tr("Terminate")}, [guarded](int choice) {
            if (choice == 1) guarded();
        }, 1);
    else
        confirm_(pids.size() == 1 ? tr("Kill the query in process %1?").arg(pids[0]) : tr("Kill the queries in %1 processes?").arg(pids.size()),
                 tr("The query stops and rolls back; its session stays connected."), {tr("Cancel"), tr("Kill")},
                 [guarded](int choice) {
            if (choice == 1) guarded();
        }, 1);
}

// What the server said: which were stopped, and which had nothing running by then.
void ProcessList::showKillResult(bool terminate) {
    const auto list = [](const QList<int>& pids) {
        QStringList out;
        for (int pid : pids) out.append(QString::number(pid));
        return out.join(QStringLiteral(", "));
    };
    if (!killFailed_.isEmpty()) {
        // The server's own reason when it gave one, like permission denied.
        const QString why = !killErrorText_.isEmpty() ? killErrorText_.section(u'\n', 0, 0)
                            : killFailed_.size() == 1 ? tr("It may have finished already, or belong to a user you can't signal.")
                                                      : tr("They may have finished already, or belong to a user you can't signal.");
        showError((killFailed_.size() == 1 ? tr("Process %1 wasn't stopped.").arg(killFailed_[0])
                                           : tr("Processes %1 weren't stopped.").arg(list(killFailed_))) +
                  QLatin1Char(' ') + why);
        keepError_ = true;  // the refresh that follows leaves it showing
    }
    if (!killDone_.isEmpty()) {
        notice_->setText(terminate ? tr("Terminated %1.").arg(list(killDone_)) : tr("Stopped the query in %1.").arg(list(killDone_)));
        notice_->show();
    } else {
        notice_->hide();
    }
}

bool ProcessList::eventFilter(QObject* watched, QEvent* event) {
    // The window's Esc shortcut (a grid's Deselect) would take the key from the table.
    if (watched == table_ && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) &&
        static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape && static_cast<QKeyEvent*>(event)->modifiers() == Qt::NoModifier) {
        event->accept();
        if (event->type() == QEvent::KeyPress) emit dismissed();
        return true;
    }
    if (watched == table_->viewport() && event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const QModelIndex index = table_->indexAt(help->pos());
        const QString text = index.data(Qt::DisplayRole).toString();
        const QFontMetrics fm(table_->font());
        // Only when it's cut off; a value that shows whole needs no tooltip.
        if (index.isValid() && fm.horizontalAdvance(text) > table_->visualRect(index).width() - 2 * uikit::Theme::instance().gridPadding())
            QToolTip::showText(help->globalPos(), text.left(kTooltipChars), table_->viewport(), table_->visualRect(index));
        else
            QToolTip::hideText();
        return true;
    }
    return SlidePanel::eventFilter(watched, event);
}

void ProcessList::showMenu(const QPoint& pos) {
    const QModelIndex at = table_->indexAt(pos);
    if (at.isValid() && !table_->selectionModel()->isSelected(at))
        table_->selectionModel()->setCurrentIndex(at, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    QMenu menu(this);
    menu.addAction(tr("Copy"), this, [this] {
        QGuiApplication::clipboard()->setText(gridclipboard::rowsText(table_, gridclipboard::Format::Text));
    })->setShortcut(QKeySequence::Copy);
    menu.addAction(tr("Copy Selected Cells"), this, [this] {
        QGuiApplication::clipboard()->setText(gridclipboard::selectionText(table_));
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    QMenu* as = menu.addMenu(tr("Copy Rows As"));
    for (const auto& [format, title] : gridclipboard::formats())
        as->addAction(title, this, [this, format] {
            QGuiApplication::clipboard()->setText(gridclipboard::rowsText(table_, format, QStringLiteral("\"pg_stat_activity\"")));
        });
    if (at.isValid()) {
        menu.addAction(tr("Quick Look"), this, [this, at] { emit table_->doubleClicked(at); });
    }
    menu.addSeparator();
    const bool any = !selectedPids().isEmpty();
    menu.addAction(tr("Kill"), this, [this] { kill(false); })->setEnabled(any);
    menu.addAction(tr("Terminate Session…"), this, [this] { kill(true); })->setEnabled(any);
    menu.addSeparator();
    menu.addAction(tr("Refresh"), this, [this] {
        keepError_ = false;
        refresh();
    });
    menu.addAction(tr("Export…"), this, [this] {
        const QString path = exportChooser()(QStringLiteral("processes.csv"));
        QString error;
        if (!path.isEmpty() && !exportTo(path, &error)) QToolTip::showText(QCursor::pos(), error, this);
    });
    menu.exec(table_->viewport()->mapToGlobal(pos));
}

std::function<QString(const QString&)>& ProcessList::exportChooser() {
    static std::function<QString(const QString&)> chooser = [](const QString& suggested) {
        return QFileDialog::getSaveFileName(QApplication::activeWindow(), QObject::tr("Export Processes"),
                                            QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(suggested),
                                            QObject::tr("CSV (*.csv);;JSON (*.json)"));
    };
    return chooser;
}

bool ProcessList::exportTo(const QString& path, QString* error) const {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const bool json = path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive);
    const rowan::CsvStyle csv = GeneralOptions::instance().csv();
    if (json) {
        file.write(rowan::exportformat::jsonStart());
        file.write(rowan::exportformat::jsonRows(model_->columns(), model_->rows(), true));
        file.write(rowan::exportformat::jsonEnd(model_->rows().isEmpty()));
    } else {
        file.write(rowan::exportformat::csvHeader(model_->columns(), csv));
        file.write(rowan::exportformat::csvRows(model_->columns(), model_->rows(), csv));
    }
    if (file.commit()) return true;
    if (error) *error = file.errorString();
    return false;
}

void ProcessList::updateButtons() {
    const bool any = !selectedPids().isEmpty();
    kill_->setEnabled(any);
    terminate_->setEnabled(any);
}

void ProcessList::showError(const QString& error) {
    error_->setText(error);
    error_->show();
}
