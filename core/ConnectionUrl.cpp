#include "ConnectionUrl.h"

#include <QCoreApplication>
#include <QUrl>
#include <QUrlQuery>

#include "Security.h"

namespace rowan::connectionurl {
namespace {

constexpr int kDefaultPort = 5432;
constexpr int kDefaultSshPort = 22;

QString tr(const char* text) { return QCoreApplication::translate("ConnectionUrl", text); }

QString decode(const QString& part) { return QUrl::fromPercentEncoding(part.toUtf8()); }

QString encode(const QString& part) { return QString::fromLatin1(QUrl::toPercentEncoding(part)); }

// user:password@host:port, any part optional but the host.
struct Authority {
    QString user;
    QString password;
    bool hasPassword = false;
    QString host;
    int port = -1;
    bool badPort = false;  // there, but not 1 to 65535
};

constexpr int kMaxPort = 65535;

// "" is no port (the default); anything else must be a whole number in range.
int parsePort(const QString& text, bool* bad) {
    if (text.isEmpty()) return -1;
    bool ok = false;
    const int port = text.toInt(&ok);
    if (!ok || port < 1 || port > kMaxPort) {
        *bad = true;
        return -1;
    }
    return port;
}

Authority splitAuthority(const QString& text) {
    Authority out;
    QString hostPart = text;
    const int at = int(text.lastIndexOf(QLatin1Char('@')));
    if (at >= 0) {
        const QString credentials = text.left(at);
        hostPart = text.mid(at + 1);
        const int colon = int(credentials.indexOf(QLatin1Char(':')));
        out.user = decode(colon < 0 ? credentials : credentials.left(colon));
        if (colon >= 0) {
            out.password = decode(credentials.mid(colon + 1));
            out.hasPassword = true;
        }
    }
    // [::1]:5432 for IPv6, host:5432 otherwise.
    if (hostPart.startsWith(QLatin1Char('['))) {
        const int close = int(hostPart.indexOf(QLatin1Char(']')));
        out.host = decode(hostPart.mid(1, close - 1));  // a zone, fe80::1%25eth0, comes encoded
        if (hostPart.mid(close + 1).startsWith(QLatin1Char(':'))) out.port = parsePort(hostPart.mid(close + 2), &out.badPort);
    } else {
        const int colon = int(hostPart.lastIndexOf(QLatin1Char(':')));
        out.host = decode(colon < 0 ? hostPart : hostPart.left(colon));
        if (colon >= 0) out.port = parsePort(hostPart.mid(colon + 1), &out.badPort);
    }
    return out;
}

QString joinAuthority(const QString& user, const QString& password, const QString& host, int port, int defaultPort) {
    QString out;
    if (!user.isEmpty() || !password.isEmpty()) {
        out += encode(user);
        if (!password.isEmpty()) out += QLatin1Char(':') + encode(password);
        out += QLatin1Char('@');
    }
    out += host.contains(QLatin1Char(':')) ? QLatin1Char('[') + host + QLatin1Char(']') : encode(host);
    if (port > 0 && port != defaultPort) out += QLatin1Char(':') + QString::number(port);
    return out;
}

// safeModeLevel counts the levels in order: 0 Silent, 1 and 2 Alert, 3 and 4 Safe.
constexpr int kSafeModeLevels = 5;

SafeMode safeModeForLevel(const QString& level) {
    bool ok = false;
    const int n = level.toInt(&ok);
    return ok && n >= 0 && n < kSafeModeLevels ? SafeMode(n) : SafeMode::Silent;
}

}  // namespace

Parsed parse(const QString& input) {
    Parsed out;
    const QString url = input.trimmed();
    const int scheme = int(url.indexOf(QStringLiteral("://")));
    if (scheme < 0) {
        out.error = tr("That isn't a connection URL. It starts like postgresql://");
        return out;
    }
    const QString kind = url.left(scheme).toLower();
    const bool ssh = kind.endsWith(QStringLiteral("+ssh"));
    const QString base = ssh ? kind.chopped(4) : kind;
    if (base != u"postgresql" && base != u"postgres") {
        out.error = tr("Only PostgreSQL URLs open here, like postgresql://user@host/database.");
        return out;
    }
    QString rest = url.mid(scheme + 3);
    QString query;
    if (const int q = int(rest.indexOf(QLatin1Char('?'))); q >= 0) {
        query = rest.mid(q + 1);
        rest = rest.left(q);
    }
    ConnectionProfile& p = out.params.profile;
    if (ssh) {
        // The SSH host first, then the database's own user@host:port/database.
        const int slash = int(rest.indexOf(QLatin1Char('/')));
        if (slash < 0) {
            out.error = tr("An SSH URL needs the database after the SSH host: postgresql+ssh://ssh-host/user@db-host/database");
            return out;
        }
        const Authority tunnel = splitAuthority(rest.left(slash));
        if (tunnel.badPort) {
            out.error = tr("The SSH port in the URL isn't a number from 1 to 65535.");
            return out;
        }
        p.ssh.enabled = true;
        p.ssh.host = tunnel.host;
        p.ssh.port = tunnel.port > 0 ? tunnel.port : kDefaultSshPort;
        p.ssh.user = tunnel.user;
        out.params.sshSecret = tunnel.password;
        rest = rest.mid(slash + 1);
    }
    const int slash = int(rest.indexOf(QLatin1Char('/')));
    const QString authority = slash < 0 ? rest : rest.left(slash);
    const QUrlQuery options(query);
    const auto value = [&options](const char* key) {
        return options.queryItemValue(QString::fromLatin1(key), QUrl::FullyDecoded);
    };
    const auto has = [&options](const char* key) { return options.hasQueryItem(QString::fromLatin1(key)); };
    // libpq allows host1:5432,host2:5432 to try in turn; a saved connection has one.
    const QString hostList = authority.mid(authority.lastIndexOf(QLatin1Char('@')) + 1);
    if (hostList.contains(QLatin1Char(',')) || value("host").contains(QLatin1Char(','))) {
        out.error = tr("This URL lists more than one host. Rowan connects to one: keep the one to use.");
        return out;
    }
    const Authority db = splitAuthority(authority);
    if (db.badPort) {
        out.error = tr("The port in the URL isn't a number from 1 to 65535.");
        return out;
    }
    // As libpq reads it: what the query names wins over the URL's own parts.
    p.host = has("host") ? value("host") : db.host;
    // libpq's default host when none is named, as in postgresql:///sales.
    if (p.host.isEmpty()) p.host = QStringLiteral("localhost");
    p.port = db.port > 0 ? db.port : kDefaultPort;
    if (has("port")) {
        bool ok = false;
        const int port = value("port").toInt(&ok);
        if (!ok || port < 1 || port > 65535) {
            out.error = tr("The URL's port isn't a number from 1 to 65535.");
            return out;
        }
        p.port = port;
    }
    p.user = has("user") ? value("user") : db.user;
    out.params.password = has("password") ? value("password") : db.password;
    if ((db.hasPassword || has("password")) && out.params.password.isEmpty()) p.passwordMode = PasswordMode::None;
    const QString database = has("dbname") ? value("dbname") : slash < 0 ? QString() : decode(rest.mid(slash + 1));
    p.database = database.isEmpty() ? QStringLiteral("postgres") : database;
    p.name = p.host;

    if (const QString name = value("name"); !name.isEmpty()) p.name = name;
    if (const QString env = value("env"); !env.isEmpty()) p.label = env;
    if (const QString color = value("statusColor"); !color.isEmpty()) p.color = color.toLower();
    QString mode = value("sslmode").toLower();
    if (mode.isEmpty()) mode = value("tLSMode").toLower();
    if (mode.isEmpty() && value("ssl") == u"true") mode = QStringLiteral("require");  // libpq takes JDBC's ssl=true
    static const QStringList modes = {"disable", "allow", "prefer", "require", "verify-ca", "verify-full"};
    if (mode.isEmpty()) {
        p.sslMode = defaultSslMode(p.host);  // as a new connection in the form would
    } else if (modes.contains(mode)) {
        p.sslMode = mode;
    } else {
        out.error = tr("The URL's sslmode %1 isn't one Postgres knows: disable, allow, prefer, require, verify-ca or verify-full.").arg(mode);
        return out;
    }
    if (has("sslrootcert")) p.sslRootCert = value("sslrootcert");
    if (has("sslcert")) p.sslCert = value("sslcert");
    if (has("sslkey")) p.sslKey = value("sslkey");
    if (const QString level = value("safeModeLevel"); !level.isEmpty()) p.safeMode = safeModeForLevel(level);
    if (value("readOnly") == u"true" || value("readOnly") == u"1") p.readOnlyConnection = true;
    out.schema = value("schema");
    out.table = value("table");
    if (out.table.isEmpty()) out.table = value("view");
    if (out.table.isEmpty()) out.table = value("item");
    out.column = value("column");
    out.operation = value("operation");
    out.value = value("value");
    out.condition = value("condition");
    return out;
}

QString format(const ConnectParams& params, bool withPasswords) {
    const ConnectionProfile& p = params.profile;
    QString out = p.ssh.enabled ? QStringLiteral("postgresql+ssh://") : QStringLiteral("postgresql://");
    if (p.ssh.enabled)
        out += joinAuthority(p.ssh.user, withPasswords ? params.sshSecret : QString(), p.ssh.host, p.ssh.port, kDefaultSshPort) +
               QLatin1Char('/');
    out += joinAuthority(p.user, withPasswords ? params.password : QString(), p.host, p.port, kDefaultPort);
    out += QLatin1Char('/') + encode(p.database);
    QUrlQuery options;
    if (!p.name.isEmpty() && p.name != p.host) options.addQueryItem(QStringLiteral("name"), p.name);
    if (!p.label.isEmpty()) options.addQueryItem(QStringLiteral("env"), p.label);
    if (!p.color.isEmpty()) options.addQueryItem(QStringLiteral("statusColor"), p.color);
    if (!p.sslMode.isEmpty() && p.sslMode != defaultSslMode(p.host)) options.addQueryItem(QStringLiteral("sslmode"), p.sslMode);
    if (p.safeMode != SafeMode::Silent) options.addQueryItem(QStringLiteral("safeModeLevel"), QString::number(int(p.safeMode)));
    if (p.readOnly()) options.addQueryItem(QStringLiteral("readOnly"), QStringLiteral("true"));
    if (!options.isEmpty()) out += QLatin1Char('?') + options.toString(QUrl::FullyEncoded);
    return out;
}

}  // namespace rowan::connectionurl
