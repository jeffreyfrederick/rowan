#pragma once

#include <atomic>
#include <memory>

// A TCP relay on 127.0.0.1 in front of a local port, for tests that need the far
// end to vanish or hang: cut() drops every connection at once, as a server that's
// killed does, and freeze() stops passing bytes, as one that hangs does.
class TcpProxy {
public:
    explicit TcpProxy(int targetPort);
    ~TcpProxy();
    TcpProxy(const TcpProxy&) = delete;
    TcpProxy& operator=(const TcpProxy&) = delete;

    int port() const;
    void cut();
    void freeze(bool frozen);
    int connections() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
