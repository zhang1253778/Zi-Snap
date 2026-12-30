#include "single_instance_guard.h"

#include <QCryptographicHash>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QPointer>
#include <QStandardPaths>

namespace {

QString resolvedLockDir(const QString& lockDirectory)
{
    const QString base = lockDirectory.trimmed().isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::TempLocation)
        : lockDirectory.trimmed();
    QDir().mkpath(base);
    return QDir::cleanPath(base);
}

QString scopedUserName()
{
    QString user = qEnvironmentVariable("USER");
    if (user.isEmpty()) user = qEnvironmentVariable("USERNAME");
    return user;
}

QString hashedInstanceId(const QString& instanceKey, const QString& lockDir)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(instanceKey.toUtf8());
    hash.addData("|");
    hash.addData(scopedUserName().toUtf8());
    hash.addData("|");
    hash.addData(lockDir.toUtf8());
    return QStringLiteral("zisnap-") + QString::fromLatin1(hash.result().toHex().left(16));
}

} // namespace

struct SingleInstanceGuard::Impl
{
    Impl(const QString& instanceKey, const QString& lockDirectory)
        : serverName(hashedInstanceId(instanceKey, resolvedLockDir(lockDirectory))),
          lockFile(QDir(resolvedLockDir(lockDirectory)).filePath(serverName + QStringLiteral(".lock")))
    {
        lockFile.setStaleLockTime(0);
        server.setSocketOptions(QLocalServer::UserAccessOption);
    }

    bool startServer()
    {
        QLocalServer::removeServer(serverName);
        return server.listen(serverName);
    }

    bool notifyPrimary(const QByteArray& activationMessage) const
    {
        QLocalSocket socket;
        socket.connectToServer(serverName, QIODevice::WriteOnly);
        if (!socket.waitForConnected(400)) return false;
        const QByteArray payload = activationMessage.isEmpty() ? QByteArrayLiteral("activate") : activationMessage;
        socket.write(payload);
        socket.flush();
        socket.waitForBytesWritten(400);
        socket.disconnectFromServer();
        return true;
    }

    QString serverName;
    QLockFile lockFile;
    QLocalServer server;
    bool primary = false;
};

SingleInstanceGuard::SingleInstanceGuard(const QString& instanceKey, const QString& lockDirectory, QObject* parent)
    : QObject(parent), impl_(std::make_unique<Impl>(instanceKey, lockDirectory))
{
    connect(&impl_->server, &QLocalServer::newConnection, this, [this] {
        while (auto* client = impl_->server.nextPendingConnection()) {
            connect(client, &QLocalSocket::readyRead, this, [this, guarded = QPointer<QLocalSocket>(client)] {
                if (!guarded) return;
                const QByteArray payload = guarded->read(4096);
                guarded->disconnectFromServer();
                if (!payload.isEmpty()) emit activationRequested(payload);
            });
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
        }
    });
}

SingleInstanceGuard::~SingleInstanceGuard()
{
    if (impl_ && impl_->primary) {
        impl_->server.close();
        QLocalServer::removeServer(impl_->serverName);
        impl_->lockFile.unlock();
        impl_->primary = false;
    }
}

bool SingleInstanceGuard::isPrimary() const
{
    return impl_->primary;
}

QString SingleInstanceGuard::serverName() const
{
    return impl_->serverName;
}

bool SingleInstanceGuard::tryAcquire(const QByteArray& activationMessage)
{
    if (impl_->primary) return true;
    if (impl_->lockFile.tryLock(0)) {
        impl_->primary = true;
        impl_->startServer();
        return true;
    }
    if (impl_->notifyPrimary(activationMessage)) return false;
    // Retry briefly in case the previous primary was shutting down.
    if (impl_->lockFile.tryLock(150)) {
        impl_->primary = true;
        impl_->startServer();
        return true;
    }
    impl_->notifyPrimary(activationMessage);
    return false;
}
