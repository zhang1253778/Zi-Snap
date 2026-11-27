#pragma once

#include <QImage>
#include <QString>

enum class OcrEngine { Automatic = 0, Vision = 1, Windows = 2, Tesseract = 3 };

struct TextRecognition
{
    QString text;
    QString error;
    QString engineName;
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
