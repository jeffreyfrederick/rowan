#include "TableGridModel.h"

#include "GridDelegate.h"

#include <QRegularExpression>

#include <algorithm>
#include <functional>


namespace {

constexpr int kFlushMs = 16;     // one frame, so a fast drag coalesces
constexpr int kWantedLimit = 2;  // only the pages still on screen are worth fetching

}  // namespace

TableGridModel::TableGridModel(QObject* parent) : QAbstractTableModel(parent) {
    wantedTimer_.setSingleShot(true);
    wantedTimer_.setInterval(kFlushMs);
    connect(&wantedTimer_, &QTimer::timeout, this, &TableGridModel::flushWanted);
}

void TableGridModel::setWindow(qint64 offset, int limit) {
    offset = qMax<qint64>(0, offset);
    limit = qMax(0, limit);
    if (offset == startOffset_ && limit == limit_) return;
    startOffset_ = offset;
    limit_ = limit;
    pinned_.clear();
    restoreTarget_ = -1;
    reload();
}

void TableGridModel::setForeignKeys(const QList<rowan::CatalogForeignKey>& keys) {
    foreignKeys_ = keys;
    if (rowCount() > 0 && columnCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
}

std::optional<rowan::CatalogForeignKey> TableGridModel::foreignKeyFor(int column) const {
    if (column < 0 || column >= columns_.size()) return std::nullopt;
    for (const rowan::CatalogForeignKey& key : foreignKeys_)
        if (key.fromColumns.contains(columns_[column].name)) return key;
    return std::nullopt;
}

int TableGridModel::columnIndex(const QString& name) const {
    for (int c = 0; c < columns_.size(); ++c)
        if (columns_[c].name == name) return c;
    return -1;
}

void TableGridModel::setSession(rowan::Session* session) {
    session_ = session;
    connect(session, &rowan::Session::pageReady, this, &TableGridModel::onPage);
}

void TableGridModel::setTable(const rowan::TableRef& table, const QList<rowan::ColumnInfo>& columns,
                              const rowan::TableFilter& filter) {
    table_ = table;
    pinned_.clear();
    restoreTarget_ = -1;
    foreignKeys_.clear();
    startOffset_ = 0;
    limit_ = 0;
    thenBy_.clear();
    columns_ = columns;
    keyColumns_.clear();
    for (const rowan::ColumnInfo& column : columns)
        if (column.primaryKey) keyColumns_.append(column.name);
    sortColumn_.clear();
    ascending_ = true;
    filter_ = filter;
    if (staged_ && isEditable()) staged_->forTable(table, columns);
    reload();
}

void TableGridModel::setFilter(const rowan::TableFilter& filter) {
    if (filter == filter_) return;
    filter_ = filter;
    pinned_.clear();
    restoreTarget_ = -1;
    reload();
}

void TableGridModel::clear() {
    table_ = {};
    pinned_.clear();
    restoreTarget_ = -1;
    columns_.clear();
    keyColumns_.clear();
    rowOrder_.clear();
    reload();
}

void TableGridModel::refresh() {
    pinned_.clear();  // a fresh read puts them where they belong
    restoreTarget_ = -1;
    if (!columns_.isEmpty()) reload();
}

rowan::ChangeSet* TableGridModel::changes() const { return staged_ ? staged_->find(table_) : nullptr; }

int TableGridModel::insertRows() const {
    const rowan::ChangeSet* set = changes();
    return set ? set->insertCount() : 0;
}

int TableGridModel::headRows() const { return insertRows() + int(pinned_.size()); }

// Null while its page is out of the window, or past the end of a page that came
// back shorter when it was fetched again (rows deleted elsewhere meanwhile).
const rowan::Row* TableGridModel::loadedRow(int row) const {
    const auto it = pages_.find(row / pageSize_);
    if (it == pages_.end() || row % pageSize_ >= it->rows.size()) return nullptr;
    return &it->rows[row % pageSize_];
}

const rowan::Row* TableGridModel::rowAt(int row) const {
    const int inserts = insertRows();
    if (row < inserts) return nullptr;
    row -= inserts;
    if (row < pinned_.size()) return &pinned_[row];
    return loadedRow(row - int(pinned_.size()));
}

bool TableGridModel::isDeleted(int row) const {
    const int inserts = insertRows();
    if (row < inserts) return false;
    const rowan::Row* loaded = rowAt(row);
    const rowan::ChangeSet* set = changes();
    return loaded && set && set->rowState(*loaded) == rowan::ChangeSet::RowState::Deleted;
}

Qt::ItemFlags TableGridModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags out = QAbstractTableModel::flags(index);
    if (index.isValid() && isEditable() && columns_[index.column()].writable() && !isDeleted(index.row()))
        out |= Qt::ItemIsEditable;
    return out;
}

bool TableGridModel::isBoolean(const QModelIndex& index) const {
    return index.isValid() && index.column() < columns_.size() && columns_[index.column()].boolean;
}

// Booleans take any of the usual spellings and store Postgres's own.
QString TableGridModel::normalized(const QModelIndex& index, const QString& text) const {
    if (text.isNull() || !isBoolean(index)) return text;
    const QString word = text.trimmed().toLower();
    static const QStringList yes = {"t", "true", "y", "yes", "1", "on"};
    static const QStringList no = {"f", "false", "n", "no", "0", "off"};
    if (yes.contains(word)) return QStringLiteral("t");
    if (no.contains(word)) return QStringLiteral("f");
    return text;  // the server will say what's wrong with it
}

bool TableGridModel::differs(const QModelIndex& index, const QString& value, bool exact) const {
    const rowan::ChangeSet* set = changes();
    if (!set || !index.isValid() || isDeleted(index.row()) || !columns_[index.column()].writable()) return false;
    // Typed or pasted empty text can't mean NULL, so it leaves a NULL alone.
    const bool emptyText = !exact && value.isEmpty() && !value.isNull();
    const int inserts = set->insertCount();
    if (index.row() < inserts) {
        if (!set->insertHasCell(index.row(), index.column())) return !emptyText;  // DEFAULT stays DEFAULT
        const QString current = set->insertCell(index.row(), index.column());
        if (current.isNull() && emptyText) return false;
        return current.isNull() != value.isNull() || current != value;
    }
    const rowan::Row* loaded = rowAt(index.row());
    if (!loaded) return false;
    const QString current = set->cell(*loaded, index.column());
    if (current.isNull() && emptyText) return false;
    return current.isNull() != value.isNull() || current != value;
}

void TableGridModel::stage(const QModelIndex& index, const QString& value) {
    rowan::ChangeSet* set = changes();
    const int inserts = set->insertCount();
    if (index.row() < inserts) set->setInsertCell(index.row(), index.column(), value);
    else if (const rowan::Row* loaded = rowAt(index.row())) set->setCell(*loaded, index.column(), value);
}

int TableGridModel::setValues(const QList<std::pair<QModelIndex, QString>>& values) {
    QList<std::pair<QModelIndex, QString>> changed;
    for (const auto& [index, text] : values) {
        const QString value = normalized(index, text);
        if (differs(index, value)) changed.append({index, value});
    }
    if (changed.isEmpty()) return 0;
    staged_->snapshot();
    for (const auto& [index, value] : changed) stage(index, value);
    for (const auto& [index, value] : changed) emit dataChanged(index, index);
    emit changesChanged();
    return int(changed.size());
}

int TableGridModel::setExact(const QList<std::pair<QModelIndex, QString>>& values) {
    QList<std::pair<QModelIndex, QString>> changed;
    for (const auto& [index, text] : values) {
        const QString value = normalized(index, text);  // true or yes in a boolean is t
        if (differs(index, value, true)) changed.append({index, value});
    }
    if (changed.isEmpty()) return 0;
    staged_->snapshot();
    for (const auto& [index, value] : changed) stage(index, value);
    for (const auto& [index, value] : changed) emit dataChanged(index, index);
    emit changesChanged();
    return int(changed.size());
}

void TableGridModel::addRows(const QList<rowan::Row>& rows) {
    if (!changes() || rows.isEmpty()) return;
    const int before = insertRows();
    staged_->snapshot();
    // Each new row goes on top, so add the last first to keep their order.
    for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
        changes()->addInsert();
        for (int c = 0; c < columns_.size() && c < it->size(); ++c) {
            const rowan::ColumnInfo& column = columns_[c];
            if (column.identity || !column.writable()) continue;  // the server numbers and computes these
            changes()->setInsertCell(0, c, (*it)[c]);
        }
    }
    repaintChanges(before);
}

bool TableGridModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (role != Qt::EditRole) return false;
    return setValues({{index, value.toString()}}) > 0;
}

void TableGridModel::setNull(const QModelIndexList& indexes) {
    QList<std::pair<QModelIndex, QString>> values;
    for (const QModelIndex& index : indexes) values.append({index, QString()});
    setValues(values);
}

bool TableGridModel::canSetNull(const QModelIndexList& indexes) const {
    for (const QModelIndex& index : indexes)
        if (index.isValid() && !columns_[index.column()].notNull && differs(index, QString())) return true;
    return false;
}

// Like a checkbox column in a spreadsheet: all on unless they already are.
void TableGridModel::toggleBooleans(const QModelIndexList& indexes) {
    QModelIndexList targets;
    for (const QModelIndex& index : indexes)
        if (isBoolean(index) && (flags(index) & Qt::ItemIsEditable)) targets.append(index);
    if (targets.isEmpty()) return;
    bool allOn = true;
    for (const QModelIndex& index : targets)
        if (index.data(DefaultRole).toBool() || index.data(Qt::EditRole).toString() != u"t") allOn = false;
    const QString value = allOn ? QStringLiteral("f") : QStringLiteral("t");
    QList<std::pair<QModelIndex, QString>> values;
    for (const QModelIndex& index : targets) values.append({index, value});
    setValues(values);
}

int TableGridModel::failedRow() const {
    const rowan::ChangeSet* set = changes();
    if (!set || !set->hasFailure()) return -1;
    const int inserts = set->insertCount();
    for (int i = 0; i < inserts; ++i)
        if (set->isInsertFailed(i)) return i;
    for (int i = 0; i < pinned_.size(); ++i)
        if (set->isRowFailed(pinned_[i])) return inserts + i;
    const int head = headRows();
    for (auto it = pages_.cbegin(); it != pages_.cend(); ++it) {
        for (int i = 0; i < it->rows.size(); ++i)
            if (set->isRowFailed(it->rows[i])) return head + it.key() * pageSize_ + i;
    }
    return -1;
}

// Inserted rows sit above the data, so a change in their count moves every row.
void TableGridModel::repaintChanges(int oldInserts) {
    if (insertRows() != oldInserts) {
        beginResetModel();
        endResetModel();
    } else if (rowCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    }
    emit changesChanged();
}

void TableGridModel::addRow() {
    if (!changes()) return;
    const int before = insertRows();
    staged_->snapshot();
    changes()->addInsert();
    repaintChanges(before);
}

void TableGridModel::deleteRows(QList<int> rows) {
    if (!changes() || rows.isEmpty()) return;
    const int before = insertRows();
    staged_->snapshot();
    std::sort(rows.begin(), rows.end(), std::greater<int>());  // inserted rows shift as they go
    for (int row : rows) {
        if (row < before) {
            changes()->removeInsert(row);
        } else if (const rowan::Row* loaded = rowAt(row)) {
            changes()->deleteRow(*loaded);
        }
    }
    repaintChanges(before);
}

void TableGridModel::restoreRows(const QList<int>& rows) {
    if (!changes()) return;
    const int before = insertRows();
    staged_->snapshot();
    for (int row : rows)
        if (row >= before)
            if (const rowan::Row* loaded = rowAt(row)) changes()->restoreRow(*loaded);
    repaintChanges(before);
}

void TableGridModel::undo() {
    if (!staged_) return;
    const int before = insertRows();
    if (!staged_->undo()) return;
    if (isEditable()) staged_->forTable(table_, columns_);
    repaintChanges(before);
}

void TableGridModel::redo() {
    if (!staged_) return;
    const int before = insertRows();
    if (!staged_->redo()) return;
    if (isEditable()) staged_->forTable(table_, columns_);
    repaintChanges(before);
}

void TableGridModel::repaintMarkers() {
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
}

void TableGridModel::stagedChangedElsewhere() {
    if (staged_ && isEditable()) staged_->forTable(table_, columns_);
    beginResetModel();
    endResetModel();
    emit changesChanged();
}

QString TableGridModel::placeholder(int column) const {
    const rowan::ColumnInfo& info = columns_[column];
    if (info.identity || info.generated) return QStringLiteral("generated");
    if (info.required()) return QStringLiteral("required");
    const QString expr = info.defaultExpr;
    if (expr.isEmpty()) return {};  // NULL
    // 'pending'::text reads better as 'pending'.
    static const QRegularExpression castLiteral(QStringLiteral(R"(^('(?:[^']|'')*')::[\w\s".\[\]]+$)"));
    const QRegularExpressionMatch match = castLiteral.match(expr);
    return match.hasMatch() ? match.captured(1) : expr;
}

bool TableGridModel::matchesKey(const rowan::Row& row, const QList<rowan::CellValue>& key) const {
    for (const rowan::CellValue& part : key) {
        int c = 0;
        while (c < columns_.size() && columns_[c].name != part.column) ++c;
        if (c == columns_.size() || row[c].isNull() != part.value.isNull() || row[c] != part.value) return false;
    }
    return !key.isEmpty();
}

void TableGridModel::applyCommitted(int oldInserts, const QList<Saved>& updated, const QList<rowan::Row>& inserted,
                                    bool reloadNeeded, int keepRow) {
    if (staged_ && isEditable()) staged_->forTable(table_, columns_);
    for (const Saved& saved : updated) {
        if (saved.row.size() != columns_.size()) continue;
        for (rowan::Row& row : pinned_)
            if (matchesKey(row, saved.key)) row = saved.row;
        for (Page& page : pages_)
            for (rowan::Row& row : page.rows)
                if (matchesKey(row, saved.key)) row = saved.row;
    }
    // Newest on top, as they were while staged; earlier ones stay below.
    QList<rowan::Row> added;
    for (const rowan::Row& row : inserted)
        if (row.size() == columns_.size()) added.prepend(row);
    pinned_ = added + pinned_;

    if (reloadNeeded) {
        // The reload puts new rows in their sorted place; pinning them too would show them twice.
        pinned_.clear();
        restoreTarget_ = qMin(qMax(0, keepRow - oldInserts), kRestorePages * pageSize_);
        reload();
    } else if (int(added.size()) == oldInserts) {
        // Same rows in the same places, now saved: repaint, don't reset.
        if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    } else {
        beginResetModel();
        endResetModel();
    }
    emit changesChanged();
}

void TableGridModel::abandon() {
    if (session_) generation_ = session_->invalidatePages();
    pending_.clear();
    wanted_.clear();
}

void TableGridModel::reload() {
    beginResetModel();
    pageSize_ = limit_ > 0 ? limit_ : rowan::pageSize();  // fixed for this load, so page arithmetic holds
    pages_.clear();
    pageEndKeys_.clear();
    pending_.clear();
    wanted_.clear();
    appendedPages_ = 0;
    rowCount_ = 0;
    atEnd_ = columns_.isEmpty();
    if (session_) generation_ = session_->invalidatePages();
    endResetModel();
    if (!columns_.isEmpty()) requestPage(0);
}

QStringList TableGridModel::orderColumns() const {
    QStringList order;
    if (!sortColumn_.isEmpty()) order.append(sortColumn_);
    for (const rowan::SortKey& then : thenBy_)
        if (!order.contains(then.column)) order.append(then.column);
    for (const QString& key : keyColumns_)
        if (!order.contains(key)) order.append(key);
    return order;
}

// Keyset paging needs a unique order and comparable values, so NULLs rule it out.
bool TableGridModel::keysetUsable() const {
    // Mixed directions can't page by a row comparison.
    for (const rowan::SortKey& then : thenBy_)
        if (then.ascending != ascending_) return false;
    if (keyColumns_.isEmpty()) return false;
    for (const QString& name : orderColumns()) {
        bool notNull = false;
        for (const rowan::ColumnInfo& column : columns_)
            if (column.name == name) notNull = column.notNull || column.primaryKey;
        if (!notNull) return false;
    }
    return true;
}

void TableGridModel::requestPage(int page) {
    if (!session_ || pending_.contains(page) || pages_.contains(page)) return;
    pending_.append(page);

    rowan::PageRequest request;
    request.table = table_;
    for (const rowan::ColumnInfo& column : columns_) request.columns.append(column.name);
    request.keyColumns = keyColumns_;
    request.sortColumn = sortColumn_;
    request.ascending = ascending_;
    request.thenBy = thenBy_;
    request.wktColumns = wktColumns();
    request.rowOrder = rowOrder_;
    request.where = filter_;
    request.keysetSafe = keysetUsable();
    applyDefaultOrder(&request);
    request.page = page;
    // The first page past an offset goes by OFFSET; the rest by key from there.
    request.offset = startOffset_ + qint64(page) * pageSize_;
    request.limit = pageSize_;
    if (page > 0 && request.keysetSafe) request.after = pageEndKeys_.value(page - 1);
    session_->fetchPage(request);
}

rowan::PageRequest TableGridModel::exportRequest() const {
    rowan::PageRequest request;
    request.table = table_;
    for (const rowan::ColumnInfo& column : columns_) request.columns.append(column.name);
    request.keyColumns = keyColumns_;
    request.sortColumn = sortColumn_;
    request.ascending = ascending_;
    request.thenBy = thenBy_;
    request.wktColumns = wktColumns();
    request.rowOrder = rowOrder_;
    request.where = filter_;
    applyDefaultOrder(&request);
    request.limit = 0;  // every row
    return request;
}

void TableGridModel::onPage(const rowan::PageResult& result) {
    if (result.generation != generation_) return;
    pending_.removeAll(result.page);
    if (!result.error.isEmpty()) {
        emit failed(result.error);
        return;
    }

    if (!result.rows.isEmpty()) {
        QList<int> indexes;
        for (const QString& name : orderColumns()) {
            for (int c = 0; c < columns_.size(); ++c)
                if (columns_[c].name == name) indexes.append(c);
        }
        rowan::Row key;
        for (int c : indexes) key.append(result.rows.last()[c]);
        pageEndKeys_.insert(result.page, key);
    }

    Page page{result.rows, ++useClock_};
    if (result.page == appendedPages_) {
        const int added = int(result.rows.size());
        if (added > 0) {
            const int shift = headRows();
            beginInsertRows({}, rowCount_ + shift, rowCount_ + shift + added - 1);
            pages_.insert(result.page, std::move(page));
            rowCount_ += added;
            endInsertRows();
        }
        ++appendedPages_;
        atEnd_ = added < pageSize_;
        // Paging back to where the view was before a reload, one page at a time.
        if (restoreTarget_ >= 0) {
            if (!atEnd_ && rowCount_ + headRows() <= restoreTarget_) {
                requestPage(appendedPages_);
            } else {
                const int row = qMin(restoreTarget_, rowCount() - 1);
                restoreTarget_ = -1;
                emit placeRestored(row);
            }
        }
    } else {
        const int first = result.page * pageSize_ + headRows();
        const int last = first + int(result.rows.size()) - 1;
        pages_.insert(result.page, std::move(page));
        if (last >= first)
            emit dataChanged(index(first, 0), index(last, int(columns_.size()) - 1));
    }
    evict();
    emit pageLoaded(result.elapsedMs);
}

void TableGridModel::evict() {
    while (pages_.size() > kWindowPages) {
        auto oldest = pages_.begin();
        for (auto it = pages_.begin(); it != pages_.end(); ++it)
            if (it->lastUsed < oldest->lastUsed) oldest = it;
        pages_.erase(oldest);
    }
}

void TableGridModel::flushWanted() {
    const QList<int> wanted = wanted_.mid(qMax<qsizetype>(0, wanted_.size() - kWantedLimit));
    wanted_.clear();
    for (int page : wanted) requestPage(page);
}

int TableGridModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rowCount_ + headRows();
}

int TableGridModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : int(columns_.size());
}

QVariant TableGridModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const rowan::ColumnInfo& column = columns_[index.column()];
    if (role == Qt::TextAlignmentRole)
        return int(cellAlignment(column));
    if (role == BooleanRole) return column.boolean;
    if (role == TimestampRole) return column.timestamp;
    if (role == NumericRole) return column.numeric;
    if (role == ForeignKeyRole) return foreignKeyFor(index.column()).has_value();
    if (role != Qt::DisplayRole && role != Qt::EditRole && role != NullRole && role != EditStateRole &&
        role != DefaultRole && role != FailedRole && role != Qt::ToolTipRole && role != PlaceholderRole &&
        role != RequiredRole && role != KeywordRole && role != RowEditedRole)
        return {};

    const rowan::ChangeSet* set = changes();
    const int inserts = set ? set->insertCount() : 0;
    if (index.row() < inserts) {
        const bool assigned = set->insertHasCell(index.row(), index.column());
        const QString value = set->insertCell(index.row(), index.column());
        const bool failed = set->isInsertFailed(index.row());
        if (role == FailedRole) return failed;
        if (role == Qt::ToolTipRole) return failed ? QVariant(staged_->failureMessage()) : QVariant();
        if (role == EditStateRole) return InsertedRow;
        if (role == RowEditedRole) return false;
        if (role == DefaultRole) return !assigned;
        if (role == PlaceholderRole) return assigned ? QVariant() : QVariant(placeholder(index.column()));
        if (role == RequiredRole) return !assigned && column.required();
        if (role == NullRole) return assigned && value.isNull();
        if (role == KeywordRole) return rowan::sqlvalue::isKeyword(value);
        if (rowan::sqlvalue::isKeyword(value)) return rowan::sqlvalue::keyword(value);
        return value;
    }
    if (role == DefaultRole || role == RequiredRole) return false;
    if (role == PlaceholderRole) return {};

    const int row = index.row() - inserts;
    const rowan::Row* found = nullptr;
    if (row < pinned_.size()) {
        found = &pinned_[row];
    } else {
        const int pageRow = row - int(pinned_.size());
        const int pageIndex = pageRow / pageSize_;
        auto it = pages_.find(pageIndex);
        if (it == pages_.end()) {
            // Reached by scrolling back over an evicted page; refill once the view settles.
            if (!wanted_.contains(pageIndex)) wanted_.append(pageIndex);
            // Never restart a running timer: steady repaints would starve the refill.
            if (!wantedTimer_.isActive()) wantedTimer_.start();
            return {};
        }
        it->lastUsed = ++useClock_;
        if (pageRow % pageSize_ >= it->rows.size()) return {};  // a refetch came back shorter
        found = &it->rows[pageRow % pageSize_];
    }
    const rowan::Row& loaded = *found;
    if (role == FailedRole || role == Qt::ToolTipRole) {
        const bool failed = set && set->isRowFailed(loaded);
        if (role == FailedRole) return failed;
        return failed ? QVariant(staged_->failureMessage()) : QVariant();
    }
    if (role == RowEditedRole) return set && set->rowState(loaded) == rowan::ChangeSet::RowState::Edited;
    if (role == EditStateRole) {
        if (!set) return Clean;
        if (set->rowState(loaded) == rowan::ChangeSet::RowState::Deleted) return DeletedRow;
        return set->isCellEdited(loaded, index.column()) ? EditedCell : Clean;
    }
    const QString value = set ? set->cell(loaded, index.column()) : loaded[index.column()];
    if (role == NullRole) return value.isNull();
    if (role == KeywordRole) return rowan::sqlvalue::isKeyword(value);
    if (rowan::sqlvalue::isKeyword(value)) return rowan::sqlvalue::keyword(value);
    return value;
}

QVariant TableGridModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role == Qt::InitialSortOrderRole && orientation == Qt::Horizontal) return int(Qt::DescendingOrder);
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole && section < columns_.size())
        return columns_[section].name;
    if (orientation == Qt::Horizontal && role == Qt::TextAlignmentRole && section < columns_.size())
        return int(cellAlignment(columns_[section]));
    return {};
}

bool TableGridModel::canFetchMore(const QModelIndex& parent) const {
    return !parent.isValid() && !atEnd_ && !pending_.contains(appendedPages_);
}

void TableGridModel::fetchMore(const QModelIndex&) { requestPage(appendedPages_); }

void TableGridModel::setSorts(const QList<rowan::SortKey>& sorts) {
    if (sorts == this->sorts()) return;
    sortColumn_ = sorts.isEmpty() ? QString() : sorts.first().column;
    ascending_ = sorts.isEmpty() || sorts.first().ascending;
    thenBy_ = sorts.mid(1);
    startOffset_ = 0;  // an Offset counted rows in the old order; the new one starts at its top
    pinned_.clear();
    restoreTarget_ = -1;
    reload();
}

void TableGridModel::applyDefaultOrder(rowan::PageRequest* request) const {
    if (!request->sortColumn.isEmpty() || !request->thenBy.isEmpty()) return;  // someone sorted it
    switch (GridOptions::instance().defaultOrder()) {
    case GridOptions::DefaultOrder::KeyAscending: break;
    case GridOptions::DefaultOrder::KeyDescending: request->ascending = false; break;
    case GridOptions::DefaultOrder::None:
        request->keyColumns.clear();  // as stored: by ctid, pages by offset
        request->keysetSafe = false;
        request->after.clear();
        break;
    }
}

// PostGIS columns, when Settings reads them as WKT.
QStringList TableGridModel::wktColumns() const {
    QStringList out;
    if (!GridOptions::instance().geometryAsWkt()) return out;
    for (const rowan::ColumnInfo& column : columns_)
        if (column.typeName.startsWith(QLatin1String("geometry")) || column.typeName.startsWith(QLatin1String("geography")))
            out.append(column.name);
    return out;
}

QList<rowan::SortKey> TableGridModel::sorts() const {
    QList<rowan::SortKey> out;
    if (!sortColumn_.isEmpty()) out.append({sortColumn_, ascending_});
    out += thenBy_;
    return out;
}

void TableGridModel::sort(int column, Qt::SortOrder order) {
    const QString name = column >= 0 && column < columns_.size() ? columns_[column].name : QString();
    const bool ascending = order == Qt::AscendingOrder;
    if (name == sortColumn_ && ascending == ascending_ && thenBy_.isEmpty()) return;
    thenBy_.clear();  // a header click sorts by that column alone
    sortColumn_ = name;
    ascending_ = ascending;
    startOffset_ = 0;  // as setSorts
    pinned_.clear();
    restoreTarget_ = -1;
    reload();
}
