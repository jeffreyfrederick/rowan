#pragma once

#include <QObject>

#include <atomic>

namespace rowan {

// Settings every connection starts with. Drivers read them on their worker
// thread at connect; sessions pass changes on to connections already open.
class SessionDefaults : public QObject {
    Q_OBJECT
public:
    static SessionDefaults& instance();

    // 0 lets a statement run as long as it takes.
    int statementTimeoutMs() const { return timeoutMs_.load(std::memory_order_relaxed); }
    void setStatementTimeoutMs(int ms);

    // How often an open connection is pinged; 0 never pings it.
    int keepAliveMs() const { return keepAliveMs_.load(std::memory_order_relaxed); }
    void setKeepAliveMs(int ms);
    // How long a query may go unanswered before Rowan offers to reconnect; 0 waits forever.
    int queryTimeoutMs() const { return queryTimeoutMs_.load(std::memory_order_relaxed); }
    void setQueryTimeoutMs(int ms) { queryTimeoutMs_ = qMax(0, ms); }

signals:
    void statementTimeoutChanged(int ms);
    void keepAliveChanged(int ms);

private:
    SessionDefaults() = default;
    std::atomic<int> timeoutMs_{0};
    std::atomic<int> keepAliveMs_{30000};
    std::atomic<int> queryTimeoutMs_{300000};
};

}  // namespace rowan
