#include "Security.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace rowan {
namespace {

constexpr int kHashChars = 12;

}  // namespace

bool isLocalHost(const QString& host) {
    const QString h = host.trimmed().toLower();
    if (h.isEmpty() || h == QLatin1String("localhost") || h.startsWith(QLatin1Char('/'))) return true;
    // 127.0.0.0/8, written as a dotted address.
    static const QRegularExpression ipv4Loopback(QStringLiteral("^127(\\.\\d{1,3}){3}$"));
    return ipv4Loopback.match(h).hasMatch() || h == QLatin1String("::1") || h == QLatin1String("[::1]");
}

QString defaultSslMode(const QString& host) {
    return isLocalHost(host) ? QStringLiteral("prefer") : QStringLiteral("require");
}

QString certificatesDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/certs");
}

QString adoptCertificate(const QString& path, const QString& dir) {
    const QFileInfo source(path.trimmed());
    if (path.trimmed().isEmpty() || !source.isFile()) return path.trimmed();
    if (source.absolutePath() == QFileInfo(dir).absoluteFilePath()) return source.absoluteFilePath();

    QFile in(source.absoluteFilePath());
    if (!in.open(QIODevice::ReadOnly)) return source.absoluteFilePath();
    const QByteArray bytes = in.readAll();
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(kHashChars));
    const QString suffix = source.suffix().isEmpty() ? QString() : QLatin1Char('.') + source.suffix();
    const QString target = dir + QLatin1Char('/') + source.completeBaseName() + QLatin1Char('-') + hash + suffix;
    if (QFileInfo::exists(target)) return target;

    QDir().mkpath(dir);
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
        return source.absoluteFilePath();
    return target;
}

}  // namespace rowan
