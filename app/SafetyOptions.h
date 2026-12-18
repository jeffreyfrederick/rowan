#pragma once

#include <QList>
#include <QObject>

#include "Types.h"

// Guards against the mistakes every database user makes once, from Settings.
class SafetyOptions : public QObject {
    Q_OBJECT
public:
    static SafetyOptions& instance();

    // Ask before an UPDATE or DELETE that has no WHERE.
    bool confirmUnfiltered() const { return confirmUnfiltered_; }
    void setConfirmUnfiltered(bool on);

    // Seconds a statement may run before the server stops it; 0 never stops it.
    static QList<int> timeouts() { return {0, 15, 30, 60, 300}; }
    int statementTimeout() const { return timeout_; }
    void setStatementTimeout(int seconds);

    // Ping open connections every 30 seconds, so idle ones aren't dropped and a
    // lost one is noticed at once.
    bool keepAlive() const { return keepAlive_; }
    void setKeepAlive(bool on);

    // Seconds without an answer before Rowan offers to reconnect; 0 never does.
    static constexpr int kDefaultQueryTimeout = 300;      // seconds, five minutes
    static constexpr int kMaxQueryTimeout = 24 * 60 * 60;  // a day
    static QList<int> queryTimeouts() { return {0, 60, 300, 900}; }  // the old presets, still valid
    int queryTimeout() const { return queryTimeout_; }
    void setQueryTimeout(int seconds);

    // The Safe Mode a new connection starts with (Default Safe Mode for new connection).
    rowan::SafeMode defaultSafeMode() const { return defaultSafeMode_; }
    void setDefaultSafeMode(rowan::SafeMode mode);

signals:
    void changed();

private:
    SafetyOptions();
    bool confirmUnfiltered_ = true;
    int timeout_ = 30;
    bool keepAlive_ = true;
    int queryTimeout_ = 300;
    rowan::SafeMode defaultSafeMode_ = rowan::SafeMode::Silent;
};
