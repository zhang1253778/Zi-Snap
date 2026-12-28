#pragma once

#include "platform/ocr_backend.h"

#include <QColor>
#include <QList>
#include <QTransform>

#include <array>

struct OcrEngineStatus
{
    OcrEngine engine;
    bool available;
    QString reason;
};

struct OcrTextStyle
{
    QColor background;
    QColor foreground;
    QColor codeBackground;
    QColor codeForeground;
    bool bold = false;
    bool monospace = false;
    OcrTextAlignment alignment = OcrTextAlignment::Left;
    QString styledMarkup;
};

struct PreparedOcrImage
{
    QImage image;
    QTransform toOriginal;
};

class OcrService
{
public:
    explicit OcrService(const OcrBackend* native);
    OcrService(const OcrBackend* native, const OcrBackend& tesseract);
    OcrService(const OcrBackend* native, const OcrBackend* ppOcr, const OcrBackend* tesseract);

    static QString engineName(OcrEngine engine);
    static QString tidyCjkSpaces(const QString& text);
    static PreparedOcrImage prepareImageForSystemOcr(const QImage& image, int maxDimension = 2600);
    QList<OcrEngineStatus> engines() const;
    TextRecognition recognize(const QImage& image, OcrEngine preference) const;
    static QList<OcrTextBlock> paragraphs(const QList<OcrTextBlock>& lines);
    static QColor dominantBackground(const QImage& image, const QRect& region = {});
    static OcrTextStyle analyzeStyle(const QImage& image, const OcrTextBlock& block,
                                     const QRectF& imageBounds = {}, const QColor& pageBackground = {});
    static bool hasStyledMarkup(const QString& text);
    static QString stripStyledMarkup(const QString& text);
    static QString renderRichHtml(const QString& markup, const OcrTextStyle& style);

private:
    std::array<const OcrBackend*, 3> backends_;
};
