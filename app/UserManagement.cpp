#include "UserManagement.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "QuerySheets.h"
#include "SqlEditor.h"
#include "uikit/Icons.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Switch.h"
#include "uikit/Theme.h"

using rowan::Session;
using rowan::roles::Object;
using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;
namespace roles = rowan::roles;

namespace {

constexpr int kSheetWidth = 960;
constexpr int kListWidth = metric::listColumn;
constexpr int kBodyHeight = 380;
constexpr int kSqlHeight = 110;
constexpr int kMaxConnections = 10000;
constexpr int kKeyRole = Qt::UserRole + 1;

// Postgres's role attributes, in plain words.
const QList<std::pair<QString, QString>>& attributeTitles() {
    static const QList<std::pair<QString, QString>> titles{
        {"CREATEDB", QObject::tr("Can create databases")},
        {"CREATEROLE", QObject::tr("Can create and change roles")},
        {"SUPERUSER", QObject::tr("User is a superuser")},
        {"REPLICATION", QObject::tr("Can initiate streaming replication, put the system in and out of backup mode")},
        {"BYPASSRLS", QObject::tr("User bypasses every row level security policy")},
        {"INHERIT", QObject::tr("Inherits the privileges of the roles it's a member of")}};
    return titles;
}

bool* attributeOf(roles::Role& r, const QString& attribute) {
    if (attribute == u"CREATEDB") return &r.createDb;
    if (attribute == u"CREATEROLE") return &r.createRole;
    if (attribute == u"SUPERUSER") return &r.superuser;
    if (attribute == u"REPLICATION") return &r.replication;
    if (attribute == u"BYPASSRLS") return &r.bypassRls;
    if (attribute == u"INHERIT") return &r.inherit;
    return nullptr;
}

QLabel* hint(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setProperty("role", "secondary");
    label->setWordWrap(true);
    return label;
}

// A list in a rounded pane, in the UI font, rows with room, as the sidebar's are.
QListWidget* paneList(const char* name, QWidget* parent) {
    auto* list = new QListWidget(parent);
    list->setObjectName(QLatin1String(name));
    list->setProperty("pane", true);
    list->setFont(uikit::font(FontRole::Ui));
    list->setFrameShape(QFrame::NoFrame);
    return list;
}

}  // namespace

UserManagement::UserManagement(Session::DriverFactory factory, uikit::FramelessWindow* host)
    : SlidePanel(Mode::Sheet, host), factory_(std::move(factory)) {
    setObjectName(QStringLiteral("UserManagement"));
    setSheetWidth(kSheetWidth);
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    auto* title = new QLabel(tr("User Management"), content);
    title->setFont(uikit::font(FontRole::Title));

    // Left: the roles, with New and Delete under them.
    roles_ = paneList("RoleList", content);
    uikit::followItemTokens(roles_->model());
    roles_->setFixedWidth(kListWidth);
    roles_->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* add = new QPushButton(tr("New User"), content);
    add->setObjectName(QStringLiteral("NewRole"));
    auto* remove = new QPushButton(tr("Delete"), content);
    remove->setObjectName(QStringLiteral("DeleteRole"));
    markDestructive(remove);
    auto* listButtons = new QHBoxLayout;
    listButtons->addWidget(add);
    listButtons->addWidget(remove);
    auto* left = new QVBoxLayout;
    left->addWidget(roles_, 1);
    left->addLayout(listButtons);

    // Right: the tabs.
    tabs_ = new uikit::SegmentedControl({tr("General"), tr("Global Privileges"), tr("Table Privileges")}, content);
    tabs_->setObjectName(QStringLiteral("RoleTabs"));
    pages_ = new QStackedWidget(content);

    auto* general = new QWidget(pages_);
    name_ = new QLineEdit(general);
    name_->setObjectName(QStringLiteral("RoleName"));
    name_->setAccessibleName(tr("Username"));
    password_ = new QLineEdit(general);
    password_->setObjectName(QStringLiteral("RolePassword"));
    password_->setAccessibleName(tr("Password"));
    password_->setEchoMode(QLineEdit::Password);
    validUntil_ = new QLineEdit(general);
    validUntil_->setObjectName(QStringLiteral("RoleValidUntil"));
    validUntil_->setPlaceholderText(tr("Forever (or a date, like 2027-01-01)"));
    connections_ = new QSpinBox(general);
    connections_->setObjectName(QStringLiteral("RoleConnections"));
    connections_->setRange(-1, kMaxConnections);
    connections_->setSpecialValueText(tr("No limit"));
    canLogin_ = new uikit::Switch(general);
    canLogin_->setObjectName(QStringLiteral("RoleCanLogin"));
    canLogin_->setAccessibleName(tr("Can log in"));
    memberOf_ = paneList("RoleMemberOf", general);
    auto* form = new uikit::FormGroup(general);
    form->addRow(tr("Username"), name_);
    form->addRow(tr("Password"), password_);
    form->addRow(tr("Valid until"), validUntil_);
    form->addRow(tr("Connection limit"), connections_);
    auto* loginRow = new QHBoxLayout;
    loginRow->addWidget(canLogin_);
    loginRow->addStretch();
    form->addRow(tr("Can log in"), loginRow);
    auto* generalLayout = new QVBoxLayout(general);
    generalLayout->setContentsMargins(0, 0, 0, 0);
    generalLayout->addWidget(form);
    generalLayout->addWidget(hint(tr("Member of"), general));
    generalLayout->addWidget(memberOf_, 1);
    pages_->addWidget(general);

    auto* global = new QWidget(pages_);
    auto* globalLayout = new QVBoxLayout(global);
    globalLayout->setContentsMargins(0, 0, 0, 0);
    for (const auto& [attribute, text] : attributeTitles()) {
        auto* box = new QCheckBox(text, global);
        box->setObjectName(QStringLiteral("Role") + attribute);
        attributes_.insert(attribute, box);
        globalLayout->addWidget(box);
    }
    globalLayout->addSpacing(metric::s8);
    globalLayout->addWidget(hint(tr("A superuser can do anything on the server. Grant only what the account needs."), global));
    globalLayout->addStretch();
    pages_->addWidget(global);

    auto* tables = new QWidget(pages_);
    schema_ = new QComboBox(tables);
    schema_->setObjectName(QStringLiteral("GrantSchema"));
    table_ = new QComboBox(tables);
    table_->setObjectName(QStringLiteral("GrantTable"));
    column_ = new QComboBox(tables);
    column_->setObjectName(QStringLiteral("GrantColumn"));
    auto* pick = new QHBoxLayout;
    pick->addWidget(schema_, 1);
    pick->addWidget(table_, 1);
    pick->addWidget(column_, 1);
    available_ = paneList("AvailablePrivileges", tables);
    available_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    granted_ = paneList("GrantedPrivileges", tables);
    granted_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    auto* grant = new QPushButton(tables);
    grant->setObjectName(QStringLiteral("GrantPrivilege"));
    grant->setToolTip(tr("Grant"));
    grant->setAccessibleName(tr("Grant"));
    auto* revoke = new QPushButton(tables);
    revoke->setObjectName(QStringLiteral("RevokePrivilege"));
    revoke->setToolTip(tr("Revoke"));
    revoke->setAccessibleName(tr("Revoke"));
    // Drawn in the theme's colors, again when it changes.
    const auto arrows = [grant, revoke] {
        grant->setIcon(uikit::icons::icon(QStringLiteral("chevron-right"), uikit::color(Token::TextPrimary), metric::icon));
        revoke->setIcon(uikit::icons::icon(QStringLiteral("chevron-left"), uikit::color(Token::TextPrimary), metric::icon));
    };
    arrows();
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, grant, arrows);
    auto* moves = new QVBoxLayout;
    moves->addStretch();
    moves->addWidget(grant);
    moves->addWidget(revoke);
    moves->addStretch();
    auto* availableBox = new QVBoxLayout;
    availableBox->addWidget(hint(tr("Available Privileges"), tables));
    availableBox->addWidget(available_);
    auto* grantedBox = new QVBoxLayout;
    grantedBox->addWidget(hint(tr("Granted Privileges"), tables));
    grantedBox->addWidget(granted_);
    auto* lists = new QHBoxLayout;
    lists->addLayout(availableBox, 1);
    lists->addLayout(moves);
    lists->addLayout(grantedBox, 1);
    auto* tablesLayout = new QVBoxLayout(tables);
    tablesLayout->setContentsMargins(0, 0, 0, 0);
    tablesLayout->addLayout(pick);
    tablesLayout->addLayout(lists, 1);
    pages_->addWidget(tables);

    auto* right = new QVBoxLayout;
    right->addWidget(tabs_, 0, Qt::AlignLeft);
    right->addWidget(pages_, 1);
    auto* body = new QHBoxLayout;
    body->setSpacing(metric::s16);
    body->addLayout(left);
    body->addLayout(right, 1);
    auto* bodyWidget = new QWidget(content);
    bodyWidget->setLayout(body);
    bodyWidget->setFixedHeight(kBodyHeight);

    error_ = new QLabel(content);
    error_->setObjectName(QStringLiteral("RoleError"));
    error_->setProperty("role", "danger");
    error_->setWordWrap(true);
    error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_->hide();
    sql_ = new QPlainTextEdit(content);
    sql_->setObjectName(QStringLiteral("RoleSql"));
    sql_->setReadOnly(true);
    sql_->setFont(uikit::font(FontRole::Data));
    sql_->setFixedHeight(kSqlHeight);
    sql_->hide();
    (new SqlHighlight(sql_->document()))->setEnabled(true);
    showSql_ = new uikit::Switch(content);
    showSql_->setAccessibleName(tr("Show SQL"));
    auto* dismiss = new QPushButton(tr("Cancel"), content);
    apply_ = new QPushButton(tr("Apply"), content);
    apply_->setObjectName(QStringLiteral("ApplyRoles"));
    apply_->setProperty("primary", true);
    auto* buttons = new uikit::ButtonRow(Qt::RightEdge);
    buttons->addWidget(showSql_);
    buttons->addWidget(hint(tr("Show SQL"), content));
    buttons->addStretch();
    buttons->addWidget(dismiss);
    buttons->addWidget(apply_);

    auto* scrolled = new QWidget;
    auto* scrolledLayout = new QVBoxLayout(scrolled);
    scrolledLayout->setContentsMargins(0, 0, 0, 0);
    scrolledLayout->setSpacing(layout->spacing());
    scrolledLayout->addWidget(bodyWidget);
    scrolledLayout->addWidget(sql_);
    scrolledLayout->addWidget(error_);
    layout->addWidget(title);
    layout->addWidget(new uikit::SheetBody(scrolled, content), 1);
    layout->addLayout(buttons);
    setContent(content);

    connect(tabs_, &uikit::SegmentedControl::currentChanged, pages_, &QStackedWidget::setCurrentIndex);
    connect(roles_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item && !filling_) select(item->data(kKeyRole).toString());
    });
    connect(roles_, &QWidget::customContextMenuRequested, this, &UserManagement::showMenu);
    connect(add, &QPushButton::clicked, this, &UserManagement::newRole);
    connect(remove, &QPushButton::clicked, this, &UserManagement::deleteSelected);
    for (QLineEdit* field : {name_, password_, validUntil_}) connect(field, &QLineEdit::textEdited, this, &UserManagement::readForm);
    connect(connections_, &QSpinBox::valueChanged, this, &UserManagement::readForm);
    connect(canLogin_, &uikit::Switch::toggled, this, &UserManagement::readForm);
    connect(memberOf_, &QListWidget::itemChanged, this, &UserManagement::readForm);
    for (QCheckBox* box : std::as_const(attributes_)) connect(box, &QCheckBox::toggled, this, &UserManagement::readForm);
    connect(schema_, &QComboBox::currentIndexChanged, this, &UserManagement::fillTables);
    connect(table_, &QComboBox::currentIndexChanged, this, &UserManagement::fillColumns);
    connect(column_, &QComboBox::currentIndexChanged, this, &UserManagement::showGrants);
    connect(grant, &QPushButton::clicked, this, &UserManagement::grantSelected);
    connect(revoke, &QPushButton::clicked, this, &UserManagement::revokeSelected);
    connect(available_, &QListWidget::itemDoubleClicked, this, &UserManagement::grantSelected);
    connect(granted_, &QListWidget::itemDoubleClicked, this, &UserManagement::revokeSelected);
    connect(showSql_, &uikit::Switch::toggled, sql_, &QWidget::setVisible);
    connect(apply_, &QPushButton::clicked, this, &UserManagement::apply);
    connect(dismiss, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
    updatePreview();
}

void UserManagement::present(const rowan::ConnectParams& params, std::shared_ptr<const rowan::Catalog> catalog) {
    const bool sameServer = params.profile.id == params_.profile.id && params.profile.database == params_.profile.database;
    params_ = params;
    catalog_ = std::move(catalog);
    {
        filling_ = true;
        schema_->clear();
        if (catalog_)
            for (const QString& schema : catalog_->schemas) schema_->addItem(schema);
        filling_ = false;
        fillTables();
    }
    slideOpen();
    // Staged work stays until it's applied; otherwise each open shows the server as it is.
    if (!sameServer || pendingStatements().isEmpty()) reload();
}

void UserManagement::ensureSession() {
    if (session_) return;
    auto* session = new Session(factory_, this);
    session_ = session;
    connect(session, &Session::opened, this, [this] { reload(); });
    connect(session, &Session::openFailed, this, &UserManagement::showError);
    connect(session, &Session::statementFinished, this, [this](const rowan::QueryResult& result) {
        if (!result.error.isEmpty()) {
            showError(result.errorMessage.isEmpty() ? result.error : result.errorMessage);
            loading_ = false;
            return;
        }
        if (result.runId == listRun_) {
            loading_ = false;
            error_->hide();
            const QString keep = currentKey_;
            entries_.clear();
            newCount_ = 0;
            for (const rowan::Row& row : result.rows) {
                Entry entry;
                entry.draft.before = roles::fromRow(row);
                entry.draft.after = *entry.draft.before;
                entry.key = entry.draft.after.name;
                entries_.append(entry);
            }
            refreshList();
            bool found = false;
            for (const Entry& e : std::as_const(entries_)) found |= e.key == keep;
            select(found ? keep : entries_.isEmpty() ? QString() : entries_.first().key);
            return;
        }
        const QString key = grantRuns_.take(result.runId);
        for (Entry& entry : entries_) {
            if (entry.key != key) continue;
            roles::Draft& d = entry.draft;
            d.grantedBefore.clear();
            for (const rowan::Row& row : result.rows) {
                const QString kind = row.value(0);
                Object o{kind == u"schema" ? Object::Kind::Schema : kind == u"column" ? Object::Kind::Column : Object::Kind::Table,
                         row.value(1), row.value(2), row.value(3)};
                d.grantedBefore[o.key()].insert(row.value(4));
                if (!d.objects.contains(o.key())) d.objects.insert(o.key(), o);
            }
            // What was staged before the load stays; the rest is as the server has it.
            for (auto it = d.grantedBefore.cbegin(); it != d.grantedBefore.cend(); ++it)
                if (!d.granted.contains(it.key())) d.granted.insert(it.key(), it.value());
            entry.grantsLoaded = true;
        }
        if (key == currentKey_) showGrants();
        updatePreview();
    });
    connect(session, &Session::committed, this, [this](const rowan::CommitResult& result) {
        if (!result.error.isEmpty()) {
            showError(tr("Nothing was changed. %1").arg(result.error));
            apply_->setEnabled(true);
            return;
        }
        const QStringList sent = pendingStatements();
        entries_.clear();
        emit applied(sent);
        reload();
    });
    session->open(params_);
}

void UserManagement::reload() {
    if (!session_) {
        loading_ = true;
        ensureSession();  // lists once it's open
        return;
    }
    loading_ = true;
    listRun_ = ++runs_;
    session_->runInBackground(listRun_, {rowan::SqlStatement{roles::listSql()}});  // a catalog read: Meta in the console
}

UserManagement::Entry* UserManagement::current() {
    for (Entry& e : entries_)
        if (e.key == currentKey_) return &e;
    return nullptr;
}

void UserManagement::refreshList() {
    filling_ = true;
    roles_->clear();
    for (const Entry& e : std::as_const(entries_)) {
        auto* item = new QListWidgetItem(e.draft.after.name.isEmpty() ? tr("(new user)") : e.draft.after.name, roles_);
        item->setData(kKeyRole, e.key);
        QFont font = item->font();
        font.setItalic(!e.draft.before);  // new, not on the server yet
        font.setStrikeOut(e.draft.drop);  // goes at Apply
        item->setFont(font);
        if (!roles::statements(e.draft).isEmpty()) {
            item->setForeground(uikit::color(Token::WarningText));
            item->setData(uikit::ItemTokenRole, int(Token::WarningText));
        }
        if (e.key == currentKey_) roles_->setCurrentItem(item);
    }
    filling_ = false;
}

void UserManagement::select(const QString& key) {
    currentKey_ = key;
    // The list picks the one the form shows, the first one loaded included.
    filling_ = true;
    for (int i = 0; i < roles_->count(); ++i)
        if (roles_->item(i)->data(kKeyRole).toString() == key && roles_->currentRow() != i) roles_->setCurrentRow(i);
    filling_ = false;
    showRole();
    if (Entry* e = current(); e && !e->grantsLoaded) loadGrants(e);
}

void UserManagement::loadGrants(Entry* entry) {
    if (!entry->draft.before) {  // a new role holds nothing yet
        entry->grantsLoaded = true;
        showGrants();
        return;
    }
    if (!session_) return;
    const int run = ++runs_;
    grantRuns_.insert(run, entry->key);
    rowan::SqlStatement statement{roles::grantsSql()};
    statement.params = {entry->draft.before->name};
    session_->runInBackground(run, {statement});
}

// The form shows the selected role's draft; editing writes back into it.
void UserManagement::showRole() {
    filling_ = true;
    Entry* e = current();
    for (QWidget* w : {static_cast<QWidget*>(name_), static_cast<QWidget*>(password_), static_cast<QWidget*>(validUntil_),
                       static_cast<QWidget*>(connections_), static_cast<QWidget*>(canLogin_), static_cast<QWidget*>(memberOf_),
                       static_cast<QWidget*>(pages_)})
        w->setEnabled(e && !e->draft.drop);
    if (e) {
        const roles::Role& r = e->draft.after;
        name_->setText(r.name);
        password_->clear();
        password_->setPlaceholderText(!e->draft.before ? tr("Password")
                                      : e->draft.verifier.isEmpty() ? tr("Unchanged")
                                                                    : tr("Changed; Apply sends it"));
        validUntil_->setText(r.validUntil);
        connections_->setValue(r.connectionLimit < 0 ? -1 : r.connectionLimit);
        canLogin_->setChecked(r.canLogin);
        for (auto it = attributes_.cbegin(); it != attributes_.cend(); ++it) {
            roles::Role copy = r;
            it.value()->setChecked(*attributeOf(copy, it.key()));
        }
        memberOf_->clear();
        for (const Entry& other : std::as_const(entries_)) {
            if (other.key == e->key || !other.draft.before) continue;
            auto* item = new QListWidgetItem(other.draft.before->name, memberOf_);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            item->setCheckState(r.memberOf.contains(other.draft.before->name) ? Qt::Checked : Qt::Unchecked);
        }
    }
    filling_ = false;
    showGrants();
    updatePreview();
}

void UserManagement::readForm() {
    if (filling_) return;
    Entry* e = current();
    if (!e) return;
    roles::Role& r = e->draft.after;
    r.name = name_->text().trimmed();
    r.validUntil = validUntil_->text().trimmed();
    r.connectionLimit = connections_->value();
    r.canLogin = canLogin_->isChecked();
    for (auto it = attributes_.cbegin(); it != attributes_.cend(); ++it) *attributeOf(r, it.key()) = it.value()->isChecked();
    r.memberOf.clear();
    for (int i = 0; i < memberOf_->count(); ++i)
        if (memberOf_->item(i)->checkState() == Qt::Checked) r.memberOf.append(memberOf_->item(i)->text());
    // Only the verifier is kept; the field itself is cleared when the role changes.
    if (sender() == password_) e->draft.verifier = password_->text().isEmpty() ? QString() : roles::scramVerifier(password_->text());
    refreshList();
    updatePreview();
}

void UserManagement::fillTables() {
    if (filling_) return;
    filling_ = true;
    table_->clear();
    table_->addItem(tr("The schema itself"));
    if (catalog_)
        for (const rowan::CatalogTable& t : catalog_->tables)
            if (t.ref.schema == schema_->currentText()) table_->addItem(t.ref.name);
    filling_ = false;
    fillColumns();
}

void UserManagement::fillColumns() {
    if (filling_) return;
    filling_ = true;
    column_->clear();
    column_->addItem(table_->currentIndex() <= 0 ? QString() : tr("The whole table"));
    column_->setEnabled(table_->currentIndex() > 0);
    if (catalog_ && table_->currentIndex() > 0)
        for (const rowan::CatalogTable& t : catalog_->tables)
            if (t.ref.schema == schema_->currentText() && t.ref.name == table_->currentText())
                for (const rowan::CatalogColumn& c : t.columns) column_->addItem(c.name);
    filling_ = false;
    showGrants();
}

Object UserManagement::currentObject() const {
    if (table_->currentIndex() <= 0) return {Object::Kind::Schema, schema_->currentText(), {}, {}};
    if (column_->currentIndex() <= 0) return {Object::Kind::Table, schema_->currentText(), table_->currentText(), {}};
    return {Object::Kind::Column, schema_->currentText(), table_->currentText(), column_->currentText()};
}

void UserManagement::showGrants() {
    if (filling_) return;
    available_->clear();
    granted_->clear();
    Entry* e = current();
    if (!e || schema_->currentText().isEmpty()) return;
    const Object o = currentObject();
    const QSet<QString> held = e->draft.granted.value(o.key());
    for (const QString& p : roles::privilegesFor(o.kind)) new QListWidgetItem(p, held.contains(p) ? granted_ : available_);
}

void UserManagement::grantSelected() {
    Entry* e = current();
    if (!e || !e->grantsLoaded) return;
    const Object o = currentObject();
    e->draft.objects.insert(o.key(), o);
    for (QListWidgetItem* item : available_->selectedItems()) e->draft.granted[o.key()].insert(item->text());
    showGrants();
    refreshList();
    updatePreview();
}

void UserManagement::revokeSelected() {
    Entry* e = current();
    if (!e || !e->grantsLoaded) return;
    const Object o = currentObject();
    e->draft.objects.insert(o.key(), o);
    for (QListWidgetItem* item : granted_->selectedItems()) e->draft.granted[o.key()].remove(item->text());
    showGrants();
    refreshList();
    updatePreview();
}

void UserManagement::newRole() {
    Entry entry;
    entry.key = QStringLiteral("+%1").arg(++newCount_);
    entry.draft.after.name = newCount_ == 1 ? QStringLiteral("new_user") : QStringLiteral("new_user_%1").arg(newCount_);
    entry.grantsLoaded = true;
    entries_.append(entry);
    currentKey_ = entry.key;
    refreshList();
    select(entry.key);
    tabs_->setCurrentIndex(0);
    name_->setFocus();
    name_->selectAll();
}

// Marked to go at Apply, and back again; a new role that isn't on the server just goes.
void UserManagement::deleteSelected() {
    Entry* e = current();
    if (!e) return;
    if (!e->draft.before) {
        entries_.removeIf([key = e->key](const Entry& x) { return x.key == key; });
        currentKey_ = entries_.isEmpty() ? QString() : entries_.first().key;
        refreshList();
        select(currentKey_);
        return;
    }
    e->draft.drop = !e->draft.drop;
    refreshList();
    showRole();
}

void UserManagement::showMenu(const QPoint& pos) {
    QMenu menu(this);
    menu.addAction(tr("New"), this, &UserManagement::newRole);
    if (QListWidgetItem* item = roles_->itemAt(pos)) {
        select(item->data(kKeyRole).toString());
        Entry* e = current();
        menu.addAction(e && e->draft.drop ? tr("Don't Delete") : tr("Delete"), this, &UserManagement::deleteSelected);
    }
    menu.exec(roles_->viewport()->mapToGlobal(pos));
}

QStringList UserManagement::pendingStatements() const {
    QStringList out;
    // Drops last, so a role others leave first is gone after they've left it.
    for (const Entry& e : entries_)
        if (!e.draft.drop) out += roles::statements(e.draft);
    for (const Entry& e : entries_)
        if (e.draft.drop) out += roles::statements(e.draft);
    return out;
}

void UserManagement::updatePreview() {
    const QStringList statements = pendingStatements();
    sql_->setPlainText(statements.isEmpty() ? tr("-- No changes") : statements.join(QStringLiteral(";\n")) + u';');
    apply_->setEnabled(!statements.isEmpty());
    apply_->setText(statements.isEmpty() ? tr("Apply") : tr("Apply (%1)").arg(statements.size()));
}

// One transaction, all or nothing, after Safe Mode has had its say.
void UserManagement::apply() {
    const QStringList statements = pendingStatements();
    if (statements.isEmpty() || !session_) return;
    error_->hide();
    const auto send = [this, statements, self = QPointer<UserManagement>(this)] {
        if (!self || !session_) return;
        QList<rowan::ParamStatement> run;
        for (const QString& sql : statements) run.append({sql, {}});
        apply_->setEnabled(false);
        session_->commit(run);
    };
    if (guard_) guard_(statements, send);
    else send();
}

QCheckBox* UserManagement::privilegeBox(const QString& attribute) const { return attributes_.value(attribute); }

QString UserManagement::errorText() const { return error_->isVisible() ? error_->text() : QString(); }

void UserManagement::showError(const QString& error) {
    error_->setText(error);
    error_->show();
}
