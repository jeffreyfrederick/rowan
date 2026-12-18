#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

#include "Types.h"

namespace rowan {

struct TunnelRequest {
    SshSettings ssh;
    QString secret;      // the SSH password, or the key's passphrase
    QString targetHost;  // as the SSH host sees it, like db.internal
    int targetPort = 5432;
    // Where the config and the user's known_hosts are read: ~/.ssh by default.
    QString sshDirectory;
    // Rowan's own known_hosts, where trusted keys are written. Empty: knownHostsFile().
    QString knownHostsFile;
};

// A host key the server offered that no known_hosts has yet, for the user to check.
struct HostKey {
    QString host;         // as written in known_hosts: host, or [host]:port
    QString algorithm;    // ssh-ed25519, ssh-rsa, ecdsa-sha2-nistp256
    QString typeName;     // ED25519, RSA, ECDSA
    QString fingerprint;  // SHA256:..., as ssh prints it
    QByteArray key;       // the raw key blob
    QString file;         // the known_hosts it goes into once trusted
    // A known host that sent a different key: file holds the old one, and
    // ownFile says it's Rowan's, the only one it may be replaced in.
    bool changed = false;
    bool ownFile = true;
};

// A local port that leads to the database through an SSH host. Every connection
// to the same target through the same host shares one SSH session, and the
// tunnel closes when the last of them lets go. One thread per tunnel pumps all
// its channels without blocking, so a client that stops reading holds up only
// its own channel: libssh2 sessions aren't thread-safe.
class SshTunnel {
public:
    // Connects, checks the host key against known_hosts, signs in and starts
    // listening on 127.0.0.1. A host seen for the first time fails with its
    // fingerprint; unknownHostKey reads it back, and trustHostKey keeps it.
    // Blocks; call it off the UI thread. Errors start with "SSH: ".
    static std::shared_ptr<SshTunnel> open(const TunnelRequest& request, QString* error);

    // The key behind an open() error for a host not known yet, if it was one.
    static std::optional<HostKey> unknownHostKey(const QString& error);
    // The new key behind an open() error for a host whose key changed, if it was one.
    static std::optional<HostKey> changedHostKey(const QString& error);
    // Writes the key to its known_hosts, so the next open() trusts it. A changed
    // key replaces the host's old lines there, and only in Rowan's own file.
    static bool trustHostKey(const HostKey& key, QString* error = nullptr);
    // Rowan's known_hosts: ROWAN_KNOWN_HOSTS, or known_hosts in the app's data folder.
    static QString knownHostsFile();

    ~SshTunnel();
    SshTunnel(const SshTunnel&) = delete;
    SshTunnel& operator=(const SshTunnel&) = delete;

    int localPort() const { return localPort_; }
    bool isAlive() const;
    // How many tunnels are open now, and how many pump threads still run, for tests.
    static int openCount();
    static int runningThreads();
    // Goes up each time a tunnel loses its server, so connections over SSH can look
    // at once rather than at their next keep-alive. Safe from any thread.
    static int lostCount();

private:
    struct Impl;
    explicit SshTunnel(std::shared_ptr<Impl> impl);

    std::shared_ptr<Impl> impl_;
    int localPort_ = 0;
};

// The bits of ~/.ssh/config Rowan uses for one host alias.
struct SshConfigEntry {
    QString hostName;
    QString user;
    int port = 0;
    QStringList identityFiles;
};
SshConfigEntry readSshConfig(const QString& text, const QString& host, const QString& home);

}  // namespace rowan
