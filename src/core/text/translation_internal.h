#pragma once

#include "translation_service.h"

#include <QJsonObject>
#include <QNetworkRequest>

class QNetworkReply;

namespace TranslationDetail {

inline const auto unknownSourceError = QStringLiteral("无法确定原文语言。请选择原文语言后重试。");

QString detectedLanguage(const QString& text);
bool sameLanguage(const QString& source, const QString& target);

struct NetworkResult {
    QJsonValue json;
    int status = 0;
    bool ok = false;
    bool timedOut = false;
    QString networkError;
    QString streamContent;
    QString streamFinishReason;
    bool usedStream = false;
};

QNetworkReply* send(QNetworkAccessManager& network, QObject& context, QNetworkRequest request, QByteArray body,
                    int timeout, std::function<void(NetworkResult)> completed);
QNetworkReply* sendStream(QNetworkAccessManager& network, QObject& context, QNetworkRequest request, QByteArray body,
                          int timeout, std::function<void(const QString&)> onContent,
                          std::function<void(NetworkResult)> completed);

QJsonObject openAiFields(const TranslationService::Settings& settings, const QUrl& endpointUrl,
                         const QString& text, const QStringList& parts, const QString& source, const QString& target);
QString parseOpenAi(const NetworkResult& response, qsizetype count, QString& text, QStringList& parts);
QString visibleStreamPreview(QString text);

} // namespace TranslationDetail
