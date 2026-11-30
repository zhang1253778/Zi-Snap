#include "translation_service.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>

#include <utility>

namespace {

const auto endpointKey = QStringLiteral("translation/endpoint");

} // namespace

TranslationService::TranslationService() : network_(new QNetworkAccessManager(this))
{
}

const QList<TranslationService::TargetLanguage>& TranslationService::targetLanguages()
{
    static const QList<TargetLanguage> languages{
        {QStringLiteral("中文"), QStringLiteral("zh")}, {QStringLiteral("英语"), QStringLiteral("en")},
        {QStringLiteral("日语"), QStringLiteral("ja")}, {QStringLiteral("韩语"), QStringLiteral("ko")},
        {QStringLiteral("法语"), QStringLiteral("fr")}, {QStringLiteral("德语"), QStringLiteral("de")},
        {QStringLiteral("西班牙语"), QStringLiteral("es")},
    };
    return languages;
}

QString TranslationService::savedEndpoint()
{
    return QSettings().value(endpointKey).toString();
}

QString TranslationService::request(const QString& endpoint, const QString& source, const QString& target,
                                    const QString& key, Completed completed)
{
    const QUrl url(endpoint.trimmed(), QUrl::StrictMode);
    const bool loopback = url.host() == QStringLiteral("localhost") || url.host() == QStringLiteral("127.0.0.1")
        || url.host() == QStringLiteral("::1");
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || (url.scheme() != QStringLiteral("https") && !(loopback && url.scheme() == QStringLiteral("http")))) {
        return QStringLiteral("请输入 HTTPS 接口地址。本机服务也可以使用 HTTP。");
    }
    const auto text = source.trimmed();
    if (text.isEmpty()) return QStringLiteral("请输入或识别要翻译的文字。");

    QSettings().setValue(endpointKey, url.toString());
    QJsonObject fields{{QStringLiteral("q"), text}, {QStringLiteral("source"), QStringLiteral("auto")},
                       {QStringLiteral("target"), target}, {QStringLiteral("format"), QStringLiteral("text")}};
    if (!key.isEmpty()) fields.insert(QStringLiteral("api_key"), key);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(15000);
    auto* reply = network_->post(request, QJsonDocument(fields).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [reply, completed = std::move(completed)] {
        const auto payload = QJsonDocument::fromJson(reply->readAll()).object();
        const auto result = payload.value(QStringLiteral("translatedText"));
        const bool success = reply->error() == QNetworkReply::NoError && result.isString();
        reply->deleteLater();
        if (success) completed(result.toString(), {});
        else completed({}, QStringLiteral("翻译失败。请检查接口地址、密钥和服务状态。"));
    });
    return {};
}
