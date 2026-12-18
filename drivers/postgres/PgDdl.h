#pragma once

#include "SchemaChange.h"

// Staged structure edits as Postgres DDL. Pure, so it tests without a server.
namespace rowan::pgsql {

// In the order they're safe to run: drafts first (renames, drops, adds, keys,
// indexes, triggers, comments), then whole-object changes in the order staged.
QList<DdlStep> schemaStatements(const SchemaChanges& changes);

// One draft's statements; for tests and Copy Script As.
QList<DdlStep> tableStatements(const TableDraft& draft);
QList<DdlStep> objectStatements(const ObjectChange& change);

// A column's definition for CREATE TABLE or ADD COLUMN: "email" text NOT NULL DEFAULT ''.
QString columnDefinition(const ColumnInfo& column);

}  // namespace rowan::pgsql
