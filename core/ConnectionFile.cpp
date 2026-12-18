#include "ConnectionFile.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <memory>

#include "ProfileStore.h"
#include "Security.h"

namespace rowan::connectionfile {
namespace {

constexpr int kKeyBytes = 32;
constexpr int kSaltBytes = 16;
constexpr int kNonceBytes = 12;
constexpr int kTagBytes = 16;
const QString kFormat = QStringLiteral("rowan-connections");
constexpr int kVersion = 1;

QString tr(const char* text) { return QCoreApplication::translate("ConnectionFile", text); }

struct CipherFree {
    void operator()(EVP_CIPHER_CTX* ctx) const { EVP_CIPHER_CTX_free(ctx); }
};
using Cipher = std::unique_ptr<EVP_CIPHER_CTX, CipherFree>;

QByteArray deriveKey(const QString& password, const QByteArray& salt, int iterations) {
    const QByteArray secret = password.toUtf8();
    QByteArray key(kKeyBytes, '\0');
    if (PKCS5_PBKDF2_HMAC(secret.constData(), int(secret.size()), reinterpret_cast<const unsigned char*>(salt.constData()),
                          int(salt.size()), iterations, EVP_sha256(), kKeyBytes,
                          reinterpret_cast<unsigned char*>(key.data())) != 1)
        return {};
    return key;
}

QByteArray randomBytes(int count) {
    QByteArray out(count, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(out.data()), count) != 1) return {};
    return out;
}

bool seal(const QByteArray& key, const QByteArray& nonce, const QByteArray& plain, QByteArray* sealed, QByteArray* tag) {
    Cipher ctx(EVP_CIPHER_CTX_new());
    int len = 0;
    sealed->resize(plain.size());
    tag->resize(kTagBytes);
    return ctx && EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, kNonceBytes, nullptr) == 1 &&
           EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, reinterpret_cast<const unsigned char*>(key.constData()),
                              reinterpret_cast<const unsigned char*>(nonce.constData())) == 1 &&
           EVP_EncryptUpdate(ctx.get(), reinterpret_cast<unsigned char*>(sealed->data()), &len,
                             reinterpret_cast<const unsigned char*>(plain.constData()), int(plain.size())) == 1 &&
           EVP_EncryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char*>(sealed->data()) + len, &len) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, kTagBytes, tag->data()) == 1;
}

// False when the password is wrong or the file was changed: GCM checks both.
bool open(const QByteArray& key, const QByteArray& nonce, const QByteArray& sealed, QByteArray tag, QByteArray* plain) {
    Cipher ctx(EVP_CIPHER_CTX_new());
    int len = 0;
    plain->resize(sealed.size());
    return ctx && EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, kNonceBytes, nullptr) == 1 &&
           EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, reinterpret_cast<const unsigned char*>(key.constData()),
                              reinterpret_cast<const unsigned char*>(nonce.constData())) == 1 &&
           EVP_DecryptUpdate(ctx.get(), reinterpret_cast<unsigned char*>(plain->data()), &len,
                             reinterpret_cast<const unsigned char*>(sealed.constData()), int(sealed.size())) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, kTagBytes, tag.data()) == 1 &&
           EVP_DecryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char*>(plain->data()) + len, &len) == 1;
}

// What moves to another machine: not the id, the last use, or local file paths.
QJsonObject portable(ConnectionProfile p) {
    p.id.clear();
    p.lastUsed = 0;
    p.sslRootCert.clear();
    p.sslCert.clear();
    p.sslKey.clear();
    p.ssh.keyPath.clear();
    QJsonObject out = profileToJson(p);
    out.remove(QStringLiteral("id"));
    out.remove(QStringLiteral("lastUsed"));
    return out;
}

}  // namespace

QByteArray write(const QList<Entry>& connections, const QStringList& groups, const QString& password) {
    QJsonArray list;
    QJsonArray secrets;
    for (const Entry& entry : connections) {
        list.append(portable(entry.params.profile));
        secrets.append(QJsonObject{{"password", entry.params.password},
                                   {"keyPassword", entry.params.sslKeyPassword},
                                   {"ssh", entry.params.sshSecret}});
    }
    QJsonObject root{{"format", kFormat}, {"version", kVersion}, {"connections", list},
                     {"groups", QJsonArray::fromStringList(groups)}};
    if (!password.isEmpty()) {
        const QByteArray salt = randomBytes(kSaltBytes);
        const QByteArray nonce = randomBytes(kNonceBytes);
        const QByteArray key = deriveKey(password, salt, kIterations);
        QByteArray sealed, tag;
        const QByteArray plain = QJsonDocument(secrets).toJson(QJsonDocument::Compact);
        if (salt.isEmpty() || nonce.isEmpty() || key.isEmpty() || !seal(key, nonce, plain, &sealed, &tag)) return {};
        root.insert(QStringLiteral("secrets"),
                    QJsonObject{{"cipher", "aes-256-gcm"},
                                {"kdf", "pbkdf2-sha256"},
                                {"iterations", kIterations},
                                {"salt", QString::fromLatin1(salt.toBase64())},
                                {"nonce", QString::fromLatin1(nonce.toBase64())},
                                {"tag", QString::fromLatin1(tag.toBase64())},
                                {"data", QString::fromLatin1(sealed.toBase64())}});
    }
    return QJsonDocument(root).toJson();
}

Contents read(const QByteArray& data, const QString& password) {
    Contents out;
    QJsonParseError parseError;
    const QJsonObject root = QJsonDocument::fromJson(data, &parseError).object();
    if (parseError.error != QJsonParseError::NoError || root["format"].toString() != kFormat) {
        out.error = tr("This isn't a Rowan connections file.");
        return out;
    }
    if (root["version"].toInt() > kVersion) {
        out.error = tr("This file is from a newer Rowan. Update Rowan to import it.");
        return out;
    }
    for (const QJsonValue& value : root["groups"].toArray()) out.groups.append(value.toString());
    for (const QJsonValue& value : root["connections"].toArray()) {
        Entry entry;
        entry.params.profile = profileFromJson(value.toObject());
        // A file that doesn't say encrypts the way a new connection would.
        if (!value.toObject().contains(QStringLiteral("sslMode")))
            entry.params.profile.sslMode = defaultSslMode(entry.params.profile.host);
        out.connections.append(entry);
    }
    const QJsonObject secrets = root["secrets"].toObject();
    out.hasSecrets = !secrets.isEmpty();
    if (!out.hasSecrets) return out;
    // The file names its own rounds; a huge count would hang whoever opens it. Refused
    // before anyone is asked for a password that can't help.
    const double rounds = secrets["iterations"].toDouble(kIterations);
    if (!(rounds >= kMinIterations && rounds <= kMaxIterations)) {
        out.error = tr("This file's passwords are locked with settings Rowan doesn't accept.");
        return out;
    }
    if (password.isEmpty()) {
        out.needsPassword = true;
        return out;
    }
    const QByteArray salt = QByteArray::fromBase64(secrets["salt"].toString().toLatin1());
    const QByteArray nonce = QByteArray::fromBase64(secrets["nonce"].toString().toLatin1());
    const QByteArray tag = QByteArray::fromBase64(secrets["tag"].toString().toLatin1());
    const QByteArray sealed = QByteArray::fromBase64(secrets["data"].toString().toLatin1());
    const QByteArray key = deriveKey(password, salt, int(rounds));
    QByteArray plain;
    if (key.isEmpty() || !open(key, nonce, sealed, tag, &plain)) {
        out.error = tr("That password doesn't open this file.");
        out.needsPassword = true;
        return out;
    }
    const QJsonArray list = QJsonDocument::fromJson(plain).array();
    for (int i = 0; i < out.connections.size() && i < list.size(); ++i) {
        const QJsonObject s = list[i].toObject();
        out.connections[i].params.password = s["password"].toString();
        out.connections[i].params.sslKeyPassword = s["keyPassword"].toString();
        out.connections[i].params.sshSecret = s["ssh"].toString();
    }
    return out;
}

}  // namespace rowan::connectionfile
