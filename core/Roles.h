#pragma once

#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

// User Management, for Postgres: roles, their attributes and memberships,
// and the privileges they hold on schemas, tables and columns.
namespace rowan::roles {

// A role as the server has it, or as it's being edited.
struct Role {
    QString name;
    bool canLogin = true;
    bool superuser = false;
    bool createDb = false;
    bool createRole = false;
    bool replication = false;
    bool bypassRls = false;
    bool inherit = true;
    int connectionLimit = -1;  // -1: no limit
    QString validUntil;        // as Postgres reads it, like 2027-01-01; empty: forever
    QStringList memberOf;      // roles it belongs to
    bool operator==(const Role&) const = default;
};

// pg_roles, the system's own (pg_*) left out. Columns, in order: rolname, rolcanlogin,
// rolsuper, rolcreatedb, rolcreaterole, rolreplication, rolbypassrls, rolinherit,
// rolconnlimit, rolvaliduntil, memberof (a comma-separated list).
QString listSql();
Role fromRow(const QStringList& row);

// What a privilege applies to: a schema, a table (or view), or one of a table's columns.
struct Object {
    enum class Kind { Schema, Table, Column };
    Kind kind = Kind::Table;
    QString schema;
    QString table;   // empty for a schema
    QString column;  // a column's
    bool operator==(const Object&) const = default;
    QString key() const;  // for maps
};
// What each kind can be granted, in Postgres's order.
QStringList privilegesFor(Object::Kind kind);
// Every privilege a role holds directly on the schemas, tables and columns of the
// current database, from their ACLs. $1 is the role. Columns: kind ('schema',
// 'table', 'column'), schema, table, column, privilege.
QString grantsSql();
using Grants = QMap<QString, QSet<QString>>;  // by Object::key()

// Postgres's SCRAM-SHA-256 verifier for a password, made here so the password itself
// is never sent, logged or kept: "SCRAM-SHA-256$4096:salt$StoredKey:ServerKey".
QString scramVerifier(const QString& password);
QString scramVerifier(const QString& password, const QByteArray& salt, int iterations);

// One role's staged work: new, changed, renamed or dropped, with a new password
// (as its verifier) and privilege changes.
struct Draft {
    std::optional<Role> before;  // as loaded; none for a new role
    Role after;
    bool drop = false;
    QString verifier;  // a new password's; empty keeps the old one
    QMap<QString, Object> objects;
    Grants grantedBefore;  // what it held on each object, as loaded
    Grants granted;        // what it should hold
};
// The statements that make the server match: create or alter, membership, grants,
// or drop. Empty when nothing changed.
QStringList statements(const Draft& draft);

}  // namespace rowan::roles
