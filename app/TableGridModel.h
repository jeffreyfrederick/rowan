#pragma once

#include <QAbstractTableModel>

#include <optional>
#include <QHash>
#include <QList>
#include <QTimer>

#include <utility>

#include "ChangeSet.h"
#include "Session.h"
#include "Types.h"

// Numbers align right, checkboxes center, everything else reads from the left.
inline Qt::Alignment cellAlignment(const rowan::ColumnInfo& column) {
    const Qt::Alignment horizontal = column.boolean ? Qt::AlignHCenter : column.numeric ? Qt::AlignRight : Qt::AlignLeft;
    return horizontal | Qt::AlignVCenter;
}

// Pages through a table without ever holding it. Rows arrive a page at a time and
// only a sliding window stays in memory; evicted pages reload by their saved key.
class TableGridModel : public QAbstractTableModel {
    Q_OBJECT
public:
    static constexpr int NullRole = Qt::UserRole + 1;
    static constexpr int BooleanRole = Qt::UserRole + 2;
    static constexpr int EditStateRole = Qt::UserRole + 3;
    static constexpr int DefaultRole = Qt::UserRole + 4;  // an inserted cell left unset
    static constexpr int FailedRole = Qt::UserRole + 5;   // the row that stopped the last commit
    static constexpr int PlaceholderRole = Qt::UserRole + 6;  // what an unset new cell will get; null for NULL
    static constexpr int RequiredRole = Qt::UserRole + 7;     // an unset new cell only the user can fill
    static constexpr int TimestampRole = Qt::UserRole + 8;    // the column holds timestamps
    int pageSize() const { return pageSize_; }
    // The grid can start partway in (Offset) and fetch other page sizes (Limit; 0
    // follows Rows per page). Row 0 is the row at the offset.
    void setWindow(qint64 offset, int limit);
    // Every sort column in order, the first as the header shows it. Empty: by key.
    void setSorts(const QList<rowan::SortKey>& sorts);
    QList<rowan::SortKey> sorts() const;
    QStringList wktColumns() const;
    // The request's order, with Settings' default when no one has sorted.
    void applyDefaultOrder(rowan::PageRequest* request) const;
    qint64 startOffset() const { return startOffset_; }
    int limit() const { return limit_; }
    static constexpr int NumericRole = Qt::UserRole + 9;      // the column holds numbers
    static constexpr int ForeignKeyRole = Qt::UserRole + 10;  // the column points at another table
    static constexpr int KeywordRole = Qt::UserRole + 11;     // a staged DEFAULT or now()
    static constexpr int RowEditedRole = Qt::UserRole + 12;   // some cell in the row has a staged edit

    enum EditState { Clean, EditedCell, DeletedRow, InsertedRow };

    static constexpr int kWindowPages = 12;
    static constexpr int kRestorePages = 50;  // how far back a reload will page to keep your place

    // Updated rows as the server saved them, by the key they were loaded with.
    struct Saved {
        QList<rowan::CellValue> key;
        rowan::Row row;
    };

    explicit TableGridModel(QObject* parent = nullptr);

    void setSession(rowan::Session* session);
    // The table's stored order (see TableDescription), for pages with nothing to sort by.
    void setRowOrder(const QStringList& columns) { rowOrder_ = columns; }
    void setTable(const rowan::TableRef& table, const QList<rowan::ColumnInfo>& columns,
                  const rowan::TableFilter& filter = {});
    void setFilter(const rowan::TableFilter& filter);
    void clear();
    // Lets go of in-flight work now, so the next job isn't queued behind it.
    void abandon();
    void refresh();  // reload from the server, keeping staged edits
    // The whole table as the grid shows it, sorted and filtered, for export.
    rowan::PageRequest exportRequest() const;
    const rowan::TableRef& table() const { return table_; }
    const rowan::TableFilter& filter() const { return filter_; }

    void setPending(rowan::PendingChanges* pending) { staged_ = pending; }
    bool isEditable() const { return !readOnly_ && !keyColumns_.isEmpty(); }
    // A read-only connection: nothing in it can be edited.
    void setReadOnly(bool readOnly) { readOnly_ = readOnly; }
    bool isReadOnly() const { return readOnly_; }
    const QList<rowan::ColumnInfo>& columns() const { return columns_; }
    // This table's foreign keys, from the schema cache; cells in them get an arrow.
    void setForeignKeys(const QList<rowan::CatalogForeignKey>& keys);
    std::optional<rowan::CatalogForeignKey> foreignKeyFor(int column) const;
    int columnIndex(const QString& name) const;
    void repaintMarkers();  // staged state changed without the rows moving
    bool isDeleted(int row) const;
    // Stages many cells as one undo step, the way a paste or a toggle should.
    // Text is read as typed: empty over NULL leaves it alone. Returns cells changed.
    int setValues(const QList<std::pair<QModelIndex, QString>>& values);
    // Set Value: exactly these, so EMPTY over NULL is an empty string; booleans still take
    // any usual spelling. Returns cells changed.
    int setExact(const QList<std::pair<QModelIndex, QString>>& values);
    // New rows with these values by column, newest on top in the order given;
    // generated and identity columns are left to the server. One undo step.
    void addRows(const QList<rowan::Row>& rows);
    int newRowCount() const { return insertRows(); }  // staged new rows, shown on top
    int headRowCount() const { return headRows(); }   // and committed ones, above the table's rows
    int loadedRowCount() const { return rowCount_; }  // the table's rows fetched so far
    // A fresh load (opening, sorting, filtering) still waiting for its first page.
    bool isLoading() const { return rowCount_ == 0 && pending_.contains(0); }
    void setNull(const QModelIndexList& indexes);
    bool canSetNull(const QModelIndexList& indexes) const;  // some cell would change
    void toggleBooleans(const QModelIndexList& indexes);
    bool isBoolean(const QModelIndex& index) const;
    void addRow();
    void deleteRows(QList<int> rows);
    void restoreRows(const QList<int>& rows);
    void undo();
    void redo();
    int failedRow() const;  // -1 when not in view
    void stagedChangedElsewhere();  // after a discard or commit

    // What a new row's unset cell will become: "generated", the default, or a
    // null string for NULL. required() columns read "required".
    QString placeholder(int column) const;
    // After a commit, with staged work already cleared. Saved rows replace their
    // old selves and new rows stay where they were added, as saved. Deletes, or
    // rows the server didn't return, need a reload; it keeps the view's place.
    void applyCommitted(int oldInserts, const QList<Saved>& updated, const QList<rowan::Row>& inserted,
                        bool reloadNeeded, int keepRow);

    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

    int loadedPageCount() const { return int(pages_.size()); }

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    bool canFetchMore(const QModelIndex& parent) const override;
    void fetchMore(const QModelIndex& parent) override;
    void sort(int column, Qt::SortOrder order) override;

signals:
    void pageLoaded(int elapsedMs);
    void failed(const QString& error);
    void changesChanged();
    void placeRestored(int row);  // a reload has paged back to where the view was

private:
    struct Page {
        QList<rowan::Row> rows;
        quint64 lastUsed = 0;
    };

    void reload();
    void requestPage(int page);
    void onPage(const rowan::PageResult& result);
    void flushWanted();
    void evict();
    QStringList orderColumns() const;
    bool keysetUsable() const;
    rowan::ChangeSet* changes() const;
    int insertRows() const;
    int headRows() const;  // staged inserts plus committed new rows, above the pages
    const rowan::Row* loadedRow(int row) const;
    const rowan::Row* rowAt(int row) const;  // any row below the staged inserts
    bool matchesKey(const rowan::Row& row, const QList<rowan::CellValue>& key) const;
    void repaintChanges(int oldInserts);
    bool differs(const QModelIndex& index, const QString& value, bool exact = false) const;
    void stage(const QModelIndex& index, const QString& value);
    QString normalized(const QModelIndex& index, const QString& text) const;

    rowan::Session* session_ = nullptr;
    rowan::PendingChanges* staged_ = nullptr;
    rowan::TableRef table_;
    QList<rowan::ColumnInfo> columns_;
    QList<rowan::CatalogForeignKey> foreignKeys_;
    QStringList keyColumns_;
    QStringList rowOrder_;
    QString sortColumn_;
    bool ascending_ = true;
    rowan::TableFilter filter_;

    mutable QHash<int, Page> pages_;
    mutable QList<int> wanted_;
    mutable quint64 useClock_ = 0;
    mutable QTimer wantedTimer_;
    QHash<int, rowan::Row> pageEndKeys_;  // survives eviction, for reloads
    QList<int> pending_;
    QList<rowan::Row> pinned_;  // committed new rows, shown where they were added until a reload
    int restoreTarget_ = -1;
    quint64 generation_ = 0;
    int appendedPages_ = 0;
    int rowCount_ = 0;
    qint64 startOffset_ = 0;
    QList<rowan::SortKey> thenBy_;
    int limit_ = 0;
    int pageSize_ = rowan::kPageSize;
    bool readOnly_ = false;  // taken from Settings at each reload
    bool atEnd_ = true;
};
