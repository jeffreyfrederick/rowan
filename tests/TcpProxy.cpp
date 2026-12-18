#include "TcpProxy.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <mutex>
#include <thread>
#include <utility>
#include <vector>

struct TcpProxy::Impl {
    SOCKET listener = INVALID_SOCKET;
    int target = 0;
    int port = 0;
    std::atomic<bool> stop{false};
    std::atomic<bool> frozen{false};
    std::atomic<bool> cutNow{false};
    std::atomic<int> open{0};
    std::thread thread;

    void run() {
        std::vector<std::pair<SOCKET, SOCKET>> pairs;
        std::vector<char> buffer(64 * 1024);
        const auto drop = [&](size_t i) {
            closesocket(pairs[i].first);
            closesocket(pairs[i].second);
            pairs.erase(pairs.begin() + std::ptrdiff_t(i));
        };
        while (!stop) {
            if (cutNow.exchange(false)) {
                while (!pairs.empty()) drop(pairs.size() - 1);
            }
            open = int(pairs.size());
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(listener, &readable);
            if (!frozen)
                for (const auto& p : pairs) {
                    FD_SET(p.first, &readable);
                    FD_SET(p.second, &readable);
                }
            timeval wait{0, 20 * 1000};
            if (select(0, &readable, nullptr, nullptr, &wait) < 0) continue;
            if (FD_ISSET(listener, &readable)) {
                const SOCKET client = accept(listener, nullptr, nullptr);
                if (client != INVALID_SOCKET) {
                    const SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                    sockaddr_in to{};
                    to.sin_family = AF_INET;
                    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                    to.sin_port = htons(u_short(target));
                    if (::connect(server, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0) {
                        pairs.emplace_back(client, server);
                    } else {
                        closesocket(server);
                        closesocket(client);
                    }
                }
            }
            if (frozen) continue;
            for (size_t i = pairs.size(); i-- > 0;) {
                bool dead = false;
                for (int side = 0; side < 2 && !dead; ++side) {
                    const SOCKET from = side ? pairs[i].second : pairs[i].first;
                    const SOCKET to = side ? pairs[i].first : pairs[i].second;
                    if (!FD_ISSET(from, &readable)) continue;
                    const int got = recv(from, buffer.data(), int(buffer.size()), 0);
                    if (got <= 0) {
                        dead = true;
                        break;
                    }
                    for (int done = 0; done < got;) {
                        const int n = send(to, buffer.data() + done, got - done, 0);
                        if (n <= 0) {
                            dead = true;
                            break;
                        }
                        done += n;
                    }
                }
                if (dead) drop(i);
            }
        }
        while (!pairs.empty()) drop(pairs.size() - 1);
    }
};

TcpProxy::TcpProxy(int targetPort) : impl_(std::make_unique<Impl>()) {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
    impl_->target = targetPort;
    impl_->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(local);
    bind(impl_->listener, reinterpret_cast<sockaddr*>(&local), sizeof(local));
    listen(impl_->listener, SOMAXCONN);
    getsockname(impl_->listener, reinterpret_cast<sockaddr*>(&local), &length);
    impl_->port = ntohs(local.sin_port);
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}

TcpProxy::~TcpProxy() {
    impl_->stop = true;
    impl_->thread.join();
    closesocket(impl_->listener);
    WSACleanup();
}

int TcpProxy::port() const { return impl_->port; }
void TcpProxy::cut() { impl_->cutNow = true; }
void TcpProxy::freeze(bool frozen) { impl_->frozen = frozen; }
int TcpProxy::connections() const { return impl_->open; }
