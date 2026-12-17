#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;

class UpdateChecker final : public QObject
{
    Q_OBJECT

public:
    struct ReleaseInfo
    {
        QString version;
        QString url;
        QString notes;
        bool hasUpdate = false;
        QString error;
    };

    using Completed = std::function<void(ReleaseInfo)>;

    explicit UpdateChecker(QObject* parent = nullptr);
    explicit UpdateChecker(QNetworkAccessManager& network, QObject* parent = nullptr);

    static QUrl defaultEndpoint();
    static QUrl releasesPageUrl();
    static bool isSafeReleaseUrl(const QUrl& url);
    static bool isNewerVersion(const QString& current, const QString& remote);
    static ReleaseInfo parseReleaseJson(const QByteArray& payload, const QString& currentVersion);

    void checkLatest(const QString& currentVersion, Completed completed,
                     const QUrl& endpoint = defaultEndpoint());

private:
    QNetworkAccessManager* network_;
};
