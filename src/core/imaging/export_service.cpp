#include "export_service.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "image_io.h"

#include <QClipboard>
#include <QColorSpace>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>
#include <QtMath>

#include <utility>

namespace {

constexpr int shadowWidth = 10;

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
    const qreal rx = qMin(region.width() / 2, qreal(cornerRadius));
    const qreal ry = qMin(region.height() / 2, qreal(cornerRadius));
    constexpr auto margin = 2 * shadowWidth;
    QPainterPath outside;
    outside.addRect(region.adjusted(-margin, -margin, margin, margin));
    outside.addRoundedRect(region, rx, ry);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipPath(outside, Qt::IntersectClip);
    painter.setBrush(Qt::NoBrush);
    for (int distance = 1; distance < shadowWidth; ++distance) {
        const qreal falloff = 1.0 - qreal(distance) / shadowWidth;
        auto tint = color;
        tint.setAlphaF(color.alphaF() * 0.9 * falloff * falloff);
        const auto contour = region.adjusted(-distance, -distance, distance, distance).translated(0, 1.5);
        const qreal rounding = cornerRadius > 0 ? distance / 4.0 : 0;
        painter.setPen(QPen(tint, 1.25));
        painter.drawRoundedRect(contour, rx + rounding, ry + rounding);
    }
    painter.restore();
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

bool ExportService::copyImage(QImage image, const ExportContext& context)
{
    if (image.isNull()) return false;
    applyEffects(image, context);
    QGuiApplication::clipboard()->setImage(image);
    rememberSelection(context);
    return true;
}

void ExportService::copyText(const QString& text)
{
    QGuiApplication::clipboard()->setText(text);
}

bool ExportService::copyFiles(const QStringList& paths)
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
    QGuiApplication::clipboard()->setMimeData(data);
    return true;
}

void ExportService::rememberSelection(const ExportContext& context)
{
    if (context.screen) CapturePreferences::setLastSelection(*context.screen, context.region);
}
