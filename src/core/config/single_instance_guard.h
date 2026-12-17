#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

class SingleInstanceGuard final : public QObject
{
    Q_OBJECT

public:
    explicit SingleInstanceGuard(const QString& instanceKey, const QString& lockDirectory = {}, QObject* parent = nullptr);
    ~SingleInstanceGuard() override;

    bool tryAcquire(const QByteArray& activationMessage = QByteArrayLiteral("activate"));
    bool isPrimary() const;
    QString serverName() const;

signals:
    void activationRequested(const QByteArray& message);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
