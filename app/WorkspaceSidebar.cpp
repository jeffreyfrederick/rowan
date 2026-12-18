#include "WorkspaceSidebar.h"
#include "MenuChip.h"

#include <algorithm>

#include <functional>

#include <QAbstractButton>
#include <QActionGroup>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainter>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QResizeEvent>
#include <QTextLayout>
#include <QTimer>
#include <QVBoxLayout>

#include "Fuzzy.h"
#include "uikit/EdgeFade.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/SearchField.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Style.h"
#include "uikit/Sidebar.h"
#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;
namespace sidebar = uikit::sidebar;

namespace {

const QString kFuzzyKey = QStringLiteral("sidebar/fuzzy");
constexpr int kHistoryLines = 2;  // of a statement, before it trails off
constexpr int kFailedDot = 6;

// History: day headers as the other tabs draw theirs; each run its statement in
// the data face, up to two lines, its time in secondary text, a red dot if it failed.
class HistoryDelegate : public uikit::SidebarDelegate {
public:
    // Rows are as tall as their statement wraps, so a new width lays them out again.
    explicit HistoryDelegate(QAbstractItemView* view) : uikit::SidebarDelegate(view), view_(view) {
        view->viewport()->installEventFilter(this);
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.data(sidebar::SectionRole).toBool()) return uikit::SidebarDelegate::sizeHint(option, index);
        const QFontMetrics fm(uikit::font(uikit::FontRole::Data));
        const int width = view_->viewport()->width();
        // The pill and body insets paint() uses, s8 each side twice.
        const int lines = statementLines(index, width - 4 * metric::s8);
        return {width, lines * fm.lineSpacing() + 3 * metric::s4};
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Resize) {
            const auto* resize = static_cast<QResizeEvent*>(event);
            if (resize->size().width() != resize->oldSize().width())
                QTimer::singleShot(0, view_, [view = view_] { view->doItemsLayout(); });
        }
        return uikit::SidebarDelegate::eventFilter(watched, event);
    }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.data(sidebar::SectionRole).toBool()) {
            uikit::SidebarDelegate::paint(p, option, index);
            return;
        }
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const bool selected = option.state & QStyle::State_Selected;
        const QRect pill = option.rect.adjusted(metric::s8, metric::hairline, -metric::s8, -metric::hairline);
        if (selected || (option.state & QStyle::State_MouseOver)) {
            p->setPen(Qt::NoPen);
            p->setBrush(selected ? uikit::selectionFill(option.widget) : uikit::color(Token::HoverTint));
            p->drawRoundedRect(pill, metric::radiusControl, metric::radiusControl);
        }
        const QRect body = pill.adjusted(metric::s8, metric::s4, -metric::s8, -metric::s4);
        const QFont data = uikit::font(uikit::FontRole::Data);
        const QFontMetrics fm(data);

        // The time, and the dot for a failed run, at the right of the first line.
        const QFont status = statusFont();
        const QString time = index.data(sidebar::CountRole).toString();
        const QFontMetrics sm(status);
        const QRect firstLine(body.left(), body.top(), body.width(), fm.lineSpacing());
        int right = body.right();
        p->setFont(status);
        p->setPen(uikit::color(Token::TextSecondary));
        const int timeWidth = sm.horizontalAdvance(time);
        p->drawText(QRect(right - timeWidth + 1, firstLine.top(), timeWidth, firstLine.height()), Qt::AlignRight | Qt::AlignVCenter, time);
        right -= timeWidth + metric::s4;
        if (index.data(WorkspaceSidebar::HistoryFailedRole).toBool()) {
            p->setPen(Qt::NoPen);
            p->setBrush(uikit::color(Token::Danger));
            p->drawEllipse(QRectF(right - kFailedDot + 1, firstLine.center().y() - kFailedDot / 2.0 + 1, kFailedDot, kFailedDot));
            right -= kFailedDot + metric::s4;
        }

        // The statement: the first line beside the time, the second the full width, then an ellipsis.
        const QString sql = index.data(Qt::DisplayRole).toString();
        QTextLayout layout(sql, data);
        QTextOption wrap;
        wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(wrap);
        layout.beginLayout();
        QTextLine one = layout.createLine();
        one.setLineWidth(firstLineWidth(index, body.width()));
        QTextLine two = layout.createLine();
        if (two.isValid()) two.setLineWidth(body.width());
        layout.endLayout();
        p->setFont(data);
        p->setPen(uikit::color(selected ? Token::TextPrimary : Token::TextSecondary));
        const QString first = sql.mid(one.textStart(), one.textLength()).trimmed();
        p->drawText(QRect(body.left(), firstLine.top(), right - body.left(), firstLine.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    two.isValid() ? first : fm.elidedText(first, Qt::ElideRight, right - body.left()));
        if (two.isValid()) {
            const QRect secondLine(body.left(), firstLine.bottom() + 1, body.width(), fm.lineSpacing());
            p->drawText(secondLine, Qt::AlignLeft | Qt::AlignVCenter,
                        fm.elidedText(sql.mid(two.textStart()).trimmed(), Qt::ElideRight, secondLine.width()));
        }
        p->restore();
    }

private:
    static QFont statusFont() {
        QFont status = uikit::font(uikit::FontRole::Status);
        status.setFeature(QFont::Tag("tnum"), 1);
        return status;
    }

    // Room for the statement's first line: what's left beside the time and the failed dot.
    static int firstLineWidth(const QModelIndex& index, int bodyWidth) {
        int room = bodyWidth - 1 - QFontMetrics(statusFont()).horizontalAdvance(index.data(sidebar::CountRole).toString()) - metric::s4;
        if (index.data(WorkspaceSidebar::HistoryFailedRole).toBool()) room -= kFailedDot + metric::s4;
        return room - metric::s4;
    }

    // One line when the statement fits beside the time, else two.
    static int statementLines(const QModelIndex& index, int bodyWidth) {
        if (bodyWidth <= 0) return kHistoryLines;
        QTextLayout layout(index.data(Qt::DisplayRole).toString(), uikit::font(uikit::FontRole::Data));
        QTextOption wrap;
        wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(wrap);
        layout.beginLayout();
        layout.createLine().setLineWidth(firstLineWidth(index, bodyWidth));
        const bool more = layout.createLine().isValid();
        layout.endLayout();
        return more ? kHistoryLines : 1;
    }

    QAbstractItemView* view_;
};

// Keeps rows that match, folders holding a match, and section headers with a
// match under them before the next header.
class SidebarFilter : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void setPattern(const QString& pattern, bool fuzzy) {
        beginFilterChange();
        pattern_ = pattern.trimmed();
        fuzzy_ = fuzzy;
        endFilterChange();
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
        if (pattern_.isEmpty()) return true;
        const QAbstractItemModel* model = sourceModel();
        const QModelIndex index = model->index(row, 0, parent);
        if (index.data(sidebar::SectionRole).toBool()) {
            for (int r = row + 1; r < model->rowCount(parent); ++r) {
                const QModelIndex next = model->index(r, 0, parent);
                if (next.data(sidebar::SectionRole).toBool()) break;
                if (acceptsDeep(next)) return true;
            }
            return false;
        }
        for (QModelIndex up = parent; up.isValid(); up = up.parent())
            if (matches(up.data(Qt::DisplayRole).toString())) return true;  // a matching folder shows all it holds
        return acceptsDeep(index);
    }

private:
    bool matches(const QString& text) const {
        if (fuzzy_) return rowan::fuzzyMatch(pattern_, text).has_value();
        return text.contains(pattern_, Qt::CaseInsensitive);
    }

    bool acceptsDeep(const QModelIndex& index) const {
        if (matches(index.data(Qt::DisplayRole).toString())) return true;
        const QAbstractItemModel* model = sourceModel();
        for (int r = 0; r < model->rowCount(index); ++r)
            if (acceptsDeep(model->index(r, 0, index))) return true;
        return false;
    }

    QString pattern_;
    bool fuzzy_ = true;
};


}  // namespace

WorkspaceSidebar::WorkspaceSidebar(QWidget* parent)
    : QWidget(parent),
      tabs_(new uikit::SegmentedControl({tr("Items"), tr("Queries"), tr("History")}, this)),
      search_(new uikit::SearchField(this)),
      settings_(new uikit::IconButton(QStringLiteral("ellipsis"), tr("Search Settings"), this)),
      stack_(new QStackedWidget(this)),
      schemaButton_(new MenuChip(this)),
      add_(new uikit::IconButton(QStringLiteral("plus"), tr("New Item"), this)) {
    add_->setObjectName(QStringLiteral("SidebarAdd"));
    setObjectName(QStringLiteral("WorkspaceSidebar"));
    setAttribute(Qt::WA_TranslucentBackground);
    fuzzy_ = QSettings().value(kFuzzyKey, true).toBool();
    options_ = ItemsOptions::load();
    tabs_->setAccessibleName(tr("Sidebar"));
    search_->setObjectName(QStringLiteral("SidebarSearch"));
    search_->setMinimumWidth(0);  // fills the row beside its settings button
    search_->setMaximumWidth(QWIDGETSIZE_MAX);
    search_->setPlaceholderText(tr("Search items"));

    const QStringList names{QStringLiteral("SidebarItems"), QStringLiteral("SidebarQueries"),
                            QStringLiteral("SidebarHistory")};
    for (int i = 0; i < 3; ++i) {
        views_[i] = new uikit::SidebarTree(stack_);
        views_[i]->setObjectName(names[i]);
        stack_->addWidget(views_[i]);
        // Rows running under the bottom bar fade out instead of being sliced, as in Finder.
        uikit::EdgeFade::install(views_[i], uikit::Token::BgSidebar, Qt::Vertical);
    }
    for (int i = 0; i < 2; ++i) {
        filters_[i] = new SidebarFilter(this);
        views_[i]->setModel(filters_[i]);
    }
    views_[History]->setTextElideMode(Qt::ElideRight);
    views_[History]->setItemDelegate(new HistoryDelegate(views_[History]));

    schemaButton_->setObjectName(QStringLiteral("SchemaMenu"));
    schemaButton_->setAccessibleName(tr("Schema"));
    schemaButton_->hide();

    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(metric::s8, 0, metric::s8, 0);
    searchRow->setSpacing(metric::s4);
    searchRow->addWidget(search_, 1);
    searchRow->addWidget(settings_);

    auto* tabRow = new QHBoxLayout;
    tabRow->setContentsMargins(metric::s8, 0, metric::s8, 0);
    tabRow->addWidget(tabs_, 1);

    auto* foot = new QHBoxLayout;
    foot->setContentsMargins(metric::s8, metric::s4, metric::s8, 0);
    foot->addWidget(schemaButton_);
    foot->addStretch();
    foot->addWidget(add_);

    // The tabs and their lists, or a panel in their place (Search in Database).
    auto* lists = new QWidget(this);
    lists->setAttribute(Qt::WA_TranslucentBackground);
    outer_ = new QStackedWidget(this);
    outer_->addWidget(lists);
    auto* top = new QVBoxLayout(this);
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(outer_);
    auto* layout = new QVBoxLayout(lists);
    layout->setContentsMargins(0, metric::s4, 0, 0);
    layout->setSpacing(metric::s8);
    layout->addLayout(tabRow);
    layout->addLayout(searchRow);
    layout->addWidget(stack_, 1);
    layout->addLayout(foot);

    connect(tabs_, &uikit::SegmentedControl::currentChanged, this, [this](int index) {
        stack_->setCurrentIndex(index);
        search_->blockSignals(true);
        search_->setText(texts_[index]);
        search_->blockSignals(false);
        static const QStringList hints{tr("Search items"), tr("Search saved queries"), tr("Search history")};
        search_->setPlaceholderText(hints[index]);
        emit tabChanged(index);
    });
    connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) {
        texts_[tab()] = text;
        applySearch();
    });
    connect(settings_, &uikit::IconButton::clicked, this, &WorkspaceSidebar::showSettings);
    connect(schemaButton_, &QAbstractButton::clicked, this, &WorkspaceSidebar::showSchemaMenu);
    connect(add_, &uikit::IconButton::clicked, this, &WorkspaceSidebar::addRequested);
}

void WorkspaceSidebar::setModel(Tab tab, QAbstractItemModel* model) {
    if (tab == History) views_[History]->setModel(model);
    else filters_[tab]->setSourceModel(model);
}

uikit::SidebarTree* WorkspaceSidebar::view(Tab tab) const { return views_[tab]; }

QModelIndex WorkspaceSidebar::sourceIndex(Tab tab, const QModelIndex& index) const {
    return tab == History ? index : filters_[tab]->mapToSource(index);
}

QModelIndex WorkspaceSidebar::viewIndex(Tab tab, const QModelIndex& source) const {
    return tab == History ? source : filters_[tab]->mapFromSource(source);
}

WorkspaceSidebar::Tab WorkspaceSidebar::tab() const { return Tab(tabs_->currentIndex()); }

void WorkspaceSidebar::setTab(Tab tab) { tabs_->setCurrentIndex(tab); }

void WorkspaceSidebar::focusSearch() {
    search_->setFocus();
    search_->selectAll();
}

void WorkspaceSidebar::setFuzzy(bool fuzzy) {
    fuzzy_ = fuzzy;
    QSettings().setValue(kFuzzyKey, fuzzy);
    applySearch();
}

void WorkspaceSidebar::applySearch() {
    const Tab current = tab();
    if (current == History) {
        emit searchChanged(current, texts_[current]);
        return;
    }
    static_cast<SidebarFilter*>(filters_[current])->setPattern(texts_[current], fuzzy_);
    if (!texts_[current].trimmed().isEmpty()) expandAll(current);
    emit searchChanged(current, texts_[current]);
}

void WorkspaceSidebar::expandAll(Tab tab) { views_[tab]->expandAll(); }

ItemsOptions ItemsOptions::load() {
    QSettings s;
    ItemsOptions o;
    o.showRecent = s.value(QStringLiteral("sidebar/showRecent"), o.showRecent).toBool();
    o.showFunctions = s.value(QStringLiteral("sidebar/showFunctions"), o.showFunctions).toBool();
    o.showSequences = s.value(QStringLiteral("sidebar/showSequences"), o.showSequences).toBool();
    o.showTypes = s.value(QStringLiteral("sidebar/showTypes"), o.showTypes).toBool();
    o.columns = Columns(qBound(0, s.value(QStringLiteral("sidebar/columns"), 0).toInt(), 2));
    o.includeSystem = s.value(QStringLiteral("sidebar/includeSystem"), o.includeSystem).toBool();
    o.lazyLoad = s.value(QStringLiteral("sidebar/lazyLoad"), o.lazyLoad).toBool();
    return o;
}

void ItemsOptions::save() const {
    QSettings s;
    s.setValue(QStringLiteral("sidebar/showRecent"), showRecent);
    s.setValue(QStringLiteral("sidebar/showFunctions"), showFunctions);
    s.setValue(QStringLiteral("sidebar/showSequences"), showSequences);
    s.setValue(QStringLiteral("sidebar/showTypes"), showTypes);
    s.setValue(QStringLiteral("sidebar/columns"), int(columns));
    s.setValue(QStringLiteral("sidebar/includeSystem"), includeSystem);
    s.setValue(QStringLiteral("sidebar/lazyLoad"), lazyLoad);
}

void WorkspaceSidebar::setItemsOptions(const ItemsOptions& options) {
    options_ = options;
    options_.save();
    emit itemsOptionsChanged();
}

// Search matching, then what the Items tab lists.
void WorkspaceSidebar::showSettings() {
    QMenu menu(this);
    // Search in Database lives here too: a value in every table's data.
    menu.addAction(tr("Search in Database…"), this, &WorkspaceSidebar::searchInDatabaseRequested);
    menu.addSeparator();
    auto* group = new QActionGroup(&menu);
    QMenu* matching = menu.addMenu(tr("Matching Strategy"));
    QAction* fuzzy = matching->addAction(tr("Fuzzy (Default)"));
    QAction* contains = matching->addAction(tr("Contains"));
    for (QAction* action : {fuzzy, contains}) {
        action->setCheckable(true);
        group->addAction(action);
    }
    (fuzzy_ ? fuzzy : contains)->setChecked(true);
    connect(fuzzy, &QAction::triggered, this, [this] { setFuzzy(true); });
    connect(contains, &QAction::triggered, this, [this] { setFuzzy(false); });
    menu.addSeparator();
    // The rest is each tab's own: Queries' sort and autosave, Items' options.
    if (tab() == Queries && queriesSettings_) {
        queriesSettings_(&menu);
        menu.exec(settings_->mapToGlobal(QPoint(0, settings_->height())));
        return;
    }
    if (tab() != Items) {
        menu.exec(settings_->mapToGlobal(QPoint(0, settings_->height())));
        return;
    }
    const auto toggle = [this, &menu](const QString& title, bool on, std::function<void(ItemsOptions&, bool)> set) {
        QAction* action = menu.addAction(title);
        action->setCheckable(true);
        action->setChecked(on);
        connect(action, &QAction::toggled, this, [this, set](bool checked) {
            ItemsOptions next = options_;
            set(next, checked);
            setItemsOptions(next);
        });
    };
    toggle(tr("Show Recently Section"), options_.showRecent, [](ItemsOptions& o, bool on) { o.showRecent = on; });
    toggle(tr("Show Function Section"), options_.showFunctions, [](ItemsOptions& o, bool on) { o.showFunctions = on; });
    toggle(tr("Show Sequence Section"), options_.showSequences, [](ItemsOptions& o, bool on) { o.showSequences = on; });
    toggle(tr("Show User Defined Type Section"), options_.showTypes, [](ItemsOptions& o, bool on) { o.showTypes = on; });
    toggle(tr("Load System Schemas"), options_.includeSystem, [](ItemsOptions& o, bool on) { o.includeSystem = on; });
    toggle(tr("Lazy Load Items in Schema"), options_.lazyLoad, [](ItemsOptions& o, bool on) { o.lazyLoad = on; });
    QMenu* columns = menu.addMenu(tr("Show Columns"));
    auto* order = new QActionGroup(columns);
    const QList<std::pair<QString, ItemsOptions::Columns>> picks{{tr("Off"), ItemsOptions::Columns::Off},
                                                                  {tr("Alphabetical"), ItemsOptions::Columns::Alphabetical},
                                                                  {tr("In Table Order"), ItemsOptions::Columns::Ordinal}};
    for (const auto& [title, value] : picks) {
        QAction* action = columns->addAction(title);
        action->setCheckable(true);
        action->setChecked(options_.columns == value);
        order->addAction(action);
        connect(action, &QAction::triggered, this, [this, value] {
            ItemsOptions next = options_;
            next.columns = value;
            setItemsOptions(next);
        });
    }
    menu.exec(settings_->mapToGlobal(QPoint(0, settings_->height())));
}

void WorkspaceSidebar::setSchemas(const QStringList& schemas, const QString& current) {
    schemas_ = schemas;
    schema_ = current;
    schemaButton_->setText(current);
    schemaButton_->setToolTip(tr("Schema: %1").arg(current));
    schemaButton_->setVisible(!schemas.isEmpty());
    schemaButton_->updateGeometry();
}

void WorkspaceSidebar::showSchemaMenu() {
    QMenu menu(this);
    menu.setToolTipsVisible(true);  // a long name shortens in the menu; the tip has all of it
    // In order, so a schema is where you look for it.
    QStringList sorted = schemas_;
    std::sort(sorted.begin(), sorted.end(), [](const QString& a, const QString& b) { return QString::localeAwareCompare(a, b) < 0; });
    for (const QString& name : std::as_const(sorted)) {
        QAction* action = menu.addAction(uikit::menuText(name));
        action->setToolTip(name);
        action->setCheckable(true);
        action->setChecked(name == schema_);
        connect(action, &QAction::triggered, this, [this, name] {
            if (name == schema_) return;
            setSchemas(schemas_, name);
            emit schemaChosen(name);
        });
    }
    // The schema's own actions, staged like every other structure change.
    menu.addSeparator();
    menu.addAction(tr("New Schema…"), this, &WorkspaceSidebar::newSchemaRequested);
    if (!schema_.isEmpty()) {
        const QString current = schema_;
        menu.addAction(tr("Rename %1…").arg(uikit::menuText(current)), this, [this, current] { emit renameSchemaRequested(current); });
        menu.addAction(tr("Delete %1…").arg(uikit::menuText(current)), this, [this, current] { emit dropSchemaRequested(current); });
    }
    menu.exec(schemaButton_->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void WorkspaceSidebar::showPanel(QWidget* panel) {
    if (outer_->indexOf(panel) < 0) outer_->addWidget(panel);
    outer_->setCurrentWidget(panel);
}

void WorkspaceSidebar::hidePanel() { outer_->setCurrentIndex(0); }

bool WorkspaceSidebar::isShowingPanel() const { return outer_->currentIndex() != 0; }
