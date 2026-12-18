#include "HostKeyPrompt.h"

#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

#include "QuerySheets.h"
#include "tunnel/SshTunnel.h"

namespace hostkey {

QString wrappingPath(const QString& path) {
    const QString native = QDir::toNativeSeparators(path);
    const QChar separator = QDir::separator();
    QString out;
    out.reserve(native.size() * 2);
    for (qsizetype i = 0; i < native.size(); ++i) {
        out += native[i];
        if (i == 1 && native[i] == u':') out += QChar(0x2060);  // word joiner
        else if (i > 2 && i + 1 < native.size() && native[i] == separator) out += QChar(0x200B);  // may break here
    }
    return out;
}

QString wrappingPaths(const QString& text) {
    static const QRegularExpression path(QStringLiteral(R"([A-Za-z]:[\\/][^\s"]*[^\s".,;:)])"));
    QString out;
    qsizetype from = 0;
    for (QRegularExpressionMatchIterator it = path.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += text.mid(from, m.capturedStart() - from) + wrappingPath(m.captured());
        from = m.capturedEnd();
    }
    return out + text.mid(from);
}

namespace {

QString tr(const char* text) { return QCoreApplication::translate("HostKeyPrompt", text); }

// The last answer given about each key, numbered in the order they were given, so
// a question raised before it follows it instead of asking again.
struct Answer {
    int number = 0;
    bool trusted = false;
};
int answerCount = 0;
QHash<QString, Answer>& answers() {
    static QHash<QString, Answer> all;
    return all;
}
QString keyId(const rowan::HostKey& key) {
    return QStringList{key.host, key.algorithm, key.fingerprint, QDir::cleanPath(key.file), key.changed ? "1" : "0"}.join(u'\n');
}
QList<std::pair<QPointer<QObject>, std::function<void()>>>& listeners() {
    static QList<std::pair<QPointer<QObject>, std::function<void()>>> all;
    return all;
}
void remember(const rowan::HostKey& key, bool trusted) {
    answers().insert(keyId(key), {++answerCount, trusted});
    listeners().removeIf([](const auto& l) { return l.first.isNull(); });
    for (const auto& [context, then] : std::as_const(listeners())) QTimer::singleShot(0, context.data(), then);
}
// Each error's key, kept: trusting a key forgets the tunnel's offers for it, and
// another workspace's error must still find its answer.
QHash<QString, QString>& raisedKeys() {
    static QHash<QString, QString> all;
    return all;
}
std::optional<rowan::HostKey> keyFor(const QString& error) {
    std::optional<rowan::HostKey> key = rowan::SshTunnel::changedHostKey(error);
    if (!key) key = rowan::SshTunnel::unknownHostKey(error);
    if (key) raisedKeys().insert(error, keyId(*key));
    return key;
}
std::optional<Answer> answerFor(const QString& error, int asOf) {
    if (asOf < 0) return std::nullopt;
    const std::optional<rowan::HostKey> key = keyFor(error);
    const QString id = key ? keyId(*key) : raisedKeys().value(error);
    const auto it = answers().constFind(id);
    return !id.isEmpty() && it != answers().constEnd() && it->number > asOf ? std::optional<Answer>(*it) : std::nullopt;
}

QString questionFor(const rowan::HostKey& key) {
    return tr("Rowan hasn't connected to %1 before, so it can't tell yet that this is the server you mean. "
              "Its %2 key fingerprint is:\n\n%3\n\nTrust it only if it matches the fingerprint the server's "
              "administrator gave you. Rowan keeps it in %4.")
        .arg(key.host, key.typeName, key.fingerprint,
             wrappingPath(key.file.isEmpty() ? rowan::SshTunnel::knownHostsFile() : key.file));
}

// A known host with a new key: a warning, as ssh's, never a quiet question.
QString warningFor(const rowan::HostKey& key) {
    QString text = tr("Someone could be listening in on this connection, or the server's key was replaced. Rowan "
                      "didn't connect.\n\nIts %1 key fingerprint is now:\n\n%2\n\n")
                       .arg(key.typeName, key.fingerprint);
    if (key.ownFile)
        return text + tr("Replace the old key only if the server's administrator confirms this new fingerprint.");
    return text + tr("The old key is in %1, which Rowan doesn't change. If the new key is expected, remove the host's "
                     "line there, for example with ssh-keygen -R \"%2\".")
                      .arg(wrappingPath(key.file), key.host);
}

}  // namespace

QString question(const QString& error) {
    if (const std::optional<rowan::HostKey> changed = rowan::SshTunnel::changedHostKey(error)) return warningFor(*changed);
    const std::optional<rowan::HostKey> key = rowan::SshTunnel::unknownHostKey(error);
    return key ? questionFor(*key) : QString();
}

bool asks(const QString& error) {
    return rowan::SshTunnel::unknownHostKey(error).has_value() || rowan::SshTunnel::changedHostKey(error).has_value();
}

bool hasDetails(const QString& error) {
    const QString first = error.section(QLatin1Char('\n'), 0, 0);
    const bool ssh = first.startsWith(QLatin1String("SSH: ")) || first.contains(QLatin1String("SSH tunnel")) ||
                     first.contains(QLatin1String("The SSH host"));
    return ssh && error.contains(QLatin1Char('\n'));
}

QString brief(const QString& error) { return hasDetails(error) ? error.section(QLatin1Char('\n'), 0, 0) : error; }

int answered() { return answerCount; }

int raised(const QString& error) {
    keyFor(error);
    return answerCount;
}

bool follows(const QString& error, int asOf) { return answerFor(error, asOf).has_value(); }

void onAnswer(QObject* context, std::function<void()> then) { listeners().append({context, std::move(then)}); }

bool askToTrust(ConfirmSheet* confirm, const QString& error, std::function<void()> retry,
                std::function<void(const QString&)> declined, int asOf) {
    if (!confirm) return false;
    // Answered since this was raised, for another workspace on the same host: that answer stands.
    if (const std::optional<Answer> given = answerFor(error, asOf)) {
        if (!given->trusted) {
            if (declined) declined(error);
        } else if (retry) {
            retry();
        }
        return true;
    }
    const std::optional<rowan::HostKey> key = keyFor(error);
    if (!key) return false;
    const std::optional<rowan::HostKey> changed = key->changed ? key : std::nullopt;
    if (changed && !changed->ownFile) {
        confirm->ask(tr("The host key for %1 has changed").arg(changed->host), warningFor(*changed), {tr("OK")},
                     [key = *key, error, declined](int choice) {
                         if (choice == 0) remember(key, false);
                         if (declined) declined(error);
                     });
        return true;
    }
    // Replacing a changed key is the risky choice: drawn as one, and never what Enter presses.
    const QString title = changed ? tr("The host key for %1 has changed").arg(key->host) : tr("Trust %1?").arg(key->host);
    const QString text = changed ? warningFor(*key) : questionFor(*key);
    const QStringList buttons{tr("Cancel"), changed ? tr("Replace Key and Connect") : tr("Trust and Connect")};
    confirm->ask(title, text, buttons, [key = *key, error, retry = std::move(retry), declined = std::move(declined)](int choice) {
        // Cancel is an answer the others follow; Esc, or the sheet put away, isn't.
        if (choice != 1) {
            if (choice == 0) remember(key, false);
            if (declined) declined(error);
            return;
        }
        QString failed;
        if (!rowan::SshTunnel::trustHostKey(key, &failed)) {
            if (declined) declined(QStringLiteral("SSH: ") + failed);
            return;
        }
        remember(key, true);
        if (retry) retry();
    }, changed ? 1 : -1);
    return true;
}

}  // namespace hostkey
