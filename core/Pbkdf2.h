#pragma once

#include <QByteArray>

namespace rowan {

// PBKDF2 with HMAC-SHA256 (RFC 8018), for keeping a passcode as a slow, salted hash.
QByteArray pbkdf2Sha256(const QByteArray& password, const QByteArray& salt, int iterations, int length);

}  // namespace rowan
