#include "Pbkdf2.h"

#include <QMessageAuthenticationCode>

namespace rowan {

QByteArray pbkdf2Sha256(const QByteArray& password, const QByteArray& salt, int iterations, int length) {
    constexpr int kBlock = 32;  // SHA-256's output
    QByteArray out;
    if (iterations <= 0 || length <= 0) return out;
    QMessageAuthenticationCode mac(QCryptographicHash::Sha256, password);
    for (quint32 block = 1; out.size() < length; ++block) {
        // U1 = HMAC(P, S || INT(block)); each next U is the HMAC of the last; T XORs them all.
        QByteArray index(4, Qt::Uninitialized);
        index[0] = char(block >> 24);
        index[1] = char(block >> 16);
        index[2] = char(block >> 8);
        index[3] = char(block);
        mac.reset();
        mac.addData(salt);
        mac.addData(index);
        QByteArray u = mac.result();
        QByteArray t = u;
        for (int i = 1; i < iterations; ++i) {
            mac.reset();
            mac.addData(u);
            u = mac.result();
            for (int b = 0; b < kBlock; ++b) t[b] = char(t[b] ^ u[b]);
        }
        out += t;
    }
    out.truncate(length);
    return out;
}

}  // namespace rowan
