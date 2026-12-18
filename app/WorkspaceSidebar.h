#pragma once

#include <functional>

class QMenu;

#include <QStringList>
#include <QWidget>

class QAbstractItemModel;
class QModelIndex;
class QAbstractButton;
class QSortFilterProxyModel;
class QStackedWidget;

namespace uikit {
class IconButton;
class SearchField;
class SegmentedControl;
class SidebarTree;
}

// The left sidebar: Items (the schema's tables and views), Queries (saved) and
// History (what ran), each with its own search. The schema menu sits at the bottom.
// What the Items tab shows, from its settings menu. Saved for every connection.
struct ItemsOptions {
    enum class Columns { Off, Alphabetical, Ordinal };
    bool showRecent = true;
    bool showFunctions = true;  // procedures too
    bool showSequences = true;
    bool showTypes = true;
    Columns columns = Columns::Off;
    bool includeSystem = false;
    bool lazyLoad = false;  // read a schema's items when it's shown, not all at once
    static ItemsOptions load();
    void save() const;
};

class WorkspaceSidebar : public QWidget {
    Q_OBJECT
public:
    enum Tab { Items, Queries, History };
    // A History row whose run failed: a red dot beside its time.
    static constexpr int HistoryFailedRole = Qt::UserRole + 31;

    explicit WorkspaceSidebar(QWidget* parent = nullptr);

    // Items and Queries filter here; History asks the store, so it only hears searchChanged.
    void setModel(Tab tab, QAbstractItemModel* model);
    uikit::SidebarTree* view(Tab tab) const;
    // From a view's index to the model the host gave.
    QModelIndex sourceIndex(Tab tab, const QModelIndex& index) const;
    QModelIndex viewIndex(Tab tab, const QModelIndex& source) const;

    Tab tab() const;
    void setTab(Tab tab);
    uikit::SegmentedControl* tabs() const { return tabs_; }
    uikit::SearchField* search() const { return search_; }
    QString searchText(Tab tab) const { return texts_.value(tab); }
    void focusSearch();
    // A panel over the tabs and their lists, until it's put away.
    void showPanel(QWidget* panel);
    void hidePanel();
    bool isShowingPanel() const;

    bool fuzzy() const { return fuzzy_; }
    void setFuzzy(bool fuzzy);

    void setSchemas(const QStringList& schemas, const QString& current);
    QString schema() const { return schema_; }
    QAbstractButton* schemaButton() const { return schemaButton_; }

    // Keeps a match's chevrons open after a search changes what shows.
    void expandAll(Tab tab);

signals:
    void tabChanged(int tab);
    void searchInDatabaseRequested();
    void searchChanged(int tab, const QString& text);
    void schemaChosen(const QString& schema);
    void addRequested();  // the + under the list
    void itemsOptionsChanged();
    void newSchemaRequested();
    void renameSchemaRequested(const QString& schema);
    void dropSchemaRequested(const QString& schema);

public:
    void showSchemaMenu();
    void showSettings();
    const ItemsOptions& itemsOptions() const { return options_; }
    void setItemsOptions(const ItemsOptions& options);
    uikit::IconButton* addButton() const { return add_; }
    // What the settings button adds on the Queries tab: sort and autosave.
    void setQueriesSettings(std::function<void(QMenu*)> fill) { queriesSettings_ = std::move(fill); }

private:
    void applySearch();
    ItemsOptions options_;

    uikit::SegmentedControl* tabs_;
    uikit::SearchField* search_;
    uikit::IconButton* settings_;
    QStackedWidget* stack_;
    uikit::SidebarTree* views_[3];
    QSortFilterProxyModel* filters_[2];
    QAbstractButton* schemaButton_;
    uikit::IconButton* add_;
    QStringList schemas_;
    QString schema_;
    QStringList texts_{QString(), QString(), QString()};
    bool fuzzy_ = true;
    std::function<void(QMenu*)> queriesSettings_;
    QStackedWidget* outer_ = nullptr;
};
