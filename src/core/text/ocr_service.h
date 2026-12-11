#pragma once

#include "platform/ocr_backend.h"

#include <QList>

#include <array>

struct OcrEngineStatus
{
    OcrEngine engine;
    bool available;
    QString reason;
};

class OcrService
{
public:
    explicit OcrService(const OcrBackend* native);
    OcrService(const OcrBackend* native, const OcrBackend& tesseract);

    static QString engineName(OcrEngine engine);
    QList<OcrEngineStatus> engines() const;
    TextRecognition recognize(const QImage& image, OcrEngine preference) const;
    static QList<OcrTextBlock> paragraphs(const QList<OcrTextBlock>& lines);

private:
    std::array<const OcrBackend*, 2> backends_;
};
