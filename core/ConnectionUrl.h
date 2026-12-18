#pragma once

#include <QString>

#include "Types.h"

// Connections as URLs, the way libpq and most clients write them:
//   postgresql://user:password@host:port/database?name=Prod&env=Production&sslmode=require
//   postgresql+ssh://ssh_user:ssh_password@ssh_host:22/user:password@host:5432/database
// Values are percent-encoded. A URL can also name a table to open, with an
// optional filter: schema, table (or view, item), and column/operation/value or condition.
namespace rowan::connectionurl {

struct Parsed {
    ConnectParams params;
    QString error;  // empty when it parsed
    QString schema;
    QString table;
    QString column;
    QString operation;
    QString value;
    QString condition;
    bool ok() const { return error.isEmpty(); }
};

Parsed parse(const QString& url);
// withPasswords false leaves the password and the SSH secret out.
QString format(const ConnectParams& params, bool withPasswords);

}  // namespace rowan::connectionurl
