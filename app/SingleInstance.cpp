#include "SingleInstance.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
constexpr int kConnectMs = 300;  // a running copy answers at once; none at all fails faster
constexpr int kWriteMs = 1000;
}  // namespace

QString SingleInstance::defaultName() {
    const QByteArray who = (QDir::homePath() + u'|' + QCoreApplication::organizationName() + u'|' +
                            QCoreApplication::applicationName())
                               .toUtf8();
    return QStringLiteral("rowan-") + QString::fromLatin1(QCryptographicHash::hash(who, QCryptographicHash::Sha256).toHex().left(16));
}

bool SingleInstance::sendToRunning(const QStringList& args, const QString& name) {
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(kConnectMs)) return false;
#ifdef Q_OS_WIN
    // Windows only lets the app in front hand the foreground on; the running copy needs it.
    AllowSetForegroundWindow(ASFW_ANY);
#endif
    socket.write(QJsonDocument(QJsonArray::fromStringList(args)).toJson(QJsonDocument::Compact));
    socket.flush();
    const bool sent = socket.waitForBytesWritten(kWriteMs) || socket.bytesToWrite() == 0;
    socket.disconnectFromServer();
    if (socket.state() != QLocalSocket::UnconnectedState) socket.waitForDisconnected(kWriteMs);
    return sent;
}

SingleInstance::SingleInstance(std::function<void(const QStringList&)> handler, const QString& name, QObject* parent)
    : QObject(parent), server_(new QLocalServer(this)), handler_(std::move(handler)) {
    server_->setSocketOptions(QLocalServer::UserAccessOption);  // only this user's launches
    if (!server_->listen(name)) {
        // A name left over from a crash (Unix sockets keep their file); nothing answered on it.
        QLocalServer::removeServer(name);
        server_->listen(name);
    }
    connect(server_, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* socket = server_->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // The whole message comes before the sender hangs up.
            connect(socket, &QLocalSocket::readChannelFinished, this, [this, socket] {
                const QJsonDocument doc = QJsonDocument::fromJson(socket->readAll());
                QStringList args;
                for (const QJsonValue& v : doc.array()) args.append(v.toString());
                if (handler_) handler_(args);
            });
        }
    });
}

bool SingleInstance::isListening() const { return server_->isListening(); }
