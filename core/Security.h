#pragma once

#include <QString>

namespace rowan {

// localhost, loopback addresses and local sockets.
bool isLocalHost(const QString& host);

// prefer falls back to plain text when a server refuses TLS, so it's only
// the default where the traffic never leaves the machine.
QString defaultSslMode(const QString& host);

// Per-user folder for certificates Rowan keeps: chosen CA and client files,
// and the trusted roots it writes out for libpq.
QString certificatesDir();

// Copies a chosen certificate or key into dir, so the profile keeps working
// after the original is moved or deleted. Same content, same copy. Returns
// the copy's path, or path unchanged when there's nothing to copy.
QString adoptCertificate(const QString& path, const QString& dir = certificatesDir());

}  // namespace rowan
