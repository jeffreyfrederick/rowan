#include "ConnectionSecurity.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QStringList>

#include "Security.h"

namespace {

QString tr(const char* text) { return QCoreApplication::translate("ConnectionSecurity", text); }

// "TLSv1.3" reads as "TLS 1.3".
QString protocolName(const QString& protocol) {
    if (protocol.isEmpty()) return QStringLiteral("TLS");
    QString name = protocol;
    return name.replace(QLatin1String("TLSv"), QLatin1String("TLS "));
}

}  // namespace

SecurityCue securityCue(const rowan::ServerInfo& info, const QString& host) {
    SecurityCue cue;
    if (!info.encrypted) {
        cue.text = tr("Not encrypted");
        if (!rowan::isLocalHost(host)) {
            cue.icon = QStringLiteral("lock-open");
            cue.token = uikit::Token::Danger;
            cue.text += tr(" · traffic to this server can be read on the network");
            cue.reason = tr("Turn on SSL in the connection's settings to encrypt it.");
            cue.warning = true;
        }
        return cue;
    }

    QStringList parts{protocolName(info.tlsProtocol)};
    if (info.hostVerified) parts << tr("certificate verified");
    else if (info.certificateVerified) parts << tr("certificate verified, host name not checked");
    else parts << tr("certificate not verified");
    if (info.clientCertificate) parts << tr("client certificate");
    cue.icon = QStringLiteral("lock");
    cue.text = parts.join(QStringLiteral(" · "));
    if (!info.hostVerified) {
        // Encrypted, but nothing proves the other end is the real server.
        cue.token = uikit::Token::WarningText;  // a line glyph beside text, so the text colour
        cue.warning = true;
        cue.reason = info.certificateVerified
                         ? tr("The certificate wasn't matched to the host name. SSL mode verify-full checks both.")
                         : tr("Nothing checked this is the real server. SSL mode verify-full checks it.");
    }
    return cue;
}

namespace {

// "connection to server at "db" (10.0.0.1), port 5432 failed: " and the like.
QString withoutPrefix(QString line) {
    static const QRegularExpression prefix(QStringLiteral(R"(^connection to server (at|on) .*? failed:\s*)"));
    line.remove(prefix);
    static const QRegularExpression severity(QStringLiteral(R"(^(FATAL|ERROR):\s+)"));
    line.remove(severity);
    return line.trimmed();
}

QString quoted(const QString& text, const QString& pattern) {
    const QRegularExpressionMatch m = QRegularExpression(pattern).match(text);
    return m.hasMatch() ? m.captured(1) : QString();
}

}  // namespace

ConnectError explainConnectError(const QString& error, const QString& host, int port) {
    QStringList lines;
    for (const QString& raw : error.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString line = raw.trimmed();
        if (!line.isEmpty() && !lines.contains(line)) lines.append(line);
    }
    // The same failure once with TLS and once without reads as one.
    QStringList reasons;
    for (const QString& line : std::as_const(lines)) {
        const QString reason = withoutPrefix(line);
        if (!reason.isEmpty() && !reasons.contains(reason)) reasons.append(reason);
    }
    const QString all = reasons.join(QLatin1Char('\n'));
    const QString where = host.isEmpty() ? QStringLiteral("localhost") : host;
    const QString server = tr("%1, port %2").arg(where).arg(port);

    QString summary;
    if (all.startsWith(QLatin1String("SSH")) || all.startsWith(QLatin1String("A bootstrap command failed")))
        summary = reasons.value(0);
    else if (const QString user = quoted(all, QStringLiteral(R"(password authentication failed for user \"([^\"]*)\")"));
             !user.isEmpty())
        summary = tr("The password for %1 is wrong.").arg(user);
    else if (all.contains(QLatin1String("no password supplied")))
        summary = tr("The server wants a password.");
    else if (all.contains(QLatin1String("Connection refused")))
        summary = tr("Nothing answered at %1. Check the host and port, and that the server is running.").arg(server);
    else if (all.contains(QLatin1String("could not translate host name")) || all.contains(QLatin1String("Unknown host")) ||
             all.contains(QLatin1String("Name or service not known")) || all.contains(QLatin1String("No such host")))
        summary = tr("Couldn't find a server named %1.").arg(where);
    else if (all.contains(QLatin1String("timeout expired")) || all.contains(QLatin1String("timed out")))
        summary = tr("%1 didn't answer in time.").arg(server);
    else if (const QString db = quoted(all, QStringLiteral(R"(database \"([^\"]*)\" does not exist)")); !db.isEmpty())
        summary = tr("There's no database named %1 on this server.").arg(db);
    else if (const QString role = quoted(all, QStringLiteral(R"(role \"([^\"]*)\" does not exist)")); !role.isEmpty())
        summary = tr("There's no user named %1 on this server.").arg(role);
    else if (all.contains(QLatin1String("no pg_hba.conf entry")))
        summary = tr("The server doesn't accept this user from this computer (pg_hba.conf).");
    else if (all.contains(QLatin1String("server does not support SSL")) || all.contains(QLatin1String("SSL is not enabled")))
        summary = tr("The server doesn't support SSL. Choose Preferred or Disabled.");
    else if (all.contains(QLatin1String("too many connections")) || all.contains(QLatin1String("remaining connection slots")))
        summary = tr("The server has no free connections.");
    if (summary.isEmpty() && reasons.size() > 1) {
        // The driver's own hint, in plain words, comes last (certificates and keys).
        const QString hint = reasons.last();
        if (hint.front().isUpper() && hint.endsWith(QLatin1Char('.'))) summary = hint;
    }
    if (summary.isEmpty()) {
        // Unknown: libpq's first reason, as it put it.
        summary = reasons.value(0);
        if (!summary.isEmpty()) summary[0] = summary[0].toUpper();
    }

    ConnectError out;
    out.summary = summary;
    const QString details = lines.join(QLatin1Char('\n'));
    if (details != summary) out.details = details;
    return out;
}
