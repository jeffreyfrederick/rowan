#include "ImportSheet.h"
#include "Counted.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

#include "Jobs.h"
#include "uikit/FramelessWindow.h"
#include "SqlEditor.h"
#include "tools/Encoding.h"
#include "uikit/Theme.h"
#include "uikit/Style.h"

using rowan::Session;
using rowan::TableRef;
using uikit::FontRole;
using uikit::Token;
namespace imp = rowan::import;
namespace metric = uikit::metric;

namespace {

constexpr int kSheetWidth = 980;
constexpr int kGridHeight = 300;
constexpr int kMaxColumnWidth = 220;
constexpr int kProgressSteps = 1000;
constexpr int kEncodingRows = 20;  // the encoding menu is long; show a screenful
constexpr int kFieldChars = 12;    // the least a pop-up shows before it elides
constexpr int kNewTable = -1;  // the table menu's New Table item
const QString kTab = QStringLiteral("Tab");

QString title(imp::Kind kind) {
    switch (kind) {
    case imp::Kind::Csv: return QObject::tr("Import CSV");
    case imp::Kind::Json: return QObject::tr("Import JSON");
    case imp::Kind::Sql: return QObject::tr("Import SQL Dump");
    }
    return {};
}

QString shownName(const TableRef& t, const QString& schema) { return t.schema == schema ? t.name : t.schema + u'.' + t.name; }

}  // namespace

std::function<QString(ImportSheet::Kind, const QString&)>& ImportSheet::fileChooser() {
    static std::function<QString(Kind, const QString&)> chooser = [](Kind kind, const QString& folder) {
        const QString filter = kind == Kind::Csv    ? QObject::tr("CSV files (*.csv *.tsv *.txt);;All Files (*)")
                               : kind == Kind::Json ? QObject::tr("JSON files (*.json *.jsonl *.ndjson);;All Files (*)")
                                                    : QObject::tr("SQL files (*.sql);;All Files (*)");
        return QFileDialog::getOpenFileName(QApplication::activeWindow(), title(kind), folder, filter);
    };
    return chooser;
}

ImportSheet::ImportSheet(uikit::FramelessWindow* host, Session::DriverFactory factory)
    : SlidePanel(Mode::Sheet, host), factory_(std::move(factory)) {
    setObjectName(QStringLiteral("ImportSheet"));
    setSheetWidth(kSheetWidth);
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    title_ = new QLabel(page);
    title_->setFont(uikit::font(FontRole::Title));
    file_ = new QLabel(page);
    file_->setProperty("role", "secondary");
    file_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    // The file: how it's read.
    delimiter_ = new QComboBox(page);
    delimiter_->setObjectName(QStringLiteral("ImportDelimiter"));
    delimiter_->setEditable(true);
    delimiter_->addItems({QStringLiteral(","), QStringLiteral(";"), kTab, QStringLiteral("|")});
    quote_ = new QComboBox(page);
    quote_->setObjectName(QStringLiteral("ImportQuote"));
    quote_->setEditable(true);
    quote_->addItems({QStringLiteral("\""), QStringLiteral("'")});
    encoding_ = new QComboBox(page);
    encoding_->setObjectName(QStringLiteral("ImportEncoding"));
    // Auto-detect, the usual ones by script, then every other encoding there is.
    encoding_->addItem(tr("Auto-detect"), rowan::encoding::kAuto);
    encoding_->insertSeparator(encoding_->count());
    for (const rowan::encoding::Choice& c : rowan::encoding::common()) encoding_->addItem(c.label, c.name);
    if (const QStringList others = rowan::encoding::all(); !others.isEmpty()) {
        encoding_->insertSeparator(encoding_->count());
        for (const QString& name : others) encoding_->addItem(name, name);
    }
    encoding_->setMaxVisibleItems(kEncodingRows);
    header_ = new QCheckBox(tr("First line is header"), page);
    header_->setObjectName(QStringLiteral("ImportHeader"));
    header_->setChecked(true);
    extra_ = new QCheckBox(tr("Ignore extra fields"), page);
    extra_->setObjectName(QStringLiteral("ImportIgnoreExtra"));
    extra_->setToolTip(tr("A row with more fields than the header imports without the extra ones."));
    transaction_ = new QCheckBox(tr("Run in one transaction"), page);
    transaction_->setObjectName(QStringLiteral("ImportTransaction"));
    transaction_->setChecked(true);
    transaction_->setToolTip(tr("All or nothing: an error undoes every statement before it."));
    auto* fileForm = fileForm_ = new QFormLayout;
    fileForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fileForm->setHorizontalSpacing(metric::s12);
    fileForm->setVerticalSpacing(metric::s8);
    fileForm->addRow(tr("Delimiter"), delimiter_);
    fileForm->addRow(tr("Quote"), quote_);
    fileForm->addRow(tr("Encoding"), encoding_);
    fileForm->addRow(QString(), header_);
    fileForm->addRow(QString(), extra_);
    fileForm->addRow(QString(), transaction_);

    // The table: where it goes, and how columns find their places.
    table_ = new QComboBox(page);
    table_->setObjectName(QStringLiteral("ImportTable"));
    newName_ = new QLineEdit(page);
    newName_->setObjectName(QStringLiteral("ImportNewTable"));
    types_ = new QComboBox(page);
    types_->setObjectName(QStringLiteral("ImportTypes"));
    types_->addItems({tr("Detect data types"), tr("All text")});
    matching_ = new QComboBox(page);
    matching_->setObjectName(QStringLiteral("ImportMatching"));
    matching_->addItems({tr("By name and order"), tr("By name"), tr("By order")});
    ignoreCase_ = new QCheckBox(tr("Ignore case"), page);
    ignoreCase_->setObjectName(QStringLiteral("ImportIgnoreCase"));
    ignoreCase_->setChecked(true);
    auto* matchRow = new QWidget(page);
    auto* matchLayout = new QHBoxLayout(matchRow);
    matchLayout->setContentsMargins(0, 0, 0, 0);
    matchLayout->setSpacing(metric::s12);
    matchLayout->addWidget(matching_, 1);
    matchLayout->addWidget(ignoreCase_);
    option_ = new QComboBox(page);
    option_->setObjectName(QStringLiteral("ImportOption"));
    option_->addItems({tr("Stop on error"), tr("Update on duplicate")});
    // Sized to the form, not to their longest item: a long table or encoding name
    // would otherwise widen the sheet's body past its edge.
    for (QComboBox* box : {delimiter_, quote_, encoding_, table_, types_, matching_, option_}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(kFieldChars);
    }
    auto* tableForm = tableForm_ = new QFormLayout;
    tableForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    tableForm->setHorizontalSpacing(metric::s12);
    tableForm->setVerticalSpacing(metric::s8);
    tableForm->addRow(tr("Table"), table_);
    tableForm->addRow(tr("Name"), newName_);
    tableForm->addRow(tr("Columns"), types_);
    tableForm->addRow(tr("Matching strategy"), matchRow);
    tableForm->addRow(tr("Insert option"), option_);

    auto* forms = new QHBoxLayout;
    forms->setSpacing(metric::s32);
    uikit::centerFormLabels(fileForm);
    uikit::centerFormLabels(tableForm);
    forms->addLayout(fileForm, 1);
    forms->addLayout(tableForm, 1);

    // Below: the first rows with a choice above each column, or the dump's text.
    grid_ = new QTableWidget(page);
    uikit::followItemTokens(grid_->model());
    grid_->setObjectName(QStringLiteral("ImportPreview"));
    grid_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    grid_->setSelectionMode(QAbstractItemView::NoSelection);
    grid_->verticalHeader()->hide();
    grid_->setFont(uikit::font(FontRole::Data));
    grid_->setWordWrap(false);
    sqlPreview_ = new SqlEditor(page);
    sqlPreview_->setObjectName(QStringLiteral("ImportSqlPreview"));
    sqlPreview_->setReadOnly(true);
    pages_ = new QStackedWidget(page);
    pages_->addWidget(grid_);
    pages_->addWidget(sqlPreview_);
    pages_->setFixedHeight(kGridHeight);

    progress_ = new QProgressBar(page);
    progress_->setObjectName(QStringLiteral("ImportProgress"));
    progress_->setRange(0, kProgressSteps);
    progress_->setTextVisible(false);
    progress_->hide();
    status_ = new QLabel(page);
    status_->setObjectName(QStringLiteral("ImportStatus"));
    status_->setWordWrap(true);
    status_->setProperty("role", "secondary");
    close_ = new QPushButton(tr("Cancel"), page);
    close_->setObjectName(QStringLiteral("ImportCancel"));
    background_ = new QPushButton(tr("Import in Background"), page);
    background_->setObjectName(QStringLiteral("ImportBackground"));
    background_->hide();
    connect(background_, &QPushButton::clicked, this, &ImportSheet::runInBackground);
    import_ = new QPushButton(tr("Import"), page);
    import_->setObjectName(QStringLiteral("ImportStart"));
    import_->setProperty("primary", true);
    import_->setDefault(true);
    auto* bottom = new uikit::ButtonRow(Qt::RightEdge);
    bottom->setSpacing(metric::buttonSpacing);
    bottom->addWidget(status_, 1);
    bottom->addWidget(progress_);
    bottom->addWidget(close_);
    bottom->addWidget(background_);
    bottom->addWidget(import_);

    auto* body = new QWidget;
    auto* bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(layout->spacing());
    bodyLayout->addWidget(file_);
    bodyLayout->addLayout(forms);
    bodyLayout->addWidget(pages_);
    layout->addWidget(title_);
    layout->addWidget(new uikit::SheetBody(body, page), 1);
    layout->addLayout(bottom);
    setContent(page);

    csvOnly_ = {delimiter_, quote_, header_, extra_};
    rowOnly_ = {table_, matchRow, option_};
    newOnly_ = {newName_, types_};
    existingOnly_ = {matchRow, option_};
    connect(encoding_, &QComboBox::currentIndexChanged, this, [this] {
        if (!filling_) loadPreview();
    });
    for (QComboBox* box : {delimiter_, quote_})
        connect(box, &QComboBox::currentTextChanged, this, [this, box] {
            if (filling_) return;
            if (box == delimiter_) sniff_ = false;  // picked by hand
            loadPreview();
        });
    connect(extra_, &QCheckBox::toggled, this, &ImportSheet::updateState);
    connect(header_, &QCheckBox::toggled, this, [this] {
        if (!filling_) loadPreview();
    });
    connect(table_, &QComboBox::currentIndexChanged, this, [this] {
        if (!filling_) tablePicked();
    });
    connect(types_, &QComboBox::currentIndexChanged, this, &ImportSheet::remap);
    connect(matching_, &QComboBox::currentIndexChanged, this, &ImportSheet::remap);
    connect(ignoreCase_, &QCheckBox::toggled, this, &ImportSheet::remap);
    connect(option_, &QComboBox::currentIndexChanged, this, &ImportSheet::updateState);
    connect(newName_, &QLineEdit::textChanged, this, &ImportSheet::updateState);
    connect(import_, &QPushButton::clicked, this, &ImportSheet::start);
    connect(close_, &QPushButton::clicked, this, [this] {
        if (running_) cancel();
        else slideClosed();
    });
}

void ImportSheet::present(Kind kind, const QString& path, const rowan::ConnectParams& params, const QList<TableRef>& tables,
                          const QString& schema, const TableRef& target) {
    kind_ = kind;
    path_ = path;
    schema_ = schema;
    params_ = params;
    tables_ = tables;
    std::sort(tables_.begin(), tables_.end(), [&](const TableRef& a, const TableRef& b) {
        if ((a.schema == schema) != (b.schema == schema)) return a.schema == schema;
        return shownName(a, schema).compare(shownName(b, schema), Qt::CaseInsensitive) < 0;
    });
    preview_ = {};
    archive_ = kind == Kind::Sql ? rowan::backup::archiveOf(path) : rowan::backup::Archive::PlainSql;
    tableColumns_.clear();
    key_.clear();
    title_->setText(title(kind));
    const QFileInfo info(path);
    file_->setText(tr("%1 · %2 · into %3").arg(info.fileName(), QLocale().formattedDataSize(info.size(), 1, QLocale::DataSizeSIFormat),
                                              params.profile.database));
    file_->setToolTip(QDir::toNativeSeparators(path));
    // Its own connection, so the workspace's tabs keep working meanwhile.
    if (session_) session_->deleteLater();
    session_ = new Session(factory_, this);
    connect(session_, &Session::structureReady, this, [this](const rowan::TableStructure& s) {
        if (isNewTable() || !(s.table == tables_.value(table_->currentData().toInt()))) return;
        structureLoading_ = false;
        tableColumns_.clear();
        key_.clear();
        for (const rowan::ColumnInfo& c : s.columns) {
            tableColumns_.append(c.name);
            if (c.primaryKey) key_.append(c.name);
        }
        if (!s.error.isEmpty()) setStatus(s.error, true);
        remap();
    });
    connect(session_, &Session::importProgress, this, [this](qint64 done, qint64 bytes, qint64 size) {
        if (size > 0) progress_->setValue(int(bytes * kProgressSteps / size));
        const QString text = kind_ == Kind::Sql ? counted(done, tr("1 statement…"), tr("%1 statements…"))
                                                : counted(done, tr("1 row…"), tr("%1 rows…"));
        setStatus(text);
        if (job_) job_->setProgress(size > 0 ? double(bytes) / double(size) : -1, text);
    });
    connect(session_, &Session::imported, this, &ImportSheet::ended);
    connect(session_, &Session::openFailed, this, [this](const QString& error) { setStatus(error, true); });
    session_->open(params);

    filling_ = true;
    table_->clear();
    for (int i = 0; i < tables_.size(); ++i) table_->addItem(shownName(tables_[i], schema), i);
    if (!tables_.isEmpty()) table_->insertSeparator(table_->count());
    table_->addItem(tr("Create new table"), kNewTable);
    int pick = table_->findData(kNewTable);
    for (int i = 0; i < tables_.size(); ++i)
        if (tables_[i] == target) pick = table_->findData(i);
    table_->setCurrentIndex(pick);
    newName_->setText(imp::tableNameFor(path));
    encoding_->setCurrentIndex(0);  // Auto-detect
    encoding_->setItemText(0, tr("Auto-detect"));
    // A .tsv is tab separated; anything else is worked out from its first lines.
    const bool tsv = info.suffix().compare(QLatin1String("tsv"), Qt::CaseInsensitive) == 0;
    delimiter_->setCurrentText(tsv ? kTab : QStringLiteral(","));
    sniff_ = kind == Kind::Csv && !tsv;
    extra_->setChecked(false);
    filling_ = false;
    progress_->hide();
    setStatus({});
    pages_->setCurrentWidget(kind == Kind::Sql ? static_cast<QWidget*>(sqlPreview_) : grid_);
    slideOpen();
    tablePicked();
    loadPreview();
}

bool ImportSheet::isNewTable() const { return table_->currentData().toInt() == kNewTable; }

bool ImportSheet::isReady() const { return !previewing_ && !structureLoading_ && preview_.error.isEmpty(); }

// The first rows or characters, read off the UI thread: a JSON file is parsed whole.
void ImportSheet::loadPreview() {
    imp::CsvOptions csv;
    const QString d = delimiter_->currentText();
    csv.delimiter = sniff_ ? QChar() : d == kTab ? QChar(u'\t') : d.isEmpty() ? QChar(u',') : d.at(0);
    csv.quote = quote_->currentText().isEmpty() ? QChar(u'"') : quote_->currentText().at(0);
    csv.header = header_->isChecked();
    previewing_ = true;
    updateState();
    const int token = ++previewToken_;
    auto* watcher = new QFutureWatcher<imp::Preview>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, token] {
        watcher->deleteLater();
        if (token != previewToken_) return;  // the options changed again meanwhile
        previewing_ = false;
        showPreview(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(&imp::preview, kind_, path_, csv, encoding_->currentData().toString()));
}

void ImportSheet::showPreview(const imp::Preview& preview) {
    preview_ = preview;
    if (sniff_ && !preview.delimiter.isNull()) {  // what the file turned out to use
        sniff_ = false;
        const QSignalBlocker block(delimiter_);
        delimiter_->setCurrentText(preview.delimiter == u'\t' ? kTab : QString(preview.delimiter));
    }
    // What Auto found, shown in the menu.
    encoding_->setItemText(0, encoding_->currentIndex() == 0 && !preview.encoding.isEmpty()
                                  ? tr("Auto-detect · %1").arg(rowan::encoding::labelFor(preview.encoding))
                                  : tr("Auto-detect"));
    if (!preview.error.isEmpty()) setStatus(preview.error, true);
    if (kind_ == Kind::Sql) {
        sqlPreview_->setPlainText(preview.text);
        if (preview.text.size() >= imp::kPreviewChars)
            setStatus(tr("Showing the first %L1 characters.").arg(imp::kPreviewChars));
        updateState();
        if (isReady()) emit ready();
        return;
    }
    grid_->clear();
    grid_->setColumnCount(int(preview.columns.size()));
    grid_->setRowCount(int(preview.rows.size()) + 1);
    grid_->setHorizontalHeaderLabels(preview.columns);
    const QColor nullColor = uikit::color(Token::TextTertiary);
    QFont italic = uikit::font(FontRole::DataItalic);
    for (int r = 0; r < preview.rows.size(); ++r)
        for (int c = 0; c < preview.columns.size(); ++c) {
            const QString v = preview.rows[r].value(c);
            auto* item = new QTableWidgetItem(v.isNull() ? QStringLiteral("NULL") : v);
            if (v.isNull()) {
                item->setForeground(nullColor);
                item->setData(uikit::ItemTokenRole, int(Token::TextTertiary));
                item->setFont(italic);
            }
            grid_->setItem(r + 1, c, item);
        }
    for (int c = 0; c < preview.columns.size(); ++c) {
        auto* choice = new QComboBox(grid_);
        choice->setObjectName(QStringLiteral("ImportMapping%1").arg(c));
        grid_->setCellWidget(0, c, choice);
        connect(choice, &QComboBox::currentIndexChanged, this, &ImportSheet::updateState);
    }
    remap();
    grid_->resizeColumnsToContents();
    for (int c = 0; c < grid_->columnCount(); ++c) grid_->setColumnWidth(c, std::min(grid_->columnWidth(c) + metric::s24, kMaxColumnWidth));
    if (isReady()) emit ready();
}

QComboBox* ImportSheet::mappingFor(int column) const { return qobject_cast<QComboBox*>(grid_->cellWidget(0, column)); }

void ImportSheet::tablePicked() {
    tableColumns_.clear();
    key_.clear();
    if (!isNewTable() && session_) {
        structureLoading_ = true;
        session_->describeStructure(tables_.value(table_->currentData().toInt()));
    } else {
        structureLoading_ = false;
    }
    remap();
}

// The choice above each column, from the matching, or the detected type.
void ImportSheet::remap() {
    if (kind_ == Kind::Sql) {
        updateState();
        return;
    }
    const bool fresh = isNewTable();
    const QList<int> matched = fresh ? QList<int>() : imp::match(preview_.columns, tableColumns_,
                                                                  imp::Match(matching_->currentIndex()), ignoreCase_->isChecked());
    for (int c = 0; c < preview_.columns.size(); ++c) {
        QComboBox* choice = mappingFor(c);
        if (!choice) continue;
        const QSignalBlocker block(choice);
        choice->clear();
        if (fresh) {
            choice->addItems(imp::typeChoices());
            QList<QString> sample;
            for (const rowan::Row& row : std::as_const(preview_.rows)) sample.append(row.value(c));
            choice->setCurrentText(types_->currentIndex() == 0 ? imp::detectType(sample) : QStringLiteral("text"));
        } else {
            choice->addItems(tableColumns_);
            choice->setCurrentIndex(matched.value(c, -1));
        }
        choice->insertSeparator(choice->count());
        choice->addItem(tr("Do not import"));
        if (choice->currentIndex() < 0) choice->setCurrentIndex(choice->count() - 1);
    }
    updateState();
    if (isReady() && !previewing_) emit ready();
}

imp::Request ImportSheet::request() const {
    imp::Request r;
    r.kind = kind_;
    r.path = path_;
    const QString d = delimiter_->currentText();
    r.csv.delimiter = d == kTab ? QChar(u'\t') : d.isEmpty() ? QChar(u',') : d.at(0);
    r.csv.quote = quote_->currentText().isEmpty() ? QChar(u'"') : quote_->currentText().at(0);
    r.csv.header = header_->isChecked();
    r.csv.ignoreExtraFields = extra_->isChecked();
    // Auto works it out again from the same first bytes, so both read the file the same
    // way, and a bad byte past them says to pick the encoding rather than try Auto.
    r.encoding = encoding_->currentData().toString();
    r.oneTransaction = transaction_->isChecked();
    if (kind_ == Kind::Sql) return r;
    imp::Plan& plan = r.plan;
    plan.create = isNewTable();
    plan.table = plan.create ? TableRef{schema_, newName_->text().trimmed()} : tables_.value(table_->currentData().toInt());
    for (int c = 0; c < preview_.columns.size(); ++c) {
        QComboBox* choice = mappingFor(c);
        if (!choice || choice->currentIndex() == choice->count() - 1) continue;  // Do not import
        imp::Target t;
        t.source = c;
        t.column = plan.create ? preview_.columns[c] : choice->currentText();
        t.type = plan.create ? choice->currentText() : QString();
        plan.columns.append(t);
    }
    plan.option = !plan.create && option_->currentIndex() == 1 ? imp::InsertOption::UpdateOnDuplicate : imp::InsertOption::StopOnError;
    plan.key = key_;
    return r;
}

void ImportSheet::setStatus(const QString& text, bool error) {
    reasonShown_ = false;
    status_->setText(text);
    status_->setProperty("role", error ? "danger" : "secondary");
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
}

QString ImportSheet::status() const { return status_->text(); }

void ImportSheet::showRow(QWidget* w, bool on) {
    if (fileForm_->indexOf(w) >= 0) fileForm_->setRowVisible(w, on);
    else if (tableForm_->indexOf(w) >= 0) tableForm_->setRowVisible(w, on);
    else w->setVisible(on);
}

// What shows for this kind and target, and whether Import can go.
void ImportSheet::updateState() {
    const auto rowVisible = [this](QWidget* w, bool on) { showRow(w, on); };
    const bool rows = kind_ != Kind::Sql;
    const bool fresh = isNewTable();
    for (QWidget* w : std::as_const(csvOnly_)) rowVisible(w, kind_ == Kind::Csv);
    rowVisible(transaction_, kind_ == Kind::Sql);
    rowVisible(table_, rows);
    for (QWidget* w : std::as_const(newOnly_)) rowVisible(w, rows && fresh);
    for (QWidget* w : std::as_const(existingOnly_)) rowVisible(w, rows && !fresh);

    QString why;
    const imp::Request r = request();
    if (params_.profile.readOnly()) why = tr("%1 is read-only, so nothing can be imported into it.").arg(params_.profile.name);
    else if (!preview_.error.isEmpty()) why = preview_.error;
    else if (kind_ == Kind::Sql && archive_ == rowan::backup::Archive::GzipSql)
        why = tr("%1 is gzipped. Unzip it, then import the .sql inside.").arg(QFileInfo(path_).fileName());
    else if (kind_ == Kind::Sql && (archive_ == rowan::backup::Archive::Custom || archive_ == rowan::backup::Archive::Tar))
        why = tr("%1 is a pg_dump archive, not SQL. Load it with File > Restore Database….").arg(QFileInfo(path_).fileName());
    else if (rows && !previewing_ && preview_.columns.isEmpty()) why = tr("The file has no rows.");
    else if (kind_ == Kind::Csv && !preview_.extraFields.isEmpty() && !extra_->isChecked()) why = preview_.extraFields;
    else if (rows && fresh && r.plan.table.name.isEmpty()) why = tr("Name the new table.");
    else if (rows && fresh && std::any_of(tables_.begin(), tables_.end(), [&](const TableRef& t) { return t == r.plan.table; }))
        why = tr("%1 is already a table. Pick it above, or choose another name.").arg(r.plan.table.name);
    else if (rows && !previewing_ && !structureLoading_ && r.plan.columns.isEmpty()) why = tr("Choose at least one column to import.");
    else if (rows && r.plan.option == imp::InsertOption::UpdateOnDuplicate) {
        if (key_.isEmpty()) why = tr("Update on duplicate needs a primary key, and %1 has none.").arg(r.plan.table.name);
        else
            for (const QString& k : std::as_const(key_))
                if (std::none_of(r.plan.columns.begin(), r.plan.columns.end(), [&](const imp::Target& t) { return t.column == k; }))
                    why = tr("Update on duplicate needs the key column %1 imported.").arg(k);
    }
    // Duplicates can only clash in a table that's already there.
    if (rows) option_->setEnabled(!fresh && !running_);
    import_->setEnabled(!running_ && why.isEmpty() && isReady());
    // Why Import is off, and gone again once it isn't; other news stays.
    if (!running_ && !why.isEmpty()) {
        setStatus(why, true);
        reasonShown_ = true;
    } else if (!running_ && reasonShown_) {
        setStatus({});
    }
    for (QWidget* w : {static_cast<QWidget*>(delimiter_), static_cast<QWidget*>(quote_), static_cast<QWidget*>(encoding_),
                       static_cast<QWidget*>(header_), static_cast<QWidget*>(extra_), static_cast<QWidget*>(table_), static_cast<QWidget*>(newName_),
                       static_cast<QWidget*>(types_), static_cast<QWidget*>(matching_), static_cast<QWidget*>(ignoreCase_),
                       static_cast<QWidget*>(transaction_), static_cast<QWidget*>(grid_)})
        w->setEnabled(!running_ && !(w == option_ && fresh));
    close_->setText(running_ ? tr("Stop") : tr("Cancel"));
    import_->setVisible(!running_);  // Stop is the one thing to press while it runs
    background_->setVisible(running_);
}

// Safe Mode first, with the statements it will send.
void ImportSheet::start() {
    if (!import_->isEnabled() || running_) return;
    const imp::Request r = request();
    QStringList statements;
    if (kind_ == Kind::Sql) {
        statements.append(tr("Every statement in %1").arg(QFileInfo(path_).fileName()));
    } else {
        if (r.plan.create) statements.append(imp::createSql(r.plan));
        if (r.plan.option == imp::InsertOption::UpdateOnDuplicate) statements.append(imp::stagingSql(r.plan));
        statements.append(imp::copySql(r.plan));
        if (r.plan.option == imp::InsertOption::UpdateOnDuplicate) statements.append(imp::mergeSql(r.plan));
    }
    if (guard_) guard_(statements, [this] { begin(); });
    else begin();
}

void ImportSheet::begin() {
    if (!session_ || running_) return;
    running_ = true;
    // Focus stays on the sheet: the fields it leaves are disabled now.
    close_->setFocus();
    progress_->setValue(0);
    progress_->show();
    setStatus(tr("Importing…"));
    const imp::Request r = request();
    const QString into = kind_ == Kind::Sql ? params_.profile.database : r.plan.table.name;
    job_ = JobCenter::instance().start(Job::Kind::Import, tr("Import %1 into %2").arg(QFileInfo(path_).fileName(), into),
                                       tr("%1 · %2").arg(params_.profile.name, params_.profile.database), host());
    job_->setStopper([this] { cancel(); });
    updateState();
    session_->importFile(r);
}

void ImportSheet::runInBackground() {
    if (!running_) return;
    if (job_) job_->setBackground(true);
    slideClosed();
}

void ImportSheet::cancel() {
    if (running_ && session_) session_->cancelImport();
}

void ImportSheet::ended(const imp::Result& result) {
    running_ = false;
    progress_->hide();
    const imp::Request r = request();
    if (result.cancelled) {
        setStatus(r.oneTransaction || kind_ != Kind::Sql ? tr("Stopped. Nothing was imported.")
                                                         : counted(result.statements, tr("Stopped after 1 statement."), tr("Stopped after %1 statements.")));
        if (job_) job_->finish(Job::State::Stopped, status());
        updateState();
        emit stopped();
        return;
    }
    if (!result.error.isEmpty()) {
        QString text = result.error;
        if (kind_ == Kind::Sql && !r.oneTransaction && result.statements > 0)
            text += u'\n' + counted(result.statements, tr("The statement before it stays in the database."),
                                       tr("%1 statements before it stay in the database."));
        setStatus(text, true);
        if (job_) job_->finish(Job::State::Failed, text);
        updateState();
        emit finished(false, result.error, r.plan.table);
        return;
    }
    const QString seconds = QLocale().toString(result.elapsedMs / 1000.0, 'f', 1);
    const QString message = kind_ == Kind::Sql
                                ? tr("Ran %1 from %2 in %3 s.").arg(counted(result.statements, tr("1 statement"), tr("%1 statements")), QFileInfo(path_).fileName(), seconds)
                                : tr("Imported %1 into %2 in %3 s.").arg(counted(result.rows, tr("1 row"), tr("%1 rows")), r.plan.table.name, seconds);
    setStatus(message);
    if (job_) job_->finish(Job::State::Done, message);
    updateState();
    slideClosed();
    emit finished(true, message, r.plan.table);
}

// Esc closes it, except mid-import: Stop does that.
void ImportSheet::keyPressEvent(QKeyEvent* event) {
    if (running_ && event->key() == Qt::Key_Escape) {
        event->accept();
        return;
    }
    SlidePanel::keyPressEvent(event);
}
