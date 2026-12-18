#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include "Types.h"

// Structure edits, staged like row edits and committed with them (rule 6). A table
// being edited is a draft: what was loaded, and what it's to become. The SQL is the
// difference, written by the driver.
namespace rowan {

struct ColumnDraft {
    ColumnInfo before;  // as loaded; an empty name means it's new
    ColumnInfo after;
    bool dropped = false;
    // What dropping it took along, so restoring it puts them back. Loaded keys and
    // indexes by name; new ones are only ever dropped by their columns.
    bool tookKey = false;
    QStringList tookForeignKeys;
    QStringList tookIndexes;
    bool isNew() const { return before.name.isEmpty(); }
    bool changed() const;
};

struct ForeignKeyDraft {
    ConstraintInfo before;  // an empty name means it's new
    ConstraintInfo after;   // name, columns, target, referencedColumns, onUpdate, onDelete
    bool dropped = false;
    bool isNew() const { return before.name.isEmpty(); }
    bool changed() const;
};

struct IndexDraft {
    IndexInfo before;  // an empty name means it's new
    QString name;
    QStringList columns;  // as written: "email", "lower(name)", "created_at DESC"
    QString method = QStringLiteral("btree");
    bool unique = false;
    QString predicate;  // a partial index's WHERE
    bool concurrently = false;
    bool dropped = false;
    bool autoName = false;  // a new one's name follows its columns until it's typed
    bool isNew() const { return before.name.isEmpty(); }
    bool changed() const;
};

struct TriggerDraft {
    TriggerInfo before;  // an empty name means it's new
    TriggerInfo after;
    bool dropped = false;
    bool isNew() const { return before.name.isEmpty(); }
    bool changed() const;
    bool onlyEnabling() const;  // just ENABLE or DISABLE, nothing else
};

// One table's edits, or a new table.
struct TableDraft {
    TableRef before;  // as loaded; an empty name means CREATE TABLE
    TableRef after;
    QString commentBefore;
    QString commentAfter;
    QList<ColumnDraft> columns;
    QStringList keyBefore;  // primary key columns
    QStringList keyAfter;
    QString keyName;        // the primary key constraint's name, when there is one
    QList<ForeignKeyDraft> foreignKeys;
    QList<IndexDraft> indexes;
    QList<TriggerDraft> triggers;

    bool isNew() const { return before.name.isEmpty(); }
    bool changed() const;
    int changeCount() const;  // one per thing touched, for "3 changes"

    // RENAME COLUMN carries the key, foreign keys and indexes along in Postgres, so
    // they're compared on the names the columns have now.
    QString renamedColumn(const QString& loaded) const;
    QStringList renamedColumns(const QStringList& loaded) const;
    bool keyChanged() const;
    bool foreignKeyChanged(const ForeignKeyDraft& key) const;
    bool indexChanged(const IndexDraft& index) const;        // anything but its name
    bool indexOnlyRenamed(const IndexDraft& index) const;    // ALTER INDEX ... RENAME is enough
    bool indexTouched(const IndexDraft& index) const { return indexChanged(index) || indexOnlyRenamed(index); }
    // An index's column as written, "name" or "name DESC", following a rename.
    static QString renameInIndexPart(const QString& part, const QString& from, const QString& to);
    static bool indexPartIs(const QString& part, const QString& column);  // the column itself, not an expression
    // Column names in an index expression or a partial index's WHERE, renamed all at
    // once (a swap stays a swap). Only names that stand for a column change: never a
    // string, a function's name, a type after ::, a field after a dot or an operator class.
    static QString renameColumnsInExpression(const QString& text, const QHash<QString, QString>& renames);

    // A draft of a table as it stands, ready to edit.
    static TableDraft from(const TableStructure& structure);
};

// Everything else: whole objects dropped, emptied, copied, made or refreshed.
struct ObjectChange {
    enum class Kind {
        DropTable, TruncateTable, CloneTable,
        CreateView, ReplaceView, DropView, RefreshMaterializedView,
        CreateSchema, RenameSchema, DropSchema,
        DropFunction, DropProcedure, DropSequence, DropType,
    };
    Kind kind = Kind::DropTable;
    TableRef target;      // the table, view or function; a schema's name is in target.schema
    TableRef newTarget;   // CloneTable's copy, RenameSchema's new name
    bool cascade = false;
    bool restartIdentity = false;  // TruncateTable
    bool withData = true;          // CloneTable
    bool materialized = false;     // the view ones
    QString definition;            // a view's SELECT; a function's or procedure's argument types
    // CloneTable: the source's columns, so serials get their own sequence and the
    // rows copy around generated and identity columns.
    QList<ColumnInfo> columns;
    bool operator==(const ObjectChange&) const = default;
};

// What the review shows and the driver turns into SQL.
struct SchemaChanges {
    QList<TableDraft> tables;   // only the ones with changes
    QList<ObjectChange> objects;
    bool isEmpty() const { return tables.isEmpty() && objects.isEmpty(); }
    int changeCount() const;
};

// One DDL statement and whether it can run inside the commit's transaction.
struct DdlStep {
    QString sql;
    QString title;  // what it does, for the preview: "Add column email"
    bool transactional = true;
};

// What a commit sends: the structure's statements first (a new table before its
// rows), then the rows'; and the ones that can't run in a transaction, after it.
struct CommitPlan {
    QList<ParamStatement> statements;  // in the transaction
    QList<DdlStep> after;
    int schemaCount = 0;               // how many of statements are DDL
    QStringList titles;                // the DDL's, for the preview
};
CommitPlan planCommit(const QList<DdlStep>& schema, const QList<ParamStatement>& rows);

// Row edits run after the structure's DDL, so they're written on the names it leaves:
// a renamed schema, table or column is followed. Edits the commit can't keep, on a
// column or table being dropped, are described in *conflict and left as they are.
QList<TableChanges> followSchema(const QList<TableChanges>& rows, const SchemaChanges& schema, QString* conflict = nullptr);

// A commit as History keeps it: each statement with its values, and under every
// update and delete what the row held before, so a change can be put back by hand.
QString commitHistoryText(const CommitPlan& plan, const QList<TableChanges>& changes);

}  // namespace rowan
