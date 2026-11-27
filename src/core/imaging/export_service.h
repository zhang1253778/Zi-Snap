#pragma once

#include <QImage>
#include <QRectF>

class QScreen;
struct CapturePreferences;

struct ExportContext
{
    int cornerRadius = 0;
    const QScreen* screen = nullptr;
    QRectF region; // Display-local selection, when exporting from the capture overlay.
};

namespace ExportService {

bool savePng(const QString& path, QImage image, const CapturePreferences& preferences, const ExportContext& context);
bool copyImage(QImage image, const ExportContext& context = {});
void copyText(const QString& text);
void rememberSelection(const ExportContext& context);

} // namespace ExportService
