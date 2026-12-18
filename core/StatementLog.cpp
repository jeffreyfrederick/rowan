#include "StatementLog.h"

namespace rowan {

StatementLog::StatementLog() { qRegisterMetaType<StatementLog::Entry>(); }

StatementLog& StatementLog::instance() {
    static StatementLog log;
    return log;
}

QString StatementLog::sourceFor(const QString& connection, const QString& database) {
    return connection + QLatin1Char('/') + database;
}

namespace {
thread_local bool t_quiet = false;
thread_local StatementLog::Kind t_kind = StatementLog::Kind::Meta;
}

StatementLog::Quiet::Quiet() : was_(t_quiet) { t_quiet = true; }
StatementLog::Quiet::~Quiet() { t_quiet = was_; }

StatementLog::As::As(Kind kind) : was_(t_kind) { t_kind = kind; }
StatementLog::As::~As() { t_kind = was_; }

StatementLog::Kind StatementLog::currentKind() { return t_kind; }

// Emitting from a worker queues the signal to receivers on the UI thread.
void StatementLog::record(const QString& source, const QString& sql) {
    if (t_quiet) return;
    emit logged({source, sql, QDateTime::currentDateTime(), t_kind});
}

}  // namespace rowan
