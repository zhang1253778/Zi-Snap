#pragma once

#include <QFutureWatcher>
#include <QImage>
#include <QPolygonF>
#include <QTimer>
#include <QUrl>

#include <optional>

struct QrCodeResult
{
    QString text;
    QUrl httpUrl;
    QRectF bounds;
    QPolygonF corners; // Physical pixels in the input image, including when scanning a subregion.

    bool isHttpUrl() const { return !httpUrl.isEmpty(); }
};

class QrCodeService final : public QObject
{
    Q_OBJECT

public:
    explicit QrCodeService(QObject* parent = nullptr);
    static QList<QrCodeResult> decode(const QImage& image, QRect region = {});
    void scan(QImage image, QRect region = {}, int debounceMs = 0);
    void invalidate();

signals:
    void scanStarted();
    void resultsReady(const QList<QrCodeResult>& results);

private:
    void startPending();

    struct Request { QImage image; QRect region; };
    QTimer debounce_;
    QFutureWatcher<QList<QrCodeResult>> worker_;
    std::optional<Request> pending_;
    std::optional<quint64> activeGeneration_;
    quint64 generation_ = 0;
};
