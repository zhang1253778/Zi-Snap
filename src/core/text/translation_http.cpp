#include "translation_internal.h"
#include "config/app_logger.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>

#include <memory>

namespace TranslationDetail {

constexpr qint64 kMaxTranslationResponseBytes = 4LL * 1024 * 1024;

QNetworkReply* send(QNetworkAccessManager& network, QObject& context, QNetworkRequest request, QByteArray body,
                    int timeout, std::function<void(NetworkResult)> completed)
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(timeout);
    if (!body.isEmpty()) request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    auto* reply = body.isEmpty() ? network.get(request) : network.post(request, body);
    const QDeadlineTimer deadline(timeout, Qt::PreciseTimer);
    QTimer::singleShot(timeout, Qt::PreciseTimer, reply, [reply] {
        if (reply->isRunning()) reply->abort();
    });
    auto buffer = std::make_shared<QByteArray>();
    auto oversized = std::make_shared<bool>(false);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, buffer, oversized] {
        if (*oversized) return;
        const QByteArray chunk = reply->readAll();
        if (buffer->size() + chunk.size() > kMaxTranslationResponseBytes) {
            *oversized = true;
            qCWarning(logText) << "Translation HTTP response exceeded size cap";
            reply->abort();
            return;
        }
        buffer->append(chunk);
    });
    QObject::connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    QObject::connect(reply, &QNetworkReply::finished, &context,
                     [reply, deadline, buffer, oversized, completed = std::move(completed)] {
        const auto error = reply->error();
        if (!*oversized) {
            const QByteArray tail = reply->readAll();
            if (buffer->size() + tail.size() > kMaxTranslationResponseBytes) *oversized = true;
            else buffer->append(tail);
        }
        if (*oversized) {
            completed({{}, reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), false, false,
                       QStringLiteral("翻译服务响应体积超过上限。")});
            return;
        }
        QJsonParseError parseError;
        const auto payload = QJsonDocument::fromJson(*buffer, &parseError);
        if (!buffer->isEmpty() && parseError.error != QJsonParseError::NoError && error == QNetworkReply::NoError) {
            qCWarning(logText) << "Translation JSON parse error:" << parseError.errorString();
        }
        completed({payload.isArray() ? QJsonValue(payload.array()) : QJsonValue(payload.object()),
                   reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), error == QNetworkReply::NoError,
                   error == QNetworkReply::TimeoutError || (error == QNetworkReply::OperationCanceledError && deadline.hasExpired()),
                   error == QNetworkReply::NoError ? QString{} : reply->errorString()});
    });
    return reply;
}

QNetworkReply* sendStream(QNetworkAccessManager& network, QObject& context, QNetworkRequest request, QByteArray body,
                          int timeout, std::function<void(const QString&)> onContent,
                          std::function<void(NetworkResult)> completed)
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(timeout);
    request.setRawHeader("Accept", "text/event-stream");
    if (!body.isEmpty()) request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    auto* reply = network.post(request, body);

    struct StreamState {
        QByteArray raw;
        QByteArray lineBuffer;
        QString content;
        QString finishReason;
        QJsonValue inlineError;
        bool sawSse = false;
        bool oversized = false;
        qint64 totalBytes = 0;
        QDeadlineTimer deadline;
        QPointer<QTimer> timer;
    };
    auto state = std::make_shared<StreamState>();
    state->deadline.setRemainingTime(timeout, Qt::PreciseTimer);
    auto* timer = new QTimer(reply);
    timer->setSingleShot(true);
    timer->setTimerType(Qt::PreciseTimer);
    state->timer = timer;
    QObject::connect(timer, &QTimer::timeout, reply, [reply] {
        if (reply->isRunning()) reply->abort();
    });
    timer->start(timeout);

    const auto processLines = [state, onContent = std::move(onContent)](bool flush) {
        while (true) {
            const qsizetype newline = state->lineBuffer.indexOf('\n');
            if (newline == -1 && !flush) break;
            QByteArray line = newline == -1 ? std::exchange(state->lineBuffer, {})
                                            : state->lineBuffer.left(newline);
            if (newline != -1) state->lineBuffer.remove(0, newline + 1);
            if (line.endsWith('\r')) line.chop(1);
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(':')) {
                if (newline == -1) break;
                continue;
            }
            if (!line.startsWith("data:")) {
                if (newline == -1) break;
                continue;
            }
            state->sawSse = true;
            const QByteArray payload = line.mid(5).trimmed();
            if (payload.isEmpty() || payload == "[DONE]") {
                if (newline == -1) break;
                continue;
            }
            const auto doc = QJsonDocument::fromJson(payload);
            if (!doc.isObject()) {
                if (newline == -1) break;
                continue;
            }
            const auto obj = doc.object();
            if (obj.contains(QStringLiteral("error"))) {
                state->inlineError = obj;
                if (newline == -1) break;
                continue;
            }
            const auto choice = obj.value(QStringLiteral("choices")).toArray().at(0).toObject();
            const auto reason = choice.value(QStringLiteral("finish_reason")).toString();
            if (!reason.isEmpty()) state->finishReason = reason;
            const auto delta = choice.value(QStringLiteral("delta")).toObject();
            const auto piece = delta.value(QStringLiteral("content")).toString();
            if (!piece.isEmpty()) {
                state->content += piece;
                if (onContent) onContent(state->content);
            }
            if (newline == -1) break;
        }
    };

    QObject::connect(reply, &QNetworkReply::readyRead, &context, [reply, state, timeout, processLines] {
        if (state->oversized) return;
        const auto chunk = reply->readAll();
        if (chunk.isEmpty()) return;
        state->totalBytes += chunk.size();
        if (state->totalBytes > kMaxTranslationResponseBytes) {
            state->oversized = true;
            qCWarning(logText) << "Translation SSE stream exceeded size cap";
            reply->abort();
            return;
        }
        state->deadline.setRemainingTime(timeout, Qt::PreciseTimer);
        if (state->timer) state->timer->start(timeout);
        if (state->raw.size() < kMaxTranslationResponseBytes) state->raw += chunk;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400) return;
        state->lineBuffer += chunk;
        processLines(false);
    });
    QObject::connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    QObject::connect(reply, &QNetworkReply::finished, &context, [reply, state, processLines, completed = std::move(completed)] {
        if (state->timer) state->timer->stop();
        if (!state->oversized) {
            const auto remaining = reply->readAll();
            if (!remaining.isEmpty()) {
                state->totalBytes += remaining.size();
                if (state->totalBytes > kMaxTranslationResponseBytes) {
                    state->oversized = true;
                } else {
                    state->raw += remaining;
                    state->lineBuffer += remaining;
                }
            }
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (state->oversized) {
            completed({{}, status, false, false, QStringLiteral("翻译流式响应体积超过上限。")});
            return;
        }
        const auto error = reply->error();
        const bool timedOut = error == QNetworkReply::TimeoutError
            || (error == QNetworkReply::OperationCanceledError && state->deadline.hasExpired());
        if (error == QNetworkReply::NoError && status < 400) {
            processLines(true);
        }
        if (state->inlineError.isObject()) {
            completed({state->inlineError, status > 0 ? status : 500, false, false, {}, {}, {}, true});
            return;
        }
        if (state->sawSse && error == QNetworkReply::NoError) {
            completed({{}, status, true, false, {}, state->content, state->finishReason, true});
            return;
        }
        const auto payload = QJsonDocument::fromJson(state->raw);
        completed({payload.isArray() ? QJsonValue(payload.array()) : QJsonValue(payload.object()),
                   status, error == QNetworkReply::NoError, timedOut,
                   error == QNetworkReply::NoError ? QString{} : reply->errorString()});
    });
    return reply;
}

} // namespace TranslationDetail
