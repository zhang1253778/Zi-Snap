#include "qrcode_service.h"

#include "imaging/coordinate_mapper.h"
#include "quirc.h"

#include <QStringDecoder>
#include <QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

namespace {

constexpr int maxScanSide = 4096;

QUrl httpUrl(const QString& text)
{
    if (!text.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
        && !text.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) return {};
    for (const auto ch : text) {
        if (ch.isSpace() || ch.category() == QChar::Other_Control || ch.category() == QChar::Other_Format
            || ch == u'\\') return {};
    }
    const QUrl url(text, QUrl::StrictMode);
    return url.isValid() && !url.host().isEmpty() && !url.authority().contains(u'@') ? url : QUrl{};
}

QList<QrCodeResult> decodeRegion(const QImage& image, QRect region)
{
    auto sample = region == image.rect() ? image : image.copy(region);
    const double scale = std::min({1.0, double(maxScanSide) / region.width(), double(maxScanSide) / region.height(),
                                   std::sqrt(8'000'000.0 / (double(region.width()) * region.height()))});
    if (scale < 1) {
        sample = sample.scaled(qMax(1, qRound(region.width() * scale)), qMax(1, qRound(region.height() * scale)),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    const auto gray = std::move(sample).convertToFormat(QImage::Format_Grayscale8);
    const std::unique_ptr<quirc, decltype(&quirc_destroy)> scanner(quirc_new(), quirc_destroy);
    if (gray.isNull() || !scanner || quirc_resize(scanner.get(), gray.width(), gray.height()) != 0) return {};

    auto* buffer = quirc_begin(scanner.get(), nullptr, nullptr);
    for (int y = 0; y < gray.height(); ++y, buffer += gray.width()) {
        std::memcpy(buffer, gray.constScanLine(y), gray.width());
    }
    quirc_end(scanner.get());

    const auto toImage = CoordinateMapper::between(QRectF(gray.rect()), QRectF(region));
    QList<QrCodeResult> results;
    const int count = quirc_count(scanner.get());
    for (int index = 0; index < count; ++index) {
        quirc_code code;
        quirc_data data;
        quirc_extract(scanner.get(), index, &code);
        if (quirc_decode(&code, &data) != QUIRC_SUCCESS) {
            quirc_flip(&code);
            if (quirc_decode(&code, &data) != QUIRC_SUCCESS) continue;
        }
        QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless | QStringConverter::Flag::ConvertInitialBom);
        const QString text = utf8(QByteArrayView(reinterpret_cast<const char*>(data.payload), data.payload_len));
        QPolygonF corners;
        for (const auto corner : code.corners) corners.append(toImage.map(QPointF(corner.x, corner.y)));
        results.append({text, utf8.hasError() ? QUrl{} : httpUrl(text), corners.boundingRect(), corners});
    }
    return results;
}

} // namespace

QList<QrCodeResult> QrCodeService::decode(const QImage& image, QRect region)
{
    region = region.isNull() ? image.rect() : region.intersected(image.rect());
    if (region.isEmpty()) return {};
    if (region.height() <= maxScanSide || region.height() <= 2LL * region.width()) return decodeRegion(image, region);

    // Overlapping bands retain small codes on scrolling captures, including across a band boundary.
    constexpr int bandOverlap = 1024;
    QList<QrCodeResult> results;
    for (int y = region.top();; y += maxScanSide - bandOverlap) {
        const QRect band(region.x(), y, region.width(), qMin(maxScanSide, region.bottom() - y + 1));
        for (auto& result : decodeRegion(image, band)) {
            const bool duplicate = std::ranges::any_of(results, [&result](const QrCodeResult& previous) {
                return previous.text == result.text && previous.bounds.contains(result.bounds.center())
                    && result.bounds.contains(previous.bounds.center());
            });
            if (!duplicate) results.append(std::move(result));
        }
        if (band.bottom() == region.bottom()) break;
    }
    return results;
}

QrCodeService::QrCodeService(QObject* parent) : QObject(parent)
{
    debounce_.setSingleShot(true);
    connect(&debounce_, &QTimer::timeout, this, &QrCodeService::startPending);
    connect(&worker_, &QFutureWatcher<QList<QrCodeResult>>::finished, this, [this] {
        if (std::exchange(activeGeneration_, std::nullopt) == generation_) {
            emit resultsReady(worker_.result());
        } else {
            startPending();
        }
    });
}

void QrCodeService::scan(QImage image, QRect region, int debounceMs)
{
    invalidate();
    pending_.emplace(Request{std::move(image), region});
    if (debounceMs > 0) debounce_.start(debounceMs);
    else startPending();
}

void QrCodeService::invalidate()
{
    ++generation_;
    debounce_.stop();
    pending_.reset();
}

void QrCodeService::startPending()
{
    if (activeGeneration_ || !pending_ || debounce_.isActive()) return;
    activeGeneration_ = generation_;
    auto request = std::exchange(pending_, std::nullopt);
    worker_.setFuture(QtConcurrent::run([request = std::move(*request)] { return decode(request.image, request.region); }));
    emit scanStarted();
}
