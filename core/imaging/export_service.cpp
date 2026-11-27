#include "export_service.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "image_io.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QPainter>

namespace {

void applyCorners(QImage& image, const ExportContext& context)
{
    if (context.cornerRadius <= 0 || image.isNull()) return;
    const QSizeF logicalSize = context.screen ? context.region.size() : image.deviceIndependentSize();
    const qreal radiusX = qMin(image.width() / 2.0, context.cornerRadius * (image.width() / logicalSize.width()));
    const qreal radiusY = qMin(image.height() / 2.0, context.cornerRadius * (image.height() / logicalSize.height()));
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

} // namespace

bool ExportService::savePng(const QString& path, QImage image, const CapturePreferences& preferences,
                            const ExportContext& context)
{
    applyCorners(image, context);
    if (!ImageIO::writePng(path, image)) return false;
    if (preferences.copyAutomatically) QGuiApplication::clipboard()->setImage(image);
    recordSavedCapture(path, image.size(), preferences.recordHistory);
    rememberSelection(context);
    return true;
}

bool ExportService::copyImage(QImage image, const ExportContext& context)
{
    if (image.isNull()) return false;
    applyCorners(image, context);
    QGuiApplication::clipboard()->setImage(image);
    rememberSelection(context);
    return true;
}

void ExportService::rememberSelection(const ExportContext& context)
{
    if (context.screen) CapturePreferences::setLastSelection(*context.screen, context.region);
}
