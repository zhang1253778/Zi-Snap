#include "export_service.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "image_io.h"

#include <QClipboard>
#include <QColorSpace>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QMimeData>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>
#include <QtMath>
#include <QtConcurrentRun>

#include <cmath>
#include <list>
#include <utility>

namespace {

constexpr int shadowWidth = 10;
constexpr int shadowMargin = 2 * shadowWidth;

void paintSelectionShadowDirect(QPainter& painter, QRectF region, qreal rx, qreal ry, const QColor& color)
{
    constexpr qreal margin = shadowMargin;
    QPainterPath outside;
    outside.addRect(region.adjusted(-margin, -margin, margin, margin));
    outside.addRoundedRect(region, rx, ry);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipPath(outside, Qt::IntersectClip);
    painter.setBrush(Qt::NoBrush);

    // 1. Wide key-light diffusion shadow (soft top-lit 3D floating elevation)
    constexpr int keyLayers = 18;
    for (int step = 1; step <= keyLayers; ++step) {
        const qreal t = qreal(step) / keyLayers;
        const qreal gaussian = std::exp(-3.2 * t * t) * (1.0 - t);
        auto tint = color;
        tint.setAlphaF(qBound(0.0, color.alphaF() * 0.28 * gaussian, 1.0));
        const qreal spreadX = step * 0.85;
        const qreal spreadTop = step * 0.62;
        const qreal spreadBottom = step * 0.78;
        const qreal offsetY = 1.0 + 3.5 * t;
        const auto contour = region.adjusted(-spreadX, -spreadTop + offsetY, spreadX, spreadBottom + offsetY);
        const qreal spreadCorner = step * 0.65;
        painter.setPen(QPen(tint, 2.4));
        painter.drawRoundedRect(contour, rx + spreadCorner, ry + spreadCorner);
    }

    // 2. Soft ambient contact shadow near the edges for crisp depth grounding
    constexpr int ambientLayers = 5;
    for (int step = 1; step <= ambientLayers; ++step) {
        const qreal t = qreal(step) / ambientLayers;
        auto tint = color;
        tint.setAlphaF(qBound(0.0, color.alphaF() * 0.25 * (1.0 - t) * (1.0 - t), 1.0));
        const qreal offsetY = 0.4 + 0.6 * t;
        const auto contour = region.adjusted(-step * 0.60, -step * 0.65 + offsetY,
                                             step * 0.60, step * 0.65 + offsetY);
        const qreal spreadCorner = step * 0.35;
        painter.setPen(QPen(tint, 1.6));
        painter.drawRoundedRect(contour, rx + spreadCorner, ry + spreadCorner);
    }

    painter.restore();
}

struct ShadowPatchKey
{
    int radius = 0;
    QRgb rgba = 0;
    int dpr = 1;
    bool operator==(const ShadowPatchKey&) const = default;
};

size_t qHash(const ShadowPatchKey& key, size_t seed = 0)
{
    return qHashMulti(seed, key.radius, key.rgba, key.dpr);
}

struct ShadowPatch
{
    QImage image;
    int insetX = 0;
    int insetTop = 0;
    int insetBottom = 0;
    int midSpan = 0;
};

ShadowPatch cachedShadowPatch(int radius, const QColor& color, int dpr)
{
    static constexpr size_t kMaxEntries = 24;
    struct Cache
    {
        QMutex mutex;
        std::list<ShadowPatchKey> order;
        QHash<ShadowPatchKey, std::pair<ShadowPatch, std::list<ShadowPatchKey>::iterator>> items;
    };
    static Cache cache;

    const ShadowPatchKey key{radius, color.rgba(), dpr};
    {
        const QMutexLocker lock(&cache.mutex);
        if (const auto it = cache.items.find(key); it != cache.items.end()) {
            cache.order.splice(cache.order.begin(), cache.order, it.value().second);
            return it.value().first;
        }
    }

    const int insetX = radius + 4;
    const int insetTop = radius + 8;
    const int insetBottom = radius + 4;
    constexpr int midSpan = 8;
    const int refW = 2 * insetX + midSpan;
    const int refH = insetTop + insetBottom + midSpan;
    const int totalW = refW + 2 * shadowMargin;
    const int totalH = refH + 2 * shadowMargin;

    QImage patchImage(totalW * dpr, totalH * dpr, QImage::Format_ARGB32_Premultiplied);
    patchImage.setDevicePixelRatio(dpr);
    patchImage.fill(Qt::transparent);
    {
        QPainter patchPainter(&patchImage);
        paintSelectionShadowDirect(patchPainter, QRectF(shadowMargin, shadowMargin, refW, refH), radius, radius, color);
    }

    ShadowPatch patch{std::move(patchImage), insetX, insetTop, insetBottom, midSpan};
    const QMutexLocker lock(&cache.mutex);
    if (const auto it = cache.items.find(key); it != cache.items.end()) {
        cache.order.splice(cache.order.begin(), cache.order, it.value().second);
        return it.value().first;
    }
    cache.order.push_front(key);
    cache.items.insert(key, {patch, cache.order.begin()});
    while (cache.order.size() > kMaxEntries) {
        cache.items.remove(cache.order.back());
        cache.order.pop_back();
    }
    return patch;
}

void applyCorners(QImage& image, const ExportContext& context)
{
    if (context.cornerRadius <= 0 || image.isNull()) return;
    const qreal pixelRadius = context.cornerRadius * image.devicePixelRatio();
    const qreal radiusX = qMin(image.width() / 2.0, pixelRadius);
    const qreal radiusY = qMin(image.height() / 2.0, pixelRadius);
    QImage mask(image.size(), QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    {
        QPainter painter(&mask);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(QRectF(mask.rect()), radiusX, radiusY);
    }
    image.convertTo(QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(QRectF(QPointF(), image.deviceIndependentSize()), mask);
}

void applyEffects(QImage& image, const ExportContext& context)
{
    applyCorners(image, context);
    if (!context.shadowColor.isValid() || image.isNull()) return;

    const auto dpr = image.devicePixelRatio();
    const int padding = qCeil(2 * shadowWidth * dpr);
    QImage output(image.size() + QSize(2 * padding, 2 * padding), QImage::Format_ARGB32_Premultiplied);
    output.setDevicePixelRatio(dpr);
    output.setColorSpace(image.colorSpace());
    output.setDotsPerMeterX(image.dotsPerMeterX());
    output.setDotsPerMeterY(image.dotsPerMeterY());
    output.fill(Qt::transparent);
    {
        QPainter painter(&output);
        const QPointF origin(padding / dpr, padding / dpr);
        const QRectF region(origin, image.deviceIndependentSize());
        ExportService::paintSelectionShadow(painter, region, context.cornerRadius, context.shadowColor);
        painter.drawImage(origin, image);
    }
    image = std::move(output);
}

} // namespace

void ExportService::paintSelectionShadow(QPainter& painter, QRectF region, int cornerRadius, const QColor& color)
{
    if (!color.isValid() || color.alpha() <= 0 || region.isEmpty()) return;
    const qreal rx = qMin(region.width() / 2.0, qreal(cornerRadius));
    const qreal ry = qMin(region.height() / 2.0, qreal(cornerRadius));

    const qreal dprReal = painter.device() ? qMax<qreal>(1.0, painter.device()->devicePixelRatioF()) : 1.0;
    const int dpr = qRound(dprReal);
    const int intRadius = qMax(0, cornerRadius);
    const int minW = 2 * (intRadius + 4) + 2;
    const int minH = (intRadius + 8) + (intRadius + 4) + 2;

    if (painter.transform().type() <= QTransform::TxTranslate
        && qFuzzyCompare(dprReal, qreal(dpr))
        && qFuzzyCompare(rx, qreal(intRadius)) && qFuzzyCompare(ry, qreal(intRadius))
        && region.width() >= minW && region.height() >= minH) {
        const auto patch = cachedShadowPatch(intRadius, color, dpr);
        const int leftW = shadowMargin + patch.insetX;
        const int rightW = shadowMargin + patch.insetX;
        const int topH = shadowMargin + patch.insetTop;
        const int bottomH = shadowMargin + patch.insetBottom;
        const int srcMidX = leftW;
        const int srcRightX = leftW + patch.midSpan;
        const int srcMidY = topH;
        const int srcBottomY = topH + patch.midSpan;

        const QRectF outer = region.adjusted(-shadowMargin, -shadowMargin, shadowMargin, shadowMargin);
        const qreal dstMidW = outer.width() - leftW - rightW;
        const qreal dstMidH = outer.height() - topH - bottomH;
        const auto blit = [&](QRectF dst, int sx, int sy, int sw, int sh) {
            if (dst.width() <= 0 || dst.height() <= 0) return;
            painter.drawImage(dst, patch.image, QRectF(sx * dpr, sy * dpr, sw * dpr, sh * dpr));
        };

        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        // 4 corners
        blit({outer.left(), outer.top(), qreal(leftW), qreal(topH)}, 0, 0, leftW, topH);
        blit({outer.right() - rightW, outer.top(), qreal(rightW), qreal(topH)}, srcRightX, 0, rightW, topH);
        blit({outer.left(), outer.bottom() - bottomH, qreal(leftW), qreal(bottomH)}, 0, srcBottomY, leftW, bottomH);
        blit({outer.right() - rightW, outer.bottom() - bottomH, qreal(rightW), qreal(bottomH)}, srcRightX, srcBottomY, rightW, bottomH);
        // 4 straight edge strips (center is fully transparent)
        blit({outer.left() + leftW, outer.top(), dstMidW, qreal(topH)}, srcMidX, 0, patch.midSpan, topH);
        blit({outer.left() + leftW, outer.bottom() - bottomH, dstMidW, qreal(bottomH)}, srcMidX, srcBottomY, patch.midSpan, bottomH);
        blit({outer.left(), outer.top() + topH, qreal(leftW), dstMidH}, 0, srcMidY, leftW, patch.midSpan);
        blit({outer.right() - rightW, outer.top() + topH, qreal(rightW), dstMidH}, srcRightX, srcMidY, rightW, patch.midSpan);
        painter.restore();
        return;
    }

    paintSelectionShadowDirect(painter, region, rx, ry, color);
}

bool ExportService::savePng(const QString& path, QImage image, const CapturePreferences& preferences,
                            const ExportContext& context)
{
    return saveImage(path, std::move(image), preferences, context);
}

bool ExportService::saveImage(const QString& path, QImage image, const CapturePreferences& preferences,
                              const ExportContext& context, int quality)
{
    const QByteArray format = ImageIO::formatForPath(path);
    if (format.isEmpty()) return false;
    applyEffects(image, context);
    QImage encoded = image;
    if (format == "JPEG" && encoded.hasAlphaChannel()) {
        QImage opaque(encoded.size(), QImage::Format_RGB32);
        opaque.setDevicePixelRatio(encoded.devicePixelRatio());
        opaque.fill(Qt::white);
        QPainter painter(&opaque);
        painter.drawImage(QPointF{}, encoded);
        encoded = std::move(opaque);
    }
    const int effectiveQuality = quality >= 0 ? quality : (format == "JPEG" ? 92 : (format == "WEBP" ? 90 : -1));
    if (!ImageIO::writeImage(path, encoded, format, effectiveQuality)) return false;
    if (preferences.copyAutomatically) QGuiApplication::clipboard()->setImage(image);
    recordSavedCapture(path, image.size(), preferences.recordHistory);
    rememberSelection(context);
    return true;
}

QString ExportService::saveDocument(const QString& path, DocumentExporter::Format format, const DocumentMerge& document,
                                    const DocumentMerge::Options& options)
{
    return DocumentExporter::write(path, format, document, options);
}

bool ExportService::finishCapture(QImage image, const CapturePreferences& preferences, const ExportContext& context)
{
    using Action = CapturePreferences::FinishAction;
    if (preferences.finishAction == Action::CopyImage) return copyImage(std::move(image), context);
    const auto path = CaptureOutput::suggestedPath(CaptureOutputKind::Screenshot,
        preferences.output(CaptureOutputKind::Screenshot), QStringLiteral("png"));
    auto savePreferences = preferences;
    savePreferences.copyAutomatically = preferences.finishAction == Action::SaveCopyImage;
    if (!savePng(path, std::move(image), savePreferences, context)) return false;
    return preferences.finishAction != Action::SaveCopyFile || copyFiles({path});
}

QFuture<bool> ExportService::recordPinnedCapture(QImage image, const CapturePreferences& preferences, const ExportContext& context)
{
    rememberSelection(context);
    if (!preferences.recordHistory || image.isNull()) return {};
    const auto path = CaptureOutput::suggestedPath(CaptureOutputKind::Screenshot,
        preferences.output(CaptureOutputKind::Screenshot), QStringLiteral("png"), QDateTime::currentDateTime(), true);
    const ExportContext effects{.cornerRadius = context.cornerRadius, .shadowColor = context.shadowColor};
    return QtConcurrent::run([path, image = std::move(image), preferences, effects]() mutable {
        auto archive = preferences;
        archive.copyAutomatically = false;
        const bool saved = savePng(path, std::move(image), archive, effects);
        CaptureOutput::releasePath(path);
        return saved;
    });
}

static void writeClipboard(QMimeData* data, ExportService::ClipboardOrigin origin)
{
    if (origin == ExportService::ClipboardOrigin::History) {
        data->setData(QString::fromLatin1(ExportService::historyClipboardFormat), QByteArrayLiteral("1"));
    }
    QGuiApplication::clipboard()->setMimeData(data);
}

bool ExportService::copyImage(QImage image, const ExportContext& context, ClipboardOrigin origin)
{
    if (image.isNull()) return false;
    applyEffects(image, context);
    auto* data = new QMimeData;
    data->setImageData(image);
    writeClipboard(data, origin);
    rememberSelection(context);
    return true;
}

void ExportService::copyText(const QString& text, ClipboardOrigin origin)
{
    auto* data = new QMimeData;
    data->setText(text);
    writeClipboard(data, origin);
}

bool ExportService::copyFiles(const QStringList& paths, ClipboardOrigin origin)
{
    if (paths.isEmpty()) return false;
    QList<QUrl> urls;
    urls.reserve(paths.size());
    for (const auto& path : paths) {
        if (!QDir::isAbsolutePath(path) || !QFileInfo::exists(path)) return false;
        urls.append(QUrl::fromLocalFile(path));
    }
    auto* data = new QMimeData;
    data->setUrls(urls);
    writeClipboard(data, origin);
    return true;
}

void ExportService::rememberSelection(const ExportContext& context)
{
    if (context.screen) CapturePreferences::setLastSelection(*context.screen, context.region);
}
