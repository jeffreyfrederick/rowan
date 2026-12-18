#include "ServerTools.h"

namespace rowan::servertools {

QString processListSql(bool idle) {
    return QStringLiteral(
        "SELECT pid, datname, usename, application_name, client_addr::text AS client_addr, query_start, state, query "
        "FROM pg_stat_activity "
        "WHERE backend_type = 'client backend' AND pid <> pg_backend_pid()%1 "
        "ORDER BY query_start DESC NULLS LAST")
        .arg(idle ? QString() : QStringLiteral(" AND state IS DISTINCT FROM 'idle'"));
}

QStringList searchMatchTitles() { return {"Contains", "Not contains", "=", "Has prefix", "Has suffix"}; }

TableFilter searchFilter(const QString& value, SearchMatch match, bool matchCase) {
    FilterCondition c;
    c.target = FilterCondition::Target::AnyColumn;
    c.value = value;
    switch (match) {
    case SearchMatch::Contains: c.op = matchCase ? FilterOp::Contains : FilterOp::ContainsCi; break;
    case SearchMatch::NotContains: c.op = matchCase ? FilterOp::NotContains : FilterOp::NotContainsCi; break;
    case SearchMatch::Equal: c.op = FilterOp::Equal; break;
    case SearchMatch::HasPrefix: c.op = matchCase ? FilterOp::HasPrefix : FilterOp::HasPrefixCi; break;
    case SearchMatch::HasSuffix: c.op = matchCase ? FilterOp::HasSuffix : FilterOp::HasSuffixCi; break;
    }
    TableFilter filter;
    filter.conditions = {c};
    return filter;
}

QString stopProcessSql(int pid, bool terminate) {
    return QStringLiteral("SELECT %1(%2)")
        .arg(terminate ? QStringLiteral("pg_terminate_backend") : QStringLiteral("pg_cancel_backend"))
        .arg(pid);
}

}  // namespace rowan::servertools
