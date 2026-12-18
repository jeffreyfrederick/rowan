#pragma once

#include <QObject>
#include <QStringList>

#include <functional>

class QLocalServer;

// One Rowan per user: a second launch hands its command line to the first and quits,
// and the first comes to the front, the way single-window apps on Windows behave.
class SingleInstance : public QObject {
    Q_OBJECT
public:
    // The pipe's name: per user and per app name, so a test or demo build keeps its own.
    static QString defaultName();

    // Hands args to a running copy listening on name. False when none answers.
    // Short local waits, before any window exists.
    static bool sendToRunning(const QStringList& args, const QString& name = defaultName());

    // Listens on name; each later launch's args reach handler.
    explicit SingleInstance(std::function<void(const QStringList&)> handler, const QString& name = defaultName(),
                            QObject* parent = nullptr);
    bool isListening() const;

private:
    QLocalServer* server_;
    std::function<void(const QStringList&)> handler_;
};
