#ifdef _WIN32
// select() on Windows watches 64 sockets unless told otherwise, and quietly drops
// the rest; one shared tunnel can carry more clients than that.
#define FD_SETSIZE 1024
#endif

#include "SshTunnel.h"

#include "ScriptLog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLockFile>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include <libssh2.h>

#include <condition_variable>
#include <cstring>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
inline void closeSocket(Socket s) { closesocket(s); }
inline int lastSocketError() { return WSAGetLastError(); }
inline bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
constexpr int kSendFlags = 0;
constexpr int kShutBoth = SD_BOTH;
static_assert(FD_SETSIZE >= 1024, "winsock was included before FD_SETSIZE was set");
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
constexpr Socket kNoSocket = -1;
inline void closeSocket(Socket s) { close(s); }
inline int lastSocketError() { return errno; }
inline bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK; }
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
constexpr int kShutBoth = SHUT_RDWR;
#endif

namespace rowan {
namespace {

constexpr int kConnectTimeoutMs = 10000;
constexpr int kSessionTimeoutMs = 15000;
constexpr int kKeepAliveSeconds = 30;
constexpr int kKeepAliveRetrySeconds = 2;  // libssh2's shortest interval
constexpr int kTcpKeepAliveIdleMs = 30000;
constexpr int kTcpKeepAliveIntervalMs = 5000;
constexpr int kPollMs = 50;
constexpr int kBufferBytes = 32 * 1024;
// What one client may have waiting before its channel stops being read. The SSH
// window then fills, and the server holds back that channel alone.
constexpr qsizetype kHeldBytes = 256 * 1024;
constexpr int kTeardownTimeoutMs = 2000;
constexpr int kDestructorWaitMs = 1000;
constexpr int kTrustLockMs = 3000;
constexpr size_t kMaxClients = FD_SETSIZE - 2;  // the listener and the SSH socket take two

QString tr(const char* text) { return QCoreApplication::translate("SshTunnel", text); }

// One plain line, then libssh2's own words for whoever wants the details.
QString sshError(LIBSSH2_SESSION* session, const QString& what) {
    char* message = nullptr;
    libssh2_session_last_error(session, &message, nullptr, 0);
    const QString detail = message ? QString::fromUtf8(message) : QString();
    return QStringLiteral("SSH: ") + what + (detail.isEmpty() ? QString() : QLatin1Char('\n') + detail);
}

void startNetworking() {
    static std::once_flag once;
    std::call_once(once, [] {
#ifdef _WIN32
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
#endif
        libssh2_init(0);
    });
}

void setBlocking(Socket s, bool blocking) {
#ifdef _WIN32
    u_long nonBlocking = blocking ? 0 : 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
#else
    const int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
#endif
}

void setNoDelay(Socket s) {
    int on = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
}

// TCP keepalive on the SSH socket, so a host that vanishes without a word is noticed.
void setTcpKeepAlive(Socket s) {
#ifdef _WIN32
    tcp_keepalive values{1, ULONG(kTcpKeepAliveIdleMs), ULONG(kTcpKeepAliveIntervalMs)};
    DWORD returned = 0;
    WSAIoctl(s, SIO_KEEPALIVE_VALS, &values, sizeof(values), nullptr, 0, &returned, nullptr, nullptr);
#else
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
#endif
}

// TCP to the SSH host, giving up after a while rather than the OS's minutes.
Socket connectTo(const QString& host, int port, QString* error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.toUtf8().constData(), QByteArray::number(port).constData(), &hints, &found) != 0 || !found) {
        *error = QStringLiteral("SSH: ") + tr("Couldn't find the host %1.").arg(host);
        return kNoSocket;
    }
    Socket out = kNoSocket;
    bool refused = false, timedOut = false;
    for (addrinfo* each = found; each && out == kNoSocket; each = each->ai_next) {
        Socket s = socket(each->ai_family, each->ai_socktype, each->ai_protocol);
        if (s == kNoSocket) continue;
        setBlocking(s, false);
        ::connect(s, each->ai_addr, int(each->ai_addrlen));
        fd_set write, failed;
        FD_ZERO(&write);
        FD_ZERO(&failed);
        FD_SET(s, &write);
        FD_SET(s, &failed);
        timeval wait{kConnectTimeoutMs / 1000, 0};
        int code = 0;
        socklen_t length = sizeof(code);
        const int ready = select(int(s) + 1, nullptr, &write, &failed, &wait);
        if (ready > 0) getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&code), &length);
        if (ready > 0 && FD_ISSET(s, &write) && code == 0) {
            setBlocking(s, true);
            setNoDelay(s);
            setTcpKeepAlive(s);
            out = s;
        } else {
            timedOut |= ready == 0;
#ifdef _WIN32
            refused |= code == WSAECONNREFUSED;
#else
            refused |= code == ECONNREFUSED;
#endif
            closeSocket(s);
        }
    }
    freeaddrinfo(found);
    if (out != kNoSocket) return out;
    // Turned away and never answered need different things checked.
    if (refused)
        *error = QStringLiteral("SSH: ") + tr("%1 refused the connection on port %2. Check that the SSH server is running and "
                                              "the port is right.").arg(host).arg(port);
    else if (timedOut)
        *error = QStringLiteral("SSH: ") + tr("%1 didn't answer on port %2 within %3 seconds. Check the host and port, and "
                                              "that no firewall or VPN is in the way.").arg(host).arg(port).arg(kConnectTimeoutMs / 1000);
    else
        *error = QStringLiteral("SSH: ") + tr("Couldn't reach %1 on port %2.").arg(host).arg(port);
    return out;
}

QString homeSsh() { return QDir::home().filePath(QStringLiteral(".ssh")); }

QString expandHome(QString path, const QString& home) {
    if (path.startsWith(QStringLiteral("~/")) || path.startsWith(QStringLiteral("~\\"))) path = home + path.mid(1);
    return QDir::fromNativeSeparators(path);
}

// The key kinds libssh2 knows: its two type codes, the algorithms that carry them,
// ssh's name for them and how known_hosts writes them.
struct KeyKind {
    int hostKeyType;
    int knownType;
    const char* algorithms;
    const char* name;
    const char* written;
};
constexpr KeyKind kKinds[] = {
    {LIBSSH2_HOSTKEY_TYPE_ED25519, LIBSSH2_KNOWNHOST_KEY_ED25519, "ssh-ed25519", "ED25519", "ssh-ed25519"},
    {LIBSSH2_HOSTKEY_TYPE_ECDSA_256, LIBSSH2_KNOWNHOST_KEY_ECDSA_256, "ecdsa-sha2-nistp256", "ECDSA", "ecdsa-sha2-nistp256"},
    {LIBSSH2_HOSTKEY_TYPE_ECDSA_384, LIBSSH2_KNOWNHOST_KEY_ECDSA_384, "ecdsa-sha2-nistp384", "ECDSA", "ecdsa-sha2-nistp384"},
    {LIBSSH2_HOSTKEY_TYPE_ECDSA_521, LIBSSH2_KNOWNHOST_KEY_ECDSA_521, "ecdsa-sha2-nistp521", "ECDSA", "ecdsa-sha2-nistp521"},
    {LIBSSH2_HOSTKEY_TYPE_RSA, LIBSSH2_KNOWNHOST_KEY_SSHRSA, "rsa-sha2-512,rsa-sha2-256,ssh-rsa", "RSA", "ssh-rsa"},
    {LIBSSH2_HOSTKEY_TYPE_DSS, LIBSSH2_KNOWNHOST_KEY_SSHDSS, "ssh-dss", "DSA", "ssh-dss"},
};

const KeyKind* kindOf(int hostKeyType) {
    for (const KeyKind& k : kKinds)
        if (k.hostKeyType == hostKeyType) return &k;
    return nullptr;
}

QString fingerprintOf(const QByteArray& key) {
    QByteArray hash = QCryptographicHash::hash(key, QCryptographicHash::Sha256).toBase64();
    while (hash.endsWith('=')) hash.chop(1);
    return QStringLiteral("SHA256:") + QString::fromLatin1(hash);
}

// known_hosts writes a host on another port as [host]:port.
QString knownHostName(const QString& host, int port) {
    return port == 22 ? host : QStringLiteral("[%1]:%2").arg(host).arg(port);
}

// One known_hosts file, read line by line so one line libssh2 can't parse
// doesn't hide the ones after it.
class KnownHostsFile {
public:
    KnownHostsFile(LIBSSH2_SESSION* session, QString path) : path_(std::move(path)), known_(libssh2_knownhost_init(session)) {
        QFile file(path_);
        if (!known_ || !file.open(QIODevice::ReadOnly)) return;
        while (!file.atEnd()) {
            const QByteArray line = file.readLine().trimmed();
            if (line.isEmpty() || line.startsWith('#')) continue;
            if (line.startsWith('@')) {
                // @revoked hosts type key is refused wherever it turns up; @cert-authority isn't used.
                const QList<QByteArray> parts = line.simplified().split(' ');
                if (parts.value(0) == "@revoked" && parts.size() >= 4) revoked_.append(parts[3]);
                continue;
            }
            libssh2_knownhost_readline(known_, line.constData(), size_t(line.size()), LIBSSH2_KNOWNHOST_FILE_OPENSSH);
        }
    }
    ~KnownHostsFile() {
        if (known_) libssh2_knownhost_free(known_);
    }
    KnownHostsFile(const KnownHostsFile&) = delete;
    KnownHostsFile& operator=(const KnownHostsFile&) = delete;

    // keyType 0 compares against every key the host has, of any kind. The name is
    // matched whole, as ssh does: libssh2 given a port would also take a plain host
    // line, which is for port 22, for any other port.
    int check(const QByteArray& host, int port, const QByteArray& key, int keyType) const {
        if (!known_) return LIBSSH2_KNOWNHOST_CHECK_FAILURE;
        libssh2_knownhost* found = nullptr;
        const QByteArray name = knownHostName(QString::fromUtf8(host), port).toUtf8();
        return libssh2_knownhost_checkp(known_, name.constData(), -1, key.constData(), size_t(key.size()),
                                        LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | keyType, &found);
    }
    // Whether the host has a key of this kind here: a made-up key mismatches only then.
    bool hasKind(const QByteArray& host, int port, int keyType) const {
        const int result = check(host, port, QByteArrayLiteral("not a key"), keyType);
        return result == LIBSSH2_KNOWNHOST_CHECK_MISMATCH || result == LIBSSH2_KNOWNHOST_CHECK_MATCH;
    }
    bool revokes(const QByteArray& key) const { return revoked_.contains(key.toBase64()); }
    const QString& path() const { return path_; }

private:
    QString path_;
    LIBSSH2_KNOWNHOSTS* known_;
    QList<QByteArray> revoked_;
};

// Host keys offered by hosts not known yet, until trusted, each by the error that
// reported it. That message names the host and the fingerprint, so two hosts with
// one key each get the question for their own name, and finding it again doesn't
// depend on how the message is worded or translated.
std::mutex offersMutex;
QHash<QString, HostKey>& offers() {
    static QHash<QString, HostKey> pending;
    return pending;
}

// The kinds of key the host is known by go first in the offer, as ssh does, so a
// host with several keys shows the one on file.
void preferKnownKinds(LIBSSH2_SESSION* session, const std::vector<std::unique_ptr<KnownHostsFile>>& files,
                      const QByteArray& host, int port) {
    QStringList first;
    for (const KeyKind& k : kKinds)
        for (const auto& file : files)
            if (file->hasKind(host, port, k.knownType)) {
                for (const QString& a : QString::fromLatin1(k.algorithms).split(QLatin1Char(',')))
                    if (!first.contains(a)) first.append(a);
                break;
            }
    if (first.isEmpty()) return;
    const char** supported = nullptr;
    const int count = libssh2_session_supported_algs(session, LIBSSH2_METHOD_HOSTKEY, &supported);
    QStringList all;
    for (int i = 0; i < count; ++i) all.append(QString::fromLatin1(supported[i]));
    if (count > 0) libssh2_free(session, supported);
    QStringList order;
    for (const QString& a : std::as_const(first))
        if (all.contains(a)) order.append(a);
    for (const QString& a : std::as_const(all))
        if (!order.contains(a)) order.append(a);
    if (!order.isEmpty()) libssh2_session_method_pref(session, LIBSSH2_METHOD_HOSTKEY, order.join(QLatin1Char(',')).toLatin1().constData());
}

// The server's key against the user's known_hosts and Rowan's own, as ssh does:
// a match goes on; a changed key, a key of another kind for a known host or a
// revoked key stop everything; a new host stops with its fingerprint, for the
// user to check and trust.
bool checkHostKey(LIBSSH2_SESSION* session, const QString& host, int port,
                  const std::vector<std::unique_ptr<KnownHostsFile>>& files, const QString& rowanFile, QString* error) {
    size_t length = 0;
    int type = 0;
    const char* raw = libssh2_session_hostkey(session, &length, &type);
    if (!raw) {
        *error = sshError(session, tr("The server sent no host key."));
        return false;
    }
    const QByteArray key(raw, qsizetype(length));
    const KeyKind* kind = kindOf(type);
    if (!kind) {
        *error = QStringLiteral("SSH: ") + tr("%1 sent a kind of host key Rowan can't check.").arg(host);
        return false;
    }
    const QString fingerprint = fingerprintOf(key);
    const QByteArray hostBytes = host.toUtf8();
    const QString shown = knownHostName(host, port);
    for (const auto& file : files)
        if (file->revokes(key)) {
            *error = QStringLiteral("SSH: ") + tr("The host key %1 sent is marked revoked in %2. Rowan won't connect.")
                                                   .arg(shown, QDir::toNativeSeparators(file->path()));
            return false;
        }
    for (const auto& file : files)
        if (file->check(hostBytes, port, key, kind->knownType) == LIBSSH2_KNOWNHOST_CHECK_MATCH) return true;
    HostKey offer;
    offer.host = shown;
    offer.algorithm = QString::fromLatin1(kind->written);
    offer.typeName = QString::fromLatin1(kind->name);
    offer.fingerprint = fingerprint;
    offer.key = key;
    offer.file = rowanFile;
    // A changed key is kept as a warning: the user may replace it only in Rowan's own
    // known_hosts, never in theirs, which Rowan only reads.
    const auto changed = [&](const QString& text, const QString& path) {
        *error = QStringLiteral("SSH: ") + text;
        offer.changed = true;
        offer.file = path;
        offer.ownFile = QFileInfo(path).absoluteFilePath() == QFileInfo(rowanFile).absoluteFilePath();
        std::lock_guard lock(offersMutex);
        offers().insert(*error, offer);
        return false;
    };
    for (const auto& file : files)
        if (file->check(hostBytes, port, key, kind->knownType) == LIBSSH2_KNOWNHOST_CHECK_MISMATCH)
            return changed(tr("The host key for %1 has changed since it was last seen. Someone could be listening in, or "
                              "the server's key was replaced. Its %2 key fingerprint is now %3. If the change is expected, "
                              "remove its line from %4.")
                               .arg(shown, QString::fromLatin1(kind->name), fingerprint, QDir::toNativeSeparators(file->path())),
                           file->path());
    for (const auto& file : files)
        if (file->check(hostBytes, port, key, 0) == LIBSSH2_KNOWNHOST_CHECK_MISMATCH)
            return changed(tr("%1 sent an %2 key, but a different kind of key is on file for it. The server may not be "
                              "the one you know. If its keys were changed, remove its line from %3.")
                               .arg(shown, QString::fromLatin1(kind->name), QDir::toNativeSeparators(file->path())),
                           file->path());
    *error = QStringLiteral("SSH: ") + tr("%1 isn't a known host yet. Its %2 key fingerprint is %3.")
                                           .arg(shown, offer.typeName, fingerprint);
    std::lock_guard lock(offersMutex);
    offers().insert(*error, offer);
    return false;
}

// Keyboard-interactive, for servers that ask for the password that way.
thread_local QByteArray interactiveSecret;
void answerPrompts(const char*, int, const char*, int, int count, const LIBSSH2_USERAUTH_KBDINT_PROMPT*,
                   LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses, void**) {
    for (int i = 0; i < count; ++i) {
        responses[i].text = static_cast<char*>(malloc(size_t(interactiveSecret.size())));
        std::memcpy(responses[i].text, interactiveSecret.constData(), size_t(interactiveSecret.size()));
        responses[i].length = unsigned(interactiveSecret.size());
    }
}

bool signIn(LIBSSH2_SESSION* session, const SshSettings& ssh, const QString& user, const QString& secret,
            const SshConfigEntry& config, const QString& sshDir, QString* error) {
    const QByteArray name = user.toUtf8();
    const QByteArray secretBytes = secret.toUtf8();
    // The ways the server takes, so asking for one it doesn't offer says what to change.
    const char* listed = libssh2_userauth_list(session, name.constData(), unsigned(name.size()));
    if (!listed && libssh2_userauth_authenticated(session)) return true;  // it wanted nothing more
    const QString methods = listed ? QString::fromLatin1(listed) : QString();
    const auto offers = [&](const char* method) { return methods.split(QLatin1Char(',')).contains(QLatin1String(method)); };
    if (!methods.isEmpty()) {
        if (!ssh.useKey && !offers("password") && !offers("keyboard-interactive") && offers("publickey")) {
            *error = QStringLiteral("SSH: ") + tr("%1 only signs in with a key. Set Sign In With to Key, and pick the key or leave "
                                                  "it empty for the agent and your usual keys.").arg(ssh.host);
            return false;
        }
        if (ssh.useKey && !offers("publickey") && (offers("password") || offers("keyboard-interactive"))) {
            *error = QStringLiteral("SSH: ") + tr("%1 doesn't take keys; it signs in with a password. Set Sign In With to Password.")
                                                   .arg(ssh.host);
            return false;
        }
    }
    if (!ssh.useKey) {
        if (libssh2_userauth_password_ex(session, name.constData(), unsigned(name.size()), secretBytes.constData(),
                                         unsigned(secretBytes.size()), nullptr) == 0)
            return true;
        interactiveSecret = secretBytes;
        const bool ok = libssh2_userauth_keyboard_interactive_ex(session, name.constData(), unsigned(name.size()), answerPrompts) == 0;
        interactiveSecret.fill('\0');
        if (!ok) *error = sshError(session, tr("The SSH password for %1 was turned down. Check the SSH user and password.").arg(user));
        return ok;
    }
    const auto tryKey = [&](const QString& path) {
        if (!QFileInfo::exists(path)) return LIBSSH2_ERROR_FILE;
        const QByteArray file = QFile::encodeName(path);
        return libssh2_userauth_publickey_fromfile_ex(session, name.constData(), unsigned(name.size()), nullptr,
                                                      file.constData(), secret.isEmpty() ? nullptr : secretBytes.constData());
    };
    if (!ssh.keyPath.isEmpty()) {
        const QString shown = QDir::toNativeSeparators(ssh.keyPath);
        const int result = tryKey(ssh.keyPath);
        if (result == 0) return true;
        if (!QFileInfo::exists(ssh.keyPath))
            *error = QStringLiteral("SSH: ") + tr("The key %1 isn't there.").arg(shown);
        else if (result == LIBSSH2_ERROR_FILE)
            *error = sshError(session, secret.isEmpty() ? tr("The key %1 couldn't be read. If it has a passphrase, enter it.").arg(shown)
                                                        : tr("The key %1 couldn't be read. Check its passphrase.").arg(shown));
        else
            // SSH doesn't say which: the user may not exist, or the key isn't one it knows.
            *error = sshError(session, tr("The server turned down the key %1 for %2. Check the SSH user, and that the "
                                          "server has this key's public half in its authorized_keys.").arg(shown, user));
        return false;
    }
    // No key named: the agent, then ~/.ssh/config's, then the usual ones.
    if (LIBSSH2_AGENT* agent = libssh2_agent_init(session)) {
        bool signedIn = false;
        if (libssh2_agent_connect(agent) == 0 && libssh2_agent_list_identities(agent) == 0) {
            libssh2_agent_publickey* identity = nullptr;
            while (!signedIn && libssh2_agent_get_identity(agent, &identity, identity) == 0)
                signedIn = libssh2_agent_userauth(agent, name.constData(), identity) == 0;
        }
        libssh2_agent_disconnect(agent);
        libssh2_agent_free(agent);
        if (signedIn) return true;
    }
    QStringList keys = config.identityFiles;
    for (const char* usual : {"id_ed25519", "id_ecdsa", "id_rsa"}) keys.append(QDir(sshDir).filePath(QString::fromLatin1(usual)));
    for (const QString& key : std::as_const(keys))
        if (tryKey(key) == 0) return true;
    *error = QStringLiteral("SSH: ") +
             tr("No key signed in as %1: none in the agent, ~/.ssh/config or the usual places worked.").arg(user);
    return false;
}

// Errors that end one channel; anything else ends the SSH session.
bool channelOnly(int code) {
    switch (code) {
    case LIBSSH2_ERROR_CHANNEL_OUTOFORDER:
    case LIBSSH2_ERROR_CHANNEL_FAILURE:
    case LIBSSH2_ERROR_CHANNEL_REQUEST_DENIED:
    case LIBSSH2_ERROR_CHANNEL_UNKNOWN:
    case LIBSSH2_ERROR_CHANNEL_WINDOW_EXCEEDED:
    case LIBSSH2_ERROR_CHANNEL_PACKET_EXCEEDED:
    case LIBSSH2_ERROR_CHANNEL_CLOSED:
    case LIBSSH2_ERROR_CHANNEL_EOF_SENT:
    case LIBSSH2_ERROR_CHANNEL_WINDOW_FULL:
    case LIBSSH2_ERROR_BAD_USE:
        return true;
    default:
        return false;
    }
}

// libssh2 sends one packet at a time, and a call that leaves one half sent has to be
// made again before any other packet can go. These say which call that was.
enum Owed : unsigned { OwesNothing = 0, OwesWrite = 1, OwesRead = 2, OwesEof = 4 };

struct Channel {
    Socket client = kNoSocket;
    LIBSSH2_CHANNEL* channel = nullptr;
    QByteArray toServer;  // read from the client, not yet taken by the channel
    QByteArray toClient;  // read from the channel, not yet taken by the client
    bool clientEof = false;
    bool eofSent = false;
    bool serverEof = false;
    bool failed = false;
    unsigned owes = OwesNothing;

    // A channel owing a read is read even while its client is behind.
    bool wantsRead() const { return !failed && !serverEof && (toClient.size() < kHeldBytes || (owes & OwesRead)); }
};

struct Closing {
    LIBSSH2_CHANNEL* channel;
    QElapsedTimer since;
    bool owes = false;
};

// Live tunnels, so connections to the same place share one.
std::mutex registryMutex;
std::map<QString, std::weak_ptr<SshTunnel>>& registry() {
    static std::map<QString, std::weak_ptr<SshTunnel>> tunnels;
    return tunnels;
}
std::atomic<int> liveTunnels{0};
std::atomic<int> liveThreads{0};
std::atomic<int> lostTunnels{0};

// The secret counts too, as a hash: a profile with a wrong password or passphrase
// must sign in for itself, not ride on a tunnel someone else opened.
QString registryKey(const TunnelRequest& r) {
    const QByteArray secret = QCryptographicHash::hash(r.secret.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("%1@%2:%3>%4:%5|%6|%7|%8")
        .arg(r.ssh.user, r.ssh.host)
        .arg(r.ssh.port)
        .arg(r.targetHost)
        .arg(r.targetPort)
        .arg(r.ssh.useKey ? r.ssh.keyPath : QStringLiteral("password"), r.sshDirectory, QString::fromLatin1(secret));
}

}  // namespace

SshConfigEntry readSshConfig(const QString& text, const QString& host, const QString& home) {
    SshConfigEntry out;
    bool applies = false;
    for (QString line : text.split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        const int split = int(line.indexOf(QRegularExpression(QStringLiteral("[\\s=]"))));
        const QString key = (split < 0 ? line : line.left(split)).toLower();
        const QString value = split < 0 ? QString() : line.mid(split + 1).trimmed().remove(QLatin1Char('"'));
        if (key == u"host") {
            applies = false;
            for (const QString& pattern : value.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts)) {
                const QRegularExpression glob(QRegularExpression::wildcardToRegularExpression(pattern),
                                              QRegularExpression::CaseInsensitiveOption);
                if (glob.match(host).hasMatch()) applies = true;
            }
            continue;
        }
        if (key == u"match") {  // too rich to follow; skip what it covers
            applies = false;
            continue;
        }
        if (!applies) continue;
        // The first value given for each wins, as in ssh.
        if (key == u"hostname" && out.hostName.isEmpty()) out.hostName = value;
        else if (key == u"user" && out.user.isEmpty()) out.user = value;
        else if (key == u"port" && out.port == 0) out.port = value.toInt();
        else if (key == u"identityfile") out.identityFiles.append(expandHome(value, home));
    }
    return out;
}

struct SshTunnel::Impl {
    Socket ssh = kNoSocket;
    Socket listener = kNoSocket;
    LIBSSH2_SESSION* session = nullptr;
    QByteArray targetHost;
    int targetPort = 0;
    QString key;
    std::atomic<bool> stop{false};
    std::atomic<bool> alive{true};
    std::mutex doneMutex;
    std::condition_variable doneSignal;
    bool done = false;

    void run();
    void teardown(std::list<Channel>& channels, std::deque<Socket>& waiting, std::vector<Closing>& closing, bool sessionDead);

    // Only for a tunnel that never started; a running one cleans up after itself.
    ~Impl() {
        if (session) {
            libssh2_session_disconnect(session, "Rowan is done with this tunnel");
            libssh2_session_free(session);
        }
        if (listener != kNoSocket) closeSocket(listener);
        if (ssh != kNoSocket) closeSocket(ssh);
    }
};

int SshTunnel::openCount() { return liveTunnels; }
int SshTunnel::runningThreads() { return liveThreads; }
int SshTunnel::lostCount() { return lostTunnels; }
bool SshTunnel::isAlive() const { return impl_->alive; }

QString SshTunnel::knownHostsFile() {
    const QString set = qEnvironmentVariable("ROWAN_KNOWN_HOSTS");
    if (!set.isEmpty()) return set;
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("known_hosts"));
}

// The error may come back wrapped, with more around it.
namespace {
std::optional<HostKey> offerFor(const QString& error, bool changed) {
    std::lock_guard lock(offersMutex);
    if (const auto it = offers().constFind(error); it != offers().constEnd())
        return it->changed == changed ? std::optional<HostKey>(*it) : std::nullopt;
    for (auto it = offers().cbegin(); it != offers().cend(); ++it)
        if (it->changed == changed && error.contains(it.key())) return *it;
    return std::nullopt;
}
}  // namespace

std::optional<HostKey> SshTunnel::unknownHostKey(const QString& error) { return offerFor(error, false); }
std::optional<HostKey> SshTunnel::changedHostKey(const QString& error) { return offerFor(error, true); }

bool SshTunnel::trustHostKey(const HostKey& key, QString* error) {
    const QString path = key.file.isEmpty() ? knownHostsFile() : key.file;
    // The user's own known_hosts is never written; its line is theirs to change.
    if (key.changed && !key.ownFile) {
        if (error) *error = tr("Rowan doesn't change %1. Remove the host's line there.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    // Other windows and other copies of Rowan may trust a host at the same moment.
    static std::mutex writing;
    std::lock_guard written(writing);
    QLockFile others(path + QStringLiteral(".lock"));
    if (!others.tryLock(kTrustLockMs)) {
        if (error) *error = tr("Couldn't write %1: it's in use.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::Append)) {
        if (error) *error = tr("Couldn't write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    const QByteArray entry = key.host.toUtf8() + ' ' + key.algorithm.toLatin1() + ' ' + key.key.toBase64();
    file.seek(0);
    QByteArray existing = file.readAll();
    // A replaced key: the host's old lines go, the rest stay as they were.
    if (key.changed) {
        QByteArray kept;
        for (const QByteArray& each : existing.split('\n')) {
            const QList<QByteArray> fields = each.simplified().split(' ');
            if (each.trimmed().isEmpty() || (!each.startsWith('@') && fields.value(0).split(',').contains(key.host.toUtf8()))) continue;
            kept += each + '\n';
        }
        file.close();
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(kept) != kept.size()) {
            if (error) *error = tr("Couldn't write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
            return false;
        }
        existing = kept;
        scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Removed the old key for %1").arg(key.host));
    }
    QByteArray line;
    if (!existing.isEmpty() && !existing.endsWith('\n')) line.append('\n');
    line += entry + '\n';
    // Trusted already, from another window's question: once is enough.
    bool present = false;
    for (const QByteArray& each : existing.split('\n')) present |= each.trimmed() == entry;
    if (!present && file.write(line) != line.size()) {
        if (error) *error = tr("Couldn't write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    file.close();
    scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Trusted %1 %2 %3").arg(key.host, key.typeName, key.fingerprint));
    std::lock_guard lock(offersMutex);
    offers().removeIf([&](QHash<QString, HostKey>::iterator it) { return it->host == key.host && it->fingerprint == key.fingerprint; });
    return true;
}

std::shared_ptr<SshTunnel> SshTunnel::open(const TunnelRequest& request, QString* error) {
    startNetworking();
    const QString key = registryKey(request);
    {
        std::lock_guard lock(registryMutex);
        if (auto live = registry()[key].lock(); live && live->isAlive()) return live;
    }
    const QString sshDir = request.sshDirectory.isEmpty() ? homeSsh() : request.sshDirectory;
    QFile configFile(QDir(sshDir).filePath(QStringLiteral("config")));
    const SshConfigEntry config = configFile.open(QIODevice::ReadOnly)
                                      ? readSshConfig(QString::fromUtf8(configFile.readAll()), request.ssh.host,
                                                      QDir::homePath())
                                      : SshConfigEntry{};
    // What the form leaves empty, ~/.ssh/config fills in.
    const QString host = config.hostName.isEmpty() ? request.ssh.host : config.hostName;
    const int port = request.ssh.port != 22 || config.port == 0 ? request.ssh.port : config.port;
    const QString user = !request.ssh.user.isEmpty() ? request.ssh.user
                         : !config.user.isEmpty()    ? config.user
                                                     : qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER"));
    if (host.isEmpty()) {
        *error = QStringLiteral("SSH: ") + tr("The SSH host is empty.");
        return {};
    }
    // Help > Enable SSH & Bash Script Log: each step, and the reason when one fails.
    struct Outcome {
        QString* error;
        ~Outcome() {
            if (error && !error->isEmpty()) scriptlog::write(QStringLiteral("SSH"), *error);
        }
    } outcome{error};
    scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Connecting to %1:%2 as %3, %4").arg(host).arg(port).arg(user,
                     request.ssh.useKey ? (request.ssh.keyPath.isEmpty() ? QStringLiteral("with the agent or the usual keys")
                                                                         : QStringLiteral("with the key ") + request.ssh.keyPath)
                                        : QStringLiteral("with a password")));

    auto impl = std::make_shared<Impl>();
    impl->key = key;
    impl->ssh = connectTo(host, port, error);
    if (impl->ssh == kNoSocket) return {};
    impl->session = libssh2_session_init();
    libssh2_session_set_timeout(impl->session, kSessionTimeoutMs);
    // The user's known_hosts is only read; what Rowan trusts goes in its own.
    const QString rowanFile = request.knownHostsFile.isEmpty() ? knownHostsFile() : request.knownHostsFile;
    std::vector<std::unique_ptr<KnownHostsFile>> known;
    known.push_back(std::make_unique<KnownHostsFile>(impl->session, QDir(sshDir).filePath(QStringLiteral("known_hosts"))));
    if (QFileInfo(rowanFile).absoluteFilePath() != QFileInfo(known.front()->path()).absoluteFilePath())
        known.push_back(std::make_unique<KnownHostsFile>(impl->session, rowanFile));
    preferKnownKinds(impl->session, known, host.toUtf8(), port);
    if (libssh2_session_handshake(impl->session, impl->ssh) != 0) {
        *error = sshError(impl->session, tr("%1 didn't answer as an SSH server.").arg(host));
        return {};
    }
    scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Handshake done"));
    const bool trusted = checkHostKey(impl->session, host, port, known, rowanFile, error);
    known.clear();
    if (!trusted) return {};
    scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Host key accepted"));
    if (!signIn(impl->session, request.ssh, user, request.secret, config, sshDir, error)) return {};
    scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Signed in as %1").arg(user));
    libssh2_keepalive_config(impl->session, 1, kKeepAliveSeconds);

    // The local end: 127.0.0.1 only, on a port the system picks.
    impl->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = 0;
    socklen_t length = sizeof(local);
    if (impl->listener == kNoSocket || bind(impl->listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0 ||
        listen(impl->listener, SOMAXCONN) != 0 ||
        getsockname(impl->listener, reinterpret_cast<sockaddr*>(&local), &length) != 0) {
        *error = QStringLiteral("SSH: ") + tr("Couldn't open a local port for the tunnel (%1).").arg(lastSocketError());
        return {};
    }
    setBlocking(impl->listener, false);
    impl->targetHost = request.targetHost.toUtf8();
    impl->targetPort = request.targetPort;
    const int localPort = ntohs(local.sin_port);

    scriptlog::write(QStringLiteral("SSH"), QStringLiteral("Tunnel open: 127.0.0.1:%1 to %2:%3")
                                                .arg(localPort).arg(request.targetHost).arg(request.targetPort));
    std::shared_ptr<SshTunnel> tunnel(new SshTunnel(impl));
    tunnel->localPort_ = localPort;
    ++liveThreads;
    std::thread([impl] {
        impl->run();
        {
            std::lock_guard lock(impl->doneMutex);
            impl->done = true;
        }
        impl->doneSignal.notify_all();
        --liveThreads;
    }).detach();
    std::lock_guard lock(registryMutex);
    registry()[key] = tunnel;
    return tunnel;
}

SshTunnel::SshTunnel(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) { ++liveTunnels; }

// The pump thread closes its channels and the session. Off the UI thread this waits
// for it a while, and leaves it to finish alone if the server is slow to say goodbye.
SshTunnel::~SshTunnel() {
    impl_->stop = true;
    const QCoreApplication* app = QCoreApplication::instance();
    if (!app || QThread::currentThread() != app->thread()) {
        std::unique_lock lock(impl_->doneMutex);
        impl_->doneSignal.wait_for(lock, std::chrono::milliseconds(kDestructorWaitMs), [this] { return impl_->done; });
    }
    {
        std::lock_guard lock(registryMutex);
        auto it = registry().find(impl_->key);
        if (it != registry().end() && it->second.expired()) registry().erase(it);
    }
    --liveTunnels;
}

// One loop for every channel, never blocking: new local connections become
// direct-tcpip channels, and bytes go both ways until either end closes. A client
// that stops reading only stops its own channel being read.
void SshTunnel::Impl::run() {
    libssh2_session_set_blocking(session, 0);
    std::vector<char> buffer(kBufferBytes);
    std::list<Channel> channels;
    std::deque<Socket> waiting;  // accepted, waiting for their channel
    std::vector<Closing> closing;
    QElapsedTimer opening;       // the channel open in flight; libssh2 has one at a time
    QElapsedTimer keepalive;
    keepalive.start();
    bool busy = false;
    bool sessionDead = false;
    bool keepaliveOwed = false;  // a keepalive went out only in part
    bool idleData = false;       // the server sent something with nothing here to read it
    const auto outbound = [this] {
        return (libssh2_session_block_directions(session) & LIBSSH2_SESSION_BLOCK_OUTBOUND) != 0;
    };
    const auto failedCall = [&](int code) {
        if (!channelOnly(code)) sessionDead = true;
    };
    // After a call: whether it left a packet half sent, or saw the last one go.
    const auto track = [&](bool wasBlocked, unsigned& owes, unsigned what) {
        if (!outbound()) owes = OwesNothing;
        else if (!wasBlocked) owes |= what;
    };

    while (!stop && !sessionDead) {
        // The rest of a half-sent keepalive goes before anything else. libssh2 sends
        // what's left of a packet on the next call that sends, and counts that call's
        // own packet as gone, so only another keepalive can safely carry it. That one
        // goes once its interval has passed, so the interval is cut to the least
        // meanwhile, and nothing else touches the session.
        if (keepaliveOwed) {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(ssh, &writable);
            timeval wait{0, kPollMs * 1000};
            if (select(int(ssh) + 1, nullptr, &writable, nullptr, &wait) < 0) break;
            if (!FD_ISSET(ssh, &writable)) continue;
            int next = 0;
            if (libssh2_keepalive_send(session, &next) != 0) {
                sessionDead = true;
                break;
            }
            if (!outbound()) {
                keepaliveOwed = false;
                libssh2_keepalive_config(session, 1, kKeepAliveSeconds);
                keepalive.start();
            } else {
                // Not due yet, or only part went again: wait rather than spin.
                std::this_thread::sleep_for(std::chrono::milliseconds(kPollMs));
            }
            continue;
        }
        fd_set readable, writable;
        FD_ZERO(&readable);
        FD_ZERO(&writable);
        Socket highest = listener;
        const auto watch = [&](Socket s, fd_set* set) {
            FD_SET(s, set);
            if (s > highest) highest = s;
        };
        watch(listener, &readable);
        // Something calls into libssh2 and so reads the SSH socket this round.
        bool drains = opening.isValid() || !waiting.empty() || !closing.empty();
        for (const Channel& c : channels) {
            drains |= c.wantsRead() || !c.toServer.isEmpty() || c.owes;
            if (!c.clientEof && !c.failed && c.toServer.isEmpty()) watch(c.client, &readable);
            if (!c.toClient.isEmpty() && !c.failed) watch(c.client, &writable);
        }
        if (drains) idleData = false;
        if (drains || !idleData) watch(ssh, &readable);
        const bool keepaliveDue = keepalive.elapsed() >= kKeepAliveSeconds * 1000;
        if (outbound() || keepaliveDue) watch(ssh, &writable);
        timeval wait{0, busy ? 0 : kPollMs * 1000};
        if (select(int(highest) + 1, &readable, &writable, nullptr, &wait) < 0) break;
        busy = false;

        // With nothing to read it, the SSH socket readable means the server closed or
        // sent something; only the first is worth acting on before there's a channel.
        if (!drains && FD_ISSET(ssh, &readable)) {
            char peek;
            const int got = recv(ssh, &peek, 1, MSG_PEEK);
            if (got == 0 || (got < 0 && !wouldBlock())) {
                sessionDead = true;
                break;
            }
            idleData = true;
        }

        if (FD_ISSET(listener, &readable)) {
            for (Socket client; (client = accept(listener, nullptr, nullptr)) != kNoSocket;) {
                // Past what select() can watch, a client is turned away rather than left hanging.
                if (channels.size() + waiting.size() >= kMaxClients) {
                    closeSocket(client);
                    continue;
                }
                setBlocking(client, false);
                setNoDelay(client);
                waiting.push_back(client);
            }
        }
        // An open in flight is seen through even when its client has given up.
        if (!waiting.empty() || opening.isValid()) {
            if (!opening.isValid()) opening.start();
            LIBSSH2_CHANNEL* channel =
                libssh2_channel_direct_tcpip_ex(session, targetHost.constData(), targetPort, "127.0.0.1", 0);
            const int code = channel ? 0 : libssh2_session_last_errno(session);
            if (channel) {
                if (waiting.empty()) {
                    closing.push_back({channel, {}});
                    closing.back().since.start();
                } else {
                    channels.push_back(Channel{waiting.front(), channel});
                    waiting.pop_front();
                }
                opening.invalidate();
                busy = true;
            } else if (code != LIBSSH2_ERROR_EAGAIN) {
                failedCall(code);
                if (!waiting.empty()) {
                    closeSocket(waiting.front());  // libpq sees the refusal and reports it
                    waiting.pop_front();
                }
                opening.invalidate();
            } else if (opening.elapsed() > kSessionTimeoutMs && !waiting.empty()) {
                closeSocket(waiting.front());
                waiting.pop_front();
                opening.start();
            }
        }

        for (auto it = channels.begin(); it != channels.end() && !sessionDead;) {
            Channel& c = *it;
            if (!outbound()) c.owes = OwesNothing;
            // Client to server: whatever's new, once what's waiting has gone.
            if (!c.clientEof && !c.failed && c.toServer.isEmpty() && FD_ISSET(c.client, &readable)) {
                const int got = recv(c.client, buffer.data(), int(buffer.size()), 0);
                if (got > 0) {
                    c.toServer.append(buffer.data(), got);
                    busy = true;
                } else if (got == 0) {
                    c.clientEof = true;
                } else if (!wouldBlock()) {
                    c.failed = true;
                }
            }
            // A failed channel still finishes the packet it left half sent, and nothing more.
            while (!c.toServer.isEmpty() && (!c.failed || (c.owes & OwesWrite))) {
                const bool wasBlocked = outbound();
                const ssize_t sent = libssh2_channel_write(c.channel, c.toServer.constData(), size_t(c.toServer.size()));
                track(wasBlocked, c.owes, OwesWrite);
                if (sent == LIBSSH2_ERROR_EAGAIN || sent == 0) break;  // 0: the server's window is full
                if (sent < 0) {
                    failedCall(int(sent));
                    c.failed = true;
                    c.owes &= ~unsigned(OwesWrite);
                    break;
                }
                c.toServer.remove(0, qsizetype(sent));
                busy = true;
                if (c.failed) break;
            }
            if (!c.eofSent && ((c.clientEof && c.toServer.isEmpty() && !c.failed) || (c.owes & OwesEof))) {
                const bool wasBlocked = outbound();
                const int sent = libssh2_channel_send_eof(c.channel);
                track(wasBlocked, c.owes, OwesEof);
                if (sent == 0) {
                    c.eofSent = true;
                } else if (sent != LIBSSH2_ERROR_EAGAIN) {
                    failedCall(sent);
                    c.failed = true;
                    c.owes &= ~unsigned(OwesEof);
                }
            }
            // Server to client, as fast as the client takes it.
            if (c.wantsRead() || (c.failed && (c.owes & OwesRead))) {
                const bool wasBlocked = outbound();
                const ssize_t got = libssh2_channel_read(c.channel, buffer.data(), buffer.size());
                track(wasBlocked, c.owes, OwesRead);
                if (got > 0 && !c.failed) {
                    c.toClient.append(buffer.data(), qsizetype(got));
                    busy = true;
                } else if (got < 0 && got != LIBSSH2_ERROR_EAGAIN) {
                    failedCall(int(got));
                    c.failed = true;
                    c.owes &= ~unsigned(OwesRead);
                }
                if (libssh2_channel_eof(c.channel)) c.serverEof = true;
            }
            if (!c.toClient.isEmpty() && !c.failed) {
                const int sent = send(c.client, c.toClient.constData(), int(c.toClient.size()), kSendFlags);
                if (sent > 0) {
                    c.toClient.remove(0, sent);
                    busy = true;
                } else if (sent < 0 && !wouldBlock()) {
                    c.failed = true;
                }
            }
            // Finished when either end fails, or the server has closed and the client has it all.
            const bool done = c.failed ? c.owes == OwesNothing : c.serverEof && c.toClient.isEmpty();
            if (done) {
                closeSocket(c.client);
                closing.push_back({c.channel, {}});
                closing.back().since.start();
                it = channels.erase(it);
                busy = true;
            } else {
                ++it;
            }
        }
        if (sessionDead) break;
        // Data another channel's read brought in waits inside libssh2; go round again at once.
        for (const Channel& c : channels) {
            if (!c.wantsRead()) continue;
            unsigned long queued = 0;
            libssh2_channel_window_read_ex(c.channel, &queued, nullptr);
            if (queued > 0) busy = true;
        }
        for (auto it = closing.begin(); it != closing.end();) {
            const bool wasBlocked = outbound();
            if (!wasBlocked) it->owes = false;
            const int freed = libssh2_channel_free(it->channel);
            it->owes = outbound() && (it->owes || !wasBlocked);
            // Past the deadline the session's own free takes it, unless it holds a packet half sent.
            if (freed == LIBSSH2_ERROR_EAGAIN && (it->owes || it->since.elapsed() < kTeardownTimeoutMs)) ++it;
            else it = closing.erase(it);
        }
        // A keepalive only when the socket has room and nothing is half sent, so it
        // usually goes whole; when it doesn't, the top of the loop finishes it.
        if (keepaliveDue && !outbound() && FD_ISSET(ssh, &writable)) {
            int next = 0;
            if (libssh2_keepalive_send(session, &next) != 0 &&
                libssh2_session_last_errno(session) != LIBSSH2_ERROR_EAGAIN)
                sessionDead = true;
            keepalive.start();
            if (!sessionDead && outbound()) {
                keepaliveOwed = true;
                libssh2_keepalive_config(session, 1, kKeepAliveRetrySeconds);
            }
        }
    }
    teardown(channels, waiting, closing, sessionDead);
}

// Clients first, so libpq hears at once that the tunnel is gone and reconnects.
void SshTunnel::Impl::teardown(std::list<Channel>& channels, std::deque<Socket>& waiting, std::vector<Closing>& closing,
                               bool sessionDead) {
    alive = false;
    if (sessionDead) scriptlog::write(QStringLiteral("SSH"), QStringLiteral("The SSH connection was lost"));
    closeSocket(listener);
    listener = kNoSocket;
    for (Socket s : waiting) closeSocket(s);
    for (const Channel& c : channels) closeSocket(c.client);
    if (sessionDead) ++lostTunnels;  // its clients see the close by now; watchers can look
    // A link that has stopped taking bytes, with a packet half sent, can't carry a
    // goodbye either: each one would wait out the timeout in turn.
    if (libssh2_session_block_directions(session) & LIBSSH2_SESSION_BLOCK_OUTBOUND) sessionDead = true;
    // A dead link fails every call at once instead of waiting out the timeout.
    if (sessionDead) shutdown(ssh, kShutBoth);
    libssh2_session_set_timeout(session, kTeardownTimeoutMs);
    libssh2_session_set_blocking(session, 1);
    // A server that stops answering gets one timeout, not one per channel; the
    // session's own free takes whatever is left.
    const auto goodbye = [&](LIBSSH2_CHANNEL* channel) {
        if (sessionDead || libssh2_channel_free(channel) != LIBSSH2_ERROR_TIMEOUT) return;
        sessionDead = true;
        shutdown(ssh, kShutBoth);
    };
    for (const Channel& c : channels) goodbye(c.channel);
    for (const Closing& c : closing) goodbye(c.channel);
    if (!sessionDead) libssh2_session_disconnect(session, "Rowan is done with this tunnel");
    libssh2_session_free(session);
    session = nullptr;
    closeSocket(ssh);
    ssh = kNoSocket;
}

}  // namespace rowan
