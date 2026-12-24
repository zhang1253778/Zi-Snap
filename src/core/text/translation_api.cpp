#include "translation_internal.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <utility>

namespace {

QString serverErrorMessage(const QJsonValue& json)
{
    const auto object = json.toObject();
    const auto errorValue = object.value(QStringLiteral("error"));
    QString detail;
    if (errorValue.isObject()) {
        detail = errorValue.toObject().value(QStringLiteral("message")).toString().trimmed();
    } else if (errorValue.isString()) {
        detail = errorValue.toString().trimmed();
    }
    if (detail.isEmpty()) detail = object.value(QStringLiteral("message")).toString().trimmed();
    if (detail.size() > 160) detail = detail.left(157) + QStringLiteral("…");
    return detail;
}

} // namespace

void TranslationService::translateApi(const Settings& settings, const QString& key, const QString& text,
                                      const QStringList& parts, const QString& source, const QString& target,
                                      Progress progress, std::function<void(Output)> finish)
{
    using namespace TranslationDetail;
    const QUrl endpointUrl = settings.provider == Provider::OpenAI
        ? resolveOpenAiEndpoint(settings.activeEndpoint())
        : QUrl(settings.activeEndpoint(), QUrl::StrictMode);
    QNetworkRequest request(endpointUrl);
    QJsonObject fields;
    if (settings.provider == Provider::LibreTranslate) {
        const QJsonValue input = parts.isEmpty() ? QJsonValue(text) : QJsonValue(QJsonArray::fromStringList(parts));
        fields = {{QStringLiteral("q"), input}, {QStringLiteral("source"), source}, {QStringLiteral("target"), target},
                  {QStringLiteral("format"), QStringLiteral("text")}};
        if (!key.isEmpty()) fields.insert(QStringLiteral("api_key"), key);
    } else {
        if (!key.isEmpty()) request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
        fields = openAiFields(settings, endpointUrl, text, parts, source, target);
    }
    if (progress) progress(QStringLiteral("正在翻译…"));
    const auto provider = settings.provider;
    const int timeout = provider == Provider::OpenAI ? 30000 : 15000;
    const auto handleResponse = [finish = std::move(finish), provider, count = parts.size()](NetworkResult response) {
        if (!response.ok) {
            const auto name = providerName(provider);
            QString error = response.timedOut ? QStringLiteral("%1 请求超时，请重试。").arg(name)
                : response.status == 401 || response.status == 403 ? QStringLiteral("%1 拒绝请求，请检查 API 密钥。").arg(name)
                : response.status == 429 ? QStringLiteral("%1 请求受限，请稍后重试。").arg(name)
                : response.status > 0 ? QStringLiteral("%1 请求失败（HTTP %2），请检查接口地址和模型配置。").arg(name).arg(response.status)
                : QStringLiteral("%1 无法连接服务器，请检查接口地址和网络状态。").arg(name);
            const auto detail = serverErrorMessage(response.json);
            if (!detail.isEmpty()) {
                error += QStringLiteral("\n%1").arg(detail);
            } else if (response.status == 0 && !response.timedOut && !response.networkError.isEmpty()) {
                error += QStringLiteral("\n%1").arg(response.networkError.left(160));
            }
            finish({.error = error});
            return;
        }
        const auto json = response.json.toObject();
        Output output;
        if (provider == Provider::LibreTranslate) {
            const auto translated = json.value(QStringLiteral("translatedText"));
            if (count == 0) {
                output.text = translated.toString();
            } else {
                for (const auto& entry : translated.toArray()) output.parts.append(entry.toString());
                if (output.parts.size() == count && std::ranges::none_of(output.parts, [](const QString& part) {
                    return part.trimmed().isEmpty();
                })) {
                    output.text = output.parts.join(QStringLiteral("\n\n"));
                }
            }
        } else {
            output.error = parseOpenAi(response, count, output.text, output.parts);
        }
        if (output.error.isEmpty() && output.text.trimmed().isEmpty()) {
            output.error = QStringLiteral("%1 没有返回有效译文，请检查服务配置或重试。").arg(providerName(provider));
            output.text.clear();
        }
        finish(std::move(output));
    };

    const auto payload = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    if (provider == Provider::OpenAI && settings.stream) {
        const bool plainTextStream = parts.isEmpty();
        sendStream(*network_, requests_, request, payload, timeout,
            [progress, plainTextStream](const QString& rawContent) {
                if (!progress || !plainTextStream) return;
                const auto preview = visibleStreamPreview(rawContent);
                if (!preview.isEmpty()) progress(preview);
            }, handleResponse);
    } else {
        send(*network_, requests_, request, payload, timeout, handleResponse);
    }
}
