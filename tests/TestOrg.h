#pragma once

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QString>

// Settings and AppData of the test run's own, named after the build folder, so
// test runs from two checkouts at once never share them.
inline QString testOrganization() {
    const QByteArray dir = QDir::cleanPath(QCoreApplication::applicationDirPath()).toLower().toUtf8();
    const QByteArray id = QCryptographicHash::hash(dir, QCryptographicHash::Sha1).toHex().left(8);
    return QStringLiteral("RowanTests-") + QString::fromLatin1(id);
}
