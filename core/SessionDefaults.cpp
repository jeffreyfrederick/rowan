#include "SessionDefaults.h"

namespace rowan {

SessionDefaults& SessionDefaults::instance() {
    static SessionDefaults defaults;
    return defaults;
}

void SessionDefaults::setStatementTimeoutMs(int ms) {
    ms = qMax(0, ms);
    if (timeoutMs_.exchange(ms) == ms) return;
    emit statementTimeoutChanged(ms);
}

void SessionDefaults::setKeepAliveMs(int ms) {
    ms = qMax(0, ms);
    if (keepAliveMs_.exchange(ms) == ms) return;
    emit keepAliveChanged(ms);
}

}  // namespace rowan
