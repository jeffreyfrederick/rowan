#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include "Types.h"

// .rowanconnection files: connections to move to another machine or share. The
// passwords go along only when asked for, and then only encrypted with a password
// the user picks (AES-256-GCM, key from PBKDF2-SHA256). Certificate and key files
// stay behind; they're chosen again after import.
namespace rowan::connectionfile {

struct Entry {
    ConnectParams params;  // the profile, and its secrets when the file carries them
};

struct Contents {
    QList<Entry> connections;
    QStringList groups;
    QString error;
    bool needsPassword = false;  // it carries passwords; give the file's password to read them
    bool hasSecrets = false;
    bool ok() const { return error.isEmpty(); }
};

// password empty: no secrets in the file.
QByteArray write(const QList<Entry>& connections, const QStringList& groups, const QString& password);
// password empty for a file without secrets; one that has them says needsPassword.
Contents read(const QByteArray& data, const QString& password = {});

inline constexpr int kIterations = 210000;  // PBKDF2 rounds, OWASP's floor for SHA-256
// The rounds a file to import may ask for; outside them it's refused, so a crafted
// file can't hang the import. Deriving the key still takes a moment: run read()
// with a password off the UI thread.
inline constexpr int kMinIterations = 1000;
inline constexpr int kMaxIterations = 5000000;

}  // namespace rowan::connectionfile
