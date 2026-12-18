#include "SafetyOptions.h"

#include <QSettings>

#include "SessionDefaults.h"

namespace {

const QString kConfirmKey = QStringLiteral("safety/confirmUnfiltered");
const QString kTimeoutKey = QStringLiteral("safety/statementTimeout");
const QString kKeepAliveKey = QStringLiteral("connection/keepAlive");
const QString kQueryTimeoutKey = QStringLiteral("connection/queryTimeout");
const QString kDefaultSafeModeKey = QStringLiteral("safety/defaultSafeMode");
constexpr int kDefaultTimeout = 30;
constexpr int kDefaultQueryTimeout = SafetyOptions::kDefaultQueryTimeout;
constexpr int kKeepAliveMs = 30000;
constexpr int kMsPerSecond = 1000;

}  // namespace

SafetyOptions& SafetyOptions::instance() {
    static SafetyOptions options;
    return options;
}

SafetyOptions::SafetyOptions() {
    QSettings settings;
    confirmUnfiltered_ = settings.value(kConfirmKey, true).toBool();
    const int seconds = settings.value(kTimeoutKey, kDefaultTimeout).toInt();
    timeout_ = timeouts().contains(seconds) ? seconds : kDefaultTimeout;
    rowan::SessionDefaults::instance().setStatementTimeoutMs(timeout_ * kMsPerSecond);
    keepAlive_ = settings.value(kKeepAliveKey, true).toBool();
    rowan::SessionDefaults::instance().setKeepAliveMs(keepAlive_ ? kKeepAliveMs : 0);
    const int query = settings.value(kQueryTimeoutKey, kDefaultQueryTimeout).toInt();
    queryTimeout_ = query >= 0 && query <= kMaxQueryTimeout ? query : kDefaultQueryTimeout;
    rowan::SessionDefaults::instance().setQueryTimeoutMs(queryTimeout_ * kMsPerSecond);
    defaultSafeMode_ = rowan::safeModeFromKey(settings.value(kDefaultSafeModeKey).toString());
}

void SafetyOptions::setDefaultSafeMode(rowan::SafeMode mode) {
    if (mode == defaultSafeMode_) return;
    defaultSafeMode_ = mode;
    QSettings().setValue(kDefaultSafeModeKey, rowan::safeModeKey(mode));
    emit changed();
}

void SafetyOptions::setQueryTimeout(int seconds) {
    if (seconds < 0 || seconds > kMaxQueryTimeout || seconds == queryTimeout_) return;
    queryTimeout_ = seconds;
    QSettings().setValue(kQueryTimeoutKey, seconds);
    rowan::SessionDefaults::instance().setQueryTimeoutMs(seconds * kMsPerSecond);
    emit changed();
}

void SafetyOptions::setKeepAlive(bool on) {
    if (on == keepAlive_) return;
    keepAlive_ = on;
    QSettings().setValue(kKeepAliveKey, on);
    rowan::SessionDefaults::instance().setKeepAliveMs(on ? kKeepAliveMs : 0);
    emit changed();
}

void SafetyOptions::setConfirmUnfiltered(bool on) {
    if (on == confirmUnfiltered_) return;
    confirmUnfiltered_ = on;
    QSettings().setValue(kConfirmKey, on);
    emit changed();
}

void SafetyOptions::setStatementTimeout(int seconds) {
    if (!timeouts().contains(seconds) || seconds == timeout_) return;
    timeout_ = seconds;
    QSettings().setValue(kTimeoutKey, seconds);
    rowan::SessionDefaults::instance().setStatementTimeoutMs(seconds * kMsPerSecond);
    emit changed();
}
