#include "text/text_recognition.h"

#import <Vision/Vision.h>

#include <QStringList>

namespace {

TextRecognition recognizeWithVision(const QImage& image)
{
    @autoreleasepool {
        CGImageRef pixels = image.toCGImage();
        if (!pixels) return {.error = QStringLiteral("无法转换 OCR 图片。")};
        VNRecognizeTextRequest* request = [VNRecognizeTextRequest new];
        request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
        request.usesLanguageCorrection = YES;
        if (@available(macOS 13.0, *)) request.automaticallyDetectsLanguage = YES;
        VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithCGImage:pixels options:@{}];
        NSError* error = nil;
        const BOOL success = [handler performRequests:@[request] error:&error];
        CFRelease(pixels);
        if (!success) {
            const auto detail = error ? QString::fromNSString(error.localizedDescription) : QString{};
            return {.error = detail.isEmpty() ? QStringLiteral("系统 OCR 失败。")
                                             : QStringLiteral("系统 OCR 失败。%1").arg(detail)};
        }
        QStringList lines;
        for (VNRecognizedTextObservation* observation in request.results) {
            const NSString* line = [observation topCandidates:1].firstObject.string;
            if (line.length) lines.append(QString::fromNSString(line));
        }
        return {.text = lines.join(u'\n')};
    }
}

} // namespace

TextRecognition recognizeImageText(const QImage& image)
{
    const auto result = recognizeWithVision(image);
    if (result.error.isEmpty()) return result;
    auto fallback = recognizeWithTesseract(image);
    if (!fallback.error.isEmpty()) fallback.error.prepend(result.error + u'\n');
    return fallback;
}
