#include "DatabaseSheet.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "uikit/Icons.h"
#include "uikit/SearchField.h"
#include "uikit/SlidePanel.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kVisibleRows = 10;
constexpr int kNameRole = Qt::UserRole + 1;
constexpr int kCurrentRole = Qt::UserRole + 2;
constexpr int kMatchRole = Qt::UserRole + 3;  // where the search matched, or -1
constexpr int kMatchLengthRole = Qt::UserRole + 4;

// A row as tall as the sidebar's: the database icon, the name with what was typed
// in the accent, and a "Current" capsule on the one this workspace is on.
class DatabaseDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {0, uikit::rowSidebar()}; }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect.adjusted(metric::s4, 1, -metric::s4, -1);
        const QString name = index.data(kNameRole).toString();
        if (name.isEmpty()) {  // "No matches"
            p->setFont(uikit::font(FontRole::Ui));
            p->setPen(uikit::color(Token::TextSecondary));
            p->drawText(r, Qt::AlignCenter, index.data(Qt::DisplayRole).toString());
            p->restore();
            return;
        }
        const bool selected = option.state & QStyle::State_Selected;
        if (selected || option.state & QStyle::State_MouseOver) {
            p->setPen(Qt::NoPen);
            p->setBrush(uikit::color(selected ? Token::AccentSoft : Token::HoverTint));
            p->drawRoundedRect(r, metric::radiusControl, metric::radiusControl);
        }
        const qreal dpr = p->device()->devicePixelRatioF();
        const int x0 = r.left() + metric::s8;
        p->drawPixmap(x0, r.center().y() - metric::icon / 2 + 1,
                      uikit::icons::pixmap(QStringLiteral("database"), metric::icon,
                                           uikit::color(selected ? Token::TextPrimary : Token::TextSecondary), dpr));

        int right = r.right() - metric::s8;
        if (index.data(kCurrentRole).toBool()) {
            const QFont status = uikit::font(FontRole::Status);
            const QString label = QCoreApplication::translate("DatabaseSheet", "Current");
            const QFontMetrics fm(status);
            const int h = fm.height() + metric::s4;
            const int w = metric::s8 + metric::iconSmall + metric::s4 + fm.horizontalAdvance(label) + metric::s8;
            const QRect capsule(right - w, r.center().y() - h / 2 + 1, w, h);
            p->setPen(Qt::NoPen);
            p->setBrush(uikit::color(Token::AccentSoft));
            p->drawRoundedRect(capsule, h / 2.0, h / 2.0);
            p->drawPixmap(capsule.left() + metric::s8, capsule.center().y() - metric::iconSmall / 2 + 1,
                          uikit::icons::pixmap(QStringLiteral("check"), metric::iconSmall, uikit::color(Token::Accent), dpr));
            p->setFont(status);
            p->setPen(uikit::color(Token::Accent));
            p->drawText(capsule.adjusted(metric::s8 + metric::iconSmall + metric::s4, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft,
                        label);
            right = capsule.left() - metric::s8;
        }

        const QFont ui = uikit::font(FontRole::Ui);
        const QFontMetrics fm(ui);
        const int left = x0 + metric::icon + metric::s8;
        const QString shown = fm.elidedText(name, Qt::ElideMiddle, right - left);
        p->setFont(ui);
        const QRect text(left, r.top(), right - left, r.height());
        const int at = index.data(kMatchRole).toInt();
        const int length = index.data(kMatchLengthRole).toInt();
        if (at < 0 || shown != name) {
            p->setPen(uikit::color(Token::TextPrimary));
            p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft, shown);
        } else {
            // What was typed, in the accent, as Open Anything shows it.
            int x = left;
            const QString parts[] = {name.left(at), name.mid(at, length), name.mid(at + length)};
            for (int i = 0; i < 3; ++i) {
                p->setPen(uikit::color(i == 1 ? Token::Accent : Token::TextPrimary));
                p->drawText(QRect(x, r.top(), right - x, r.height()), Qt::AlignVCenter | Qt::AlignLeft, parts[i]);
                x += fm.horizontalAdvance(parts[i]);
            }
        }
        p->restore();
    }
};

}  // namespace

DatabaseSheet::DatabaseSheet(QWidget* host) : FloatingPanel(host) {
    setObjectName(QStringLiteral("DatabaseSheet"));
    setAccessibleName(tr("Databases"));
    auto* outer = new QVBoxLayout(card());
    outer->setContentsMargins(metric::s8, metric::s8, metric::s8, metric::s8);
    outer->setSpacing(0);
    pages_ = new QStackedWidget(card());
    outer->addWidget(pages_);

    // The list.
    auto* listPage = new QWidget(pages_);
    auto* listLayout = new QVBoxLayout(listPage);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(metric::s8);
    search_ = new uikit::SearchField(listPage);
    search_->setObjectName(QStringLiteral("DatabaseSearch"));
    search_->setPlaceholderText(tr("Search databases"));
    search_->setAccessibleName(tr("Search databases"));
    search_->setMinimumWidth(0);
    search_->setMaximumWidth(QWIDGETSIZE_MAX);
    search_->installEventFilter(this);
    list_ = new QListWidget(listPage);
    list_->setObjectName(QStringLiteral("DatabaseList"));
    list_->setAccessibleName(tr("Databases"));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setItemDelegate(new DatabaseDelegate(list_));
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setFocusPolicy(Qt::NoFocus);  // typing stays in the search field
    list_->setUniformItemSizes(true);
    list_->setMouseTracking(true);
    list_->viewport()->setAttribute(Qt::WA_Hover);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->viewport()->setAutoFillBackground(false);
    list_->setStyleSheet(QStringLiteral("QListWidget { background: transparent; }"));
    newButton_ = new QPushButton(tr("New Database…"), listPage);
    newButton_->setObjectName(QStringLiteral("NewDatabase"));
    openHere_ = new QPushButton(tr("Open in Current Tab"), listPage);
    openHere_->setObjectName(QStringLiteral("OpenHere"));
    openHere_->setToolTip(tr("Switch this workspace to it"));
    open_ = new QPushButton(tr("Open"), listPage);
    open_->setObjectName(QStringLiteral("OpenDatabase"));
    open_->setToolTip(tr("Open it in a workspace of its own"));
    open_->setProperty("primary", true);
    auto* listButtons = new uikit::ButtonRow;
    listButtons->setSpacing(metric::buttonSpacing);
    listButtons->addWidget(newButton_);
    listButtons->addStretch();
    listButtons->addWidget(openHere_);
    listButtons->addWidget(open_);
    listLayout->addWidget(search_);
    listLayout->addWidget(list_);
    listLayout->addLayout(listButtons);
    pages_->addWidget(listPage);

    // New or Rename.
    auto* formPage = new QWidget(pages_);
    auto* formLayout = new QVBoxLayout(formPage);
    formLayout->setContentsMargins(metric::s8, metric::s4, metric::s8, 0);
    formLayout->setSpacing(metric::s8);
    formTitle_ = new QLabel(formPage);
    formTitle_->setFont(uikit::font(FontRole::Title));
    name_ = new QLineEdit(formPage);
    name_->setObjectName(QStringLiteral("DatabaseName"));
    name_->installEventFilter(this);
    template_ = new QComboBox(formPage);
    template_->setObjectName(QStringLiteral("DatabaseTemplate"));
    template_->addItems({QStringLiteral("template1"), QStringLiteral("template0")});
    template_->setToolTip(tr("template0 is the untouched original; template1 carries anything added to it"));
    encoding_ = new QComboBox(formPage);
    encoding_->setObjectName(QStringLiteral("DatabaseEncoding"));
    encoding_->addItem(tr("Server Default"), QString());
    for (const char* e : {"UTF8", "LATIN1", "WIN1252", "SQL_ASCII"}) encoding_->addItem(QString::fromLatin1(e), QString::fromLatin1(e));
    collation_ = new QLineEdit(formPage);
    collation_->setObjectName(QStringLiteral("DatabaseCollation"));
    collation_->setPlaceholderText(tr("Server default"));
    collation_->installEventFilter(this);
    auto* group = new uikit::FormGroup(formPage);
    group->addRow(tr("Name"), name_);
    templateRow_ = group->addRow(tr("Template"), template_);
    encodingRow_ = group->addRow(tr("Encoding"), encoding_);
    collationRow_ = group->addRow(tr("Collation"), collation_);
    error_ = new QLabel(formPage);
    error_->setObjectName(QStringLiteral("DatabaseError"));
    error_->setProperty("role", "danger");
    error_->setWordWrap(true);
    error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_->hide();
    back_ = new QPushButton(tr("Back"), formPage);
    auto* back = back_;
    submit_ = new QPushButton(formPage);
    submit_->setObjectName(QStringLiteral("DatabaseSubmit"));
    submit_->setProperty("primary", true);
    auto* formButtons = new uikit::ButtonRow;
    formButtons->setSpacing(metric::buttonSpacing);
    formButtons->addStretch();
    formButtons->addWidget(back);
    formButtons->addWidget(submit_);
    formLayout->addWidget(formTitle_);
    formLayout->addWidget(group);
    formLayout->addWidget(error_);
    formLayout->addLayout(formButtons);
    pages_->addWidget(formPage);

    connect(search_, &QLineEdit::textChanged, this, &DatabaseSheet::filter);
    connect(list_, &QListWidget::itemDoubleClicked, this, [this] { open(false); });
    connect(list_, &QListWidget::currentRowChanged, this, &DatabaseSheet::updateButtons);
    connect(list_, &QWidget::customContextMenuRequested, this, &DatabaseSheet::showMenu);
    connect(openHere_, &QPushButton::clicked, this, [this] { open(true); });
    connect(open_, &QPushButton::clicked, this, [this] { open(false); });
    connect(newButton_, &QPushButton::clicked, this, &DatabaseSheet::beginNew);
    connect(back, &QPushButton::clicked, this, &DatabaseSheet::showList);
    connect(submit_, &QPushButton::clicked, this, &DatabaseSheet::submit);
}

void DatabaseSheet::present(const QStringList& databases, const QString& current, bool canEdit) {
    current_ = current;
    canEdit_ = canEdit;
    search_->blockSignals(true);
    search_->clear();
    search_->blockSignals(false);
    setDatabases(databases, current);
    showPage(0);
    showPanel();
    search_->setFocus();
}

void DatabaseSheet::setDatabases(const QStringList& databases, const QString& select) {
    databases_ = databases;
    filter();
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->data(kNameRole).toString() == select) list_->setCurrentRow(i);
}

void DatabaseSheet::filter() {
    const QString text = search_->text().trimmed();
    const QString was = selected();
    list_->clear();
    for (const QString& name : std::as_const(databases_)) {
        const int at = text.isEmpty() ? -1 : int(name.indexOf(text, 0, Qt::CaseInsensitive));
        if (!text.isEmpty() && at < 0) continue;
        auto* item = new QListWidgetItem(name, list_);
        item->setData(kNameRole, name);
        item->setData(kCurrentRole, name == current_);
        item->setData(kMatchRole, at);
        item->setData(kMatchLengthRole, int(text.size()));
        item->setToolTip(name);
        if (name == current_) item->setData(Qt::AccessibleDescriptionRole, tr("Current"));
    }
    if (!list_->count()) {
        auto* none = new QListWidgetItem(tr("No matches"), list_);
        none->setFlags(Qt::NoItemFlags);
    } else {
        int row = 0;
        for (int i = 0; i < list_->count(); ++i)
            if (list_->item(i)->data(kNameRole).toString() == was) row = i;
        list_->setCurrentRow(row);
    }
    list_->setFixedHeight(qMin(int(list_->count()), kVisibleRows) * uikit::rowSidebar());
    updateButtons();
}

QString DatabaseSheet::selected() const {
    const QListWidgetItem* item = list_->currentItem();
    return item ? item->data(kNameRole).toString() : QString();
}

bool DatabaseSheet::showingForm() const { return pages_->currentIndex() == 1; }

// Only what applies shows: nothing opens the database this workspace is already on.
void DatabaseSheet::updateButtons() {
    const QString name = selected();
    const bool other = !name.isEmpty() && name != current_;
    newButton_->setVisible(canEdit_);
    open_->setVisible(other);
    openHere_->setVisible(other);
    if (isOpen()) place();
}

void DatabaseSheet::open(bool here) {
    const QString name = selected();
    if (name.isEmpty()) return;
    hidePanel();
    emit openRequested(name, here);
}

void DatabaseSheet::step(int delta) {
    if (!list_->count() || list_->item(0)->data(kNameRole).toString().isEmpty()) return;
    list_->setCurrentRow(qBound(0, list_->currentRow() + delta, list_->count() - 1));
}

void DatabaseSheet::showMenu(const QPoint& pos) {
    QListWidgetItem* item = list_->itemAt(pos);
    if (!item || item->data(kNameRole).toString().isEmpty()) return;
    list_->setCurrentItem(item);
    const QString name = item->data(kNameRole).toString();
    // The database a workspace is on can't be opened again, renamed or dropped from it.
    const bool other = name != current_;
    QMenu menu(this);
    if (other) {
        menu.addAction(tr("Open in New Tab"), this, [this] { this->open(false); });
        menu.addAction(tr("Open in Current Tab"), this, [this] { this->open(true); });
    }
    menu.addAction(tr("Copy Name"), this, [name] { QGuiApplication::clipboard()->setText(name); });
    if (canEdit_) {
        menu.addSeparator();
        menu.addAction(tr("New Database…"), this, &DatabaseSheet::beginNew);
        if (other) {
            menu.addAction(tr("Rename…"), this, [this, name] { beginRename(name); });
            menu.addAction(tr("Drop…"), this, [this, name] {
                hidePanel();
                emit dropRequested(name);
            });
        }
    }
    menu.exec(list_->viewport()->mapToGlobal(pos));
}

void DatabaseSheet::showPage(int page) {
    // Focus moves to the new page before the old one hides, so it never leaves the panel.
    QWidget* field = page == 0 ? static_cast<QWidget*>(search_) : name_;
    pages_->widget(page)->show();
    setFocusTarget(field);
    if (isAncestorOf(QApplication::focusWidget())) field->setFocus();
    pages_->setCurrentIndex(page);
    if (isOpen()) place();
}

int DatabaseSheet::cardHeight() const {
    const QMargins m = card()->layout()->contentsMargins();
    return m.top() + pages_->currentWidget()->sizeHint().height() + m.bottom();
}

void DatabaseSheet::beginNew() {
    renaming_.clear();
    formTitle_->setText(tr("New Database"));
    submit_->setText(tr("Create"));
    name_->clear();
    template_->setCurrentIndex(0);
    encoding_->setCurrentIndex(0);
    collation_->clear();
    for (QWidget* row : {templateRow_, encodingRow_, collationRow_}) row->show();
    error_->hide();
    setBusy(false);
    showPage(1);
    name_->setFocus();
}

void DatabaseSheet::beginRename(const QString& name) {
    renaming_ = name;
    formTitle_->setText(tr("Rename %1").arg(name));
    submit_->setText(tr("Rename"));
    name_->setText(name);
    name_->selectAll();
    for (QWidget* row : {templateRow_, encodingRow_, collationRow_}) row->hide();
    error_->hide();
    setBusy(false);
    showPage(1);
    if (!isOpen()) showPanel();
    name_->setFocus();
}

void DatabaseSheet::showList() {
    setBusy(false);
    error_->hide();
    showPage(0);
    search_->setFocus();
}

void DatabaseSheet::submit() {
    const QString name = name_->text().trimmed();
    if (name.isEmpty()) {
        showError(tr("A database needs a name."));
        return;
    }
    if (renaming_.isEmpty() && databases_.contains(name)) {
        showError(tr("There's already a database named %1.").arg(name));
        return;
    }
    error_->hide();
    setBusy(true);
    if (renaming_.isEmpty()) {
        emit createRequested(name, encoding_->currentData().toString(), template_->currentText(), collation_->text().trimmed());
    } else if (name != renaming_) {
        emit renameRequested(renaming_, name);
    } else {
        showList();
    }
}

void DatabaseSheet::showError(const QString& error) {
    setBusy(false);
    error_->setText(error.section(QLatin1Char('\n'), 0, 0));
    error_->setToolTip(error);
    error_->show();
    if (isOpen()) {
        place();
        if (showingForm()) name_->setFocus();
    }
}

void DatabaseSheet::setBusy(bool busy) {
    // Focus stays in the panel while the field is off, so it doesn't close.
    if (busy && name_->hasFocus()) back_->setFocus();
    submit_->setEnabled(!busy);
    name_->setEnabled(!busy);
}

bool DatabaseSheet::eventFilter(QObject* watched, QEvent* event) {
    const bool field = watched == search_ || watched == name_ || watched == collation_;
    // Esc and Ctrl+Enter are the panel's, before any window shortcut on them.
    if (field && event->type() == QEvent::ShortcutOverride) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            event->accept();
            return true;
        }
    }
    if (field && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            // Clears the search first, then closes; a form goes back to the list.
            if (watched == search_ && !search_->text().isEmpty()) search_->clear();
            else if (showingForm()) showList();
            else hidePanel();
            return true;
        }
        if (watched == search_) {
            switch (key->key()) {
            case Qt::Key_Down: step(1); return true;
            case Qt::Key_Up: step(-1); return true;
            case Qt::Key_PageDown: step(kVisibleRows); return true;
            case Qt::Key_PageUp: step(-kVisibleRows); return true;
            case Qt::Key_Return:
            case Qt::Key_Enter:
                // Ctrl+Enter switches this workspace; Enter opens beside it.
                open(key->modifiers() & Qt::ControlModifier);
                return true;
            default: break;
            }
        } else if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            submit();
            return true;
        }
    }
    return FloatingPanel::eventFilter(watched, event);
}

void DatabaseSheet::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        if (showingForm()) showList();
        else hidePanel();
        return;
    }
    FloatingPanel::keyPressEvent(event);
}
