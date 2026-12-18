#pragma once

#include <QSet>
#include <QString>
#include <QStringList>

#include "Types.h"

// SQL text for Postgres. Pure functions, so they test without a server.
namespace rowan::pgsql {

struct Statement {
    QString sql;
    Row params;
};

QString quoteIdent(const QString& name);
QString escapeLike(const QString& text);
Statement pageStatement(const PageRequest& request);
// SELECT count(*) under the request's filter.
Statement countStatement(const PageRequest& request);
// The filter bar's conditions as one WHERE term, appending their values to params.
// Empty when nothing is active. columns are what Any column searches.
QString filterSql(const TableFilter& filter, const QStringList& columns, Row* params);
// The statement with its values written in, to show (never to run).
QString displaySql(const Statement& statement);
QList<ParamStatement> changeStatements(const QList<TableChanges>& changes);

// Quotes only when the server would: anything but a plain lower-case name, or a
// keyword that isn't unreserved (pg_get_keywords, catcode <> 'U').
QString quoteIdentIfNeeded(const QString& name, const QSet<QString>& keywords);

// What the DDL needs beyond the structure itself.
struct DdlParts {
    QString viewDefinition;  // pg_get_viewdef, for views
    QString partitionKey;    // pg_get_partkeydef, for partitioned tables
    QString foreignServer;
};
QString tableDdl(const TableStructure& structure, const DdlParts& parts, const QSet<QString>& keywords);

// libpq's error text with each message once: a dropped connection is reported both
// as the request went out and as the answer didn't come, in the same words. A
// message is a line and the indented lines under it.
QString withoutRepeats(const QString& libpqError);

}  // namespace rowan::pgsql
