#pragma once

#include <QImage>
#include <QString>

struct TextRecognition
{
    QString text;
    QString error;
};

TextRecognition recognizeImageText(const QImage& image);
TextRecognition recognizeWithTesseract(const QImage& image);
void showTextTools(QImage image = {}, bool showTranslation = true);
