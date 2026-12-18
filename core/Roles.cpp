#include "Roles.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>

#include "Pbkdf2.h"
#include "SqlScript.h"

namespace rowan::roles {

namespace {

constexpr int kScramIterations = 4096;  // what Postgres itself uses
constexpr int kScramSaltBytes = 16;

QString ident(const QString& name) { return sqlscript::quoteIdent(name); }

bool truthy(const QString& value) { return value == u"t" || value == u"true"; }

QString objectSql(const Object& o) {
    switch (o.kind) {
    case Object::Kind::Schema: return QStringLiteral("SCHEMA ") + ident(o.schema);
    case Object::Kind::Table:
    case Object::Kind::Column: return QStringLiteral("TABLE ") + ident(o.schema) + u'.' + ident(o.table);
    }
    return {};
}

// "SELECT, INSERT" on a table; "SELECT (email)" on a column.
QString privilegeList(const Object& o, const QStringList& privileges) {
    QStringList parts;
    for (const QString& p : privileges)
        parts.append(o.kind == Object::Kind::Column ? p + QStringLiteral(" (") + ident(o.column) + u')' : p);
    return parts.join(QStringLiteral(", "));
}

QStringList attributeWords(const Role& r, const Role* was) {
    QStringList words;
    const auto flag = [&](bool now, bool before, const char* on, const char* off) {
        if (!was || now != before) words.append(QLatin1String(now ? on : off));
    };
    flag(r.canLogin, was ? was->canLogin : !r.canLogin, "LOGIN", "NOLOGIN");
    flag(r.superuser, was ? was->superuser : !r.superuser, "SUPERUSER", "NOSUPERUSER");
    flag(r.createDb, was ? was->createDb : !r.createDb, "CREATEDB", "NOCREATEDB");
    flag(r.createRole, was ? was->createRole : !r.createRole, "CREATEROLE", "NOCREATEROLE");
    flag(r.replication, was ? was->replication : !r.replication, "REPLICATION", "NOREPLICATION");
    flag(r.bypassRls, was ? was->bypassRls : !r.bypassRls, "BYPASSRLS", "NOBYPASSRLS");
    flag(r.inherit, was ? was->inherit : !r.inherit, "INHERIT", "NOINHERIT");
    if (!was || r.connectionLimit != was->connectionLimit)
        words.append(QStringLiteral("CONNECTION LIMIT %1").arg(r.connectionLimit < 0 ? -1 : r.connectionLimit));
    if (!was || r.validUntil != was->validUntil)
        words.append(QStringLiteral("VALID UNTIL ") +
                     sqlscript::quoteLiteral(r.validUntil.trimmed().isEmpty() ? QStringLiteral("infinity") : r.validUntil.trimmed()));
    return words;
}

}  // namespace

QString listSql() {
    return QStringLiteral(
        "SELECT r.rolname, r.rolcanlogin, r.rolsuper, r.rolcreatedb, r.rolcreaterole, r.rolreplication, r.rolbypassrls, "
        "r.rolinherit, r.rolconnlimit, CASE WHEN r.rolvaliduntil = 'infinity' THEN NULL ELSE r.rolvaliduntil::date::text END, "
        "(SELECT json_agg(g.rolname ORDER BY g.rolname) FROM pg_auth_members m JOIN pg_roles g ON g.oid = m.roleid "
        "WHERE m.member = r.oid) "
        "FROM pg_roles r WHERE r.rolname !~ '^pg_' ORDER BY r.rolname");
}

Role fromRow(const QStringList& row) {
    Role r;
    r.name = row.value(0);
    r.canLogin = truthy(row.value(1));
    r.superuser = truthy(row.value(2));
    r.createDb = truthy(row.value(3));
    r.createRole = truthy(row.value(4));
    r.replication = truthy(row.value(5));
    r.bypassRls = truthy(row.value(6));
    r.inherit = truthy(row.value(7));
    bool ok = false;
    const int limit = row.value(8).toInt(&ok);
    r.connectionLimit = ok ? limit : -1;
    r.validUntil = row.value(9);
    // A JSON array, since a role's name may hold a comma; a plain list from older callers.
    const QString groups = row.value(10).trimmed();
    if (groups.startsWith(u'[')) {
        for (const QJsonValue& v : QJsonDocument::fromJson(groups.toUtf8()).array()) r.memberOf.append(v.toString());
    } else {
        r.memberOf = groups.split(u',', Qt::SkipEmptyParts);
    }
    return r;
}

QString Object::key() const {
    return QString::number(int(kind)) + u'\x1f' + schema + u'\x1f' + table + u'\x1f' + column;
}

QStringList privilegesFor(Object::Kind kind) {
    switch (kind) {
    case Object::Kind::Schema: return {"USAGE", "CREATE"};
    case Object::Kind::Table: return {"SELECT", "INSERT", "UPDATE", "DELETE", "TRUNCATE", "REFERENCES", "TRIGGER"};
    case Object::Kind::Column: return {"SELECT", "INSERT", "UPDATE", "REFERENCES"};
    }
    return {};
}

QString grantsSql() {
    // A NULL ACL means the owner's defaults; aclexplode of acldefault reads them the same way.
    return QStringLiteral(
        "WITH who AS (SELECT oid FROM pg_roles WHERE rolname = $1) "
        "SELECT 'schema', n.nspname, NULL, NULL, a.privilege_type FROM pg_namespace n "
        "CROSS JOIN LATERAL aclexplode(coalesce(n.nspacl, acldefault('n', n.nspowner))) a "
        "WHERE a.grantee = (SELECT oid FROM who) AND n.nspname !~ '^pg_' AND n.nspname <> 'information_schema' "
        "UNION ALL "
        "SELECT 'table', n.nspname, c.relname, NULL, a.privilege_type FROM pg_class c "
        "JOIN pg_namespace n ON n.oid = c.relnamespace "
        "CROSS JOIN LATERAL aclexplode(coalesce(c.relacl, acldefault('r', c.relowner))) a "
        "WHERE a.grantee = (SELECT oid FROM who) AND c.relkind IN ('r', 'p', 'v', 'm', 'f') "
        "AND n.nspname !~ '^pg_' AND n.nspname <> 'information_schema' "
        "UNION ALL "
        "SELECT 'column', n.nspname, c.relname, t.attname, a.privilege_type FROM pg_attribute t "
        "JOIN pg_class c ON c.oid = t.attrelid JOIN pg_namespace n ON n.oid = c.relnamespace "
        "CROSS JOIN LATERAL aclexplode(t.attacl) a "
        "WHERE t.attacl IS NOT NULL AND a.grantee = (SELECT oid FROM who) AND t.attnum > 0 AND NOT t.attisdropped "
        "ORDER BY 1, 2, 3, 4, 5");
}

QString scramVerifier(const QString& password) {
    QByteArray salt(kScramSaltBytes, Qt::Uninitialized);
    QRandomGenerator::system()->generate(salt.begin(), salt.end());
    return scramVerifier(password, salt, kScramIterations);
}

// RFC 5802 and 7677 as Postgres stores them. The password is normalized the way
// SASLprep mostly does (NFKC), as Postgres does before hashing.
QString scramVerifier(const QString& password, const QByteArray& salt, int iterations) {
    const QByteArray salted = pbkdf2Sha256(password.normalized(QString::NormalizationForm_KC).toUtf8(), salt, iterations, 32);
    const QByteArray clientKey = QMessageAuthenticationCode::hash("Client Key", salted, QCryptographicHash::Sha256);
    const QByteArray storedKey = QCryptographicHash::hash(clientKey, QCryptographicHash::Sha256);
    const QByteArray serverKey = QMessageAuthenticationCode::hash("Server Key", salted, QCryptographicHash::Sha256);
    return QStringLiteral("SCRAM-SHA-256$%1:%2$%3:%4")
        .arg(iterations)
        .arg(QString::fromLatin1(salt.toBase64()), QString::fromLatin1(storedKey.toBase64()),
             QString::fromLatin1(serverKey.toBase64()));
}

QStringList statements(const Draft& d) {
    QStringList out;
    if (d.drop) {
        if (d.before) out.append(QStringLiteral("DROP ROLE ") + ident(d.before->name));
        return out;
    }
    const QString role = ident(d.after.name);
    if (!d.before) {
        QStringList words = attributeWords(d.after, nullptr);
        if (!d.verifier.isEmpty()) words.append(QStringLiteral("PASSWORD ") + sqlscript::quoteLiteral(d.verifier));
        out.append(QStringLiteral("CREATE ROLE %1 WITH %2").arg(role, words.join(u' ')));
    } else {
        if (d.after.name != d.before->name)
            out.append(QStringLiteral("ALTER ROLE %1 RENAME TO %2").arg(ident(d.before->name), role));
        QStringList words = attributeWords(d.after, &*d.before);
        if (!d.verifier.isEmpty()) words.append(QStringLiteral("PASSWORD ") + sqlscript::quoteLiteral(d.verifier));
        if (!words.isEmpty()) out.append(QStringLiteral("ALTER ROLE %1 WITH %2").arg(role, words.join(u' ')));
    }
    // Membership: what it joins, what it leaves.
    const QStringList was = d.before ? d.before->memberOf : QStringList();
    for (const QString& group : d.after.memberOf)
        if (!was.contains(group)) out.append(QStringLiteral("GRANT %1 TO %2").arg(ident(group), role));
    for (const QString& group : was)
        if (!d.after.memberOf.contains(group)) out.append(QStringLiteral("REVOKE %1 FROM %2").arg(ident(group), role));
    // Privileges, object by object, in the order they were touched.
    for (auto it = d.objects.cbegin(); it != d.objects.cend(); ++it) {
        const QSet<QString> before = d.grantedBefore.value(it.key());
        const QSet<QString> after = d.granted.value(it.key());
        QStringList grant, revoke;
        for (const QString& p : privilegesFor(it->kind)) {
            if (after.contains(p) && !before.contains(p)) grant.append(p);
            if (before.contains(p) && !after.contains(p)) revoke.append(p);
        }
        if (!grant.isEmpty())
            out.append(QStringLiteral("GRANT %1 ON %2 TO %3").arg(privilegeList(*it, grant), objectSql(*it), role));
        if (!revoke.isEmpty())
            out.append(QStringLiteral("REVOKE %1 ON %2 FROM %3").arg(privilegeList(*it, revoke), objectSql(*it), role));
    }
    return out;
}

}  // namespace rowan::roles
