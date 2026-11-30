#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <functional>

class QNetworkAccessManager;

class TranslationService final : public QObject
{
public:
    using Completed = std::function<void(const QString& text, const QString& error)>;
    struct TargetLanguage { QString name; QString code; };

    TranslationService();
    static const QList<TargetLanguage>& targetLanguages();
    static QString savedEndpoint();
    QString request(const QString& endpoint, const QString& source, const QString& target, const QString& key,
                    Completed completed);

private:
    QNetworkAccessManager* network_;
};
