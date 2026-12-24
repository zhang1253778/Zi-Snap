#pragma once

#include "document_exporter.h"

#include <QColor>
#include <QFuture>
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

enum class ClipboardOrigin { Normal, History };
inline constexpr auto historyClipboardFormat = "application/x-zisnap-clipboard-history-restore";

void paintSelectionShadow(QPainter& painter, QRectF region, int cornerRadius, const QColor& color);
bool savePng(const QString& path, QImage image, const CapturePreferences& preferences, const ExportContext& context);
bool saveImage(const QString& path, QImage image, const CapturePreferences& preferences,
               const ExportContext& context, int quality = -1);
QString saveDocument(const QString& path, DocumentExporter::Format format, const DocumentMerge& document,
                     const DocumentMerge::Options& options);
bool copyImage(QImage image, const ExportContext& context = {}, ClipboardOrigin origin = ClipboardOrigin::Normal);
bool finishCapture(QImage image, const CapturePreferences& preferences, const ExportContext& context);
QFuture<bool> recordPinnedCapture(QImage image, const CapturePreferences& preferences, const ExportContext& context);
void copyText(const QString& text, ClipboardOrigin origin = ClipboardOrigin::Normal);
bool copyFiles(const QStringList& paths, ClipboardOrigin origin = ClipboardOrigin::Normal);
void rememberSelection(const ExportContext& context);

} // namespace ExportService
