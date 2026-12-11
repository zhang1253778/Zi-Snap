#include "platform/ocr_backend.h"
#include "imaging/coordinate_mapper.h"

#import <Vision/Vision.h>

#include <QStringList>

namespace {

class VisionBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Vision; }
    QString unavailableReason() const override
    {
        @autoreleasepool {
            VNRecognizeTextRequest* request = [VNRecognizeTextRequest new];
            return [request supportedRecognitionLanguagesAndReturnError:nullptr].count
                ? QString{} : QStringLiteral("Vision 没有可用的识别语言。");
        }
    }
    TextRecognition recognize(const QImage& image) const override;
};

TextRecognition VisionBackend::recognize(const QImage& image) const
{
    @autoreleasepool {
        const auto reason = unavailableReason();
        if (!reason.isEmpty()) return {.error = reason};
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
        QList<OcrTextBlock> positions;
        const auto toPixels = CoordinateMapper::between(QRectF(0, 0, 1, 1), QRectF(image.rect()));
        for (VNRecognizedTextObservation* observation in request.results) {
            const NSString* line = [observation topCandidates:1].firstObject.string;
            if (!line.length) continue;
            const auto text = QString::fromNSString(line).trimmed();
            if (text.isEmpty()) continue;
            const CGRect box = observation.boundingBox;
            const auto bounds = toPixels.mapRect(QRectF(box.origin.x, 1 - CGRectGetMaxY(box),
                                                       box.size.width, box.size.height));
            lines.append(text);
            positions.append({text, bounds});
        }
        return {.text = lines.join(u'\n'), .lines = std::move(positions)};
    }
}

} // namespace

const OcrBackend* nativeOcrBackend()
{
    static const VisionBackend backend;
    return &backend;
}
