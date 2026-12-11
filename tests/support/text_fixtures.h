#pragma once

#include "text/ocr_service.h"

#include <QBuffer>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>

namespace TestSupport {

class StubOcrBackend final : public OcrBackend
{
public:
    explicit StubOcrBackend(OcrEngine engine) : engine_(engine) {}
    OcrEngine engine() const override { return engine_; }
    QString unavailableReason() const override { return available ? QString{} : QStringLiteral("unavailable"); }
    TextRecognition recognize(const QImage&) const override
    {
        if (!available) return {.error = unavailableReason()};
        ++attempts;
        return result;
    }

    bool available = true;
    TextRecognition result;
    mutable int attempts = 0;

private:
    OcrEngine engine_;
};

class TranslationReply final : public QNetworkReply
{
public:
    TranslationReply(const QByteArray& data, int status, QObject* parent) : QNetworkReply(parent)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (status >= 400) setError(QNetworkReply::UnknownContentError, QStringLiteral("fixture HTTP error"));
        buffer_.setData(data);
        buffer_.open(ReadOnly);
        open(ReadOnly);
        QTimer::singleShot(0, this, [this] {
            setFinished(true);
            emit readyRead();
            emit finished();
        });
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return buffer_.bytesAvailable() + QNetworkReply::bytesAvailable(); }

private:
    qint64 readData(char* data, qint64 size) override { return buffer_.read(data, size); }
    QBuffer buffer_;
};

class TranslationNetwork final : public QNetworkAccessManager
{
public:
    struct Response { QByteArray data; int status = 200; };
    QList<Response> responses;
    QList<QNetworkRequest> requests;
    QList<QByteArray> bodies;

private:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& outgoing, QIODevice* data) override
    {
        requests.append(outgoing);
        bodies.append(data ? data->readAll() : QByteArray{});
        auto reply = responses.takeFirst();
        return new TranslationReply(reply.data, reply.status, this);
    }
};

} // namespace TestSupport
