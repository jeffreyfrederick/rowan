#include "PasswordSource.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QProcess>
#include <QSettings>

#include "ScriptLog.h"
#include <QTimer>

#include <memory>

namespace passwordsource {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("PasswordSource", text); }

constexpr auto kApprovedKey = "security/approvedCommands";
constexpr auto kImportedKey = "security/importedCommands";

QString command(const rowan::ConnectionProfile& p) {
    return p.passwordMode == rowan::PasswordMode::Command ? p.passwordCommand.trimmed() : QString();
}

// The connection and exactly what it would run.
QString fingerprint(const rowan::ConnectionProfile& p) {
    const QByteArray text = (p.id + QChar(0) + command(p) + QChar(0) + p.bootstrap.trimmed()).toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex());
}

}  // namespace

bool hasCommands(const rowan::ConnectionProfile& p) { return !command(p).isEmpty() || !p.bootstrap.trimmed().isEmpty(); }

bool needsApproval(const rowan::ConnectionProfile& p) {
    if (!hasCommands(p)) return false;
    const QSettings settings;
    const bool foreign = !p.source.isEmpty() || settings.value(kImportedKey).toStringList().contains(p.id);
    return foreign && !settings.value(kApprovedKey).toStringList().contains(fingerprint(p));
}

void approve(const rowan::ConnectionProfile& p) {
    QSettings settings;
    QStringList imported = settings.value(kImportedKey).toStringList();
    if (imported.removeAll(p.id)) settings.setValue(kImportedKey, imported);
    if (!hasCommands(p)) return;
    QStringList approved = settings.value(kApprovedKey).toStringList();
    const QString print = fingerprint(p);
    if (approved.contains(print)) return;
    approved.append(print);
    settings.setValue(kApprovedKey, approved);
}

void markImported(const QString& profileId) {
    QSettings settings;
    QStringList imported = settings.value(kImportedKey).toStringList();
    if (imported.contains(profileId)) return;
    imported.append(profileId);
    settings.setValue(kImportedKey, imported);
}

QString describeCommands(const rowan::ConnectionProfile& p) {
    QStringList parts;
    if (!command(p).isEmpty()) parts.append(tr("Password command:\n%1").arg(command(p)));
    if (!p.bootstrap.trimmed().isEmpty()) parts.append(tr("Bootstrap SQL:\n%1").arg(p.bootstrap.trimmed()));
    return parts.join(QStringLiteral("\n\n"));
}

void resolve(rowan::ConnectParams params, QObject* context,
             std::function<void(const rowan::ConnectParams&, const QString&)> done) {
    if (params.profile.passwordMode == rowan::PasswordMode::None) params.password.clear();
    if (params.profile.passwordMode != rowan::PasswordMode::Command) {
        done(params, {});
        return;
    }
    const QString command = params.profile.passwordCommand.trimmed();
    if (command.isEmpty()) {
        done(params, tr("The password command is empty."));
        return;
    }
    // Not the command line: it can hold a secret of its own, like a vault token.
    rowan::scriptlog::write(QStringLiteral("Command"), QStringLiteral("Running the password command for %1").arg(params.profile.name));
    auto* process = new QProcess(context);
    struct State {
        bool finished = false;
        rowan::ConnectParams params;
        std::function<void(const rowan::ConnectParams&, const QString&)> done;
    };
    auto state = std::make_shared<State>(State{false, params, std::move(done)});
    const auto finish = [process, state](const QString& password, const QString& error) {
        if (state->finished) return;
        state->finished = true;
        state->params.password = password;
        process->deleteLater();
        state->done(state->params, error);
    };
    QObject::connect(process, &QProcess::finished, context, [process, finish](int code, QProcess::ExitStatus status) {
        const QString out = QString::fromLocal8Bit(process->readAllStandardOutput());
        const QString err = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
        // Its exit and what it said on stderr; what it printed is the password, so never that.
        rowan::scriptlog::write(QStringLiteral("Command"), QStringLiteral("Exited %1%2").arg(code).arg(err.isEmpty() ? QString() : QStringLiteral(", stderr: ") + err));
        if (status != QProcess::NormalExit || code != 0) {
            finish({}, tr("The password command failed (exit %1)%2").arg(code).arg(err.isEmpty() ? QString() : QStringLiteral(": ") + err));
            return;
        }
        const QString password = out.section(QLatin1Char('\n'), 0, 0).trimmed();
        if (password.isEmpty()) finish({}, tr("The password command printed nothing."));
        else finish(password, {});
    });
    QObject::connect(process, &QProcess::errorOccurred, context, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish({}, tr("The password command couldn't start."));
    });
    QTimer::singleShot(kTimeoutMs, process, [process, finish] {
        process->kill();
        finish({}, tr("The password command took longer than %1 seconds.").arg(kTimeoutMs / 1000));
    });
#ifdef Q_OS_WIN
    // cmd.exe doesn't read the backslash escapes QProcess puts on quotes, so the line goes
    // as typed: /s drops only the outer pair of quotes and runs what's between them.
    process->setProgram(QStringLiteral("cmd.exe"));
    process->setNativeArguments(QStringLiteral("/d /s /c \"") + command + QLatin1Char('"'));
#else
    process->setProgram(QStringLiteral("/bin/sh"));
    process->setArguments({QStringLiteral("-c"), command});
#endif
    process->start();
}

}  // namespace passwordsource
