#pragma once

#include "document_exporter.h"

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QStringList>

class QScreen;
class QPainter;
struct CapturePreferences;

struct ExportContext
{
    int cornerRadius = 0;
    const QScreen* screen = nullptr;
    QRectF region; // Display-local selection, when exporting from the capture overlay.
    QColor shadowColor; // Invalid when the selection shadow is disabled.
};

namespace ExportService {

void paintSelectionShadow(QPainter& painter, QRectF region, int cornerRadius, const QColor& color);
bool savePng(const QString& path, QImage image, const CapturePreferences& preferences, const ExportContext& context);
bool saveImage(const QString& path, QImage image, const CapturePreferences& preferences,
               const ExportContext& context, int quality = -1);
QString saveDocument(const QString& path, DocumentExporter::Format format, const DocumentMerge& document,
                     const DocumentMerge::Options& options);
bool copyImage(QImage image, const ExportContext& context = {});
bool finishCapture(QImage image, const CapturePreferences& preferences, const ExportContext& context);
bool recordPinnedCapture(QImage image, const CapturePreferences& preferences, const ExportContext& context);
void copyText(const QString& text);
bool copyFiles(const QStringList& paths);
void rememberSelection(const ExportContext& context);

} // namespace ExportService
