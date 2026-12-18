#include "PgDriver.h"

#include "tools/Encoding.h"
#include "PgDdl.h"
#include "tunnel/SshTunnel.h"
#include <QCoreApplication>

#include "SessionDefaults.h"

#include <QDir>
#include <QHash>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

#include <libpq-fe.h>

#include <cstring>
#include <memory>
#include <optional>
#include <mutex>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

#include "PgSql.h"
#include "Security.h"
#include "SqlScript.h"
#include "StatementLog.h"

namespace rowan {
namespace {

constexpr auto kConnectTimeoutSeconds = "10";
constexpr int kVersionDivisor = 10000;
constexpr int kIdentityVersion = 100000;   // Postgres 10
constexpr int kGeneratedVersion = 120000;  // Postgres 12
constexpr int kIncludeVersion = 110000;    // Postgres 11
constexpr int kExportBatch = 1000;
constexpr int kCancelErrorBytes = 256;
constexpr qsizetype kPemLineLength = 64;

struct ResultDeleter {
    void operator()(PGresult* r) const { PQclear(r); }
};
using ResultPtr = std::unique_ptr<PGresult, ResultDeleter>;

// Which console each live connection reports to.
std::mutex sourcesMutex;
QHash<const PGconn*, QString> sources;

// Bound values after the statement, so the console says what was sent: $1 = '5', $2 = NULL.
constexpr int kLoggedValueChars = 120;
QString withValues(const QString& sql, const Row& params) {
    if (params.isEmpty()) return sql;
    QStringList values;
    for (int i = 0; i < params.size(); ++i) {
        QString value = params[i];
        if (value.size() > kLoggedValueChars) value = value.left(kLoggedValueChars) + QStringLiteral("…");
        values.append(QStringLiteral("$%1 = %2").arg(i + 1).arg(params[i].isNull() ? QStringLiteral("NULL") : sqlscript::quoteLiteral(value)));
    }
    return sql + QStringLiteral("  -- ") + values.join(QStringLiteral(", "));  // as history writes them
}

void logSent(const PGconn* conn, const QString& sql, const Row& params = {}) {
    if (sql.trimmed().isEmpty()) return;  // nothing worth a console line
    if (!conn || PQstatus(conn) != CONNECTION_OK) return;  // a dead connection sends nothing
    QString source;
    {
        std::lock_guard lock(sourcesMutex);
        source = sources.value(conn);
    }
    if (!source.isNull()) StatementLog::instance().record(source, withValues(sql, params));
}

// Connections through an SSH tunnel: the SSH host, and the tunnel to ask if it's still up.
struct Tunneled {
    QString sshHost;
    std::weak_ptr<SshTunnel> tunnel;
};
std::mutex tunneledMutex;
QHash<const PGconn*, Tunneled> tunneled;

// libpq's own words, after one plain line saying the tunnel is involved when a
// tunneled connection has dropped.
QString explainLost(const PGconn* conn, const QString& raw) {
    if (!conn || PQstatus(conn) != CONNECTION_BAD) return raw;
    Tunneled through;
    {
        std::lock_guard lock(tunneledMutex);
        const auto it = tunneled.constFind(conn);
        if (it == tunneled.constEnd()) return raw;
        through = *it;
    }
    const std::shared_ptr<SshTunnel> tunnel = through.tunnel.lock();
    const QString line = tunnel && tunnel->isAlive()
                             ? QCoreApplication::translate("PgDriver", "The connection through the SSH tunnel to %1 was lost.").arg(through.sshHost)
                             : QCoreApplication::translate("PgDriver", "The SSH tunnel to %1 closed, and the connection with it.").arg(through.sshHost);
    return raw.isEmpty() ? line : line + QLatin1Char('\n') + raw;
}

// With no connection at all, libpq says "connection pointer is NULL"; that's for us, not the user.
QString lastError(PGconn* conn) {
    if (!conn) return QStringLiteral("Not connected");
    return explainLost(conn, pgsql::withoutRepeats(QString::fromUtf8(PQerrorMessage(conn)).trimmed()));
}

bool resultOk(const PGresult* result) {
    const ExecStatusType status = PQresultStatus(result);
    return status == PGRES_TUPLES_OK || status == PGRES_COMMAND_OK;
}

// Values go as bound parameters, never into the SQL text.
// types gives each a type by OID; 0, or none given, lets the server infer it.
ResultPtr exec(PGconn* conn, const QString& sql, const Row& params = {}, const QList<unsigned>& types = {}) {
    std::vector<QByteArray> storage;
    std::vector<const char*> values;
    storage.reserve(params.size());
    values.reserve(params.size());
    for (const QString& param : params) {
        storage.push_back(param.toUtf8());
        values.push_back(param.isNull() ? nullptr : storage.back().constData());
    }
    logSent(conn, sql, params);
    const std::vector<Oid> oids(types.begin(), types.end());
    return ResultPtr(PQexecParams(conn, sql.toUtf8().constData(), int(values.size()),
                                  oids.size() == values.size() ? oids.data() : nullptr, values.data(), nullptr, nullptr, 0));
}

// The worker's connection reads its bytes with this when View Using Encoding is set;
// each connection has a thread of its own, so this is that connection's.
thread_local encoding::Decoder* t_viewDecoder = nullptr;

QString cell(const PGresult* result, int row, int column) {
    if (PQgetisnull(result, row, column)) return {};
    const char* bytes = PQgetvalue(result, row, column);
    const int size = PQgetlength(result, row, column);
    if (t_viewDecoder) {
        QString out;
        if (t_viewDecoder->decode(QByteArray::fromRawData(bytes, size), out, true, nullptr)) return out;
    }
    return QString::fromUtf8(bytes, size);
}

bool isNumericType(const QString& type) {
    static const QStringList numeric = {"smallint", "integer", "bigint", "numeric", "real",
                                        "double precision", "money", "oid"};
    return numeric.contains(type.section(QLatin1Char('('), 0, 0).trimmed());
}

// Enough of pg_type's built-ins to align numbers and draw booleans.
void describeOid(Oid oid, ColumnInfo* column) {
    constexpr Oid kBool = 16, kInt8 = 20, kInt2 = 21, kInt4 = 23, kOid = 26;
    constexpr Oid kFloat4 = 700, kFloat8 = 701, kMoney = 790, kNumeric = 1700;
    constexpr Oid kJson = 114, kJsonb = 3802, kTimestamp = 1114, kTimestampTz = 1184;
    column->boolean = oid == kBool;
    column->json = oid == kJson || oid == kJsonb;
    column->timestamp = oid == kTimestamp || oid == kTimestampTz;
    column->numeric = oid == kInt8 || oid == kInt2 || oid == kInt4 || oid == kOid || oid == kFloat4 ||
                      oid == kFloat8 || oid == kMoney || oid == kNumeric;
}

QList<ColumnInfo> columnsOf(const PGresult* result) {
    QList<ColumnInfo> columns;
    for (int c = 0; c < PQnfields(result); ++c) {
        ColumnInfo column;
        column.name = QString::fromUtf8(PQfname(result, c));
        describeOid(PQftype(result, c), &column);
        column.sourceTable = PQftable(result, c);
        column.sourceColumn = PQftablecol(result, c);
        columns.append(column);
    }
    return columns;
}

void appendRows(const PGresult* result, QList<Row>* rows, int limit) {
    const int columns = PQnfields(result);
    for (int r = 0; r < PQntuples(result) && rows->size() < limit; ++r) {
        Row row;
        row.reserve(columns);
        for (int c = 0; c < columns; ++c) row.append(cell(result, r, c));
        rows->append(std::move(row));
    }
}

// Column lists come back as JSON arrays: any name survives, commas and quotes included.
QStringList jsonNames(const QString& json) {
    QStringList names;
    for (const QJsonValue& value : QJsonDocument::fromJson(json.toUtf8()).array()) names.append(value.toString());
    return names;
}

// pg_constraint's one-letter codes, as the SQL spells them.
QString referentialAction(const QString& code) {
    if (code == u"r") return QStringLiteral("RESTRICT");
    if (code == u"c") return QStringLiteral("CASCADE");
    if (code == u"n") return QStringLiteral("SET NULL");
    if (code == u"d") return QStringLiteral("SET DEFAULT");
    return QStringLiteral("NO ACTION");
}

// The message and its parts: Postgres sends DETAIL, HINT and the position apart
// from the message, and each is worth showing on its own.
void readError(const PGconn* conn, const PGresult* result, QueryResult* out) {
    out->error = explainLost(conn, QString::fromUtf8(PQresultErrorMessage(result)).trimmed());
    const auto field = [result](int code) {
        const char* value = PQresultErrorField(result, code);
        return value ? QString::fromUtf8(value) : QString();
    };
    out->errorMessage = field(PG_DIAG_MESSAGE_PRIMARY);
    out->errorDetail = field(PG_DIAG_MESSAGE_DETAIL);
    out->errorHint = field(PG_DIAG_MESSAGE_HINT);
    out->errorCode = field(PG_DIAG_SQLSTATE);
    const QString position = field(PG_DIAG_STATEMENT_POSITION);  // characters, from 1
    if (!position.isEmpty()) out->errorOffset = position.toInt() - 1;
}

bool verifiesServer(const QString& sslMode) { return sslMode.startsWith(QLatin1String("verify-")); }

QByteArray windowsRoots() {
    QByteArray pem;
#ifdef Q_OS_WIN
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return pem;
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(store, cert))) {
        const QByteArray der(reinterpret_cast<const char*>(cert->pbCertEncoded), qsizetype(cert->cbCertEncoded));
        const QByteArray body = der.toBase64();
        pem += "-----BEGIN CERTIFICATE-----\n";
        for (qsizetype i = 0; i < body.size(); i += kPemLineLength) pem += body.mid(i, kPemLineLength) + '\n';
        pem += "-----END CERTIFICATE-----\n";
    }
    CertCloseStore(store, 0);
#endif
    return pem;
}

// libpq only trusts roots from a file, and OpenSSL doesn't know the Windows
// store. Write the store out once per run, plus Mozilla's bundle for public
// roots Windows hasn't fetched yet. Rewritten at each start, so an edited
// copy doesn't survive; it lives in the per-user folder for the same reason.
QString trustedRootsFile() {
    static std::mutex mutex;
    static QString path;
    std::lock_guard lock(mutex);
    if (!path.isEmpty()) return path;

    QByteArray pem = windowsRoots();
    QFile mozilla(QStringLiteral(":/rowan/certs/cacert.pem"));
    if (mozilla.open(QIODevice::ReadOnly)) pem += mozilla.readAll();
    if (pem.isEmpty()) return {};

    const QString dir = certificatesDir();
    QDir().mkpath(dir);
    QSaveFile file(dir + QStringLiteral("/trusted-roots.pem"));  // temp file, then rename
    if (!file.open(QIODevice::WriteOnly) || file.write(pem) != pem.size() || !file.commit()) return {};
    path = file.fileName();
    return path;
}

// An encrypted client key gets its password from here, never from a console
// prompt, which would hang a GUI app. Set around the connect on its own thread.
thread_local QByteArray keyPassword;

int keyPasswordHook(char* buffer, int size, PGconn*) {
    if (size <= 0) return 0;
    const int length = int(qMin<qsizetype>(keyPassword.size(), size - 1));
    std::memcpy(buffer, keyPassword.constData(), size_t(length));
    buffer[length] = '\0';
    return length;
}

bool hostEndsWith(const QString& host, std::initializer_list<const char*> suffixes) {
    const QString h = host.trimmed().toLower();
    for (const char* suffix : suffixes)
        if (h.endsWith(QLatin1String(suffix))) return true;
    return false;
}

}  // namespace

QString connectHint(const ConnectionProfile& p, const QString& error) {
    if (error.contains(QLatin1String("certificate verify failed"))) {
        if (!p.sslRootCert.isEmpty()) return QStringLiteral("The server's certificate isn't signed by the chosen CA certificate.");
        if (hostEndsWith(p.host, {".rds.amazonaws.com", ".rds.amazonaws.com.cn"}))
            return QStringLiteral("Amazon RDS uses its own CA. Download the RDS certificate bundle and choose it here.");
        if (hostEndsWith(p.host, {".sql.goog"}))
            return QStringLiteral("Google Cloud SQL uses its own CA. Download the instance's server-ca.pem and choose it here.");
        return QStringLiteral("The server's certificate isn't from a trusted authority. Choose its CA certificate, or use require to encrypt without verifying.");
    }
    if (error.contains(QLatin1String("does not match host name")))
        return QStringLiteral("The certificate was issued for another name. Connect using that name, or use verify-ca to check only the CA.");
    if (error.contains(QLatin1String("private key file")))
        return QStringLiteral("The client key couldn't be read. If it's encrypted, check its password.");
    if (error.contains(QLatin1String("requires a valid client certificate")))
        return QStringLiteral("The server asks for a client certificate. Choose one in the SSL settings.");
    return {};
}

PgDriver::~PgDriver() { disconnect(); }

QString PgDriver::trustedRoots() { return trustedRootsFile(); }

QString PgDriver::clientVersion() {
    const int version = PQlibVersion();  // 170002 for 17.2
    return QStringLiteral("%1.%2").arg(version / kVersionDivisor).arg(version % kVersionDivisor);
}

bool PgDriver::connect(const ConnectParams& params, ServerInfo* info, QString* error) {
    disconnect();
    pendingSettings_.clear();  // the startup options carry today's values
    const ConnectionProfile& p = params.profile;
    const QByteArray host = p.host.toUtf8();
    QByteArray port = QByteArray::number(p.port);
    // Over SSH, libpq dials the tunnel's local port; host stays the real name so
    // verify-full still checks the certificate against it.
    QByteArray hostAddress;
    if (p.ssh.enabled) {
        TunnelRequest request;
        request.ssh = p.ssh;
        request.secret = params.sshSecret;
        request.targetHost = p.host.isEmpty() ? QStringLiteral("localhost") : p.host;
        request.targetPort = p.port;
        request.sshDirectory = qEnvironmentVariable("ROWAN_SSH_DIR");
        QString failed;
        tunnel_ = SshTunnel::open(request, &failed);
        if (!tunnel_) {
            if (error) *error = failed;
            return false;
        }
        hostAddress = "127.0.0.1";
        port = QByteArray::number(tunnel_->localPort());
    }
    const QByteArray database = p.database.toUtf8();
    const QByteArray user = p.user.toUtf8();
    const QByteArray password = params.password.toUtf8();
    const QByteArray ssl = p.sslMode.toUtf8();
    const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toUtf8(); };
    QByteArray rootCert;
    if (verifiesServer(p.sslMode)) rootCert = native(p.sslRootCert.isEmpty() ? trustedRootsFile() : p.sslRootCert);
    const QByteArray clientCert = native(p.sslCert);
    const QByteArray clientKey = native(p.sslCert.isEmpty() ? QString() : p.sslKey);

    // Session settings ride along as startup options, so they hold from the first statement.
    QByteArrayList startup;
    if (const int timeout = SessionDefaults::instance().statementTimeoutMs(); timeout > 0)
        startup.append("-c statement_timeout=" + QByteArray::number(timeout));
    if (p.readOnly()) startup.append("-c default_transaction_read_only=on");
    readOnly_ = p.readOnly();
    const QByteArray options = startup.join(' ');
    // Viewing in another encoding: the server sends the bytes as stored, and they're read
    // here (SQL_ASCII on the client turns its conversion off).
    const bool otherEncoding = !p.viewEncoding.isEmpty() && p.viewEncoding.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) != 0;
    viewDecoder_.reset();
    t_viewDecoder = nullptr;
    if (otherEncoding) {
        auto decoder = std::make_unique<encoding::Decoder>();
        if (decoder->open(p.viewEncoding, error)) viewDecoder_ = std::move(decoder);
        else return false;
    }

    // libpq skips empty values, so unset files fall back to its defaults.
    const char* keys[] = {"host", "port", "dbname", "user", "password", "sslmode",
                          "connect_timeout", "application_name", "client_encoding",
                          "sslrootcert", "sslcert", "sslkey", "options", "hostaddr", nullptr};
    const char* values[] = {host.constData(), port.constData(), database.constData(),
                            user.constData(), password.constData(), ssl.constData(),
                            kConnectTimeoutSeconds, "Rowan", viewDecoder_ ? "SQL_ASCII" : "UTF8",
                            rootCert.constData(), clientCert.constData(), clientKey.constData(),
                            options.constData(), hostAddress.constData(), nullptr};

    static std::once_flag hookInstalled;
    std::call_once(hookInstalled, [] { PQsetSSLKeyPassHook_OpenSSL(keyPasswordHook); });
    keyPassword = params.sslKeyPassword.toUtf8();
    conn_ = PQconnectdbParams(keys, values, 0);
    keyPassword.fill('\0');
    keyPassword.clear();

    if (PQstatus(conn_) != CONNECTION_OK) {
        if (error) {
            *error = lastError(conn_);
            // The SSH host turned the forward down or the database didn't answer it: libpq
            // only saw the tunnel's local end close.
            if (tunnel_ && error->contains(QLatin1String("closed the connection unexpectedly")))
                *error = QCoreApplication::translate("PgDriver", "The SSH host %1 couldn't reach the database at %2:%3.")
                             .arg(p.ssh.host, p.host.isEmpty() ? QStringLiteral("localhost") : p.host)
                             .arg(p.port) +
                         QLatin1Char('\n') + *error;
            const QString hint = connectHint(p, *error);
            if (!hint.isEmpty()) *error += QLatin1Char('\n') + hint;
        }
        disconnect();
        return false;
    }

    // The server's notices land in notices_, for the statement that caused them.
    PQsetNoticeReceiver(conn_, &PgDriver::onNotice, this);
    t_viewDecoder = viewDecoder_.get();

    // Bootstrap commands run first, in order; one failing fails the connect.
    for (const SqlStatement& statement : sqlscript::split(p.bootstrap)) {
        const ResultPtr r = exec(conn_, statement.text);
        if (!resultOk(r.get())) {
            if (error)
                *error = QCoreApplication::translate("PgDriver", "A bootstrap command failed: %1\n%2")
                             .arg(statement.text.simplified(), lastError(conn_));
            disconnect();
            return false;
        }
    }
    {
        std::lock_guard lock(cancelMutex_);
        cancel_ = PQgetCancel(conn_);
    }
    {
        std::lock_guard lock(sourcesMutex);
        sources.insert(conn_, StatementLog::sourceFor(p.id.isEmpty() ? p.name : p.id, p.database));
    }
    if (tunnel_) {
        std::lock_guard lock(tunneledMutex);
        tunneled.insert(conn_, {p.ssh.host, tunnel_});
    }
    if (info) {
        info->version = QStringLiteral("PostgreSQL %1").arg(PQserverVersion(conn_) / kVersionDivisor);
        info->backendPid = PQbackendPID(conn_);
        info->encrypted = PQsslInUse(conn_);
        info->tlsProtocol = info->encrypted ? QString::fromLatin1(PQsslAttribute(conn_, "protocol")) : QString();
        info->certificateVerified = info->encrypted && verifiesServer(p.sslMode);
        info->hostVerified = info->encrypted && p.sslMode == QLatin1String("verify-full");
        if (info->encrypted && !p.sslCert.isEmpty()) {
            // libpq sends the certificate only when the server asks for it.
            const ResultPtr r = exec(conn_, QStringLiteral(
                "SELECT client_dn IS NOT NULL FROM pg_stat_ssl WHERE pid = pg_backend_pid()"));
            info->clientCertificate = resultOk(r.get()) && PQntuples(r.get()) == 1 && cell(r.get(), 0, 0) == QLatin1String("t");
        }
    }
    return true;
}

void PgDriver::disconnect() {
    cursors_.clear();
    cursorQueries_.clear();
    held_.clear();
    lost_.clear();
    unsettled_.clear();
    keywords_.clear();
    ownTransaction_ = false;
    {
        std::lock_guard lock(cancelMutex_);
        if (cancel_) PQfreeCancel(cancel_);
        cancel_ = nullptr;
    }
    if (conn_) {
        {
            std::lock_guard lock(sourcesMutex);
            sources.remove(conn_);
        }
        {
            std::lock_guard lock(tunneledMutex);
            tunneled.remove(conn_);
        }
        PQfinish(conn_);
    }
    conn_ = nullptr;
    tunnel_.reset();
}

qint64 PgDriver::countRows(const PageRequest& request, QString* error) {
    if (!conn_) {
        if (error) *error = QStringLiteral("Not connected");
        return -1;
    }
    const pgsql::Statement st = pgsql::countStatement(request);
    const ResultPtr r = exec(conn_, st.sql, st.params);
    if (!resultOk(r.get()) || PQntuples(r.get()) != 1) {
        if (error) *error = lastError(conn_);
        return -1;
    }
    return cell(r.get(), 0, 0).toLongLong();
}

QList<DdlStep> PgDriver::schemaStatements(const SchemaChanges& changes) const { return pgsql::schemaStatements(changes); }

QString PgDriver::pageSql(const PageRequest& request) const {
    PageRequest first = request;
    first.after.clear();  // the first page; later ones only add the key they start after
    first.offset = 0;
    return pgsql::displaySql(pgsql::pageStatement(first));
}

// An empty query: it answers even inside a failed transaction, and costs nothing.
// It goes straight to libpq so the console doesn't log a blank line every ping.
bool PgDriver::isAlive(QString* error) {
    if (conn_) {
        const ResultPtr r(PQexec(conn_, ""));
        if (PQstatus(conn_) == CONNECTION_OK) return true;
    }
    if (error) *error = conn_ ? lastError(conn_) : QStringLiteral("Not connected");
    return false;
}

void PgDriver::cancel() {
    std::lock_guard lock(cancelMutex_);
    if (!cancel_) return;
    char buffer[kCancelErrorBytes];
    PQcancel(cancel_, buffer, sizeof(buffer));
}

QStringList PgDriver::listDatabases(QString* error) {
    const ResultPtr result = exec(conn_, QStringLiteral(
        "SELECT datname FROM pg_database WHERE datallowconn AND NOT datistemplate ORDER BY datname"));
    QStringList names;
    if (!resultOk(result.get())) {
        if (error) *error = lastError(conn_);
        return names;
    }
    for (int i = 0; i < PQntuples(result.get()); ++i) names.append(cell(result.get(), i, 0));
    return names;
}

QList<SchemaInfo> PgDriver::listSchemas(QString* error, const QString& only) {
    // $1 empty reads every schema's items; a name reads that schema's alone.
    const ResultPtr result = exec(conn_, QStringLiteral(R"(
        SELECT n.nspname, c.relname, c.relkind, c.reltuples::bigint,
               CASE WHEN c.relkind IN ('r', 'p', 'm') THEN pg_total_relation_size(c.oid) END,
               obj_description(c.oid, 'pg_class'),
               n.nspname IN ('pg_catalog', 'information_schema')
        FROM pg_namespace n
        LEFT JOIN pg_class c ON c.relnamespace = n.oid
             AND c.relkind IN ('r', 'p', 'v', 'm', 'f') AND NOT c.relispartition
             AND (COALESCE($1::text, '') = '' OR n.nspname = $1::name)
        WHERE (n.nspname NOT LIKE 'pg\_%' OR n.nspname = 'pg_catalog')
          AND has_schema_privilege(n.oid, 'USAGE')
        ORDER BY n.nspname IN ('pg_catalog', 'information_schema'), n.nspname = 'public' DESC, n.nspname,
                 c.relkind IN ('v', 'm'), c.relname
    )"), {only});
    QList<SchemaInfo> schemas;
    if (!resultOk(result.get())) {
        if (error) *error = lastError(conn_);
        return schemas;
    }
    for (int i = 0; i < PQntuples(result.get()); ++i) {
        const QString schema = cell(result.get(), i, 0);
        if (schemas.isEmpty() || schemas.last().name != schema)
            schemas.append({schema, {}, cell(result.get(), i, 6) == u"t", only.isEmpty() || only == schema});
        if (PQgetisnull(result.get(), i, 1)) continue;

        TableInfo table;
        table.ref = {schema, cell(result.get(), i, 1)};
        switch (PQgetvalue(result.get(), i, 2)[0]) {
        case 'v':
            table.kind = TableInfo::Kind::View;
            break;
        case 'm':
            table.kind = TableInfo::Kind::MaterializedView;
            break;
        case 'f':
            table.kind = TableInfo::Kind::Foreign;
            break;
        default:
            break;
        }
        table.estimatedRows = cell(result.get(), i, 3).toLongLong();
        if (!PQgetisnull(result.get(), i, 4)) table.totalBytes = cell(result.get(), i, 4).toLongLong();
        table.comment = cell(result.get(), i, 5);
        schemas.last().tables.append(table);
    }
    return schemas;
}

TableDescription PgDriver::describeTable(const TableRef& table) {
    TableDescription out;
    out.table = table;
    // Identity arrived in 10 and generated columns in 12; older servers have neither.
    const int version = PQserverVersion(conn_);
    const QString identity = version >= kIdentityVersion ? QStringLiteral("a.attidentity") : QStringLiteral("''");
    const QString generated = version >= kGeneratedVersion ? QStringLiteral("a.attgenerated") : QStringLiteral("''");
    const ResultPtr result = exec(conn_, QStringLiteral(R"(
        SELECT a.attname, format_type(a.atttypid, a.atttypmod), a.attnotnull,
               COALESCE(a.attnum = ANY(i.indkey), false), t.typname,
               pg_get_expr(d.adbin, d.adrelid), %1::text, %2::text, c.relkind::text
        FROM pg_attribute a
        JOIN pg_class c ON c.oid = a.attrelid
        JOIN pg_namespace n ON n.oid = c.relnamespace
        JOIN pg_type t ON t.oid = a.atttypid
        LEFT JOIN pg_index i ON i.indrelid = c.oid AND i.indisprimary
        LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
        WHERE n.nspname = $1 AND c.relname = $2 AND a.attnum > 0 AND NOT a.attisdropped
        ORDER BY a.attnum
    )").arg(identity, generated), {table.schema, table.name});
    if (!resultOk(result.get())) {
        out.error = lastError(conn_);
        return out;
    }
    for (int i = 0; i < PQntuples(result.get()); ++i) {
        ColumnInfo column;
        column.name = cell(result.get(), i, 0);
        column.typeName = cell(result.get(), i, 1);
        column.notNull = cell(result.get(), i, 2) == u"t";
        column.primaryKey = cell(result.get(), i, 3) == u"t";
        column.numeric = isNumericType(column.typeName);
        column.boolean = column.typeName == u"boolean";
        column.json = column.typeName == u"json" || column.typeName == u"jsonb";
        column.timestamp = column.typeName.startsWith(u"timestamp");
        const QString identityKind = cell(result.get(), i, 6);
        const bool isGenerated = cell(result.get(), i, 7) == u"s";
        // A generated column's expression lives in pg_attrdef too, but it isn't a default.
        if (!isGenerated) column.defaultExpr = cell(result.get(), i, 5);
        column.generated = isGenerated;
        column.identityAlways = identityKind == u"a";
        column.identity = !identityKind.isEmpty() || column.defaultExpr.startsWith(u"nextval(");  // serial too
        out.columns.append(column);
        if (i == 0) {
            const QString relkind = cell(result.get(), i, 8);
            if (relkind == u"r" || relkind == u"m" || relkind == u"t") out.rowOrder = {QStringLiteral("ctid")};
            else if (relkind == u"p") out.rowOrder = {QStringLiteral("tableoid"), QStringLiteral("ctid")};
        }
    }
    return out;
}

QString PgDriver::objectSource(const TableRef& object, SourceKind kind, const QString& arguments, QString* error) {
    const QString name = pgsql::quoteIdent(object.schema) + QLatin1Char('.') + pgsql::quoteIdent(object.name);
    const auto gone = [&](const ResultPtr& result) {
        if (error) *error = resultOk(result.get()) ? QStringLiteral("%1 no longer exists.").arg(object.name) : lastError(conn_);
        return QString();
    };
    if (kind == SourceKind::Sequence) {
        const ResultPtr r = exec(conn_, QStringLiteral(
            "SELECT format_type(s.seqtypid, NULL), s.seqincrement, s.seqmin, s.seqmax, s.seqstart, s.seqcache, s.seqcycle, "
            "(SELECT quote_ident(tn.nspname) || '.' || quote_ident(tc.relname) || '.' || quote_ident(a.attname) "
            " FROM pg_depend d JOIN pg_class tc ON tc.oid = d.refobjid JOIN pg_namespace tn ON tn.oid = tc.relnamespace "
            " JOIN pg_attribute a ON a.attrelid = d.refobjid AND a.attnum = d.refobjsubid "
            " WHERE d.classid = 'pg_class'::regclass AND d.objid = s.seqrelid AND d.deptype IN ('a', 'i') LIMIT 1) "
            "FROM pg_sequence s WHERE s.seqrelid = $1::regclass"), {name});
        if (!resultOk(r.get()) || PQntuples(r.get()) != 1) return gone(r);
        QString sql = QStringLiteral("CREATE SEQUENCE %1\n    AS %2\n    INCREMENT BY %3\n    MINVALUE %4\n    MAXVALUE %5\n"
                                     "    START WITH %6\n    CACHE %7\n    %8")
                          .arg(name, cell(r.get(), 0, 0), cell(r.get(), 0, 1), cell(r.get(), 0, 2), cell(r.get(), 0, 3),
                               cell(r.get(), 0, 4), cell(r.get(), 0, 5),
                               cell(r.get(), 0, 6) == u"t" ? QStringLiteral("CYCLE") : QStringLiteral("NO CYCLE"));
        if (!PQgetisnull(r.get(), 0, 7)) sql += QStringLiteral("\n    OWNED BY %1").arg(cell(r.get(), 0, 7));
        return sql + QLatin1Char(';');
    }
    if (kind == SourceKind::Type) {
        const ResultPtr r = exec(conn_, QStringLiteral(
            "SELECT t.typtype, "
            "(SELECT string_agg(quote_literal(e.enumlabel), ', ' ORDER BY e.enumsortorder) FROM pg_enum e WHERE e.enumtypid = t.oid), "
            "format_type(t.typbasetype, t.typtypmod), t.typnotnull, t.typdefault, "
            "(SELECT string_agg(pg_get_constraintdef(c.oid), ' ') FROM pg_constraint c WHERE c.contypid = t.oid AND c.contype = 'c'), "
            "(SELECT string_agg(quote_ident(a.attname) || ' ' || format_type(a.atttypid, a.atttypmod), ', ' ORDER BY a.attnum) "
            " FROM pg_attribute a WHERE a.attrelid = t.typrelid AND a.attnum > 0 AND NOT a.attisdropped), "
            "(SELECT format_type(r.rngsubtype, NULL) FROM pg_range r WHERE r.rngtypid = t.oid) "
            "FROM pg_type t WHERE t.oid = $1::regtype"), {name});
        if (!resultOk(r.get()) || PQntuples(r.get()) != 1) return gone(r);
        switch (PQgetvalue(r.get(), 0, 0)[0]) {
        case 'e': return QStringLiteral("CREATE TYPE %1 AS ENUM (%2);").arg(name, cell(r.get(), 0, 1));
        case 'c': return QStringLiteral("CREATE TYPE %1 AS (%2);").arg(name, cell(r.get(), 0, 6));
        case 'r': return QStringLiteral("CREATE TYPE %1 AS RANGE (SUBTYPE = %2);").arg(name, cell(r.get(), 0, 7));
        case 'd': {
            QString sql = QStringLiteral("CREATE DOMAIN %1 AS %2").arg(name, cell(r.get(), 0, 2));
            if (!PQgetisnull(r.get(), 0, 4)) sql += QStringLiteral(" DEFAULT ") + cell(r.get(), 0, 4);
            if (cell(r.get(), 0, 3) == u"t") sql += QStringLiteral(" NOT NULL");
            if (!PQgetisnull(r.get(), 0, 5)) sql += QLatin1Char(' ') + cell(r.get(), 0, 5);
            return sql + QLatin1Char(';');
        }
        default:
            if (error) *error = QStringLiteral("%1 isn't a type Rowan can show.").arg(object.name);
            return {};
        }
    }
    if (kind == SourceKind::Function) {
        const ResultPtr result = exec(conn_, QStringLiteral("SELECT pg_get_functiondef(($1 || '(' || $2 || ')')::regprocedure)"),
                                      {name, arguments});
        if (!resultOk(result.get()) || PQntuples(result.get()) != 1) {
            if (error) *error = resultOk(result.get()) ? QStringLiteral("%1 no longer exists.").arg(object.name) : lastError(conn_);
            return {};
        }
        return cell(result.get(), 0, 0).trimmed() + QLatin1Char(';');
    }
    const ResultPtr result = exec(conn_, QStringLiteral("SELECT c.relkind, pg_get_viewdef(c.oid, true), c.oid, c.relispopulated,"
                                                        " obj_description(c.oid, 'pg_class'), pg_get_userbyid(c.relowner) <> current_user,"
                                                        " quote_ident(pg_get_userbyid(c.relowner)) FROM pg_class c "
                                                        "JOIN pg_namespace n ON n.oid = c.relnamespace "
                                                        "WHERE n.nspname = $1 AND c.relname = $2 AND c.relkind IN ('v', 'm')"),
                                  {object.schema, object.name});
    if (!resultOk(result.get()) || PQntuples(result.get()) != 1) {
        if (error) *error = resultOk(result.get()) ? QStringLiteral("%1 no longer exists.").arg(object.name) : lastError(conn_);
        return {};
    }
    QString body = cell(result.get(), 0, 1).trimmed();
    if (body.endsWith(QLatin1Char(';'))) body.chop(1);
    if (cell(result.get(), 0, 0) != u"m") return QStringLiteral("CREATE OR REPLACE VIEW %1 AS\n%2;").arg(name, body);
    return materializedViewScript(name, body, cell(result.get(), 0, 2), cell(result.get(), 0, 3) == u"t",
                                  PQgetisnull(result.get(), 0, 4) ? QString() : cell(result.get(), 0, 4),
                                  cell(result.get(), 0, 5) == u"t" ? cell(result.get(), 0, 6) : QString());
}

// A materialized view can't be replaced: it's dropped and made again, in one
// transaction, with its indexes, comment, grants and owner put back. Views built
// on it would stop the DROP, so the script names them first.
QString PgDriver::materializedViewScript(const QString& name, const QString& body, const QString& oid, bool populated,
                                         const QString& comment, const QString& owner) {
    QStringList out;
    out << QStringLiteral("-- A materialized view can't be changed in place, so this drops it and makes it again.")
        << QStringLiteral("-- Its storage options, tablespace, indexes, comments and grants are made again below;")
        << QStringLiteral("-- its data is computed anew.");
    const ResultPtr users = exec(conn_, QStringLiteral(
        "SELECT DISTINCT w.ev_class::regclass::text FROM pg_depend d JOIN pg_rewrite w ON w.oid = d.objid"
        " WHERE d.classid = 'pg_rewrite'::regclass AND d.refobjid = $1::oid AND w.ev_class <> $1::oid ORDER BY 1"),
        {oid});
    if (resultOk(users.get()) && PQntuples(users.get()) > 0) {
        QStringList names;
        for (int r = 0; r < PQntuples(users.get()); ++r) names.append(cell(users.get(), r, 0));
        out << QStringLiteral("-- These are built on it, so the DROP will fail until they're dropped first: %1.")
                   .arg(names.join(QStringLiteral(", ")));
    }
    // USING, WITH (...) and TABLESPACE as it has them; heap and the default tablespace go unsaid.
    QString storage;
    const ResultPtr rel = exec(conn_, QStringLiteral(
        "SELECT CASE WHEN am.amname <> 'heap' THEN quote_ident(am.amname) END,"
        " (SELECT string_agg(split_part(o, '=', 1) || '=' || quote_literal(substr(o, strpos(o, '=') + 1)), ', ')"
        "  FROM unnest(c.reloptions) o),"
        " quote_ident(t.spcname)"
        " FROM pg_class c LEFT JOIN pg_am am ON am.oid = c.relam LEFT JOIN pg_tablespace t ON t.oid = c.reltablespace"
        " WHERE c.oid = $1::oid"), {oid});
    if (resultOk(rel.get()) && PQntuples(rel.get()) == 1) {
        if (!PQgetisnull(rel.get(), 0, 0)) storage += QStringLiteral(" USING ") + cell(rel.get(), 0, 0);
        if (!PQgetisnull(rel.get(), 0, 1)) storage += QStringLiteral(" WITH (%1)").arg(cell(rel.get(), 0, 1));
        if (!PQgetisnull(rel.get(), 0, 2)) storage += QStringLiteral(" TABLESPACE ") + cell(rel.get(), 0, 2);
    }
    // What the script doesn't make again, said up front when it has any.
    const ResultPtr lost = exec(conn_, QStringLiteral(
        "SELECT EXISTS (SELECT 1 FROM pg_attribute WHERE attrelid = $1::oid AND attnum > 0 AND NOT attisdropped"
        "               AND (attoptions IS NOT NULL OR attstattarget > 0)),"
        " EXISTS (SELECT 1 FROM pg_statistic_ext WHERE stxrelid = $1::oid),"
        " EXISTS (SELECT 1 FROM pg_seclabel WHERE objoid = $1::oid AND classoid = 'pg_class'::regclass)"), {oid});
    if (resultOk(lost.get()) && PQntuples(lost.get()) == 1) {
        QStringList gone;
        if (cell(lost.get(), 0, 0) == u"t") gone << QStringLiteral("column statistics targets and options");
        if (cell(lost.get(), 0, 1) == u"t") gone << QStringLiteral("extended statistics");
        if (cell(lost.get(), 0, 2) == u"t") gone << QStringLiteral("security labels");
        if (!gone.isEmpty()) out << QStringLiteral("-- Not made again: %1.").arg(gone.join(QStringLiteral(", ")));
    }
    out << QString() << QStringLiteral("BEGIN;") << QStringLiteral("DROP MATERIALIZED VIEW %1;").arg(name)
        << QStringLiteral("CREATE MATERIALIZED VIEW %1%2 AS\n%3%4;")
               .arg(name, storage, body, populated ? QString() : QStringLiteral("\nWITH NO DATA"));
    // Indexes with their own options (pg_get_indexdef has them), tablespace, comment and CLUSTER mark.
    const ResultPtr indexes = exec(conn_, QStringLiteral(
        "SELECT pg_get_indexdef(i.indexrelid), format('%I.%I', n.nspname, ic.relname), quote_ident(t.spcname),"
        " obj_description(i.indexrelid, 'pg_class'), i.indisclustered, quote_ident(ic.relname)"
        " FROM pg_index i JOIN pg_class ic ON ic.oid = i.indexrelid JOIN pg_namespace n ON n.oid = ic.relnamespace"
        " LEFT JOIN pg_tablespace t ON t.oid = ic.reltablespace"
        " WHERE i.indrelid = $1::oid ORDER BY i.indexrelid"), {oid});
    for (int r = 0; resultOk(indexes.get()) && r < PQntuples(indexes.get()); ++r) {
        const QString index = cell(indexes.get(), r, 1);
        out << cell(indexes.get(), r, 0) + QLatin1Char(';');
        if (!PQgetisnull(indexes.get(), r, 2))
            out << QStringLiteral("ALTER INDEX %1 SET TABLESPACE %2;").arg(index, cell(indexes.get(), r, 2));
        if (!PQgetisnull(indexes.get(), r, 3))
            out << QStringLiteral("COMMENT ON INDEX %1 IS %2;").arg(index, sqlscript::quoteLiteral(cell(indexes.get(), r, 3)));
        if (cell(indexes.get(), r, 4) == u"t")
            out << QStringLiteral("ALTER MATERIALIZED VIEW %1 CLUSTER ON %2;").arg(name, cell(indexes.get(), r, 5));
    }
    if (!comment.isEmpty()) out << QStringLiteral("COMMENT ON MATERIALIZED VIEW %1 IS %2;").arg(name, sqlscript::quoteLiteral(comment));
    const ResultPtr columnComments = exec(conn_, QStringLiteral(
        "SELECT quote_ident(a.attname), col_description(a.attrelid, a.attnum) FROM pg_attribute a"
        " WHERE a.attrelid = $1::oid AND a.attnum > 0 AND NOT a.attisdropped"
        " AND col_description(a.attrelid, a.attnum) IS NOT NULL ORDER BY a.attnum"), {oid});
    for (int r = 0; resultOk(columnComments.get()) && r < PQntuples(columnComments.get()); ++r)
        out << QStringLiteral("COMMENT ON COLUMN %1.%2 IS %3;")
                   .arg(name, cell(columnComments.get(), r, 0), sqlscript::quoteLiteral(cell(columnComments.get(), r, 1)));
    const ResultPtr grants = exec(conn_, QStringLiteral(
        "SELECT a.privilege_type, CASE WHEN a.grantee = 0 THEN 'PUBLIC' ELSE quote_ident(pg_get_userbyid(a.grantee)) END,"
        " a.is_grantable FROM pg_class c, aclexplode(c.relacl) a WHERE c.oid = $1::oid AND a.grantee <> c.relowner"
        " ORDER BY 2, 1"), {oid});
    for (int r = 0; resultOk(grants.get()) && r < PQntuples(grants.get()); ++r)
        out << QStringLiteral("GRANT %1 ON %2 TO %3%4;")
                   .arg(cell(grants.get(), r, 0), name, cell(grants.get(), r, 1),
                        cell(grants.get(), r, 2) == u"t" ? QStringLiteral(" WITH GRANT OPTION") : QString());
    const ResultPtr columnGrants = exec(conn_, QStringLiteral(
        "SELECT a.privilege_type, quote_ident(att.attname),"
        " CASE WHEN a.grantee = 0 THEN 'PUBLIC' ELSE quote_ident(pg_get_userbyid(a.grantee)) END, a.is_grantable"
        " FROM pg_class c JOIN pg_attribute att ON att.attrelid = c.oid, aclexplode(att.attacl) a"
        " WHERE c.oid = $1::oid AND att.attnum > 0 AND NOT att.attisdropped AND a.grantee <> c.relowner"
        " ORDER BY 3, 1, att.attnum"), {oid});
    for (int r = 0; resultOk(columnGrants.get()) && r < PQntuples(columnGrants.get()); ++r)
        out << QStringLiteral("GRANT %1 (%2) ON %3 TO %4%5;")
                   .arg(cell(columnGrants.get(), r, 0), cell(columnGrants.get(), r, 1), name, cell(columnGrants.get(), r, 2),
                        cell(columnGrants.get(), r, 3) == u"t" ? QStringLiteral(" WITH GRANT OPTION") : QString());
    if (!owner.isEmpty()) out << QStringLiteral("ALTER MATERIALIZED VIEW %1 OWNER TO %2;").arg(name, owner);
    out << QStringLiteral("COMMIT;");
    return out.join(QLatin1Char('\n'));
}

TableStructure PgDriver::describeStructure(const TableRef& table) {
    TableStructure out;
    out.table = table;
    const int version = PQserverVersion(conn_);
    const ResultPtr rel = exec(conn_, QStringLiteral(R"(
        SELECT c.oid::text, c.relkind, obj_description(c.oid, 'pg_class'),
               CASE WHEN c.relkind IN ('v', 'm') THEN pg_get_viewdef(c.oid, true) END,
               %1,
               (SELECT s.srvname FROM pg_foreign_table f JOIN pg_foreign_server s ON s.oid = f.ftserver
                WHERE f.ftrelid = c.oid)
        FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
        WHERE n.nspname = $1 AND c.relname = $2
    )").arg(version >= kIdentityVersion ? QStringLiteral("CASE WHEN c.relkind = 'p' THEN pg_get_partkeydef(c.oid) END")
                                        : QStringLiteral("NULL")),
                               {table.schema, table.name});
    if (!resultOk(rel.get()) || PQntuples(rel.get()) != 1) {
        out.error = resultOk(rel.get()) ? QStringLiteral("%1.%2 no longer exists.").arg(table.schema, table.name)
                                        : lastError(conn_);
        return out;
    }
    const QString oid = cell(rel.get(), 0, 0);
    switch (PQgetvalue(rel.get(), 0, 1)[0]) {
    case 'v': out.kind = TableInfo::Kind::View; break;
    case 'm': out.kind = TableInfo::Kind::MaterializedView; break;
    case 'f': out.kind = TableInfo::Kind::Foreign; break;
    default: break;
    }
    out.comment = cell(rel.get(), 0, 2);
    pgsql::DdlParts parts;
    parts.viewDefinition = cell(rel.get(), 0, 3);
    parts.partitionKey = cell(rel.get(), 0, 4);
    out.partitionKey = parts.partitionKey;
    parts.foreignServer = cell(rel.get(), 0, 5);

    const TableDescription described = describeTable(table);
    if (!described.error.isEmpty()) {
        out.error = described.error;
        return out;
    }
    out.columns = described.columns;
    const QString generated = version >= kGeneratedVersion ? QStringLiteral("a.attgenerated = 's'") : QStringLiteral("false");
    const ResultPtr extra = exec(conn_, QStringLiteral(R"(
        SELECT col_description(a.attrelid, a.attnum),
               CASE WHEN %1 THEN pg_get_expr(d.adbin, d.adrelid) END
        FROM pg_attribute a
        LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
        WHERE a.attrelid = $1::oid AND a.attnum > 0 AND NOT a.attisdropped
        ORDER BY a.attnum
    )").arg(generated), {oid});
    if (resultOk(extra.get()) && PQntuples(extra.get()) == out.columns.size()) {
        for (int i = 0; i < out.columns.size(); ++i) {
            out.columns[i].comment = cell(extra.get(), i, 0);
            out.columns[i].expression = cell(extra.get(), i, 1);
        }
    }

    // INCLUDE columns arrived in 11; before that every column is a key column.
    const QString keyCount = version >= kIncludeVersion ? QStringLiteral("i.indnkeyatts") : QStringLiteral("i.indnatts");
    const ResultPtr indexes = exec(conn_, QStringLiteral(R"(
        SELECT ic.relname, am.amname, i.indisunique, i.indisprimary,
               array_to_string(ARRAY(SELECT pg_get_indexdef(i.indexrelid, k, true) ||
                                            CASE WHEN i.indoption[k - 1] & 1 = 1 THEN ' DESC' ELSE '' END
                                     FROM generate_series(1, %1) k ORDER BY k), ', '),
               pg_get_expr(i.indpred, i.indrelid, true),
               pg_get_indexdef(i.indexrelid),
               EXISTS (SELECT 1 FROM pg_constraint con
                       WHERE con.conindid = i.indexrelid AND con.conrelid = i.indrelid
                         AND con.contype IN ('p', 'u', 'x')),
               (SELECT json_agg(a.attname ORDER BY a.attnum) FROM pg_attribute a
                WHERE a.attrelid = i.indrelid AND a.attnum > 0
                  AND (a.attnum = ANY(i.indkey) OR EXISTS (
                       SELECT 1 FROM pg_depend d
                       WHERE d.classid = 'pg_class'::regclass AND d.objid = i.indexrelid
                         AND d.refobjid = i.indrelid AND d.refobjsubid = a.attnum)))
        FROM pg_index i
        JOIN pg_class ic ON ic.oid = i.indexrelid
        JOIN pg_am am ON am.oid = ic.relam
        WHERE i.indrelid = $1::oid
        ORDER BY i.indisprimary DESC, ic.relname
    )").arg(keyCount), {oid});
    if (!resultOk(indexes.get())) {
        out.error = lastError(conn_);
        return out;
    }
    for (int i = 0; i < PQntuples(indexes.get()); ++i) {
        IndexInfo index;
        index.name = cell(indexes.get(), i, 0);
        index.method = cell(indexes.get(), i, 1);
        index.unique = cell(indexes.get(), i, 2) == u"t";
        index.primary = cell(indexes.get(), i, 3) == u"t";
        index.columns = cell(indexes.get(), i, 4);
        index.predicate = cell(indexes.get(), i, 5);
        index.definition = cell(indexes.get(), i, 6);
        index.constraint = cell(indexes.get(), i, 7) == u"t";
        index.uses = jsonNames(cell(indexes.get(), i, 8));
        out.indexes.append(index);
    }

    // 'n' (NOT NULL, stored as a constraint from 18) is already on the column.
    const ResultPtr constraints = exec(conn_, QStringLiteral(R"(
        SELECT conname, contype, pg_get_constraintdef(con.oid, true),
               (SELECT json_agg(a.attname ORDER BY array_position(con.conkey, a.attnum)) FROM pg_attribute a
                WHERE a.attrelid = con.conrelid AND a.attnum = ANY(con.conkey)),
               (SELECT format('%I.%I', n.nspname, c.relname) FROM pg_class c
                JOIN pg_namespace n ON n.oid = c.relnamespace WHERE c.oid = con.confrelid),
               (SELECT json_agg(a.attname ORDER BY array_position(con.confkey, a.attnum)) FROM pg_attribute a
                WHERE a.attrelid = con.confrelid AND a.attnum = ANY(con.confkey)),
               con.confdeltype, con.confupdtype,
               (SELECT json_build_array(n.nspname, c.relname) FROM pg_class c
                JOIN pg_namespace n ON n.oid = c.relnamespace WHERE c.oid = con.confrelid)
        FROM pg_constraint con
        WHERE conrelid = $1::oid AND contype IN ('p', 'u', 'f', 'c', 'x')
        ORDER BY CASE contype WHEN 'p' THEN 0 WHEN 'u' THEN 1 WHEN 'f' THEN 2 WHEN 'c' THEN 3 ELSE 4 END, conname
    )"), {oid});
    if (!resultOk(constraints.get())) {
        out.error = lastError(conn_);
        return out;
    }
    for (int i = 0; i < PQntuples(constraints.get()); ++i) {
        ConstraintInfo constraint;
        constraint.name = cell(constraints.get(), i, 0);
        switch (PQgetvalue(constraints.get(), i, 1)[0]) {
        case 'p': constraint.kind = ConstraintInfo::Kind::PrimaryKey; break;
        case 'u': constraint.kind = ConstraintInfo::Kind::Unique; break;
        case 'f': constraint.kind = ConstraintInfo::Kind::ForeignKey; break;
        case 'x': constraint.kind = ConstraintInfo::Kind::Exclusion; break;
        default: constraint.kind = ConstraintInfo::Kind::Check; break;
        }
        constraint.definition = cell(constraints.get(), i, 2);
        constraint.columns = jsonNames(cell(constraints.get(), i, 3));
        if (constraint.kind == ConstraintInfo::Kind::ForeignKey) {
            constraint.references = cell(constraints.get(), i, 4);
            constraint.referencedColumns = jsonNames(cell(constraints.get(), i, 5));
            constraint.onDelete = referentialAction(cell(constraints.get(), i, 6));
            constraint.onUpdate = referentialAction(cell(constraints.get(), i, 7));
            const QStringList target = jsonNames(cell(constraints.get(), i, 8));
            constraint.target = {target.value(0), target.value(1)};
        }
        out.constraints.append(constraint);
    }

    // Foreign keys elsewhere that point at this table, by the columns they point at.
    const ResultPtr referrers = exec(conn_, QStringLiteral(R"(
        SELECT con.conname,
               (SELECT format('%I.%I', n.nspname, c.relname) FROM pg_class c
                JOIN pg_namespace n ON n.oid = c.relnamespace WHERE c.oid = con.conrelid),
               pg_get_constraintdef(con.oid, true),
               (SELECT json_agg(a.attname ORDER BY a.attnum) FROM pg_attribute a
                WHERE a.attrelid = con.confrelid AND a.attnum = ANY(con.confkey)),
               (SELECT json_build_array(n.nspname, c.relname) FROM pg_class c
                JOIN pg_namespace n ON n.oid = c.relnamespace WHERE c.oid = con.conrelid)
        FROM pg_constraint con
        WHERE con.confrelid = $1::oid AND con.contype = 'f'
        ORDER BY 2, 1
    )"), {oid});
    if (resultOk(referrers.get())) {
        for (int i = 0; i < PQntuples(referrers.get()); ++i) {
            ConstraintInfo ref;
            ref.kind = ConstraintInfo::Kind::ForeignKey;
            ref.name = cell(referrers.get(), i, 0);
            ref.table = cell(referrers.get(), i, 1);
            ref.definition = cell(referrers.get(), i, 2);
            ref.columns = jsonNames(cell(referrers.get(), i, 3));
            const QStringList from = jsonNames(cell(referrers.get(), i, 4));
            ref.from = {from.value(0), from.value(1)};
            out.referencedBy.append(ref);
        }
    }

    // Triggers it defines (not the ones constraints make), each in parts and whole.
    const ResultPtr triggers = exec(conn_, QStringLiteral(
        "SELECT t.tgname, t.tgenabled <> 'D', pg_get_triggerdef(t.oid), "
        "  CASE WHEN t.tgtype & 2 = 2 THEN 'BEFORE' WHEN t.tgtype & 64 = 64 THEN 'INSTEAD OF' ELSE 'AFTER' END, "
        "  t.tgtype & 1 = 1, concat_ws(' OR ', CASE WHEN t.tgtype & 4 = 4 THEN 'INSERT' END, "
        "    CASE WHEN t.tgtype & 16 = 16 THEN 'UPDATE' END, CASE WHEN t.tgtype & 8 = 8 THEN 'DELETE' END, "
        "    CASE WHEN t.tgtype & 32 = 32 THEN 'TRUNCATE' END), "
        "  p.pronamespace::regnamespace::text || '.' || p.proname, "
        "  substring(pg_get_triggerdef(t.oid) from 'WHEN \\((.*)\\) EXECUTE') "
        "FROM pg_trigger t JOIN pg_proc p ON p.oid = t.tgfoid "
        "WHERE t.tgrelid = (quote_ident($1) || '.' || quote_ident($2))::regclass AND NOT t.tgisinternal "
        "ORDER BY t.tgname"),
        {table.schema, table.name});
    if (resultOk(triggers.get())) {
        for (int i = 0; i < PQntuples(triggers.get()); ++i) {
            TriggerInfo t;
            t.name = cell(triggers.get(), i, 0);
            t.enabled = cell(triggers.get(), i, 1) == u"t";
            t.definition = cell(triggers.get(), i, 2);
            t.timing = cell(triggers.get(), i, 3);
            t.forEachRow = cell(triggers.get(), i, 4) == u"t";
            t.events = cell(triggers.get(), i, 5).split(QStringLiteral(" OR "), Qt::SkipEmptyParts);
            t.function = cell(triggers.get(), i, 6);
            t.condition = cell(triggers.get(), i, 7);
            out.triggers.append(t);
        }
    }

    out.ddl = pgsql::tableDdl(out, parts, keywords());
    return out;
}

// Four queries, all on the worker: a big database answers in well under a second.
Catalog PgDriver::loadCatalog() {
    Catalog out;
    const ResultPtr schemas = exec(conn_, QStringLiteral(R"(
        SELECT nspname FROM pg_namespace
        WHERE nspname NOT LIKE 'pg\_%' AND nspname <> 'information_schema' AND has_schema_privilege(oid, 'USAGE')
        ORDER BY nspname
    )"));
    if (!resultOk(schemas.get())) {
        out.error = lastError(conn_);
        return out;
    }
    for (int i = 0; i < PQntuples(schemas.get()); ++i) out.schemas.append(cell(schemas.get(), i, 0));

    const ResultPtr columns = exec(conn_, QStringLiteral(R"(
        SELECT n.nspname, c.relname, c.relkind, a.attname, format_type(a.atttypid, a.atttypmod),
               EXISTS (SELECT 1 FROM pg_index i WHERE i.indrelid = c.oid AND i.indisprimary AND a.attnum = ANY (i.indkey))
        FROM pg_class c
        JOIN pg_namespace n ON n.oid = c.relnamespace
        LEFT JOIN pg_attribute a ON a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped
        WHERE c.relkind IN ('r', 'p', 'v', 'm', 'f') AND NOT c.relispartition
          AND n.nspname NOT LIKE 'pg\_%' AND n.nspname <> 'information_schema'
          AND has_schema_privilege(n.oid, 'USAGE')
        ORDER BY n.nspname, c.relname, a.attnum
    )"));
    if (!resultOk(columns.get())) {
        out.error = lastError(conn_);
        return out;
    }
    for (int i = 0; i < PQntuples(columns.get()); ++i) {
        const TableRef ref{cell(columns.get(), i, 0), cell(columns.get(), i, 1)};
        if (out.tables.isEmpty() || !(out.tables.last().ref == ref)) {
            CatalogTable table;
            table.ref = ref;
            switch (PQgetvalue(columns.get(), i, 2)[0]) {
            case 'v': table.kind = TableInfo::Kind::View; break;
            case 'm': table.kind = TableInfo::Kind::MaterializedView; break;
            case 'f': table.kind = TableInfo::Kind::Foreign; break;
            default: break;
            }
            out.tables.append(table);
        }
        if (!PQgetisnull(columns.get(), i, 3))
            out.tables.last().columns.append(
                {cell(columns.get(), i, 3), cell(columns.get(), i, 4), PQgetvalue(columns.get(), i, 5)[0] == 't'});
    }

    // Callable functions only: not the ones behind operators, type I/O or triggers.
    const ResultPtr functions = exec(conn_, QStringLiteral(R"(
        SELECT n.nspname, p.proname, pg_get_function_arguments(p.oid), pg_get_function_result(p.oid)
        FROM pg_proc p
        JOIN pg_namespace n ON n.oid = p.pronamespace
        JOIN pg_type rt ON rt.oid = p.prorettype
        WHERE (n.nspname = 'pg_catalog' OR (n.nspname NOT LIKE 'pg\_%' AND n.nspname <> 'information_schema'))
          AND p.proname NOT LIKE '\_%'
          AND rt.typname NOT IN ('internal', 'cstring', 'trigger', 'event_trigger', 'language_handler',
                                 'fdw_handler', 'index_am_handler', 'tsm_handler', 'table_am_handler')
          AND NOT EXISTS (SELECT 1 FROM pg_type t WHERE t.oid = ANY(p.proargtypes)
                          AND t.typname IN ('internal', 'cstring'))
          AND NOT EXISTS (SELECT 1 FROM pg_operator o WHERE o.oprcode = p.oid)
          AND has_function_privilege(p.oid, 'EXECUTE')
          AND %1
        ORDER BY p.proname, n.nspname = 'pg_catalog' DESC, p.pronargs
    )").arg(PQserverVersion(conn_) >= 110000 ? QStringLiteral("p.prokind <> 'p'")  // a procedure runs with CALL, not in an expression
                                             : QStringLiteral("true")));
    if (resultOk(functions.get())) {
        for (int i = 0; i < PQntuples(functions.get()); ++i)
            out.functions.append({cell(functions.get(), i, 0), cell(functions.get(), i, 1), cell(functions.get(), i, 2),
                                  cell(functions.get(), i, 3)});
    }

    // The sidebar's routines: trigger functions, and procedures (11 and later).
    const bool procedures = PQserverVersion(conn_) >= 110000;
    const ResultPtr routines = exec(conn_, QStringLiteral(R"(
        SELECT n.nspname, p.proname, pg_get_function_arguments(p.oid), COALESCE(pg_get_function_result(p.oid), ''), %1
        FROM pg_proc p
        JOIN pg_namespace n ON n.oid = p.pronamespace
        WHERE n.nspname NOT LIKE 'pg\_%' AND n.nspname <> 'information_schema'
          AND (p.prorettype = 'trigger'::regtype OR %1 = 'p')
          AND has_schema_privilege(n.oid, 'USAGE')
        ORDER BY 1, 2
    )").arg(procedures ? QStringLiteral("p.prokind") : QStringLiteral("'f'::\"char\"")));
    if (resultOk(routines.get())) {
        for (int i = 0; i < PQntuples(routines.get()); ++i) {
            const CatalogFunction routine{cell(routines.get(), i, 0), cell(routines.get(), i, 1), cell(routines.get(), i, 2),
                                          cell(routines.get(), i, 3)};
            if (cell(routines.get(), i, 4) == u"p") out.procedures.append(routine);
            else out.triggerFunctions.append(routine);
        }
    }
    // Sequences (pg_sequence arrived in 10) with the column that owns each.
    if (PQserverVersion(conn_) >= 100000) {
        const ResultPtr sequences = exec(conn_, QStringLiteral(R"(
            SELECT n.nspname, c.relname,
                   COALESCE((SELECT tc.relname || '.' || a.attname FROM pg_depend d
                             JOIN pg_class tc ON tc.oid = d.refobjid
                             JOIN pg_attribute a ON a.attrelid = d.refobjid AND a.attnum = d.refobjsubid
                             WHERE d.classid = 'pg_class'::regclass AND d.objid = c.oid AND d.deptype IN ('a', 'i') LIMIT 1),
                            format_type(s.seqtypid, NULL))
            FROM pg_class c
            JOIN pg_namespace n ON n.oid = c.relnamespace
            JOIN pg_sequence s ON s.seqrelid = c.oid
            WHERE c.relkind = 'S' AND n.nspname NOT LIKE 'pg\_%' AND n.nspname <> 'information_schema'
              AND has_schema_privilege(n.oid, 'USAGE')
            ORDER BY 1, 2
        )"));
        if (resultOk(sequences.get()))
            for (int i = 0; i < PQntuples(sequences.get()); ++i)
                out.sequences.append({cell(sequences.get(), i, 0), cell(sequences.get(), i, 1), cell(sequences.get(), i, 2)});
    }
    // Types: enums, domains, standalone composites and ranges (not the row type every table has).
    const ResultPtr userTypes = exec(conn_, QStringLiteral(R"(
        SELECT n.nspname, t.typname,
               CASE t.typtype WHEN 'e' THEN 'enum' WHEN 'd' THEN 'domain' WHEN 'c' THEN 'composite' ELSE 'range' END
        FROM pg_type t
        JOIN pg_namespace n ON n.oid = t.typnamespace
        WHERE t.typtype IN ('e', 'd', 'c', 'r')
          AND (t.typtype <> 'c' OR EXISTS (SELECT 1 FROM pg_class c WHERE c.oid = t.typrelid AND c.relkind = 'c'))
          AND n.nspname NOT LIKE 'pg\_%' AND n.nspname <> 'information_schema'
          AND has_schema_privilege(n.oid, 'USAGE')
        ORDER BY 1, 2
    )"));
    if (resultOk(userTypes.get()))
        for (int i = 0; i < PQntuples(userTypes.get()); ++i)
            out.userTypes.append({cell(userTypes.get(), i, 0), cell(userTypes.get(), i, 1), cell(userTypes.get(), i, 2)});

    // For JOIN … ON suggestions: every foreign key between tables the user can see.
    const ResultPtr keys = exec(conn_, QStringLiteral(R"(
        SELECT con.conname, fn.nspname, fc.relname, tn.nspname, tc.relname,
               (SELECT json_agg(a.attname ORDER BY array_position(con.conkey, a.attnum)) FROM pg_attribute a
                WHERE a.attrelid = con.conrelid AND a.attnum = ANY(con.conkey)),
               (SELECT json_agg(a.attname ORDER BY array_position(con.confkey, a.attnum)) FROM pg_attribute a
                WHERE a.attrelid = con.confrelid AND a.attnum = ANY(con.confkey))
        FROM pg_constraint con
        JOIN pg_class fc ON fc.oid = con.conrelid JOIN pg_namespace fn ON fn.oid = fc.relnamespace
        JOIN pg_class tc ON tc.oid = con.confrelid JOIN pg_namespace tn ON tn.oid = tc.relnamespace
        WHERE con.contype = 'f' AND has_schema_privilege(fn.oid, 'USAGE') AND has_schema_privilege(tn.oid, 'USAGE')
        ORDER BY 2, 3, 1
    )"));
    if (resultOk(keys.get())) {
        for (int i = 0; i < PQntuples(keys.get()); ++i)
            out.foreignKeys.append({cell(keys.get(), i, 0), {cell(keys.get(), i, 1), cell(keys.get(), i, 2)},
                                    jsonNames(cell(keys.get(), i, 5)), {cell(keys.get(), i, 3), cell(keys.get(), i, 4)},
                                    jsonNames(cell(keys.get(), i, 6))});
    }
    out.searchPath = searchPath();

    // The database's own types, for the column type menu.
    const ResultPtr types = exec(conn_, QStringLiteral(
        "SELECT format_type(t.oid, NULL) FROM pg_type t JOIN pg_namespace n ON n.oid = t.typnamespace "
        "WHERE t.typtype IN ('d', 'e') AND n.nspname NOT IN ('pg_catalog', 'information_schema') ORDER BY 1"));
    if (resultOk(types.get()))
        for (int i = 0; i < PQntuples(types.get()); ++i) out.types.append(cell(types.get(), i, 0));
    const ResultPtr words = exec(conn_, QStringLiteral("SELECT word, catcode FROM pg_get_keywords() ORDER BY word"));
    if (resultOk(words.get())) {
        for (int i = 0; i < PQntuples(words.get()); ++i) {
            out.keywords.append(cell(words.get(), i, 0));
            if (cell(words.get(), i, 1) != u"U") out.reserved.insert(cell(words.get(), i, 0));
        }
    }
    return out;
}

// The schemas an unqualified name is looked up in, in order, as this session has them.
QStringList PgDriver::searchPath() {
    if (!conn_ || PQtransactionStatus(conn_) == PQTRANS_INERROR) return {};  // an aborted transaction can't answer
    const StatementLog::As meta(StatementLog::Kind::Meta);
    const ResultPtr result = exec(conn_, QStringLiteral("SELECT to_json(current_schemas(true))::text"));
    return resultOk(result.get()) && PQntuples(result.get()) == 1 ? jsonNames(cell(result.get(), 0, 0)) : QStringList();
}

// Names that need quotes in DDL, the same set the server's quote_ident uses.
const QSet<QString>& PgDriver::keywords() {
    if (!keywords_.isEmpty()) return keywords_;
    const StatementLog::As meta(StatementLog::Kind::Meta);
    const ResultPtr result = exec(conn_, QStringLiteral("SELECT word FROM pg_get_keywords() WHERE catcode <> 'U'"));
    if (resultOk(result.get()))
        for (int i = 0; i < PQntuples(result.get()); ++i) keywords_.insert(cell(result.get(), i, 0));
    return keywords_;
}

// Single-row mode keeps memory flat however big the table is. Stopping early
// cancels the statement, since the server would otherwise send every row.
QString PgDriver::readTable(const PageRequest& request, const RowSink& sink) {
    applySettings();
    // An export streams as one statement, so the timeout would cut long ones off.
    const int timeout = SessionDefaults::instance().statementTimeoutMs();
    if (timeout > 0) {
        const StatementLog::As meta(StatementLog::Kind::Meta);
        exec(conn_, QStringLiteral("SET statement_timeout = 0"));
    }
    const QString error = streamTable(request, sink);
    if (timeout > 0) {
        const StatementLog::As meta(StatementLog::Kind::Meta);
        exec(conn_, QStringLiteral("SET statement_timeout = %1").arg(timeout));
    }
    return error;
}

QString PgDriver::streamTable(const PageRequest& request, const RowSink& sink) {
    const pgsql::Statement statement = pgsql::pageStatement(request);
    std::vector<QByteArray> storage;
    std::vector<const char*> values;
    for (const QString& param : statement.params) {
        storage.push_back(param.toUtf8());
        values.push_back(param.isNull() ? nullptr : storage.back().constData());
    }
    logSent(conn_, statement.sql, statement.params);
    if (!PQsendQueryParams(conn_, statement.sql.toUtf8().constData(), int(values.size()), nullptr, values.data(),
                           nullptr, nullptr, 0))
        return lastError(conn_);
    PQsetSingleRowMode(conn_);

    QString error;
    bool stopped = false;
    QList<Row> batch;
    batch.reserve(kExportBatch);
    while (PGresult* raw = PQgetResult(conn_)) {
        const ResultPtr result(raw);
        const ExecStatusType status = PQresultStatus(raw);
        if (status == PGRES_SINGLE_TUPLE) {
            if (stopped) continue;  // draining after a cancel
            appendRows(raw, &batch, kExportBatch);
            if (batch.size() < kExportBatch) continue;
            if (!sink(batch)) {
                stopped = true;
                cancel();
            }
            batch.clear();
        } else if (status != PGRES_TUPLES_OK && !stopped) {
            error = explainLost(conn_, QString::fromUtf8(PQresultErrorMessage(raw)).trimmed());
        }
    }
    if (!stopped && error.isEmpty() && !batch.isEmpty()) sink(batch);
    return error;
}

PageResult PgDriver::fetchPage(const PageRequest& request) {
    applySettings();
    PageResult out;
    out.page = request.page;
    out.generation = request.generation;

    QElapsedTimer timer;
    timer.start();
    const pgsql::Statement statement = pgsql::pageStatement(request);
    const ResultPtr result = exec(conn_, statement.sql, statement.params);
    out.elapsedMs = int(timer.elapsed());
    if (!resultOk(result.get())) {
        out.error = lastError(conn_);
        return out;
    }

    const int rows = PQntuples(result.get());
    const int columns = PQnfields(result.get());
    out.rows.reserve(rows);
    for (int r = 0; r < rows; ++r) {
        Row row;
        row.reserve(columns);
        for (int c = 0; c < columns; ++c) row.append(cell(result.get(), r, c));
        out.rows.append(std::move(row));
    }
    return out;
}

// Outside any transaction, so neither our cursors nor the user's ROLLBACK are touched.
void PgDriver::applySettings() {
    if (!conn_ || pendingSettings_.isEmpty() || PQtransactionStatus(conn_) != PQTRANS_IDLE) return;
    const StatementLog::As meta(StatementLog::Kind::Meta);
    for (const QString& sql : std::as_const(pendingSettings_)) exec(conn_, sql);
    pendingSettings_.clear();
}

void PgDriver::closeCursors() {
    endReading(false);
    lost_.clear();
}

// Held cursors live outside any transaction; the rest only inside the user's.
// In an aborted one nothing can be closed, so the held ones wait for next time.
void PgDriver::endReading(bool keepHeld) {
    if (!conn_) return;
    const StatementLog::Quiet housekeeping;  // closing results isn't a statement of the user's
    if (!unsettled_.isEmpty()) {
        // Closed before its commit, so the server never reads the rest in.
        if (keepHeld) settleCursor();
        else exec(conn_, QStringLiteral("CLOSE ") + pgsql::quoteIdent(std::exchange(unsettled_, QString())));
    }
    if (ownTransaction_) {
        // A failed transaction turns COMMIT into a rollback.
        exec(conn_, QStringLiteral("COMMIT"));
        ownTransaction_ = false;
    }
    const PGTransactionStatusType status = PQtransactionStatus(conn_);
    QStringList kept;
    for (const QString& cursor : std::as_const(cursors_)) {
        const bool held = held_.contains(cursor);
        if (held && (keepHeld || status == PQTRANS_INERROR)) {
            kept.append(cursor);
            continue;
        }
        if (held || status == PQTRANS_INTRANS) exec(conn_, QStringLiteral("CLOSE ") + pgsql::quoteIdent(cursor));
        held_.remove(cursor);
        cursorQueries_.remove(cursor);
    }
    cursors_ = kept;
}

// Held cursors close whenever; one in the user's transaction only while it's healthy.
// In an aborted one it's left for the next closeCursors().
void PgDriver::closeCursor(const QString& cursor) {
    lost_.remove(cursor);
    if (!conn_ || !cursors_.contains(cursor)) return;
    const StatementLog::Quiet housekeeping;
    if (unsettled_ == cursor) {
        // Closed before its commit, so the server never reads the rest in.
        unsettled_.clear();
        exec(conn_, QStringLiteral("CLOSE ") + pgsql::quoteIdent(cursor));
        forgetCursor(cursor);
        if (ownTransaction_) {
            exec(conn_, QStringLiteral("COMMIT"));
            ownTransaction_ = false;
        }
        return;
    }
    if (!unsettled_.isEmpty()) settle();  // the last result reads the rest in first
    const PGTransactionStatusType status = PQtransactionStatus(conn_);
    if (status == PQTRANS_INERROR || status == PQTRANS_ACTIVE) return;
    if (held_.contains(cursor) || status == PQTRANS_INTRANS) exec(conn_, QStringLiteral("CLOSE ") + pgsql::quoteIdent(cursor));
    forgetCursor(cursor);
}

bool PgDriver::settle() {
    if (unsettled_.isEmpty()) return true;
    const StatementLog::Quiet settling;  // the COMMIT that reads the rest in, part of its statement
    return settleCursor().isEmpty();
}

// The commit runs the rest of the query into the held cursor. The server doesn't
// time a COMMIT, so the session's statement_timeout is kept here instead. An error
// or a cancel there loses the rest, as it would without a cursor.
QString PgDriver::settleCursor(QueryResult* out) {
    const QString cursor = std::exchange(unsettled_, QString());
    if (!conn_ || !ownTransaction_ || cursor.isEmpty()) return {};
    qint64 timeoutMs = 0;
    {
        const StatementLog::Quiet quiet;
        const ResultPtr setting = exec(conn_, QStringLiteral("SELECT setting FROM pg_settings WHERE name = 'statement_timeout'"));
        if (resultOk(setting.get()) && PQntuples(setting.get()) == 1) timeoutMs = cell(setting.get(), 0, 0).toLongLong();
    }
    ownTransaction_ = false;
    QString error;
    bool timedOut = false;
    if (!PQsendQuery(conn_, "COMMIT")) {
        error = lastError(conn_);
    } else {
        const pg_usec_time_t deadline = timeoutMs > 0 ? PQgetCurrentTimeUSec() + timeoutMs * 1000 : -1;
        while (PQisBusy(conn_)) {
            const int ready = PQsocketPoll(PQsocket(conn_), 1, 0, timedOut ? -1 : deadline);
            if (ready == 0) {
                timedOut = true;
                cancel();
                continue;
            }
            if (ready < 0 || !PQconsumeInput(conn_)) break;
        }
        while (PGresult* raw = PQgetResult(conn_)) {
            const ResultPtr result(raw);
            if (resultOk(raw) || !error.isEmpty()) continue;
            error = explainLost(conn_, QString::fromUtf8(PQresultErrorMessage(raw)).trimmed());
            if (out) readError(conn_, raw, out);
        }
        if (error.isEmpty() && PQstatus(conn_) != CONNECTION_OK) error = lastError(conn_);
    }
    if (error.isEmpty()) return {};
    if (timedOut)
        error = QCoreApplication::translate("PgDriver", "Reading the rest of these results took longer than the statement "
                                                        "timeout (%1 ms), so it was stopped.").arg(timeoutMs);
    forgetCursor(cursor);
    if (out) {
        if (timedOut) out->error = out->errorMessage = error;
        else if (out->error.isEmpty()) out->error = error;
        out->cursor.clear();
        out->hasMore = false;
    } else {
        lost_.insert(cursor, timedOut ? error
                                      : QCoreApplication::translate("PgDriver", "The rest of these results couldn't be read: %1").arg(error));
    }
    return error;
}

void PgDriver::forgetCursor(const QString& cursor) {
    cursors_.removeAll(cursor);
    cursorQueries_.remove(cursor);
    held_.remove(cursor);
}

void PgDriver::finishCursor(const QString& cursor) {
    const StatementLog::Quiet housekeeping;
    exec(conn_, QStringLiteral("CLOSE ") + pgsql::quoteIdent(cursor));
    forgetCursor(cursor);
    if (ownTransaction_) {
        exec(conn_, QStringLiteral("COMMIT"));
        ownTransaction_ = false;
    }
}

// The FETCH does the cursor's work, so it's what another session's process list
// shows; the query it reads from rides along in a comment, so that list says what's running.
namespace {
constexpr int kFetchCommentChars = 900;  // inside Postgres's usual 1024-byte activity text
QString fetchComment(const QString& sql) {
    QString text = sql.simplified();
    if (text.size() > kFetchCommentChars) text = text.left(kFetchCommentChars) + QStringLiteral("…");
    // Postgres nests block comments, so neither end can appear inside.
    text.replace(QStringLiteral("*/"), QStringLiteral("* /")).replace(QStringLiteral("/*"), QStringLiteral("/ *"));
    return text.isEmpty() ? QString() : QStringLiteral(" /* ") + text + QStringLiteral(" */");
}
}  // namespace

QueryResult PgDriver::fetchRows(const QString& cursor, int limit) {
    QueryResult out;
    // More of a statement already logged: its FETCH is the cursor's housekeeping.
    const StatementLog::Quiet reading;
    const ResultPtr result = exec(conn_, QStringLiteral("FETCH FORWARD %1 FROM %2").arg(limit).arg(pgsql::quoteIdent(cursor)) +
                                             fetchComment(cursorQueries_.value(cursor)));
    if (!resultOk(result.get())) {
        if (result) readError(conn_, result.get(), &out);  // a runtime error, like a division by zero
        else out.error = lastError(conn_);
        if (ownTransaction_) {
            const StatementLog::Quiet housekeeping;
            exec(conn_, QStringLiteral("ROLLBACK"));
            ownTransaction_ = false;
        }
        if (PQtransactionStatus(conn_) == PQTRANS_IDLE) {
            forgetCursor(cursor);  // outside a transaction only this one is lost
        } else {
            // The user's transaction is aborted, and every cursor declared in it.
            QStringList kept;
            for (const QString& c : std::as_const(cursors_)) {
                if (held_.contains(c) && c != cursor) kept.append(c);
                else cursorQueries_.remove(c);
            }
            held_.remove(cursor);
            cursors_ = kept;
        }
        return out;
    }
    out.columns = columnsOf(result.get());
    appendRows(result.get(), &out.rows, limit);
    out.cursor = cursor;
    out.hasMore = out.rows.size() == limit;
    if (!out.hasMore) {
        out.cursor.clear();
        finishCursor(cursor);
    }
    return out;
}

// A parameter the server can't give a type, like :x IS NULL or SELECT :x || 'a',
// goes again as text. It's refused before anything runs, so trying again is safe.
QString PgDriver::execute(const QString& sql) {
    if (!conn_) return QStringLiteral("Not connected");
    const ResultPtr r = exec(conn_, sql);
    if (resultOk(r.get()) || PQresultStatus(r.get()) == PGRES_EMPTY_QUERY) return {};
    const QString message = explainLost(conn_, QString::fromUtf8(PQresultErrorMessage(r.get())).trimmed());
    return message.isEmpty() ? lastError(conn_) : message;
}

// The data goes as it comes, so a file of any size streams through.
QString PgDriver::copyIn(const QString& sql, const std::function<int(QByteArray& chunk)>& next) {
    if (!conn_) return QStringLiteral("Not connected");
    {
        const ResultPtr started = exec(conn_, sql);
        if (PQresultStatus(started.get()) != PGRES_COPY_IN) {
            const QString message = explainLost(conn_, QString::fromUtf8(PQresultErrorMessage(started.get())).trimmed());
            return message.isEmpty() ? lastError(conn_) : message;
        }
    }
    QString error;
    bool abandoned = false;
    QByteArray chunk;
    while (true) {
        chunk.clear();
        const int step = next(chunk);
        if (step < 0) {
            abandoned = true;
            break;
        }
        if (!chunk.isEmpty() && PQputCopyData(conn_, chunk.constData(), int(chunk.size())) != 1) {
            error = lastError(conn_);
            break;
        }
        if (step == 0) break;
    }
    PQputCopyEnd(conn_, abandoned || !error.isEmpty() ? "abandoned" : nullptr);
    // The server's verdict, then whatever follows it.
    while (PGresult* r = PQgetResult(conn_)) {
        const ResultPtr owned(r);
        if (PQresultStatus(r) != PGRES_COMMAND_OK && error.isEmpty() && !abandoned)
            error = explainLost(conn_, QString::fromUtf8(PQresultErrorMessage(r)).trimmed());
    }
    return abandoned && error.isEmpty() ? QStringLiteral("Stopped") : error;
}

// "NOTICE:  text", then DETAIL and HINT when the server sent them, as psql shows it.
void PgDriver::onNotice(void* driver, const PGresult* result) {
    const auto field = [result](int code) { return QString::fromUtf8(PQresultErrorField(result, code)); };
    QString text = field(PG_DIAG_SEVERITY) + QStringLiteral(":  ") + field(PG_DIAG_MESSAGE_PRIMARY);
    if (const QString detail = field(PG_DIAG_MESSAGE_DETAIL); !detail.isEmpty()) text += QStringLiteral("\nDETAIL:  ") + detail;
    if (const QString hint = field(PG_DIAG_MESSAGE_HINT); !hint.isEmpty()) text += QStringLiteral("\nHINT:  ") + hint;
    static_cast<PgDriver*>(driver)->notices_.append(text);
}

QueryResult PgDriver::runStatement(const QString& sql, int limit, const Row& params) {
    constexpr unsigned kTextOid = 25;
    static const QRegularExpression which(QStringLiteral(R"(parameter \$(\d+))"));
    QList<unsigned> types(params.size(), 0);
    // The session is read-only by a setting the editor could turn off; that's refused here.
    if (readOnly_ && sqlscript::undoesReadOnly(sql)) {
        QueryResult refused;
        refused.error = refused.errorMessage =
            QStringLiteral("This connection is read-only, so statements that change read-only mode or start a READ WRITE "
                           "transaction aren't sent. Turn Read-only off in the connection's settings to write.");
        return refused;
    }
    while (true) {
        notices_.clear();
        QueryResult out = runTyped(sql, limit, params, types);
        out.notices = notices_;
        if (out.errorCode != QLatin1String("42P18")) return out;
        const int n = which.match(out.errorMessage).captured(1).toInt();
        if (n < 1 || n > types.size() || types[n - 1] == kTextOid) return out;
        types[n - 1] = kTextOid;
    }
}

QueryResult PgDriver::runTyped(const QString& sql, int limit, const Row& params, const QList<unsigned>& types) {
    QElapsedTimer timer;
    timer.start();
    QueryResult out;

    if (!unsettled_.isEmpty()) settle();  // the last result reads the rest in first
    applySettings();
    const QString keyword = sqlscript::firstKeyword(sql);
    const bool readsRows = keyword == u"SELECT" || keyword == u"WITH" || keyword == u"VALUES" || keyword == u"TABLE";
    if (readsRows) {
        // Outside the user's own transaction the cursor is WITH HOLD: once the first
        // page is read the transaction commits and the server keeps the rest, so
        // nothing holds locks or a snapshot while the results sit open. Inside the
        // user's transaction it lives as long as that transaction does.
        const bool idle = PQtransactionStatus(conn_) == PQTRANS_IDLE;
        // The console shows the statement once, as written; the transaction, savepoint,
        // cursor and first FETCH around it would be six lines for every SELECT.
        std::optional<StatementLog::Quiet> wrapping(std::in_place);
        if (idle) {
            exec(conn_, QStringLiteral("BEGIN"));
            ownTransaction_ = true;
        }
        // Some SELECT-shaped statements can't be cursors, like SELECT INTO, a
        // data-changing WITH or (held) FOR UPDATE. The savepoint keeps earlier cursors
        // alive when one fails.
        exec(conn_, QStringLiteral("SAVEPOINT rowan_cursor"));
        const QString cursor = QStringLiteral("rowan_c%1").arg(++nextCursor_);
        const ResultPtr declared =
            exec(conn_, QStringLiteral("DECLARE %1 NO SCROLL CURSOR %2FOR %3")
                            .arg(pgsql::quoteIdent(cursor), idle ? QStringLiteral("WITH HOLD ") : QString(), sql),
                 params, types);
        if (resultOk(declared.get())) {
            exec(conn_, QStringLiteral("RELEASE SAVEPOINT rowan_cursor"));
            wrapping.reset();
            logSent(conn_, sql, params);
            wrapping.emplace();
            cursors_.append(cursor);
            cursorQueries_.insert(cursor, sql);
            if (idle) held_.insert(cursor);
            out = fetchRows(cursor, limit);
            wrapping.reset();
            findSource(&out);  // still in the transaction, so it sees what the query saw
            if (out.hasMore && ownTransaction_) {
                // Committing reads the whole result in, so a deferred caller shows the
                // first page before settle() does it.
                unsettled_ = cursor;
                if (!deferSettle_) {
                    const StatementLog::Quiet settling;
                    settleCursor(&out);
                }
            }
            out.elapsedMs = int(timer.elapsed());
            return out;
        }
        exec(conn_, QStringLiteral("ROLLBACK TO SAVEPOINT rowan_cursor"));
        exec(conn_, QStringLiteral("RELEASE SAVEPOINT rowan_cursor"));
        if (ownTransaction_) {
            exec(conn_, QStringLiteral("COMMIT"));
            ownTransaction_ = false;
        }
    }

    endReading(true);  // this statement must not run inside a transaction held for reading
    applySettings();
    out = runPlain(sql, limit, params, types);
    out.elapsedMs = int(timer.elapsed());
    if (!readsRows) sources_.clear();  // a statement that changes things may change a table's shape
    findSource(&out);
    return out;
}

// Whether the rows can be edited, and where they'd go: every column the query took
// from a table took it from one table, a real one, whose primary key is in the result.
// Runs after the statement, in its transaction; a savepoint keeps a failure from
// spoiling the user's own transaction.
void PgDriver::findSource(QueryResult* out) {
    if (!out->error.isEmpty() || out->columns.isEmpty()) return;
    const StatementLog::As meta(StatementLog::Kind::Meta);
    unsigned oid = 0;
    for (const ColumnInfo& column : std::as_const(out->columns)) {
        if (!column.sourceTable) continue;
        if (oid && column.sourceTable != oid) {
            out->readOnly = QStringLiteral("These rows come from more than one table, so they can't be edited.");
            return;
        }
        oid = column.sourceTable;
    }
    if (!oid) {
        out->readOnly = QStringLiteral("These rows were computed by the query, not read from a table, so they can't be edited.");
        return;
    }
    auto found = sources_.constFind(oid);
    if (found == sources_.constEnd()) {
        Source source;
        const bool inside = PQtransactionStatus(conn_) != PQTRANS_IDLE;
        if (inside) {
            const StatementLog::Quiet housekeeping;
            exec(conn_, QStringLiteral("SAVEPOINT rowan_source"));
        }
        bool ok = false;
        const ResultPtr rel = exec(conn_, QStringLiteral("SELECT n.nspname, c.relname, c.relkind FROM pg_class c"
                                                         " JOIN pg_namespace n ON n.oid = c.relnamespace WHERE c.oid = $1"),
                                   {QString::number(oid)});
        if (resultOk(rel.get()) && PQntuples(rel.get()) == 1) {
            ok = true;
            source.table = {cell(rel.get(), 0, 0), cell(rel.get(), 0, 1)};
            const QString kind = cell(rel.get(), 0, 2);
            source.isTable = kind == u"r" || kind == u"p";
            const ResultPtr atts = exec(conn_, QStringLiteral("SELECT attnum, attname FROM pg_attribute"
                                                              " WHERE attrelid = $1 AND attnum > 0 AND NOT attisdropped"),
                                        {QString::number(oid)});
            ok = resultOk(atts.get());
            for (int r = 0; ok && r < PQntuples(atts.get()); ++r)
                source.names.insert(cell(atts.get(), r, 0).toInt(), cell(atts.get(), r, 1));
            if (ok && source.isTable) {
                const TableDescription description = describeTable(source.table);
                ok = description.error.isEmpty();
                source.columns = description.columns;
            }
        }
        if (inside) {
            const StatementLog::Quiet housekeeping;
            if (!ok) exec(conn_, QStringLiteral("ROLLBACK TO SAVEPOINT rowan_source"));
            exec(conn_, QStringLiteral("RELEASE SAVEPOINT rowan_source"));
        }
        if (!ok) {
            out->readOnly = QStringLiteral("Rowan couldn't read where these rows come from, so they can't be edited.");
            return;
        }
        found = sources_.insert(oid, source);
    }
    const Source& source = *found;
    const QString name = source.table.schema + u'.' + source.table.name;
    if (!source.isTable) {
        out->readOnly = QStringLiteral("These rows come from %1, which isn't a table, so they can't be edited.").arg(name);
        return;
    }
    QList<int> index;
    for (const ColumnInfo& column : std::as_const(out->columns)) {
        int at = -1;
        if (column.sourceTable == oid) {
            const QString attname = source.names.value(column.sourceColumn);
            for (int c = 0; c < source.columns.size() && at < 0; ++c)
                if (source.columns[c].name == attname) at = c;
        }
        index.append(at);
    }
    QStringList key, missing;
    for (int c = 0; c < source.columns.size(); ++c) {
        if (!source.columns[c].primaryKey) continue;
        key.append(source.columns[c].name);
        if (!index.contains(c)) missing.append(source.columns[c].name);
    }
    if (key.isEmpty()) {
        out->readOnly = QStringLiteral("%1 has no primary key, so its rows are read-only.").arg(name);
        return;
    }
    if (!missing.isEmpty()) {
        out->readOnly = QStringLiteral("Add %1's primary key (%2) to the SELECT to edit these rows.").arg(name, key.join(QStringLiteral(", ")));
        return;
    }
    out->source = source.table;
    out->sourceColumns = source.columns;
    out->sourceIndex = index;
}

// Single-row mode, so a huge RETURNING is read and dropped rather than held.
QueryResult PgDriver::runPlain(const QString& sql, int limit, const Row& params, const QList<unsigned>& types) {
    QueryResult out;
    logSent(conn_, sql, params);
    // Bound values go apart from the text; without any, the simple protocol as before.
    std::vector<QByteArray> storage;
    std::vector<const char*> values;
    storage.reserve(params.size());
    for (const QString& param : params) {
        storage.push_back(param.toUtf8());
        values.push_back(param.isNull() ? nullptr : storage.back().constData());
    }
    const std::vector<Oid> oids(types.begin(), types.end());
    const bool sent = params.isEmpty()
                          ? PQsendQuery(conn_, sql.toUtf8().constData())
                          : PQsendQueryParams(conn_, sql.toUtf8().constData(), int(values.size()),
                                              oids.size() == values.size() ? oids.data() : nullptr, values.data(),
                                              nullptr, nullptr, 0);
    if (!sent) {
        out.error = lastError(conn_);
        return out;
    }
    PQsetSingleRowMode(conn_);
    while (PGresult* raw = PQgetResult(conn_)) {
        const ResultPtr result(raw);
        switch (PQresultStatus(raw)) {
        case PGRES_SINGLE_TUPLE:
            if (out.columns.isEmpty()) out.columns = columnsOf(raw);
            if (out.rows.size() < limit) appendRows(raw, &out.rows, limit);
            else out.truncated = true;
            break;
        case PGRES_TUPLES_OK:
        case PGRES_COMMAND_OK:
            if (out.columns.isEmpty() && PQnfields(raw) > 0) out.columns = columnsOf(raw);
            out.commandTag = QString::fromUtf8(PQcmdStatus(raw));
            break;
        default:
            readError(conn_, raw, &out);
            break;
        }
    }
    return out;
}

QList<ParamStatement> PgDriver::changeStatements(const QList<TableChanges>& changes) const {
    return pgsql::changeStatements(changes);
}

CommitResult PgDriver::commitChanges(const QList<ParamStatement>& statements) {
    QElapsedTimer timer;
    timer.start();
    CommitResult out;
    out.statements = int(statements.size());

    const auto fail = [&](const QString& error, int statement) {
        out.error = error;
        out.returned.clear();
        out.failedStatement = statement;
        exec(conn_, QStringLiteral("ROLLBACK"));
        out.elapsedMs = int(timer.elapsed());
        return out;
    };

    // An open cursor holds its table: ALTER and DROP would refuse to run. Held ones
    // hold nothing, so their results can still load more.
    endReading(true);
    const ResultPtr begin = exec(conn_, QStringLiteral("BEGIN"));
    if (!resultOk(begin.get())) {
        out.error = lastError(conn_);
        return out;
    }
    out.returned.resize(statements.size());
    for (int i = 0; i < statements.size(); ++i) {
        const ParamStatement& st = statements[i];
        const ResultPtr result = exec(conn_, st.sql, st.params);
        if (!resultOk(result.get())) return fail(lastError(conn_), i);
        if (PQntuples(result.get()) > 0) {
            Row row;
            for (int c = 0; c < PQnfields(result.get()); ++c) row.append(cell(result.get(), 0, c));
            out.returned[i] = row;
        }
        // Zero rows means someone else changed the key since this row loaded.
        if (st.expectedRows >= 0 && QByteArray(PQcmdTuples(result.get())).toInt() != st.expectedRows)
            return fail(QStringLiteral("A row changed on the server since it was loaded, so nothing was saved. "
                                       "Refresh the table and try again."), i);
    }
    const ResultPtr commit = exec(conn_, QStringLiteral("COMMIT"));
    if (!resultOk(commit.get())) {
        out.error = lastError(conn_);
        out.returned.clear();
    }
    out.elapsedMs = int(timer.elapsed());
    return out;
}

QueryResult PgDriver::fetchCursor(const QString& cursor, int limit) {
    QElapsedTimer timer;
    timer.start();
    QueryResult out;
    if (!unsettled_.isEmpty()) settle();  // the last result reads the rest in first
    if (const auto lost = lost_.constFind(cursor); lost != lost_.cend()) {
        out.error = *lost;
        return out;
    }
    if (!cursors_.contains(cursor)) {
        out.error = QStringLiteral("These results were closed by a later statement. Run the query again to continue.");
        return out;
    }
    out = fetchRows(cursor, limit);
    out.elapsedMs = int(timer.elapsed());
    return out;
}

}  // namespace rowan
