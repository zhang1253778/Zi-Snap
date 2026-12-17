#pragma once

#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>

enum class OcrEngine { Automatic = 0, Vision = 1, Windows = 2, Tesseract = 3, PpOcr = 4 };
enum class OcrTextAlignment { Left = 0, Center = 1, Right = 2 };

struct OcrTextSpan
{
    QString text;
    QRectF bounds; // Physical pixels in the input image.
};

struct OcrTextBlock
{
    QString text;
    QRectF bounds; // Physical pixels in the input image.
    qreal lineHeight = 0;
    OcrTextAlignment alignment = OcrTextAlignment::Left;
    bool monospace = false;
    QList<OcrTextSpan> spans;
};

struct TextRecognition
{
    QString text;
    QString error;
    QString engineName;
    QList<OcrTextBlock> lines;
};

class OcrBackend
{
public:
    virtual ~OcrBackend() = default;
    virtual OcrEngine engine() const = 0;
    virtual QString unavailableReason() const = 0;
    virtual TextRecognition recognize(const QImage& image) const = 0;
};

const OcrBackend* nativeOcrBackend();
