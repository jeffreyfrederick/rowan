#include "ExportSheet.h"
#include "Counted.h"

#include "GeneralOptions.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "GridDelegate.h"
#include "Jobs.h"
#include "uikit/FramelessWindow.h"
#include "tools/Encoding.h"
#include "uikit/Icons.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Theme.h"
#include "uikit/Style.h"

using rowan::Session;
using rowan::TableInfo;
using rowan::TableRef;
using uikit::FontRole;
namespace ej = rowan::exportjob;
namespace metric = uikit::metric;

namespace {

constexpr int kSheetWidth = 980;
constexpr int kListWidth = 380;
constexpr int kBodyHeight = 380;  // at least; it grows to fit the format's options
constexpr int kColumnsHeight = 130;
constexpr int kRefRole = Qt::UserRole + 1;
constexpr int kKindRole = Qt::UserRole + 2;
constexpr int kEncodingRows = 20;
constexpr int kEncodingChars = 16;  // "Unicode (UTF-8)"; the longest names would push the sheet wider than a small window
const QString kTab = QStringLiteral("Tab");
enum Column { Name, Structure, Drop, Data };

QString key(const TableRef& t) { return t.schema + u'.' + t.name; }

// The sidebar's icons: a table, or an eye for a view.
QIcon kindIcon(TableInfo::Kind kind) {
    const QString name = kind == TableInfo::Kind::Table || kind == TableInfo::Kind::Foreign ? QStringLiteral("table-2") : QStringLiteral("eye");
    return uikit::icons::icon(name, uikit::color(uikit::Token::TextSecondary));
}

}  // namespace

std::function<QString(const QString&)>& ExportSheet::folderChooser() {
    static std::function<QString(const QString&)> chooser = [](const QString& folder) {
        return QFileDialog::getExistingDirectory(QApplication::activeWindow(), QObject::tr("Choose Where to Export"), folder);
    };
    return chooser;
}

ExportSheet::ExportSheet(uikit::FramelessWindow* host, Session::DriverFactory factory)
    : SlidePanel(Mode::Sheet, host), factory_(std::move(factory)) {
    setObjectName(QStringLiteral("ExportSheet"));
    setSheetWidth(kSheetWidth);
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    title_ = new QLabel(tr("Export"), page);
    title_->setFont(uikit::font(FontRole::Title));
    subtitle_ = new QLabel(page);
    subtitle_->setProperty("role", "secondary");

    // Left: what goes out.
    items_ = new QTreeWidget(page);
    items_->setObjectName(QStringLiteral("ExportItems"));
    items_->setAccessibleName(tr("Tables and views"));
    items_->setProperty("pane", true);  // the same fill as the columns list under it
    items_->setColumnCount(4);
    items_->setHeaderLabels({tr("Name"), tr("Structure"), tr("Drop"), tr("Data")});
    items_->header()->setStretchLastSection(false);
    items_->header()->setSectionResizeMode(Name, QHeaderView::Stretch);
    // The check columns as wide as their headers; the names get the rest.
    for (int c : {Structure, Drop, Data}) items_->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    items_->setRootIsDecorated(true);
    columnsLabel_ = new QLabel(page);
    columnsLabel_->setFont(uikit::font(FontRole::SectionLabel));
    columnsLabel_->setProperty("role", "secondary");
    columns_ = new QListWidget(page);
    columns_->setObjectName(QStringLiteral("ExportColumns"));
    columns_->setAccessibleName(tr("Columns"));
    columns_->setProperty("pane", true);
    columns_->setFixedHeight(kColumnsHeight);
    auto* left = new QVBoxLayout;
    left->setSpacing(metric::s8);
    left->addWidget(items_, 1);
    left->addWidget(columnsLabel_);
    left->addWidget(columns_);

    // Right: the format and its options.
    format_ = new uikit::SegmentedControl({tr("CSV"), tr("JSON"), tr("SQL"), tr("Excel")}, page);
    format_->setObjectName(QStringLiteral("ExportFormat"));
    options_ = new QStackedWidget(page);

    auto* csvPage = new QWidget(options_);
    auto* csvForm = new QFormLayout(csvPage);
    csvForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    csvForm->setHorizontalSpacing(metric::s12);
    csvForm->setVerticalSpacing(metric::s8);
    delimiter_ = new QComboBox(csvPage);
    delimiter_->setObjectName(QStringLiteral("ExportDelimiter"));
    delimiter_->setEditable(true);
    delimiter_->addItems({QStringLiteral(","), QStringLiteral(";"), kTab, QStringLiteral("|")});
    quote_ = new QComboBox(csvPage);
    quote_->setObjectName(QStringLiteral("ExportQuote"));
    quote_->setEditable(true);
    quote_->addItems({QStringLiteral("\""), QStringLiteral("'")});
    lineBreak_ = new QComboBox(csvPage);
    lineBreak_->setObjectName(QStringLiteral("ExportLineBreak"));
    lineBreak_->addItem(tr("Windows (CRLF)"), QStringLiteral("\r\n"));
    lineBreak_->addItem(tr("Unix (LF)"), QStringLiteral("\n"));
    lineBreak_->addItem(tr("Classic Mac (CR)"), QStringLiteral("\r"));
    decimal_ = new QComboBox(csvPage);
    decimal_->setObjectName(QStringLiteral("ExportDecimal"));
    decimal_->addItem(tr("Period ( . )"), QStringLiteral("."));
    decimal_->addItem(tr("Comma ( , )"), QStringLiteral(","));
    encoding_ = new QComboBox(csvPage);
    encoding_->setObjectName(QStringLiteral("ExportEncoding"));
    for (const rowan::encoding::Choice& c : rowan::encoding::common()) encoding_->addItem(c.label, c.name);
    if (const QStringList others = rowan::encoding::all(); !others.isEmpty()) {
        encoding_->insertSeparator(encoding_->count());
        for (const QString& name : others) encoding_->addItem(name, name);
    }
    encoding_->setMaxVisibleItems(kEncodingRows);
    encoding_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    encoding_->setMinimumContentsLength(kEncodingChars);
    nullAsEmpty_ = new QCheckBox(tr("Convert NULL to EMPTY"), csvPage);
    nullAsEmpty_->setObjectName(QStringLiteral("ExportNullAsEmpty"));
    nullAsEmpty_->setChecked(true);
    nullAsEmpty_->setToolTip(tr("On: NULL is an empty field, and an empty string is \"\". Off: NULL is written as NULL."));
    flatten_ = new QCheckBox(tr("Convert line break to space"), csvPage);
    flatten_->setObjectName(QStringLiteral("ExportFlatten"));
    header_ = new QCheckBox(tr("Put field names in the first row"), csvPage);
    header_->setObjectName(QStringLiteral("ExportHeader"));
    header_->setChecked(true);
    bom_ = new QCheckBox(tr("Start with a byte-order mark (for Excel)"), csvPage);
    bom_->setObjectName(QStringLiteral("ExportBom"));
    bom_->setToolTip(tr("Excel opens a UTF-8 CSV as UTF-8 only when it starts with this mark."));
    csvForm->addRow(tr("Delimiter"), delimiter_);
    csvForm->addRow(tr("Quote"), quote_);
    csvForm->addRow(tr("Line break"), lineBreak_);
    csvForm->addRow(tr("Decimal"), decimal_);
    csvForm->addRow(tr("Encoding"), encoding_);
    csvForm->addRow(QString(), nullAsEmpty_);
    csvForm->addRow(QString(), flatten_);
    csvForm->addRow(QString(), header_);
    csvForm->addRow(QString(), bom_);
    uikit::centerFormLabels(csvForm);

    const auto note = [this](const QString& text) {
        auto* label = new QLabel(text, options_);
        label->setWordWrap(true);
        label->setProperty("role", "secondary");
        label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        return label;
    };
    auto* jsonPage = new QWidget(options_);
    auto* jsonLayout = new QVBoxLayout(jsonPage);
    jsonLayout->addWidget(note(tr("Each table's rows as an array of JSON objects, UTF-8. Numbers, booleans and json columns keep their type.")));
    jsonLayout->addStretch();
    auto* sqlPage = new QWidget(options_);
    auto* sqlLayout = new QVBoxLayout(sqlPage);
    gzip_ = new QCheckBox(tr("Compress the file using Gzip"), sqlPage);
    gzip_->setObjectName(QStringLiteral("ExportGzip"));
    sqlLayout->addWidget(note(tr("One .sql file with every item checked. For each, pick Structure, a DROP … IF EXISTS first, and Data in the list.")));
    sqlLayout->addWidget(gzip_);
    sqlLayout->addStretch();
    auto* excelPage = new QWidget(options_);
    auto* excelLayout = new QVBoxLayout(excelPage);
    excelHeader_ = new QCheckBox(tr("Put field names in the first row"), excelPage);
    excelHeader_->setObjectName(QStringLiteral("ExportExcelHeader"));
    excelHeader_->setChecked(true);
    excelLayout->addWidget(note(tr("One workbook per table. Numbers, booleans and dates stay numbers, booleans and dates; times with a "
                                   "time zone are shown in the grid's zone, named in the header. Past Excel's 1,048,576 rows, the rest go on another sheet.")));
    excelDatesAsText_ = new QCheckBox(tr("Dates as text"), excelPage);
    excelDatesAsText_->setObjectName(QStringLiteral("ExportExcelDatesAsText"));
    excelDatesAsText_->setToolTip(tr("Exactly as Postgres writes them, microseconds and all, instead of Excel dates."));
    excelLayout->addWidget(excelHeader_);
    excelLayout->addWidget(excelDatesAsText_);
    excelLayout->addStretch();
    for (QWidget* w : {csvPage, jsonPage, sqlPage, excelPage}) options_->addWidget(w);

    rowsLabel_ = new QLabel(page);
    rows_ = new QComboBox(page);
    rows_->setObjectName(QStringLiteral("ExportRows"));
    pattern_ = new QLineEdit(page);
    pattern_->setObjectName(QStringLiteral("ExportPattern"));
    pattern_->setAccessibleName(tr("File name"));
    auto* customize = new QPushButton(tr("Customize…"), page);
    customize->setObjectName(QStringLiteral("ExportCustomize"));
    preview_ = new QLabel(page);
    preview_->setProperty("role", "secondary");
    auto* nameRow = new QHBoxLayout;
    nameRow->setSpacing(metric::s8);
    nameRow->addWidget(pattern_, 1);
    nameRow->addWidget(customize);
    auto* bottomForm = new QFormLayout;
    bottomForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    bottomForm->setHorizontalSpacing(metric::s12);
    bottomForm->addRow(rowsLabel_, rows_);
    bottomForm->addRow(tr("File name"), nameRow);
    bottomForm->addRow(QString(), preview_);

    auto* right = new QVBoxLayout;
    right->setSpacing(metric::s12);
    right->addWidget(format_, 0, Qt::AlignLeft);
    right->addWidget(options_, 1);
    uikit::centerFormLabels(bottomForm);
    right->addLayout(bottomForm);

    auto* body = new QHBoxLayout;
    body->setSpacing(metric::s24);
    auto* leftBox = new QWidget(page);
    leftBox->setLayout(left);
    leftBox->setFixedWidth(kListWidth);
    body->addWidget(leftBox);
    body->addLayout(right, 1);
    auto* bodyBox = new QWidget(page);
    bodyBox->setLayout(body);
    bodyBox->setMinimumHeight(kBodyHeight);

    progress_ = new QProgressBar(page);
    progress_->setObjectName(QStringLiteral("ExportProgress"));
    progress_->setTextVisible(false);
    progress_->hide();
    status_ = new QLabel(page);
    status_->setObjectName(QStringLiteral("ExportStatus"));
    status_->setWordWrap(true);
    status_->setProperty("role", "secondary");
    reveal_ = new QPushButton(tr("Open Folder"), page);
    reveal_->setObjectName(QStringLiteral("ExportReveal"));
    reveal_->hide();
    close_ = new QPushButton(tr("Cancel"), page);
    close_->setObjectName(QStringLiteral("ExportCancel"));
    background_ = new QPushButton(tr("Export in Background"), page);
    background_->setObjectName(QStringLiteral("ExportBackground"));
    background_->hide();
    connect(background_, &QPushButton::clicked, this, &ExportSheet::runInBackground);
    export_ = new QPushButton(tr("Export…"), page);
    export_->setObjectName(QStringLiteral("ExportStart"));
    export_->setProperty("primary", true);
    export_->setDefault(true);
    auto* bottom = new uikit::ButtonRow(Qt::RightEdge);
    bottom->setSpacing(metric::buttonSpacing);
    bottom->addWidget(status_, 1);
    bottom->addWidget(progress_);
    bottom->addWidget(reveal_);
    bottom->addWidget(close_);
    bottom->addWidget(background_);
    bottom->addWidget(export_);

    layout->addWidget(title_);
    layout->addWidget(subtitle_);
    layout->addWidget(new uikit::SheetBody(bodyBox, page), 1);
    layout->addLayout(bottom);
    setContent(page);

    connect(items_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int) {
        if (!filling_) itemsChanged();
    });
    connect(columns_, &QListWidget::itemChanged, this, &ExportSheet::updateState);
    connect(format_, &uikit::SegmentedControl::currentChanged, this, &ExportSheet::formatChanged);
    connect(customize, &QPushButton::clicked, this, &ExportSheet::showCustomize);
    connect(pattern_, &QLineEdit::textChanged, this, &ExportSheet::updateState);
    connect(encoding_, &QComboBox::currentIndexChanged, this, &ExportSheet::updateState);
    connect(rows_, &QComboBox::currentIndexChanged, this, &ExportSheet::updateState);
    connect(gzip_, &QCheckBox::toggled, this, &ExportSheet::updateState);
    connect(export_, &QPushButton::clicked, this, &ExportSheet::start);
    connect(close_, &QPushButton::clicked, this, [this] {
        if (running_) cancel();
        else slideClosed();
    });
    connect(reveal_, &QPushButton::clicked, this, [this] {
        if (lastFolder_.isEmpty()) return;
#ifdef Q_OS_WIN
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QDir::toNativeSeparators(lastFolder_)});
#else
        QDesktopServices::openUrl(QUrl::fromLocalFile(lastFolder_));
#endif
    });
}

void ExportSheet::present(const rowan::ConnectParams& params, const QList<TableInfo>& items, const QList<TableRef>& checked,
                          std::optional<Current> current, Rows rows) {
    resultMode_ = false;
    results_.clear();
    title_->setText(tr("Export"));
    params_ = params;
    current_ = current;
    subtitle_->setText(tr("%1 · %2").arg(params.profile.name, params.profile.database));
    if (session_) session_->deleteLater();
    session_ = new Session(factory_, this);
    connect(session_, &Session::described, this, [this](const rowan::TableDescription& d) {
        if (!(d.table == columnsOf_)) return;
        const QSignalBlocker block(columns_);
        columns_->clear();
        for (const rowan::ColumnInfo& c : d.columns) {
            auto* item = new QListWidgetItem(c.name, columns_);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
            item->setToolTip(c.typeName);
        }
        updateState();
    });
    connect(session_, &Session::itemsProgress, this, [this](int done, qint64 rows) {
        progress_->setValue(done);
        const QString text = tr("%L1 of %L2 · %3…").arg(std::min(done + 1, total_)).arg(total_).arg(counted(rows, tr("1 row"), tr("%1 rows")));
        setStatus(text);
        if (job_) job_->setProgress(total_ > 0 ? double(done) / total_ : -1, text);
    });
    connect(session_, &Session::itemsExported, this, &ExportSheet::ended);
    connect(session_, &Session::openFailed, this, [this](const QString& error) { setStatus(error, true); });
    session_->open(params);

    filling_ = true;
    restore();
    fillItems(items, checked);
    rows_->clear();
    if (current) {
        rows_->addItem(tr("All rows"), int(Rows::All));
        if (current->hasFilter) rows_->addItem(tr("Filtered rows"), int(Rows::Filtered));
        rows_->addItem(tr("Current page"), int(Rows::Page));
        rows_->setCurrentIndex(std::max(0, rows_->findData(int(rows))));
    }
    filling_ = false;
    reveal_->hide();
    progress_->hide();
    setStatus({});
    formatChanged();
    itemsChanged();
    slideOpen();
}

void ExportSheet::presentResults(const rowan::ConnectParams& params, const QList<ResultItem>& results, int current) {
    resultMode_ = true;
    results_ = results;
    current_.reset();
    params_ = params;
    title_->setText(tr("Export Results"));
    subtitle_->setText(tr("%1 · %2").arg(params.profile.name, params.profile.database));
    if (session_) session_->deleteLater();  // results export on their own tab's connection
    session_ = nullptr;
    filling_ = true;
    restore();
    fillResults(current);
    rows_->clear();
    filling_ = false;
    reveal_->hide();
    progress_->hide();
    setStatus({});
    formatChanged();
    itemsChanged();
    slideOpen();
}

// A row per result, the one in front checked; ticking them all is Export Results from All Tabs.
void ExportSheet::fillResults(int current) {
    items_->clear();
    for (const ResultItem& r : std::as_const(results_)) {
        auto* item = new QTreeWidgetItem(items_, {r.label});
        item->setData(Name, kRefRole, QStringLiteral("result:%1").arg(r.index));
        item->setIcon(Name, uikit::icons::icon(QStringLiteral("table-2"), uikit::color(uikit::Token::TextSecondary)));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Name, r.index == current || results_.size() == 1 ? Qt::Checked : Qt::Unchecked);
    }
}

void ExportSheet::fillItems(const QList<TableInfo>& items, const QList<TableRef>& checked) {
    items_->clear();
    QMap<QString, QTreeWidgetItem*> schemas;
    QList<TableInfo> sorted = items;
    std::sort(sorted.begin(), sorted.end(), [](const TableInfo& a, const TableInfo& b) {
        return a.ref.schema != b.ref.schema ? a.ref.schema < b.ref.schema : a.ref.name.compare(b.ref.name, Qt::CaseInsensitive) < 0;
    });
    for (const TableInfo& info : std::as_const(sorted)) {
        QTreeWidgetItem*& parent = schemas[info.ref.schema];
        if (!parent) {
            parent = new QTreeWidgetItem(items_, {info.ref.schema});
            parent->setFlags(parent->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
            parent->setIcon(Name, uikit::icons::icon(QStringLiteral("folder"), uikit::color(uikit::Token::TextSecondary)));
        }
        auto* item = new QTreeWidgetItem(parent, {info.ref.name});
        item->setData(Name, kRefRole, key(info.ref));
        item->setData(Name, kKindRole, int(info.kind));
        item->setIcon(Name, kindIcon(info.kind));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        const bool on = std::any_of(checked.begin(), checked.end(), [&](const TableRef& t) { return t == info.ref; });
        item->setCheckState(Name, on ? Qt::Checked : Qt::Unchecked);
        // SQL per item: structure always; DROP off; data for tables, not views.
        item->setCheckState(Structure, Qt::Checked);
        item->setCheckState(Drop, Qt::Unchecked);
        item->setCheckState(Data, info.kind == TableInfo::Kind::Table ? Qt::Checked : Qt::Unchecked);
    }
    for (QTreeWidgetItem* parent : std::as_const(schemas)) {
        bool any = false;
        for (int i = 0; i < parent->childCount(); ++i) any = any || parent->child(i)->checkState(Name) == Qt::Checked;
        parent->setExpanded(any || schemas.size() == 1);
    }
}

QTreeWidgetItem* ExportSheet::itemFor(const TableRef& table) const {
    for (int s = 0; s < items_->topLevelItemCount(); ++s)
        for (int i = 0; i < items_->topLevelItem(s)->childCount(); ++i)
            if (items_->topLevelItem(s)->child(i)->data(Name, kRefRole).toString() == key(table)) return items_->topLevelItem(s)->child(i);
    return nullptr;
}

void ExportSheet::setChecked(const TableRef& table, bool on) {
    if (QTreeWidgetItem* item = itemFor(table)) item->setCheckState(Name, on ? Qt::Checked : Qt::Unchecked);
}

QList<QTreeWidgetItem*> ExportSheet::checkedItems() const {
    QList<QTreeWidgetItem*> out;
    if (resultMode_) {
        for (int i = 0; i < items_->topLevelItemCount(); ++i)
            if (items_->topLevelItem(i)->checkState(Name) == Qt::Checked) out.append(items_->topLevelItem(i));
        return out;
    }
    for (int s = 0; s < items_->topLevelItemCount(); ++s)
        for (int i = 0; i < items_->topLevelItem(s)->childCount(); ++i)
            if (items_->topLevelItem(s)->child(i)->checkState(Name) == Qt::Checked) out.append(items_->topLevelItem(s)->child(i));
    return out;
}

// One item checked: its columns to pick from (Column Selection).
void ExportSheet::itemsChanged() {
    const QList<QTreeWidgetItem*> picked = checkedItems();
    if (resultMode_) {
        const ResultItem* one = nullptr;
        if (picked.size() == 1)
            for (const ResultItem& r : std::as_const(results_))
                if (QStringLiteral("result:%1").arg(r.index) == picked.first()->data(Name, kRefRole).toString()) one = &r;
        const TableRef which{QStringLiteral("result"), one ? one->label : QString()};
        if (!(which == columnsOf_)) {
            columnsOf_ = which;
            const QSignalBlocker block(columns_);
            columns_->clear();
            if (one)
                for (const rowan::ColumnInfo& c : one->columns) {
                    auto* item = new QListWidgetItem(c.name, columns_);
                    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                    item->setCheckState(Qt::Checked);
                    item->setToolTip(c.typeName);
                }
        }
        columnsLabel_->setText(one ? tr("COLUMNS OF %1").arg(one->label.toUpper()) : QString());
        columnsLabel_->setVisible(one);
        columns_->setVisible(one);
        updateState();
        return;
    }
    TableRef one;
    if (picked.size() == 1) {
        const QString k = picked.first()->data(Name, kRefRole).toString();
        one = {k.section(u'.', 0, 0), k.section(u'.', 1)};
    }
    if (!(one == columnsOf_)) {
        columnsOf_ = one;
        columns_->clear();
        if (!one.name.isEmpty() && session_) session_->describe(one);
    }
    columnsLabel_->setText(one.name.isEmpty() ? QString() : tr("COLUMNS OF %1").arg(one.name.toUpper()));
    columnsLabel_->setVisible(!one.name.isEmpty());
    columns_->setVisible(!one.name.isEmpty());
    updateState();
}

void ExportSheet::formatChanged() {
    const Format f = Format(format_->currentIndex());
    options_->setCurrentIndex(format_->currentIndex());
    for (int c : {Structure, Drop, Data}) items_->setColumnHidden(c, f != Format::Sql || resultMode_);
    // Each format keeps its own pattern: a file per table, or one SQL file.
    // Results are named for themselves, a file each, in every format.
    const QString saved = resultMode_ ? QStringLiteral("{table}")
                                      : QSettings().value(QStringLiteral("export/pattern/%1").arg(int(f)), ej::defaultPattern(f)).toString();
    gzip_->setVisible(!resultMode_);
    const QSignalBlocker block(pattern_);
    pattern_->setText(saved);
    updateState();
}

void ExportSheet::showCustomize() {
    QMenu menu(this);
    const QList<std::pair<QString, QString>> patterns{{tr("Connection Name"), QStringLiteral("{connection}")},
                                                      {tr("Database Name"), QStringLiteral("{database}")},
                                                      {tr("Schema Name"), QStringLiteral("{schema}")},
                                                      {tr("Table Name"), QStringLiteral("{table}")},
                                                      {tr("Tag"), QStringLiteral("{tag}")},
                                                      {tr("Date"), QStringLiteral("{date}")},
                                                      {tr("Time"), QStringLiteral("{time}")}};
    for (const auto& [title, token] : patterns)
        menu.addAction(QStringLiteral("%1   %2").arg(title, token), this, [this, token] { pattern_->insert(token); });
    menu.addSeparator();
    menu.addAction(tr("Reset to Default"), this, [this] { pattern_->setText(ej::defaultPattern(Format(format_->currentIndex()))); });
    menu.exec(QCursor::pos());
}

ej::Plan ExportSheet::plan(const QString& folder) const {
    ej::Plan p;
    p.format = Format(format_->currentIndex());
    p.folder = folder;
    p.pattern = pattern_->text().trimmed();
    p.connection = params_.profile.name;
    p.database = params_.profile.database;
    p.tag = params_.profile.label;
    p.at = QDateTime::currentDateTime();
    p.geometryAsWkt = GridOptions::instance().geometryAsWkt();
    p.excelDatesAsText = excelDatesAsText_->isChecked();
    p.localTime = GridOptions::instance().timeZone() == GridOptions::TimeZone::Local;
    p.gzip = gzip_->isChecked();
    const QString d = delimiter_->currentText();
    p.csv.delimiter = d == kTab ? QChar(u'\t') : d.isEmpty() ? QChar(u',') : d.at(0);
    p.csv.quote = quote_->currentText().isEmpty() ? QChar(u'"') : quote_->currentText().at(0);
    p.csv.lineBreak = lineBreak_->currentData().toString();
    p.csv.decimal = decimal_->currentData().toString().at(0);
    p.csv.nullAsEmpty = nullAsEmpty_->isChecked();
    p.csv.flattenLineBreaks = flatten_->isChecked();
    p.csv.header = p.format == Format::Excel ? excelHeader_->isChecked() : header_->isChecked();
    p.csv.encoding = encoding_->currentData().toString();
    p.csv.byteOrderMark = bom_->isChecked() && bom_->isEnabled();
    const QList<QTreeWidgetItem*> picked = checkedItems();
    if (resultMode_) {
        for (QTreeWidgetItem* row : picked) {
            ej::Item item;
            item.table = {QString(), row->text(Name)};
            item.data = true;
            if (picked.size() == 1) {
                QStringList on;
                for (int i = 0; i < columns_->count(); ++i)
                    if (columns_->item(i)->checkState() == Qt::Checked) on.append(columns_->item(i)->text());
                if (on.size() < columns_->count()) item.columns = on.isEmpty() ? QStringList{QString()} : on;
            }
            p.items.append(item);
        }
        return p;
    }
    for (QTreeWidgetItem* row : picked) {
        const QString k = row->data(Name, kRefRole).toString();
        ej::Item item;
        item.table = {k.section(u'.', 0, 0), k.section(u'.', 1)};
        item.kind = TableInfo::Kind(row->data(Name, kKindRole).toInt());
        item.structure = row->checkState(Structure) == Qt::Checked;
        item.drop = row->checkState(Drop) == Qt::Checked;
        item.data = row->checkState(Data) == Qt::Checked;
        // The table tab's rows, when it was opened from one.
        // All rows keeps the tab's order but not its filter.
        if (current_ && current_->filtered.table == item.table && rows_->count() > 0) {
            const Rows r = Rows(rows_->currentData().toInt());
            rowan::PageRequest read = r == Rows::Page ? current_->page : current_->filtered;
            if (r == Rows::All) read.where = {};
            item.read = read;
        }
        // A column selection, for one item; every column is the same as none picked.
        if (picked.size() == 1 && item.table == columnsOf_) {
            QStringList on;
            for (int i = 0; i < columns_->count(); ++i)
                if (columns_->item(i)->checkState() == Qt::Checked) on.append(columns_->item(i)->text());
            if (on.size() < columns_->count()) item.columns = on.isEmpty() ? QStringList{QString()} : on;
        }
        p.items.append(item);
    }
    return p;
}

void ExportSheet::setStatus(const QString& text, bool error) {
    reasonShown_ = false;
    status_->setText(text);
    status_->setProperty("role", error ? "danger" : "secondary");
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
}

QString ExportSheet::status() const { return status_->text(); }

void ExportSheet::updateState() {
    const Format f = Format(format_->currentIndex());
    const ej::Plan p = plan(QString());
    // The table tab's rows only matter while that table is checked.
    const bool currentChecked = current_ && std::any_of(p.items.begin(), p.items.end(), [&](const ej::Item& i) {
        return i.table == current_->filtered.table;
    });
    rowsLabel_->setText(current_ ? tr("Rows of %1").arg(current_->filtered.table.name) : QString());
    rowsLabel_->setVisible(currentChecked && rows_->count() > 0);
    rows_->setVisible(currentChecked && rows_->count() > 0);
    // A mark only Unicode encodings have.
    const QString enc = encoding_->currentData().toString();
    bom_->setEnabled(enc.startsWith(QLatin1String("UTF"), Qt::CaseInsensitive));
    // The names it will write.
    const QStringList files = outputsFor(p);
    preview_->setText(files.isEmpty() ? QString()
                      : files.size() == 1 ? tr("→ %1").arg(QFileInfo(files.first()).fileName())
                                          : tr("→ %1 and %Ln more", nullptr, int(files.size() - 1)).arg(QFileInfo(files.first()).fileName()));
    QString why;
    if (p.items.isEmpty()) why = resultMode_ ? tr("Check the results to export.") : tr("Check the tables and views to export.");
    else if (std::any_of(p.items.begin(), p.items.end(), [](const ej::Item& i) { return i.columns == QStringList{QString()}; }))
        why = tr("Check at least one column.");
    else if (f == Format::Sql && !resultMode_ && std::all_of(p.items.begin(), p.items.end(), [](const ej::Item& i) { return !i.structure && !i.drop && !i.data; }))
        why = tr("Check Structure, Drop or Data for at least one item.");
    else if (pattern_->text().trimmed().isEmpty()) why = tr("Give the file a name.");
    export_->setEnabled(!running_ && why.isEmpty());
    if (!running_ && !why.isEmpty()) {
        setStatus(why, true);
        reasonShown_ = true;
    } else if (!running_ && reasonShown_) {
        setStatus({});
    }
    items_->setEnabled(!running_);
    columns_->setEnabled(!running_);
    options_->setEnabled(!running_);
    format_->setEnabled(!running_);
    pattern_->setEnabled(!running_);
    rows_->setEnabled(!running_);
    close_->setText(running_ ? tr("Stop") : tr("Cancel"));
    background_->setVisible(running_);
}

// A saved connection by its id; one opened from a URL, by its server and database.
QString ExportSheet::folderKey(const rowan::ConnectionProfile& profile) {
    const QString who = !profile.id.isEmpty() ? profile.id
                                              : QStringLiteral("%1@%2:%3").arg(profile.user, profile.host).arg(profile.port);
    return QStringLiteral("export/folders/") + QString::fromLatin1(who.toUtf8().toPercentEncoding());
}

// A remembered folder that's since been deleted or unplugged starts the picker at the
// nearest folder above it that's still there, after the other remembered one.
QString ExportSheet::startFolder(const QString& own, const QString& last) {
    const auto exists = [](const QString& path) { return !path.isEmpty() && QFileInfo(path).isDir(); };
    if (exists(own)) return own;
    if (exists(last)) return last;
    for (const QString& gone : {own, last}) {
        if (gone.isEmpty()) continue;
        // Up a level at a time by name; QDir::cdUp won't step through a folder that's gone.
        for (QString path = QDir::cleanPath(gone), up = QFileInfo(path).absolutePath(); up != path;
             path = up, up = QFileInfo(path).absolutePath())
            if (exists(up)) return up;
    }
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

// Export…: the folder, then a word before anything already there is replaced.
void ExportSheet::start() {
    if (!export_->isEnabled() || running_) return;
    // The picker starts where this connection's last export went, then anyone's, then Documents.
    QSettings settings;
    const QString own = folderKey(params_.profile);
    const QString chosen = folderChooser()(startFolder(settings.value(own).toString(),
                                                       settings.value(QStringLiteral("export/folder")).toString()));
    if (chosen.isEmpty()) return;
    settings.setValue(QStringLiteral("export/folder"), chosen);
    settings.setValue(own, chosen);
    remember();
    const QString folder = ej::folderFor(plan(chosen), chosen);
    QStringList existing;
    for (const QString& f : outputsFor(plan(folder)))
        if (QFileInfo::exists(f)) existing.append(QFileInfo(f).fileName());
    if (existing.isEmpty() || !confirm_) {
        begin(folder);
        return;
    }
    const QString title = existing.size() == 1 ? tr("Replace %1?").arg(existing.first()) : tr("Replace %1 files?").arg(existing.size());
    QString text = tr("In %1: %2").arg(QDir::toNativeSeparators(folder), existing.mid(0, 5).join(QStringLiteral(", ")));
    if (existing.size() > 5) text += tr(" and %1 more").arg(existing.size() - 5);
    confirm_(title, text, {tr("Cancel"), tr("Replace")}, [this, folder](int choice) {
        if (choice == 1) begin(folder);
    }, 1);
}

void ExportSheet::begin(const QString& folder) {
    if (running_ || (!resultMode_ && !session_)) return;
    QDir().mkpath(folder);  // a folder of its own, for several files
    const ej::Plan p = plan(folder);
    running_ = true;
    total_ = int(p.items.size());
    lastFolder_ = folder;
    progress_->setRange(0, total_);
    progress_->setValue(0);
    progress_->show();
    reveal_->hide();
    setStatus(tr("Exporting…"));
    const QString what = p.items.size() == 1 ? p.items.first().table.name : tr("%1 items").arg(p.items.size());
    job_ = JobCenter::instance().start(Job::Kind::Export, tr("Export %1 to %2").arg(what, QFileInfo(folder).fileName()),
                                       tr("%1 · %2").arg(params_.profile.name, params_.profile.database), host());
    job_->setStopper([this] { cancel(); });
    updateState();
    if (resultMode_) {
        QList<int> chosen;
        for (QTreeWidgetItem* row : checkedItems()) chosen.append(row->data(Name, kRefRole).toString().section(u':', 1).toInt());
        resultTally_ = {};
        resultTally_.files = outputsFor(p);
        emit resultsRequested(p, chosen, resultTally_.files);
        return;
    }
    session_->exportItems(p);
}

QStringList ExportSheet::outputsFor(const ej::Plan& p) const {
    if (!resultMode_ || p.format != Format::Sql) return ej::outputs(p);
    ej::Plan named = p;
    named.format = Format::Csv;
    named.gzip = false;
    QStringList out;
    for (const QString& f : ej::outputs(named)) out.append(f.left(f.size() - 4) + QStringLiteral(".sql"));
    return out;
}

void ExportSheet::resultDone(bool ok, qint64 rows, const QString& error, bool cancelled) {
    if (!running_) return;
    resultTally_.rows += rows;
    if (cancelled || !ok) {
        resultTally_.cancelled = cancelled;
        resultTally_.error = error;
        resultTally_.item = checkedItems().value(resultTally_.items) ? checkedItems().value(resultTally_.items)->text(Name) : QString();
        ended(resultTally_);
        return;
    }
    ++resultTally_.items;
    progress_->setValue(resultTally_.items);
    if (resultTally_.items >= total_) ended(resultTally_);
}

void ExportSheet::runInBackground() {
    if (!running_) return;
    if (job_) job_->setBackground(true);
    slideClosed();
}

void ExportSheet::cancel() {
    if (resultMode_ && running_) {
        emit resultsStopped();
        return;
    }
    if (running_ && session_) session_->cancelExport();
}

void ExportSheet::ended(const ej::Result& result) {
    running_ = false;
    progress_->hide();
    if (result.cancelled) {
        setStatus(tr("Stopped. Nothing was saved."));
        if (job_) job_->finish(Job::State::Stopped, status());
        updateState();
        emit stopped();
        return;
    }
    if (!result.error.isEmpty()) {
        setStatus(result.item.isEmpty() ? result.error : tr("%1: %2").arg(result.item, result.error), true);
        if (job_) job_->finish(Job::State::Failed, status());
        updateState();
        emit finished(false, result.error);
        return;
    }
    const QString rows = counted(result.rows, tr("1 row"), tr("%1 rows"));
    QString message = result.files.size() == 1
                          ? tr("Exported %1 to %2.").arg(rows, QFileInfo(result.files.first()).fileName())
                          : tr("Exported %1 items, %2, to %3.").arg(result.items).arg(rows, QFileInfo(lastFolder_).fileName());
    if (result.truncated > 0)
        message += u' ' + counted(result.truncated, tr("1 value was longer than Excel allows and was cut to 32,767 characters."),
                                  tr("%1 values were longer than Excel allows and were cut to 32,767 characters."));
    setStatus(message);
    if (job_) job_->finish(Job::State::Done, message, lastFolder_);
    reveal_->show();
    updateState();
    close_->setText(tr("Done"));
    emit finished(true, message);
}

void ExportSheet::remember() const {
    QSettings s;
    s.beginGroup(QStringLiteral("export"));
    s.setValue(QStringLiteral("format"), format_->currentIndex());
    if (!resultMode_) s.setValue(QStringLiteral("pattern/%1").arg(format_->currentIndex()), pattern_->text().trimmed());
    s.setValue(QStringLiteral("delimiter"), delimiter_->currentText());
    s.setValue(QStringLiteral("quote"), quote_->currentText());
    s.setValue(QStringLiteral("lineBreak"), lineBreak_->currentIndex());
    s.setValue(QStringLiteral("decimal"), decimal_->currentIndex());
    s.setValue(QStringLiteral("encoding"), encoding_->currentData());
    s.setValue(QStringLiteral("nullAsEmpty"), nullAsEmpty_->isChecked());
    s.setValue(QStringLiteral("flatten"), flatten_->isChecked());
    s.setValue(QStringLiteral("header"), header_->isChecked());
    s.setValue(QStringLiteral("bom"), bom_->isChecked());
    s.setValue(QStringLiteral("excelHeader"), excelHeader_->isChecked());
    s.setValue(QStringLiteral("excelDatesAsText"), excelDatesAsText_->isChecked());
    s.setValue(QStringLiteral("gzip"), gzip_->isChecked());
}

void ExportSheet::restore() {
    QSettings s;
    s.beginGroup(QStringLiteral("export"));
    format_->setCurrentIndex(s.value(QStringLiteral("format"), 0).toInt());
    const rowan::CsvStyle csv = GeneralOptions::instance().csv();
    const QString delimiter = csv.delimiter == u'\t' ? kTab : QString(csv.delimiter);
    delimiter_->setCurrentText(s.value(QStringLiteral("delimiter"), delimiter).toString());
    quote_->setCurrentText(s.value(QStringLiteral("quote"), QString(csv.quoteChar())).toString());
    lineBreak_->setCurrentIndex(s.value(QStringLiteral("lineBreak"), std::max(0, lineBreak_->findData(csv.lineBreak))).toInt());
    decimal_->setCurrentIndex(s.value(QStringLiteral("decimal"), std::max(0, decimal_->findData(QString(csv.decimal)))).toInt());
    encoding_->setCurrentIndex(std::max(0, encoding_->findData(s.value(QStringLiteral("encoding"), QStringLiteral("UTF-8")))));
    nullAsEmpty_->setChecked(s.value(QStringLiteral("nullAsEmpty"), true).toBool());
    flatten_->setChecked(s.value(QStringLiteral("flatten"), false).toBool());
    header_->setChecked(s.value(QStringLiteral("header"), true).toBool());
    bom_->setChecked(s.value(QStringLiteral("bom"), false).toBool());
    excelHeader_->setChecked(s.value(QStringLiteral("excelHeader"), true).toBool());
    excelDatesAsText_->setChecked(s.value(QStringLiteral("excelDatesAsText"), false).toBool());
    gzip_->setChecked(s.value(QStringLiteral("gzip"), false).toBool());
}

// Esc closes it, except mid-export: Stop does that.
void ExportSheet::keyPressEvent(QKeyEvent* event) {
    if (running_ && event->key() == Qt::Key_Escape) {
        event->accept();
        return;
    }
    SlidePanel::keyPressEvent(event);
}
