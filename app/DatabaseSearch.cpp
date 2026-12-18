#include "DatabaseSearch.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTreeWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "uikit/SearchField.h"
#include "uikit/Theme.h"

using rowan::Session;
using rowan::TableRef;
using uikit::FontRole;
namespace metric = uikit::metric;
namespace st = rowan::servertools;

namespace {

constexpr int kTableRole = Qt::UserRole + 1;
constexpr int kSchemaRole = Qt::UserRole + 2;

bool systemSchema(const QString& schema) { return schema.startsWith(QLatin1String("pg_")) || schema == u"information_schema"; }

}  // namespace

DatabaseSearch::DatabaseSearch(Session::DriverFactory factory, QWidget* parent)
    : QWidget(parent), factory_(std::move(factory)) {
    setObjectName(QStringLiteral("DatabaseSearch"));
    setAttribute(Qt::WA_TranslucentBackground);
    auto* title = new QLabel(tr("Search in Database"), this);
    title->setFont(uikit::font(FontRole::SectionLabel));
    title->setProperty("role", "secondary");
    auto* done = new QPushButton(tr("Done"), this);
    done->setObjectName(QStringLiteral("SearchDone"));
    done->setToolTip(tr("Done (Esc)"));
    auto* head = new QHBoxLayout;
    head->addWidget(title, 1);
    head->addWidget(done);

    value_ = new uikit::SearchField(this);
    value_->setObjectName(QStringLiteral("DatabaseSearchValue"));
    value_->setPlaceholderText(tr("Search in database…"));
    value_->setMinimumWidth(0);
    value_->setMaximumWidth(QWIDGETSIZE_MAX);
    match_ = new QComboBox(this);
    match_->setObjectName(QStringLiteral("DatabaseSearchMatch"));
    match_->setAccessibleName(tr("Match"));
    match_->addItems(st::searchMatchTitles());
    matchCase_ = new QCheckBox(tr("Match Case"), this);
    matchCase_->setObjectName(QStringLiteral("DatabaseSearchCase"));
    auto* options = new QHBoxLayout;
    options->addWidget(match_, 1);
    options->addWidget(matchCase_);
    scope_ = new QComboBox(this);
    scope_->setObjectName(QStringLiteral("DatabaseSearchScope"));
    scope_->setAccessibleName(tr("Search in"));
    scope_->addItems({tr("Search all items"), tr("Select items")});
    tables_ = new QLineEdit(this);
    tables_->setObjectName(QStringLiteral("DatabaseSearchTables"));
    tables_->setPlaceholderText(tr("Table names, like orders, billing.invoices"));
    tables_->hide();
    warning_ = new QLabel(tr("Searching a large database runs a query on every table, which can take a while and adds "
                             "load to the server."), this);
    warning_->setProperty("role", "secondary");
    warning_->setFont(uikit::font(FontRole::Status));
    warning_->setWordWrap(true);
    start_ = new QPushButton(tr("Start Search"), this);
    start_->setObjectName(QStringLiteral("DatabaseSearchStart"));
    start_->setProperty("primary", true);
    progress_ = new QLabel(this);
    progress_->setObjectName(QStringLiteral("DatabaseSearchProgress"));
    progress_->setProperty("role", "secondary");
    progress_->setFont(uikit::font(FontRole::Status));
    progress_->setWordWrap(true);
    results_ = new QTreeWidget(this);
    uikit::followItemTokens(results_->model());
    results_->setObjectName(QStringLiteral("DatabaseSearchResults"));
    results_->setColumnCount(2);
    results_->setHeaderHidden(true);
    results_->setRootIsDecorated(false);
    results_->setFrameShape(QFrame::NoFrame);
    results_->setFont(uikit::font(FontRole::Ui));
    results_->setIndentation(metric::s12);
    results_->header()->setStretchLastSection(false);
    results_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    results_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::s8, metric::s8, metric::s8, 0);
    layout->setSpacing(metric::s8);
    layout->addLayout(head);
    layout->addWidget(value_);
    layout->addLayout(options);
    layout->addWidget(scope_);
    layout->addWidget(tables_);
    layout->addWidget(start_);
    layout->addWidget(warning_);
    layout->addWidget(progress_);
    layout->addWidget(results_, 1);

    connect(done, &QPushButton::clicked, this, &DatabaseSearch::doneRequested);
    connect(scope_, &QComboBox::currentIndexChanged, this, [this](int index) {
        tables_->setVisible(index == 1);
        if (index == 1) tables_->setFocus();
    });
    connect(value_, &QLineEdit::returnPressed, this, &DatabaseSearch::start);
    connect(tables_, &QLineEdit::returnPressed, this, &DatabaseSearch::start);
    connect(value_, &QLineEdit::textChanged, this, &DatabaseSearch::updateButton);
    connect(start_, &QPushButton::clicked, this, [this] {
        if (!running_) start();
        else if (paused_) resume();
        else pause();
    });
    connect(results_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        const QString name = item->data(0, kTableRole).toString();
        if (name.isEmpty()) return;  // a schema's heading
        emit openRequested(TableRef{item->data(0, kSchemaRole).toString(), name}, runningFilter_);
    });
    updateButton();
}

DatabaseSearch::~DatabaseSearch() { stop(); }

void DatabaseSearch::begin(const rowan::ConnectParams& params, std::shared_ptr<const rowan::Catalog> catalog) {
    if (params.profile.id != params_.profile.id || params.profile.database != params_.profile.database) {
        stop();
        hits_.clear();
        results_->clear();
        progress_->clear();
    }
    params_ = params;
    catalog_ = std::move(catalog);
    value_->setFocus();
    value_->selectAll();
    // Opened from a menu, the menu hands focus back to its button as it closes;
    // take it again once that's done.
    QTimer::singleShot(0, value_, [field = value_] {
        field->setFocus();
        field->selectAll();
    });
}

rowan::TableFilter DatabaseSearch::filter() const {
    return st::searchFilter(value_->text(), st::SearchMatch(match_->currentIndex()), matchCase_->isChecked());
}

// Every table, or the ones typed: "orders" in any schema, "billing.invoices" in that one.
QList<rowan::CatalogTable> DatabaseSearch::scopeTables() const {
    QList<rowan::CatalogTable> out;
    if (!catalog_) return out;
    QStringList wanted;
    if (scope_->currentIndex() == 1)
        for (const QString& part : tables_->text().split(u',', Qt::SkipEmptyParts)) wanted.append(part.trimmed().toLower());
    for (const rowan::CatalogTable& t : catalog_->tables) {
        if (t.kind != rowan::TableInfo::Kind::Table || systemSchema(t.ref.schema)) continue;
        if (scope_->currentIndex() == 1 &&
            !wanted.contains(t.ref.name.toLower()) && !wanted.contains((t.ref.schema + u'.' + t.ref.name).toLower()))
            continue;
        out.append(t);
    }
    return out;
}

void DatabaseSearch::start() {
    if (value_->text().isEmpty() && match_->currentIndex() != int(st::SearchMatch::Equal)) return;
    stop();
    hits_.clear();
    results_->clear();
    queue_.clear();
    at_ = 0;
    skipped_ = 0;
    runningFilter_ = filter();
    running_ = true;
    paused_ = false;
    listed_ = false;
    updateButton();
    // Its own connection reads every schema's tables first, so a table made since the
    // workspace connected, in any schema, is searched too.
    progress_->setText(tr("Listing tables…"));
    ensureSession();
    if (sessionOpen_) session_->loadCatalog();  // else once it's open
}

// The tables to go through, from the catalog just read (or the workspace's, if that failed).
void DatabaseSearch::listed(std::shared_ptr<const rowan::Catalog> catalog) {
    if (!running_ || listed_) return;
    listed_ = true;
    if (catalog && catalog->error.isEmpty()) catalog_ = std::move(catalog);
    queue_ = scopeTables();
    if (queue_.isEmpty()) {
        running_ = false;
        progress_->setText(scope_->currentIndex() == 1 ? tr("No tables by those names.") : tr("No tables to search."));
        updateButton();
        return;
    }
    next();
}

void DatabaseSearch::ensureSession() {
    if (session_) return;
    auto* session = new Session(factory_, this);
    session_ = session;
    sessionOpen_ = false;
    connect(session, &Session::opened, this, [this] {
        sessionOpen_ = true;
        if (!running_) return;
        if (!listed_) session_->loadCatalog();
        else if (!paused_) next();
    });
    connect(session, &Session::catalogReady, this, &DatabaseSearch::listed);
    connect(session, &Session::openFailed, this, [this](const QString& error) {
        progress_->setText(error);
        running_ = false;
        updateButton();
    });
    connect(session, &Session::rowsCounted, this, [this](quint64 token, qint64 rows, const QString& error) {
        if (token != token_) return;  // paused or started over meanwhile
        if (rows > 0) {
            hits_.append({queue_[at_].ref, rows});
            showHits();
        } else if (rows < 0 && !error.isEmpty()) {
            ++skipped_;  // a table it can't read, say; the rest go on
        }
        ++at_;
        next();
    });
    session->open(params_);
}

void DatabaseSearch::next() {
    if (!running_ || paused_ || !session_ || !sessionOpen_) return;
    if (at_ >= queue_.size()) {
        finish();
        return;
    }
    const rowan::CatalogTable& table = queue_[at_];
    progress_->setText(tr("Searching %1.%2… %3 of %4").arg(table.ref.schema, table.ref.name).arg(at_ + 1).arg(queue_.size()));
    rowan::PageRequest request;
    request.table = table.ref;
    for (const rowan::CatalogColumn& column : table.columns) request.columns.append(column.name);
    request.where = runningFilter_;
    session_->countRows(request, ++token_);
}

void DatabaseSearch::finish() {
    running_ = false;
    paused_ = false;
    QString text;
    if (!hits_.isEmpty()) {
        qint64 rows = 0;
        for (const Hit& hit : std::as_const(hits_)) rows += hit.rows;
        text = tr("%1 in %2 of %3 tables.")
                   .arg(rows == 1 ? tr("1 row") : tr("%1 rows").arg(QLocale().toString(rows)))
                   .arg(hits_.size())
                   .arg(queue_.size());
    }
    if (hits_.isEmpty()) text = queue_.size() == 1 ? tr("No matches in 1 table.") : tr("No matches in %1 tables.").arg(queue_.size());
    if (skipped_ > 0) text += QLatin1Char(' ') + (skipped_ == 1 ? tr("1 couldn't be read.") : tr("%1 couldn't be read.").arg(skipped_));
    progress_->setText(text);
    updateButton();
}

// The table being counted stops now; on Resume it's counted again from the start.
void DatabaseSearch::pause() {
    if (!running_ || paused_) return;
    paused_ = true;
    ++token_;  // its answer, cancelled, is let go
    if (session_) session_->cancel();
    progress_->setText(tr("Paused at %1 of %2.").arg(at_ + 1).arg(queue_.size()));
    updateButton();
}

void DatabaseSearch::resume() {
    if (!running_ || !paused_) return;
    paused_ = false;
    updateButton();
    if (!listed_) {
        if (session_ && sessionOpen_) session_->loadCatalog();
        return;
    }
    next();
}

void DatabaseSearch::stop() {
    ++token_;
    running_ = false;
    paused_ = false;
    if (session_) {
        session_->cancel();
        session_->deleteLater();
    }
    session_ = nullptr;
    sessionOpen_ = false;
    updateButton();
}

// Grouped by schema when there's more than one.
void DatabaseSearch::showHits() {
    results_->clear();
    QStringList schemas;
    for (const Hit& hit : std::as_const(hits_))
        if (!schemas.contains(hit.table.schema)) schemas.append(hit.table.schema);
    const bool grouped = schemas.size() > 1;
    results_->setRootIsDecorated(false);
    QHash<QString, QTreeWidgetItem*> heads;
    for (const Hit& hit : std::as_const(hits_)) {
        QTreeWidgetItem* parent = nullptr;
        if (grouped) {
            parent = heads.value(hit.table.schema);
            if (!parent) {
                parent = new QTreeWidgetItem(results_, {hit.table.schema});
                parent->setFont(0, uikit::font(FontRole::SectionLabel));
                parent->setFlags(Qt::ItemIsEnabled);
                parent->setSizeHint(0, QSize(0, uikit::rowSidebar()));
                parent->setExpanded(true);
                heads.insert(hit.table.schema, parent);
            }
        }
        auto* item = parent ? new QTreeWidgetItem(parent, {hit.table.name, QLocale().toString(hit.rows)})
                            : new QTreeWidgetItem(results_, {hit.table.name, QLocale().toString(hit.rows)});
        item->setSizeHint(0, QSize(0, uikit::rowSidebar()));  // as tall as the sidebar's own rows
        item->setData(0, kTableRole, hit.table.name);
        item->setData(0, kSchemaRole, hit.table.schema);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setForeground(1, uikit::color(uikit::Token::TextSecondary));
        item->setData(1, uikit::ItemTokenRole, int(uikit::Token::TextSecondary));
        item->setToolTip(0, tr("%1.%2: %3 matching rows. Click to open it filtered.")
                                .arg(hit.table.schema, hit.table.name, QLocale().toString(hit.rows)));
        if (parent) parent->setExpanded(true);
    }
}

void DatabaseSearch::updateButton() {
    start_->setText(!running_ ? tr("Start Search") : paused_ ? tr("Resume") : tr("Pause"));
    start_->setEnabled(running_ || !value_->text().isEmpty() || match_->currentIndex() == int(st::SearchMatch::Equal));
}

void DatabaseSearch::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        emit doneRequested();
        return;
    }
    QWidget::keyPressEvent(event);
}
