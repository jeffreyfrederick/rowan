#include "DraftModels.h"

#include <QIcon>
#include <QPixmap>
#include <QRegularExpression>

#include "TableGridModel.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

namespace {

QStringList splitList(const QString& text) {
    QStringList out;
    int depth = 0;
    QString part;
    for (const QChar ch : text) {
        if (ch == u'(') ++depth;
        if (ch == u')') --depth;
        if (ch == u',' && depth == 0) {
            if (!part.trimmed().isEmpty()) out.append(part.trimmed());
            part.clear();
            continue;
        }
        part += ch;
    }
    if (!part.trimmed().isEmpty()) out.append(part.trimmed());
    return out;
}

QVariant faintDash(const QString& text, int role) {
    if (role == Qt::DisplayRole) return text.isEmpty() ? QStringLiteral("—") : text;
    if (role == TableGridModel::KeywordRole) return text.isEmpty();
    return text;
}

QIcon keyOrBlank(bool key) {
    if (key) return uikit::icons::icon(QStringLiteral("key-round"), uikit::color(uikit::Token::Warning), uikit::metric::iconSmall);
    QPixmap blank(uikit::metric::iconSmall, uikit::metric::iconSmall);
    blank.fill(Qt::transparent);
    return QIcon(blank);
}

}  // namespace

// ---- Indexes ----

IndexesModel::IndexesModel(QObject* parent) : QAbstractTableModel(parent) {}

void IndexesModel::setDraft(const rowan::TableDraft& draft, const QList<rowan::IndexInfo>& fixed, bool editable) {
    beginResetModel();
    draft_ = draft;
    fixed_.clear();
    for (const rowan::IndexInfo& index : fixed)
        if (index.primary || index.constraint) fixed_.append(index);
    editable_ = editable;
    endResetModel();
}

int IndexesModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(fixed_.size() + draft_.indexes.size()); }
int IndexesModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant IndexesModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case Name: return tr("index_name");
    case Columns: return tr("columns");
    case Method: return tr("method");
    case Unique: return tr("is_unique");
    case Condition: return tr("condition");
    case Concurrently: return tr("concurrently");
    default: return {};
    }
}

QVariant IndexesModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const int row = index.row();
    if (role == TableGridModel::NullRole || role == TableGridModel::ForeignKeyRole) return false;
    if (role == TableGridModel::BooleanRole) return index.column() == Unique || index.column() == Concurrently;
    if (role == Qt::TextAlignmentRole) return int(Qt::AlignLeft | Qt::AlignVCenter);
    // The constraint-made ones: as loaded, fixed, the key's wearing the key.
    if (row < fixed_.size()) {
        const rowan::IndexInfo& i = fixed_[row];
        if (role == Qt::DecorationRole && index.column() == Name) return keyOrBlank(i.primary);
        if (role == Qt::ToolTipRole) return tr("Made by a constraint; it changes with the constraint.");
        if (role == TableGridModel::EditStateRole) return TableGridModel::Clean;
        if (role != Qt::DisplayRole && role != Qt::EditRole && role != TableGridModel::KeywordRole) return {};
        switch (index.column()) {
        case Name: return i.name;
        case Columns: return faintDash(i.columns, role);
        case Method: return i.method;
        case Unique: return i.unique ? QStringLiteral("t") : QStringLiteral("f");
        case Condition: return faintDash(i.predicate, role);
        case Concurrently: return QStringLiteral("f");
        default: return {};
        }
    }
    const rowan::IndexDraft& d = draft_.indexes[row - fixed_.size()];
    if (role == Qt::DecorationRole && index.column() == Name) return keyOrBlank(false);
    if (role == TableGridModel::EditStateRole) {
        if (d.dropped) return TableGridModel::DeletedRow;
        if (d.isNew()) return TableGridModel::InsertedRow;
        bool edited = false;
        switch (index.column()) {
        case Name: edited = d.name != d.before.name; break;
        case Columns: edited = draft_.indexChanged(d) && d.columns.join(QStringLiteral(", ")) != d.before.columns; break;
        case Method: edited = d.method != d.before.method; break;
        case Unique: edited = d.unique != d.before.unique; break;
        case Condition: edited = draft_.indexChanged(d) && d.predicate != d.before.predicate; break;
        default: break;
        }
        return edited ? TableGridModel::EditedCell : TableGridModel::Clean;
    }
    if (role != Qt::DisplayRole && role != Qt::EditRole && role != TableGridModel::KeywordRole) return {};
    switch (index.column()) {
    case Name: return d.name;
    case Columns: return faintDash(d.columns.join(QStringLiteral(", ")), role);
    case Method: return d.method;
    case Unique: return d.unique ? QStringLiteral("t") : QStringLiteral("f");
    case Condition: return faintDash(d.predicate, role);
    case Concurrently: return d.concurrently ? QStringLiteral("t") : QStringLiteral("f");
    default: return {};
    }
}

Qt::ItemFlags IndexesModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags out = QAbstractTableModel::flags(index);
    if (!editable_ || !index.isValid() || index.row() < fixed_.size()) return out;
    if (draft_.indexes[index.row() - fixed_.size()].dropped) return out;
    return out | Qt::ItemIsEditable;
}

bool IndexesModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (role != Qt::EditRole || !(flags(index) & Qt::ItemIsEditable)) return false;
    rowan::IndexDraft& d = draft_.indexes[index.row() - fixed_.size()];
    const QString text = value.toString().trimmed();
    const bool flag = value.typeId() == QMetaType::Bool ? value.toBool() : text == u"t";
    switch (index.column()) {
    case Name:
        if (text.isEmpty() || text == d.name) return false;
        d.name = text;
        d.autoName = false;
        break;
    case Columns: {
        const QStringList columns = splitList(text);
        if (columns.isEmpty() || columns == d.columns) return false;
        d.columns = columns;
        if (d.isNew() && d.autoName) d.name = defaultName(columns, index.row() - int(fixed_.size()));
        break;
    }
    case Method:
        if (text.isEmpty() || text == d.method) return false;
        d.method = text;
        break;
    case Unique:
        if (flag == d.unique) return false;
        d.unique = flag;
        break;
    case Condition:
        if (text == d.predicate) return false;
        d.predicate = text;
        break;
    case Concurrently:
        if (flag == d.concurrently) return false;
        d.concurrently = flag;
        break;
    default: return false;
    }
    edited();
    return true;
}

int IndexesModel::addIndex() {
    if (!editable_) return -1;
    rowan::IndexDraft d;
    QString first;
    for (const rowan::ColumnDraft& c : draft_.columns)
        if (!c.dropped) {
            first = c.after.name;
            break;
        }
    d.columns = {first};
    d.name = defaultName(d.columns, -1);
    d.autoName = true;
    const int row = rowCount();
    beginInsertRows({}, row, row);
    draft_.indexes.append(d);
    endInsertRows();
    edited();
    return row;
}

QString IndexesModel::defaultName(const QStringList& columns, int skip) const {
    // As Postgres names them: a call by its function, other expressions "expr";
    // quotes and DESC drop off.
    static const QRegularExpression plain(QStringLiteral(R"re(^"?([^"(\s]+)"?$)re"));
    static const QRegularExpression call(QStringLiteral(R"re(^\s*(?:[A-Za-z_][A-Za-z0-9_$]*\.)?([A-Za-z_][A-Za-z0-9_$]*)\s*\()re"));
    QStringList parts;
    for (const QString& column : columns) {
        if (column.contains(QLatin1Char('('))) {
            const QRegularExpressionMatch m = call.match(column);
            parts.append(m.hasMatch() ? m.captured(1) : QStringLiteral("expr"));
            continue;
        }
        const QRegularExpressionMatch m = plain.match(column.section(QLatin1Char(' '), 0, 0));
        parts.append(m.hasMatch() ? m.captured(1) : QStringLiteral("expr"));
    }
    const QString base = QStringLiteral("%1_%2_idx").arg(draft_.after.name, parts.join(QLatin1Char('_')));
    const auto taken = [&](const QString& name) {
        for (int i = 0; i < draft_.indexes.size(); ++i)
            if (i != skip && draft_.indexes[i].name == name) return true;
        for (const rowan::IndexInfo& i : fixed_)
            if (i.name == name) return true;
        return false;
    };
    QString name = base;
    for (int n = 1; taken(name); ++n) name = base + QString::number(n);
    return name;
}

void IndexesModel::removeIndexes(QList<int> rows) {
    if (!editable_) return;
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows) {
        const int at = row - int(fixed_.size());
        if (at < 0 || at >= draft_.indexes.size()) continue;
        if (draft_.indexes[at].isNew()) {
            beginRemoveRows({}, row, row);
            draft_.indexes.removeAt(at);
            endRemoveRows();
        } else {
            draft_.indexes[at].dropped = !draft_.indexes[at].dropped;  // again brings it back
        }
    }
    edited();
}

void IndexesModel::edited() {
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
    emit draftEdited(draft_);
}

// ---- Triggers ----

TriggersModel::TriggersModel(QObject* parent) : QAbstractTableModel(parent) {}

void TriggersModel::setDraft(const rowan::TableDraft& draft, bool editable) {
    beginResetModel();
    draft_ = draft;
    editable_ = editable;
    endResetModel();
}

int TriggersModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(draft_.triggers.size()); }
int TriggersModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant TriggersModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case Name: return tr("trigger_name");
    case Timing: return tr("timing");
    case Events: return tr("events");
    case Level: return tr("level");
    case Function: return tr("function");
    case Condition: return tr("condition");
    case Enabled: return tr("enabled");
    default: return {};
    }
}

QVariant TriggersModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const rowan::TriggerDraft& d = draft_.triggers[index.row()];
    const rowan::TriggerInfo& t = d.after;
    if (role == TableGridModel::NullRole || role == TableGridModel::ForeignKeyRole) return false;
    if (role == TableGridModel::BooleanRole) return index.column() == Enabled;
    if (role == Qt::TextAlignmentRole) return int(Qt::AlignLeft | Qt::AlignVCenter);
    if (role == TableGridModel::EditStateRole) {
        if (d.dropped) return TableGridModel::DeletedRow;
        if (d.isNew()) return TableGridModel::InsertedRow;
        bool edited = false;
        switch (index.column()) {
        case Name: edited = t.name != d.before.name; break;
        case Timing: edited = t.timing != d.before.timing; break;
        case Events: edited = t.events != d.before.events; break;
        case Level: edited = t.forEachRow != d.before.forEachRow; break;
        case Function: edited = t.function != d.before.function; break;
        case Condition: edited = t.condition != d.before.condition; break;
        case Enabled: edited = t.enabled != d.before.enabled; break;
        default: break;
        }
        return edited ? TableGridModel::EditedCell : TableGridModel::Clean;
    }
    if (role != Qt::DisplayRole && role != Qt::EditRole && role != TableGridModel::KeywordRole) return {};
    switch (index.column()) {
    case Name: return t.name;
    case Timing: return t.timing;
    case Events: return t.events.join(QStringLiteral(", "));
    case Level: return t.forEachRow ? QStringLiteral("ROW") : QStringLiteral("STATEMENT");
    case Function: return t.function;
    case Condition: return faintDash(t.condition, role);
    case Enabled: return t.enabled ? QStringLiteral("t") : QStringLiteral("f");
    default: return {};
    }
}

Qt::ItemFlags TriggersModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags out = QAbstractTableModel::flags(index);
    if (!editable_ || !index.isValid() || draft_.triggers[index.row()].dropped) return out;
    return out | Qt::ItemIsEditable;
}

bool TriggersModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (role != Qt::EditRole || !(flags(index) & Qt::ItemIsEditable)) return false;
    rowan::TriggerInfo& t = draft_.triggers[index.row()].after;
    const QString text = value.toString().trimmed();
    switch (index.column()) {
    case Name:
        if (text.isEmpty() || text == t.name) return false;
        t.name = text;
        break;
    case Timing:
        if (!timings().contains(text.toUpper()) || text.toUpper() == t.timing) return false;
        t.timing = text.toUpper();
        break;
    case Events: {
        QStringList events;
        for (const QString& e : text.toUpper().split(QRegularExpression(QStringLiteral("[,\\s]+|\\bOR\\b")), Qt::SkipEmptyParts))
            if (QStringList({"INSERT", "UPDATE", "DELETE", "TRUNCATE"}).contains(e) && !events.contains(e)) events.append(e);
        if (events.isEmpty() || events == t.events) return false;
        t.events = events;
        break;
    }
    case Level: {
        const bool row = text.toUpper() != u"STATEMENT";
        if (row == t.forEachRow) return false;
        t.forEachRow = row;
        break;
    }
    case Function:
        if (text.isEmpty() || text == t.function) return false;
        t.function = text;
        break;
    case Condition:
        if (text == t.condition) return false;
        t.condition = text;
        break;
    case Enabled: {
        const bool on = value.typeId() == QMetaType::Bool ? value.toBool() : text == u"t";
        if (on == t.enabled) return false;
        t.enabled = on;
        break;
    }
    default: return false;
    }
    edited();
    return true;
}

int TriggersModel::addTrigger(const QString& function) {
    if (!editable_) return -1;
    rowan::TriggerDraft d;
    int n = 1;
    const auto taken = [this](const QString& name) {
        for (const rowan::TriggerDraft& t : draft_.triggers)
            if (t.after.name == name) return true;
        return false;
    };
    while (taken(QStringLiteral("%1_trigger_%2").arg(draft_.after.name).arg(n))) ++n;
    d.after.name = QStringLiteral("%1_trigger_%2").arg(draft_.after.name).arg(n);
    d.after.events = {"INSERT"};
    d.after.function = function;
    const int row = rowCount();
    beginInsertRows({}, row, row);
    draft_.triggers.append(d);
    endInsertRows();
    edited();
    return row;
}

void TriggersModel::removeTriggers(QList<int> rows) {
    if (!editable_) return;
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows) {
        if (row < 0 || row >= draft_.triggers.size()) continue;
        if (draft_.triggers[row].isNew()) {
            beginRemoveRows({}, row, row);
            draft_.triggers.removeAt(row);
            endRemoveRows();
        } else {
            draft_.triggers[row].dropped = !draft_.triggers[row].dropped;
        }
    }
    edited();
}

void TriggersModel::edited() {
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
    emit draftEdited(draft_);
}
