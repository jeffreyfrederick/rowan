#include "StructureView.h"

#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QSet>
#include <QWheelEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QComboBox>
#include <QPointer>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include "ColumnsModel.h"
#include "DraftModels.h"
#include "GridClipboard.h"
#include "GridDelegate.h"
#include "SqlEditor.h"
#include "TableGridModel.h"
#include "uikit/SearchField.h"
#include "uikit/Style.h"
#include "uikit/GridHeader.h"
#include "uikit/EdgeFade.h"
#include "uikit/EmptyState.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

using rowan::ColumnInfo;
using rowan::ConstraintInfo;
using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kCopiedMs = 1500;
constexpr int kMaxColumnWidth = 360;
constexpr int kDdlPadding = 2 * metric::s8;
constexpr int kKeyRole = Qt::UserRole + 1;
const QString kEmptyCell = QStringLiteral("—");

QLabel* sectionLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text.toUpper(), parent);
    label->setFont(uikit::font(FontRole::SectionLabel));
    label->setProperty("role", "secondary");
    return label;
}

QLabel* noneLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setProperty("role", "secondary");
    label->setContentsMargins(metric::s8, 0, 0, 0);
    label->hide();
    return label;
}

// The column list's cells: menus for the type and default, a checkbox for
// is_nullable, text for the rest. The foreign key opens its own sheet.
class StructureDelegate : public GridDelegate {
public:
    StructureDelegate(StructureView* view, QObject* parent) : GridDelegate(parent), view_(view) {}

    // A menu to pick from (or type into), by list and column; empty for plain text.
    QStringList choices(const QModelIndex& index, bool* editable) const {
        *editable = true;
        if (qobject_cast<const ColumnsModel*>(index.model())) {
            if (index.column() == ColumnsModel::Type) return view_->types();
            if (index.column() == ColumnsModel::Default) return ColumnsModel::commonDefaults();
        } else if (qobject_cast<const IndexesModel*>(index.model())) {
            if (index.column() == IndexesModel::Method) return IndexesModel::methods();
        } else if (qobject_cast<const TriggersModel*>(index.model())) {
            *editable = false;
            if (index.column() == TriggersModel::Timing) return TriggersModel::timings();
            if (index.column() == TriggersModel::Level) return TriggersModel::levels();
            *editable = true;
            if (index.column() == TriggersModel::Function) return view_->triggerFunctions();
            if (index.column() == TriggersModel::Events)
                return {"INSERT", "UPDATE", "DELETE", "INSERT, UPDATE", "INSERT, UPDATE, DELETE", "TRUNCATE"};
        }
        return {};
    }

    // Cells with a menu (or the foreign key's sheet) wear an arrow.
    bool hasMenu(const QModelIndex& index) const {
        // The foreign key opens its sheet rather than an editor, so it goes by the draft.
        if (const auto* columns = qobject_cast<const ColumnsModel*>(index.model()); columns && index.column() == ColumnsModel::ForeignKey)
            return columns->isEditable();
        if (!(index.flags() & Qt::ItemIsEditable)) return false;
        bool editable = true;
        return !choices(index, &editable).isEmpty();
    }
    static QRect menuArrow(const QStyleOptionViewItem& option) { return GridDelegate::arrowRect(option); }

protected:
    // The menu's chevron, on the cell under the pointer and the current one; the grid
    // keeps the text clear of it.
    QString trailingIcon(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (hasMenu(index)) {
            const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
            if ((option.state & QStyle::State_MouseOver) || (view && view->currentIndex() == index)) return QStringLiteral("chevron-down");
            return {};
        }
        return GridDelegate::trailingIcon(option, index);
    }

public:

    // Opens the cell's menu: its picker with the list down, or the foreign key's sheet.
    void openMenu(QAbstractItemView* view, const QModelIndex& index) const {
        if (!view || !hasMenu(index)) return;
        if (qobject_cast<const ColumnsModel*>(index.model()) && index.column() == ColumnsModel::ForeignKey) {
            emit view_->foreignKeyRequested(index.row());
            return;
        }
        dropDown_ = true;
        view->setCurrentIndex(index);
        view->edit(index);
        dropDown_ = false;
    }

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.data(TableGridModel::BooleanRole).toBool()) return nullptr;  // a checkbox
        bool editable = true;
        const QStringList items = choices(index, &editable);
        if (!items.isEmpty()) {
            auto* box = new QComboBox(parent);
            box->setObjectName(QStringLiteral("StructureChoice"));
            box->setEditable(editable);
            box->setInsertPolicy(QComboBox::NoInsert);
            box->addItems(items);
            box->setFont(uikit::font(FontRole::Data));
            if (dropDown_) QTimer::singleShot(0, box, &QComboBox::showPopup);  // from the arrow: the list, at once
            return box;
        }
        return GridDelegate::createEditor(parent, option, index);
    }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QComboBox*>(editor)) {
            box->setCurrentText(index.data(Qt::EditRole).toString());
            if (box->lineEdit()) box->lineEdit()->selectAll();
            return;
        }
        GridDelegate::setEditorData(editor, index);
    }
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QComboBox*>(editor)) {
            // Advanced… isn't a value: its menu comes up once the editor has closed.
            if (box->currentText() == ColumnsModel::advancedChoice() && qobject_cast<const ColumnsModel*>(model)) {
                QTimer::singleShot(0, view_, [view = QPointer<StructureView>(view_), row = index.row()] {
                    if (view) view->showAdvancedDefault(row);
                });
                return;
            }
            model->setData(index, box->currentText(), Qt::EditRole);
            return;
        }
        GridDelegate::setModelData(editor, model, index);
    }

protected:
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                     const QModelIndex& index) override {
        // A checkbox (is_nullable, is_unique, enabled): a click or Space flips it.
        if (index.data(TableGridModel::BooleanRole).toBool() && (model->flags(index) & Qt::ItemIsEditable)) {
            const bool click = event->type() == QEvent::MouseButtonRelease &&
                               static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton &&
                               checkboxRect(option).adjusted(-metric::s4, -metric::s4, metric::s4, metric::s4)
                                   .contains(static_cast<QMouseEvent*>(event)->position().toPoint());
            const bool space = event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Space;
            if (click || space) {
                model->setData(index, index.data(Qt::EditRole).toString() == u"t" ? QStringLiteral("f") : QStringLiteral("t"),
                               Qt::EditRole);
                return true;
            }
            if (event->type() == QEvent::MouseButtonDblClick) return true;
        }
        // The arrow opens the cell's menu.
        if (event->type() == QEvent::MouseButtonRelease && hasMenu(index) &&
            static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton &&
            menuArrow(option).adjusted(-metric::s4, -metric::s4, metric::s4, metric::s4)
                .contains(static_cast<QMouseEvent*>(event)->position().toPoint())) {
            auto* view = const_cast<QAbstractItemView*>(qobject_cast<const QAbstractItemView*>(option.widget));
            QTimer::singleShot(0, view_, [this, view = QPointer<QAbstractItemView>(view), at = QPersistentModelIndex(index)] {
                if (view && at.isValid()) openMenu(view, at);
            });
            return true;
        }
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }

private:
    StructureView* view_;
    mutable bool dropDown_ = false;
};

}  // namespace

QString StructureView::constraintKind(ConstraintInfo::Kind kind) {
    switch (kind) {
    case ConstraintInfo::Kind::PrimaryKey: return QObject::tr("Primary key");
    case ConstraintInfo::Kind::Unique: return QObject::tr("Unique");
    case ConstraintInfo::Kind::ForeignKey: return QObject::tr("Foreign key");
    case ConstraintInfo::Kind::Check: return QObject::tr("Check");
    case ConstraintInfo::Kind::Exclusion: return QObject::tr("Exclusion");
    }
    return {};
}

// Identity and generated columns say so; others show their default.
QString StructureView::defaultText(const ColumnInfo& c) {
    if (c.generated) return QObject::tr("generated: %1").arg(c.expression);
    if (c.identityAlways) return QObject::tr("identity, always");
    if (c.identity && c.defaultExpr.isEmpty()) return QObject::tr("identity");
    return c.defaultExpr;
}

StructureView::StructureView(QWidget* parent)
    : QWidget(parent),
      stack_(new QStackedWidget(this)),
      message_(new uikit::EmptyState(QStringLiteral("table-2"), tr("Choose a table to see its structure"), this)),
      scroll_(new QScrollArea(this)),
      copiedTimer_(new QTimer(this)) {
    connect(&uikit::Theme::instance(), &uikit::Theme::metricsChanged, this, [this] {
        for (auto* table : findChildren<QTableView*>()) fitHeight(table);
    });
    auto* page = new QWidget(scroll_);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::s16, metric::s12, metric::s16, metric::s24);
    layout->setSpacing(metric::s8);

    // Name and primary key, over the columns.
    auto* fields = new QHBoxLayout;
    fields->setSpacing(metric::s8);
    const auto label = [page](const QString& text) {
        auto* l = new QLabel(text, page);
        l->setProperty("role", "secondary");
        return l;
    };
    name_ = new QLineEdit(page);
    name_->setObjectName(QStringLiteral("TableName"));
    name_->setAccessibleName(tr("Table name"));
    key_ = new QLineEdit(page);
    key_->setObjectName(QStringLiteral("PrimaryKey"));
    key_->setAccessibleName(tr("Primary key"));
    key_->setReadOnly(true);
    key_->setPlaceholderText(tr("No primary key"));
    // The chevron sits in the field's right end, as on a pop-up button, not out beside it.
    keyMenu_ = new uikit::IconButton(QStringLiteral("chevron-down"), tr("Primary Key Columns (Ctrl+Alt+K)"), key_);
    keyMenu_->setObjectName(QStringLiteral("PrimaryKeyMenu"));
    keyMenu_->setCompact(metric::s24, metric::iconSmall);
    auto* inField = new QHBoxLayout(key_);
    inField->setContentsMargins(0, 0, metric::focusInset + metric::s4, 0);
    inField->addStretch();
    inField->addWidget(keyMenu_);
    key_->setTextMargins(0, 0, metric::s24 + metric::s4, 0);
    search_ = new uikit::SearchField(page);
    search_->setObjectName(QStringLiteral("ColumnFilter"));
    search_->setPlaceholderText(tr("Search columns"));
    fields->addWidget(label(tr("Name")));
    fields->addWidget(name_, 2);
    fields->addSpacing(metric::s8);
    fields->addWidget(label(tr("Primary")));
    fields->addWidget(key_, 2);
    fields->addSpacing(metric::s8);
    fields->addWidget(search_, 1);
    fieldsRow_ = new QWidget(page);
    fieldsRow_->setLayout(fields);
    fields->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(fieldsRow_);
    connect(name_, &QLineEdit::editingFinished, this, [this] {
        rowan::TableDraft draft = columnsModel_->draft();
        const QString wanted = name_->text().trimmed();
        if (!columnsModel_->isEditable() || wanted.isEmpty() || wanted == draft.after.name) {
            name_->setText(draft.after.name);
            name_->setCursorPosition(0);
            return;
        }
        draft.after.name = wanted;
        emit draftEdited(draft);
    });
    connect(keyMenu_, &uikit::IconButton::clicked, this, &StructureView::showKeyMenu);
    connect(search_, &QLineEdit::textChanged, this, &StructureView::filterColumns);

    comment_ = new QLabel(page);
    comment_->setProperty("role", "secondary");
    comment_->setWordWrap(true);
    comment_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(comment_);

    const auto section = [&](const QString& title, QTableView* table, QLabel* none) {
        auto* box = new QWidget(page);
        auto* boxLayout = new QVBoxLayout(box);
        boxLayout->setContentsMargins(0, metric::s8, 0, 0);
        boxLayout->setSpacing(metric::s4);
        boxLayout->addWidget(sectionLabel(title, box));
        boxLayout->addWidget(table);
        boxLayout->addWidget(none);
        // Each section is exactly as tall as it needs; spare height goes below the DDL,
        // never between a heading and its table.
        box->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        layout->addWidget(box);
        return box;
    };
    columns_ = makeTable({tr("Name"), tr("Type"), tr("Nullable"), tr("Default"), tr("Comment")});
    indexes_ = makeTable({tr("Name"), tr("Columns"), tr("Method"), tr("Unique"), tr("Condition")});
    constraints_ = makeTable({tr("Name"), tr("Type"), tr("Definition")});
    columns_->setObjectName(QStringLiteral("StructureColumns"));
    // The column list edits: it reads the draft, not a plain copy.
    columnsModel_ = new ColumnsModel(columns_);
    {
        QItemSelectionModel* old = columns_->selectionModel();
        columns_->setModel(columnsModel_);
        delete old;
        // The list's pick tells the inspector, as the other lists' do.
        connect(columns_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& current) {
            if (!current.isValid()) {
                if (active_ == columns_) {
                    active_ = nullptr;
                    emit selectionChanged();
                }
                return;
            }
            active_ = columns_;
            for (QTableView* other : {indexes_, constraints_})
                if (other) other->selectionModel()->clear();
            emit selectionChanged();
        });
        // More columns picked: the right sidebar's form covers them all.
        connect(columns_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
            if (active_ == columns_) emit selectionChanged();
        });
    }
    columns_->setItemDelegate(new StructureDelegate(this, columns_));
    // The current row's tint is per cell: moving it repaints the whole list, or the old row keeps part of it.
    GridDelegate::followCurrentRow(columns_);
    GridDelegate::followCurrentRow(constraints_);
    columns_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    columns_->setSelectionBehavior(QAbstractItemView::SelectItems);
    columns_->setFocusPolicy(Qt::StrongFocus);
    connect(columnsModel_, &ColumnsModel::draftEdited, this, &StructureView::draftEdited);
    connect(columns_, &QAbstractItemView::doubleClicked, this, [this](const QModelIndex& index) {
        if (index.column() == ColumnsModel::ForeignKey && columnsModel_->isEditable()) emit foreignKeyRequested(index.row());
    });
    columns_->viewport()->installEventFilter(this);
    columns_->installEventFilter(this);
    columns_->setMouseTracking(true);
    columns_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(columns_, &QWidget::customContextMenuRequested, this, &StructureView::showColumnsMenu);
    types_ = ColumnsModel::commonTypes();
    indexes_->setObjectName(QStringLiteral("StructureIndexes"));
    constraints_->setObjectName(QStringLiteral("StructureConstraints"));
    columns_->setAccessibleName(tr("Columns"));
    indexes_->setAccessibleName(tr("Indexes"));
    constraints_->setAccessibleName(tr("Constraints"));
    noColumns_ = noneLabel(tr("No columns"), page);
    noIndexes_ = noneLabel(tr("No indexes"), page);
    noConstraints_ = noneLabel(tr("No constraints"), page);
    columnSection_ = section(tr("Columns"), columns_, noColumns_);
    indexSection_ = section(tr("Indexes"), indexes_, noIndexes_);
    constraintSection_ = section(tr("Constraints"), constraints_, noConstraints_);
    triggers_ = makeTable({});
    // Index and Triggers: New and Delete on a right-click, a
    // double-click below the last one adds one.
    for (QTableView* list : {indexes_, triggers_}) {
        list->viewport()->installEventFilter(this);
        list->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(list, &QWidget::customContextMenuRequested, this, [this, list](const QPoint& pos) { showListMenu(list, pos); });
    }
    triggers_->setObjectName(QStringLiteral("StructureTriggers"));
    triggers_->setAccessibleName(tr("Triggers"));
    noTriggers_ = noneLabel(tr("No triggers"), page);
    triggerSection_ = section(tr("Triggers"), triggers_, noTriggers_);
    // The index and trigger lists edit too, over the same draft.
    indexesModel_ = new IndexesModel(indexes_);
    triggersModel_ = new TriggersModel(triggers_);
    for (auto [table, model] : {std::pair<QTableView*, QAbstractItemModel*>{indexes_, indexesModel_},
                                std::pair<QTableView*, QAbstractItemModel*>{triggers_, triggersModel_}}) {
        QItemSelectionModel* old = table->selectionModel();
        table->setModel(model);
        delete old;
        table->setItemDelegate(new StructureDelegate(this, table));
        GridDelegate::followCurrentRow(table);
        table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        table->setSelectionBehavior(QAbstractItemView::SelectItems);
        table->setFocusPolicy(Qt::StrongFocus);
        table->installEventFilter(this);
        table->setMouseTracking(true);  // the menu arrow shows on the cell under the pointer
        QTableView* list = table;
        connect(table->selectionModel(), &QItemSelectionModel::currentChanged, this, [this, list](const QModelIndex& current) {
            if (!current.isValid()) {
                if (active_ == list) {
                    active_ = nullptr;
                    emit selectionChanged();
                }
                return;
            }
            active_ = list;
            for (QTableView* other : {columns_, indexes_, constraints_, triggers_})
                if (other && other != list) other->selectionModel()->clear();
            emit selectionChanged();
        });
    }
    connect(indexesModel_, &IndexesModel::draftEdited, this, &StructureView::draftEdited);
    connect(triggersModel_, &TriggersModel::draftEdited, this, &StructureView::draftEdited);

    // DDL: a heading with the copy button beside it, then the text.
    auto* ddlHeader = new QHBoxLayout;
    ddlHeader->setContentsMargins(0, metric::s8, 0, 0);
    ddlHeader->setSpacing(metric::s4);
    ddlHeading_ = sectionLabel(tr("DDL"), page);
    ddlHeader->addWidget(ddlHeading_);
    ddlHeader->addStretch();
    copied_ = new QLabel(tr("Copied"), page);
    copied_->setProperty("role", "secondary");
    copied_->hide();
    copy_ = new uikit::IconButton(QStringLiteral("copy"), tr("Copy DDL (Ctrl+Shift+C)"), page);
    copy_->setObjectName(QStringLiteral("CopyDdl"));
    ddlHeader->addWidget(copied_);
    ddlHeader->addWidget(copy_);
    layout->addLayout(ddlHeader);

    ddl_ = new SqlEditor(page);
    ddl_->setObjectName(QStringLiteral("StructureDdl"));
    ddl_->setAccessibleName(tr("DDL"));
    ddl_->setReadOnly(true);
    ddl_->setPlaceholderText({});
    ddl_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ddl_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(ddl_);
    layout->addStretch(1);
    ddlWidgets_ = {copied_, copy_, ddl_, ddlHeading_};

    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setWidget(page);

    stack_->addWidget(message_);
    stack_->addWidget(scroll_);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(stack_);

    copiedTimer_->setSingleShot(true);
    copiedTimer_->setInterval(kCopiedMs);
    connect(copiedTimer_, &QTimer::timeout, copied_, &QWidget::hide);
    connect(copy_, &uikit::IconButton::clicked, this, &StructureView::copyDdl);
    // The key icons are tinted, so they follow the theme.
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, [this] {
        if (hasStructure()) setStructure(structure_);
    });
}

QTableView* StructureView::makeTable(const QStringList& headings) {
    auto* table = new QTableView(this);
    auto* model = new QStandardItemModel(0, int(headings.size()), table);
    model->setHorizontalHeaderLabels(headings);
    table->setModel(model);
    table->setFrameShape(QFrame::NoFrame);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setFocusPolicy(Qt::TabFocus);
    table->setIconSize({metric::iconSmall, metric::iconSmall});
    table->verticalHeader()->hide();
    table->setHorizontalHeader(new uikit::GridHeader(table));
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    uikit::styleGrid(table);
    GridDelegate::installRowTab(table);  // Tab along the row and out, never round to the next
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->horizontalHeader()->setFont(uikit::font(FontRole::Ui));
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setSectionsClickable(false);
    uikit::EdgeFade::install(table, Token::BgWindow, Qt::Horizontal);
    // Wheel scrolling belongs to the page, not to a table that never scrolls.
    table->viewport()->installEventFilter(this);
    connect(table->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this, table](const QModelIndex& current) {
        if (!current.isValid()) {
            if (active_ == table) {
                active_ = nullptr;
                emit selectionChanged();
            }
            return;
        }
        active_ = table;
        // Not with signals blocked: the lists repaint from these same signals.
        // Their "nothing current" comes back here and is ignored, as they aren't active.
        for (QTableView* other : {columns_, indexes_, constraints_})
            if (other && other != table) other->selectionModel()->clear();
        emit selectionChanged();
    });
    return table;
}

bool StructureView::eventFilter(QObject* watched, QEvent* event) {
    if ((watched == columns_ || watched == indexes_ || watched == triggers_) && watched &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && key->modifiers() == Qt::AltModifier) {
            event->accept();
            if (event->type() == QEvent::KeyPress) openCellMenu(static_cast<QTableView*>(watched));
            return true;
        }
        // Space: the right sidebar; a checkbox keeps Space for itself.
        const QModelIndex current = static_cast<QTableView*>(watched)->currentIndex();
        if (key->key() == Qt::Key_Space && key->modifiers() == Qt::NoModifier &&
            !current.data(TableGridModel::BooleanRole).toBool()) {
            event->accept();
            if (event->type() == QEvent::KeyPress) emit inspectRequested();
            return true;
        }
    }
    if ((watched == indexes_ || watched == triggers_) && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Delete || key == Qt::Key_Backspace) {
            if (watched == indexes_) removeSelectedIndexes();
            else removeSelectedTriggers();
            return true;
        }
    }
    if (watched == columns_ && event->type() == QEvent::KeyPress) {  // a cell being edited has the keys itself
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace) {
            removeSelectedColumns();
            return true;
        }
    }
    for (QTableView* list : {indexes_, triggers_})  // either may not exist yet while the view is built
        if (list && event->type() == QEvent::MouseButtonDblClick && watched == list->viewport() && columnsModel_->isEditable() &&
            !list->indexAt(static_cast<QMouseEvent*>(event)->position().toPoint()).isValid()) {
            if (list == indexes_) addIndex();
            else addTrigger();
            return true;
        }
    if (watched == columns_->viewport() && event->type() == QEvent::MouseButtonDblClick &&
        !columns_->indexAt(static_cast<QMouseEvent*>(event)->position().toPoint()).isValid()) {
        addColumn();  // below the last row
        return true;
    }
    if (event->type() == QEvent::Wheel) {
        auto* wheel = static_cast<QWheelEvent*>(event);
        if (qAbs(wheel->angleDelta().y()) > qAbs(wheel->angleDelta().x())) {
            QCoreApplication::sendEvent(scroll_->verticalScrollBar(), wheel);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void StructureView::fill(QTableView* table, QLabel* none, const QList<QStringList>& rows, const QSet<int>& keyRows,
                         bool iconSlot) {
    auto* model = static_cast<QStandardItemModel*>(table->model());
    model->removeRows(0, model->rowCount());
    const QIcon key = uikit::icons::icon(QStringLiteral("key-round"), uikit::color(Token::Warning), metric::iconSmall);
    // Every name gets the icon's room, so keyed and plain names line up.
    QPixmap blank(table->iconSize() * table->devicePixelRatioF());
    blank.setDevicePixelRatio(table->devicePixelRatioF());
    blank.fill(Qt::transparent);
    const QIcon blankIcon(blank);
    for (int r = 0; r < rows.size(); ++r) {
        QList<QStandardItem*> items;
        for (const QString& text : rows[r]) {
            // Empty reads as a faint dash, so it can't be mistaken for not loaded yet.
            auto* item = new QStandardItem(text.isEmpty() ? kEmptyCell : text);
            if (text.isEmpty()) item->setForeground(uikit::color(Token::TextTertiary));
            else item->setToolTip(text);
            items.append(item);
        }
        // Key columns lead with a key, in the column list and the index list alike.
        if (keyRows.contains(r)) {
            items[0]->setIcon(key);
            items[0]->setData(true, kKeyRole);
        } else if (iconSlot) {
            items[0]->setIcon(blankIcon);
        }
        model->appendRow(items);
    }
    QHeaderView* header = table->horizontalHeader();
    table->resizeColumnsToContents();
    for (int c = 0; c < header->count() - 1; ++c)
        header->resizeSection(c, qMin(header->sectionSize(c) + metric::s8, kMaxColumnWidth));
    table->setVisible(!rows.isEmpty());
    none->setVisible(rows.isEmpty());
    fitHeight(table);
}

void StructureView::fitHeight(QTableView* table) {
    int rows = 0;
    for (int r = 0; r < table->model()->rowCount(); ++r) rows += table->isRowHidden(r) ? 0 : 1;
    table->setFixedHeight(table->horizontalHeader()->sizeHint().height() + rows * uikit::rowGrid() +
                          2 * table->frameWidth());
}

void StructureView::fitDdl() {
    const QFontMetrics metrics(ddl_->font());
    const int lines = qMax(1, ddl_->document()->blockCount());
    ddl_->setFixedHeight(lines * metrics.lineSpacing() + kDdlPadding + ddl_->horizontalScrollBar()->sizeHint().height());
}

void StructureView::setStructure(const rowan::TableStructure& structure) {
    const bool sameTable = structure_.table == structure.table;
    const Selected kept = sameTable ? selected() : Selected::None;  // a theme repaint keeps the pick
    const int keptRow = sameTable ? selectedRow() : -1;
    active_ = nullptr;
    structure_ = structure;
    const bool isView = structure.kind == rowan::TableInfo::Kind::View;

    // Columns show the draft; until one is staged, the table as loaded.
    if (!sameTable) fitted_ = false;
    if (!sameTable || columnsModel_->draft().before != structure.table) setDraft(rowan::TableDraft::from(structure), false);



    QList<QStringList> constraintRows;
    for (const ConstraintInfo& constraint : structure.constraints)
        constraintRows.append({constraint.name, constraintKind(constraint.kind), constraint.definition});
    fill(constraints_, noConstraints_, constraintRows);

    viewHasNoKeys_ = isView;

    comment_->setText(structure.comment);
    ddl_->setPlainText(structure.ddl.trimmed());
    fitDdl();
    copied_->hide();
    stack_->setCurrentWidget(scroll_);
    showPage();
    QTableView* restore = kept == Selected::Column ? columns_ : kept == Selected::Index ? indexes_
                        : kept == Selected::Constraint ? constraints_ : nullptr;
    if (restore && keptRow < restore->model()->rowCount()) restore->setCurrentIndex(restore->model()->index(keptRow, 0));
    else emit selectionChanged();
}

StructureView::Selected StructureView::selected() const {
    if (!active_ || !active_->currentIndex().isValid()) return Selected::None;
    if (active_ == columns_) return Selected::Column;
    if (active_ == indexes_) return Selected::Index;
    return Selected::Constraint;
}

bool StructureView::select(Selected list, const QString& name) {
    QTableView* table = list == Selected::Column ? columns_ : list == Selected::Index ? indexes_
                      : list == Selected::Constraint ? constraints_ : nullptr;
    if (!table) return false;
    setPage(list == Selected::Index ? Page::Indexes : Page::Columns);
    for (int row = 0; row < table->model()->rowCount(); ++row) {
        const QModelIndex index = table->model()->index(row, 0);
        if (index.data().toString() != name) continue;
        table->setCurrentIndex(index);
        table->selectRow(row);
        // The page scrolls to it; the lists themselves never scroll.
        scroll_->ensureWidgetVisible(table, 0, metric::s24);
        return true;
    }
    return false;
}

int StructureView::selectedRow() const { return selected() == Selected::None ? -1 : active_->currentIndex().row(); }

void StructureView::setDraft(const rowan::TableDraft& draft, bool editable) {
    const QModelIndex current = columns_->currentIndex();
    const QModelIndex currentIndex = indexes_->currentIndex();
    const QModelIndex currentTrigger = triggers_->currentIndex();
    columnsModel_->setDraft(draft, editable);
    indexesModel_->setDraft(draft, structure_.indexes, editable);
    triggersModel_->setDraft(draft, editable);
    for (QTableView* list : {indexes_, triggers_}) {
        list->resizeColumnsToContents();
        QHeaderView* h = list->horizontalHeader();
        for (int c = 0; c < h->count() - 1; ++c)
            h->resizeSection(c, qBound(metric::s24 * 4, h->sectionSize(c) + metric::s16, kMaxColumnWidth));
        fitHeight(list);
    }
    noIndexes_->setVisible(indexesModel_->rowCount() == 0);
    indexes_->setVisible(indexesModel_->rowCount() > 0);
    noTriggers_->setVisible(triggersModel_->rowCount() == 0);
    triggers_->setVisible(triggersModel_->rowCount() > 0);
    if (currentIndex.isValid() && currentIndex.row() < indexesModel_->rowCount()) indexes_->setCurrentIndex(currentIndex);
    if (currentTrigger.isValid() && currentTrigger.row() < triggersModel_->rowCount()) triggers_->setCurrentIndex(currentTrigger);
    QHeaderView* header = columns_->horizontalHeader();
    if (!fitted_) {  // the first fill: each column as wide as its heading and values need
        fitted_ = true;
        const QFontMetrics headings(header->font());
        const QFontMetrics cells(uikit::font(FontRole::Data));
        for (int c = 0; c < header->count() - 1; ++c) {
            int width = headings.horizontalAdvance(columnsModel_->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString());
            for (int r = 0; r < columnsModel_->rowCount(); ++r)
                width = qMax(width, cells.horizontalAdvance(columnsModel_->index(r, c).data().toString()));
            if (c == ColumnsModel::Name) width += metric::iconSmall + metric::s4;  // the key's room
            header->resizeSection(c, qBound(metric::s24 * 4, width + 2 * metric::s12, kMaxColumnWidth));
        }
    }
    columns_->setVisible(true);
    noColumns_->setVisible(draft.columns.isEmpty());
    fitHeight(columns_);
    if (current.isValid() && current.row() < columnsModel_->rowCount()) columns_->setCurrentIndex(current);
    name_->setText(draft.after.name);
    name_->setCursorPosition(0);  // a long name reads from its start
    name_->setReadOnly(!editable);
    keyMenu_->setVisible(editable);
    showKey();
    filterColumns();
}

void StructureView::setPage(Page page) {
    page_ = page;
    showPage();
}

// What each page shows: the columns with the name and key; the indexes; the
// triggers; the DDL. A view has no indexes or triggers to show.
void StructureView::showPage() {
    const bool columns = page_ == Page::Columns;
    fieldsRow_->setVisible(columns);
    comment_->setVisible(columns && !comment_->text().isEmpty());
    columnSection_->setVisible(columns);
    constraintSection_->setVisible(columns && !viewHasNoKeys_);
    indexSection_->setVisible(page_ == Page::Indexes);
    triggerSection_->setVisible(page_ == Page::Triggers);
    for (QWidget* w : ddlWidgets_) w->setVisible(page_ == Page::Ddl);
    scroll_->verticalScrollBar()->setValue(0);
}

void StructureView::addIndex() {
    if (page_ != Page::Indexes) setPage(Page::Indexes);
    const int row = indexesModel_->addIndex();
    if (row < 0) return;
    QTimer::singleShot(0, indexes_, [this, row] {
        const QModelIndex at = indexesModel_->index(row, IndexesModel::Columns);
        indexes_->setCurrentIndex(at);
        indexes_->edit(at);
    });
}

void StructureView::addTrigger() {
    if (page_ != Page::Triggers) setPage(Page::Triggers);
    const int row = triggersModel_->addTrigger(functions_.value(0));
    if (row < 0) return;
    QTimer::singleShot(0, triggers_, [this, row] {
        const QModelIndex at = triggersModel_->index(row, TriggersModel::Function);
        triggers_->setCurrentIndex(at);
        triggers_->edit(at);
    });
}

void StructureView::removeSelectedIndexes() {
    QList<int> rows;
    for (const QModelIndex& index : indexes_->selectionModel()->selectedIndexes())
        if (!rows.contains(index.row())) rows.append(index.row());
    if (rows.isEmpty() && indexes_->currentIndex().isValid()) rows.append(indexes_->currentIndex().row());
    indexesModel_->removeIndexes(rows);
}

void StructureView::removeSelectedTriggers() {
    QList<int> rows;
    for (const QModelIndex& index : triggers_->selectionModel()->selectedIndexes())
        if (!rows.contains(index.row())) rows.append(index.row());
    if (rows.isEmpty() && triggers_->currentIndex().isValid()) rows.append(triggers_->currentIndex().row());
    triggersModel_->removeTriggers(rows);
}

void StructureView::setFunctions(const QStringList& triggerFunctions) { functions_ = triggerFunctions; }

void StructureView::showKey() { key_->setText(columnsModel_->draft().keyAfter.join(QStringLiteral(", "))); }

// The key's columns, in the order they're picked: a composite key is ordered.
void StructureView::showKeyMenu() {
    if (!columnsModel_->isEditable()) return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("PrimaryKeyChoices"));
    const rowan::TableDraft draft = columnsModel_->draft();
    for (const rowan::ColumnDraft& column : draft.columns) {
        if (column.dropped) continue;
        const QString name = column.after.name;
        QAction* action = menu.addAction(uikit::menuText(name), this, [this, name] {
            rowan::TableDraft next = columnsModel_->draft();
            if (next.keyAfter.contains(name)) next.keyAfter.removeAll(name);
            else next.keyAfter.append(name);
            // A key's columns can't be NULL.
            for (rowan::ColumnDraft& c : next.columns)
                if (next.keyAfter.contains(c.after.name)) c.after.notNull = true;
            emit draftEdited(next);
        });
        action->setCheckable(true);
        action->setChecked(draft.keyAfter.contains(name));
    }
    menu.exec(keyMenu_->mapToGlobal(QPoint(0, keyMenu_->height())));
}

void StructureView::addColumn() {
    const int row = columnsModel_->addColumn();
    if (row < 0) return;
    // The staged draft comes back through setDraft; then name it.
    QTimer::singleShot(0, columns_, [this, row] {
        const QModelIndex name = columnsModel_->index(row, ColumnsModel::Name);
        columns_->setCurrentIndex(name);
        columns_->edit(name);
    });
}

void StructureView::removeSelectedColumns() {
    if (!columnsModel_->isEditable()) return;
    QList<int> rows;
    for (const QModelIndex& index : columns_->selectionModel()->selectedIndexes())
        if (!rows.contains(index.row())) rows.append(index.row());
    if (rows.isEmpty() && columns_->currentIndex().isValid()) rows.append(columns_->currentIndex().row());
    // Deleting dropped ones brings them back, as in the grid.
    bool allDropped = !rows.isEmpty();
    for (int row : rows) allDropped = allDropped && columnsModel_->draft().columns.value(row).dropped;
    if (allDropped) columnsModel_->restoreColumns(rows);
    else columnsModel_->removeColumns(rows);
}

// Copy Rows As, Copy Selected Cells As (no INSERT: these are columns, not rows),
// and the column's own actions.
QList<int> StructureView::selectedColumnRows() const {
    QList<int> rows;
    for (const QModelIndex& index : columns_->selectionModel()->selectedIndexes())
        if (!rows.contains(index.row())) rows.append(index.row());
    if (rows.isEmpty() && columns_->currentIndex().isValid()) rows.append(columns_->currentIndex().row());
    std::sort(rows.begin(), rows.end());
    return rows;
}

void StructureView::openCellMenu(QTableView* table) {
    if (auto* delegate = dynamic_cast<StructureDelegate*>(table->itemDelegate())) delegate->openMenu(table, table->currentIndex());
}

void StructureView::showListMenu(QTableView* list, const QPoint& pos) {
    if (!columnsModel_->isEditable()) return;
    const bool indexes = list == indexes_;
    const QModelIndex at = list->indexAt(pos);
    if (at.isValid() && !list->selectionModel()->isRowSelected(at.row(), {})) list->selectRow(at.row());
    auto* menu = new QMenu(list);
    menu->setObjectName(indexes ? QStringLiteral("IndexMenu") : QStringLiteral("TriggerMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(indexes ? tr("New Index") : tr("New Trigger"), this, indexes ? &StructureView::addIndex : &StructureView::addTrigger);
    menu->addAction(tr("Delete"), this, indexes ? &StructureView::removeSelectedIndexes : &StructureView::removeSelectedTriggers)
        ->setEnabled(at.isValid());
    menu->popup(list->viewport()->mapToGlobal(pos));
}

void StructureView::showColumnsMenu(const QPoint& pos) {
    const QModelIndex index = columns_->indexAt(pos);
    if (index.isValid() && !columns_->selectionModel()->isSelected(index)) columns_->setCurrentIndex(index);
    QMenu menu(this);
    QMenu* rows = menu.addMenu(tr("Copy Rows As"));
    QMenu* cells = menu.addMenu(tr("Copy Selected Cells As"));
    for (const auto& [format, title] : gridclipboard::formats()) {
        if (format == gridclipboard::Format::Insert) continue;
        rows->addAction(title, this, [this, format] { QApplication::clipboard()->setText(gridclipboard::rowsText(columns_, format)); });
        cells->addAction(title, this, [this, format] { QApplication::clipboard()->setText(gridclipboard::cellsText(columns_, format)); });
    }
    if (columnsModel_->isEditable()) {
        menu.addSeparator();
        QAction* add = menu.addAction(tr("New Column"), this, &StructureView::addColumn);
        add->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));
        if (index.isValid()) {
            const bool dropped = columnsModel_->draft().columns.value(index.row()).dropped;
            QAction* remove = menu.addAction(dropped ? tr("Restore Column") : tr("Delete"), this,
                                             &StructureView::removeSelectedColumns);
            remove->setShortcut(QKeySequence::Delete);
            if (!dropped)
                menu.addAction(columnsModel_->foreignKeyFor(index.row()) >= 0 ? tr("Edit Foreign Key…") : tr("Add Foreign Key…"),
                               this, [this, row = index.row()] { emit foreignKeyRequested(row); });
        }
    }
    menu.exec(columns_->viewport()->mapToGlobal(pos));
}

// Advanced… for a default: an expression typed in full, or nextval() of a
// sequence, Postgres's own way to number a column.
void StructureView::showAdvancedDefault(int row) {
    auto* model = qobject_cast<ColumnsModel*>(columns_->model());
    if (!model || row < 0 || row >= model->rowCount()) return;
    const QModelIndex cell = model->index(row, ColumnsModel::Default);
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("AdvancedDefaultMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(tr("Expression…"), this, [this, row] { emit defaultExpressionRequested(row); });
    QMenu* sequences = menu->addMenu(tr("Sequence"));
    sequences->setObjectName(QStringLiteral("AdvancedDefaultSequences"));
    for (const QString& sequence : std::as_const(sequences_))
        sequences->addAction(uikit::menuText(sequence), this, [model, cell, sequence] {
            model->setData(cell, QStringLiteral("nextval('%1'::regclass)").arg(sequence), Qt::EditRole);
        });
    if (sequences_.isEmpty()) sequences->addAction(tr("No Sequences"))->setEnabled(false);
    const QRect at = columns_->visualRect(cell);
    menu->popup(columns_->viewport()->mapToGlobal(at.bottomLeft()));
}

void StructureView::setTypes(const QStringList& types) {
    types_ = ColumnsModel::commonTypes();
    for (const QString& type : types)
        if (!types_.contains(type)) types_.append(type);
}

void StructureView::focusSearch() {
    search_->setFocus();
    search_->selectAll();
}

void StructureView::filterColumns() {
    const QString text = search_->text().trimmed();
    for (int r = 0; r < columnsModel_->rowCount(); ++r)
        columns_->setRowHidden(r, !text.isEmpty() && !columnsModel_->draft().columns[r].after.name.contains(text, Qt::CaseInsensitive));
    fitHeight(columns_);
}

void StructureView::showMessage(const QString& icon, const QString& text) {
    structure_ = {};
    if (active_) {
        active_ = nullptr;
        emit selectionChanged();
    }
    message_->setIcon(icon);
    message_->setText(text);
    stack_->setCurrentWidget(message_);
}

void StructureView::copyDdl() {
    if (!hasStructure()) return;
    QGuiApplication::clipboard()->setText(structure_.ddl);
    copied_->show();
    copiedTimer_->start();
}
