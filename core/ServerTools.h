#pragma once

#include <QString>
#include <QStringList>

#include "TableFilter.h"

// The SQL behind the Tools menu, for Postgres.
namespace rowan::servertools {

// The process list: every client session, newest first, the list's own
// connection left out; idle false keeps only the ones doing something. Columns: pid,
// datname, usename, application_name, client_addr, query_start, state, query.
QString processListSql(bool idle = true);
// Kill cancels the query and keeps the session (pg_cancel_backend); terminate ends
// the session too (pg_terminate_backend).
QString stopProcessSql(int pid, bool terminate);

// Search in Database: a value matched against every column of a table,
// as the filter bar's Any column does, so a hit opens filtered to the same rows.
enum class SearchMatch { Contains, NotContains, Equal, HasPrefix, HasSuffix };
QStringList searchMatchTitles();  // "Contains", "Not contains", "=", "Has prefix", "Has suffix"
// Without Match Case, Contains and the prefix and suffix modes ignore case; = is exact.
TableFilter searchFilter(const QString& value, SearchMatch match, bool matchCase);

}  // namespace rowan::servertools
