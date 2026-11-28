#include "singleInstance.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QLocalSocket>
#include <QThread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace harmony::app {

SingleInstance::SingleInstance(const QString& lockPath)
    : lock_(lockPath),
      endpoint_(QStringLiteral("harmony-") + QString::fromLatin1(
          QCryptographicHash::hash(lockPath.toUtf8(), QCryptographicHash::Sha256).toHex().first(32))) {
    lock_.setStaleLockTime(0);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
}

SingleInstance::Start SingleInstance::start(const std::function<void()>& activate) {
    const QDeadlineTimer deadline(3000);
    do {
        if (lock_.tryLock(0)) {
            // Только владелец блокировки может убрать сокет после аварийного выхода.
            QLocalServer::removeServer(endpoint_);
            if (!server_.listen(endpoint_)) {
                lock_.unlock();
                return Start::Unavailable;
            }
            QObject::connect(&server_, &QLocalServer::newConnection, &server_, [this, activate] {
                while (auto* connection = server_.nextPendingConnection()) {
                    connection->deleteLater();
                }
                activate();
            });
            return Start::Primary;
        }
        if (lock_.error() != QLockFile::LockFailedError) return Start::Unavailable;

        qint64 owner = 0;
        if (lock_.getLockInfo(&owner, nullptr, nullptr)) {
#ifdef Q_OS_WIN
            // Процесс, который запустил пользователь, может передать право поднять окно.
            AllowSetForegroundWindow(static_cast<DWORD>(owner));
#endif
            QLocalSocket existing;
            existing.connectToServer(endpoint_);
            if (existing.state() == QLocalSocket::ConnectedState || existing.waitForConnected(100)) {
                return Start::Forwarded;
            }
        }
        // У владельца блокировки может ещё не быть слушающего сокета.
        QThread::msleep(25);
    } while (!deadline.hasExpired());
    return Start::Unavailable;
}

void SingleInstance::release() {
    server_.close();
    QObject::disconnect(&server_, &QLocalServer::newConnection, &server_, nullptr);
    lock_.unlock();
}

} // namespace harmony::app
