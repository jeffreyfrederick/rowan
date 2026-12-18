#include "ScriptLog.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>

#include <atomic>
#include <mutex>

namespace rowan::scriptlog {
namespace {

constexpr auto kEnabledKey = "help/scriptLog";
std::atomic<int> state{-1};  // -1 unread, 0 off, 1 on: read once, then kept here for every thread
std::mutex fileMutex;

}  // namespace

bool enabled() {
    int now = state.load();
    if (now < 0) {
        now = QSettings().value(kEnabledKey, false).toBool() ? 1 : 0;
        state.store(now);
    }
    return now == 1;
}

void setEnabled(bool on) {
    QSettings().setValue(kEnabledKey, on);
    state.store(on ? 1 : 0);
    write(QStringLiteral("Rowan"), on ? QStringLiteral("Log on") : QStringLiteral("Log off"));
}

QString path() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("ssh-and-script.log"));
}

void write(const QString& source, const QString& text) {
    if (!enabled() && source != u"Rowan") return;
    const QString line = QStringLiteral("%1  [%2] %3\n")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), source, text);
    std::lock_guard lock(fileMutex);
    QDir().mkpath(QFileInfo(path()).absolutePath());
    QFile file(path());
    if (file.open(QIODevice::Append | QIODevice::Text)) file.write(line.toUtf8());
}

}  // namespace rowan::scriptlog
