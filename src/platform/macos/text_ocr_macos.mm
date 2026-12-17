#include "platform/ocr_backend.h"
#include "imaging/coordinate_mapper.h"

#import <Vision/Vision.h>

#include <QStringList>

namespace {

bool isAsciiCodeChar(unichar ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')
        || ch == '_' || ch == '-' || ch == '.' || ch == '/' || ch == ':' || ch == '+' || ch == '#'
        || ch == '(' || ch == ')' || ch == '{' || ch == '}' || ch == '[' || ch == ']' || ch == '<' || ch == '>';
}

bool isSplitPunctuation(unichar ch)
{
    switch (ch) {
    case 0xFF1A: // ：
    case 0xFF0C: // ，
    case 0x3002: // 。
    case 0xFF1B: // ；
    case 0xFF08: // （
    case 0xFF09: // ）
    case 0x3001: // 、
    case 0x2022: // •
    case 0x00B7: // ·
    case ',':
    case ';':
        return true;
    default:
        return false;
    }
}

QList<OcrTextSpan> extractVisionSpans(VNRecognizedText* candidate, const QTransform& toPixels)
{
    NSString* raw = candidate.string;
    const NSUInteger total = raw.length;
    if (total == 0) return {};

    // Trim leading/trailing whitespace while tracking UTF-16 offsets in raw for boundingBoxForRange:.
    NSCharacterSet* ws = [NSCharacterSet whitespaceAndNewlineCharacterSet];
    NSUInteger start = 0;
    while (start < total && [ws characterIsMember:[raw characterAtIndex:start]]) ++start;
    NSUInteger end = total;
    while (end > start && [ws characterIsMember:[raw characterAtIndex:end - 1]]) --end;
    if (start >= end) return {};

    auto charClass = [&](unichar ch) -> int {
        if ([ws characterIsMember:ch]) return 0;
        if (isSplitPunctuation(ch)) return 1;
        if (isAsciiCodeChar(ch)) return 2;
        return 3;
    };

    QList<OcrTextSpan> spans;
    NSUInteger pos = start;
    while (pos < end) {
        const int cls = charClass([raw characterAtIndex:pos]);
        NSUInteger next = pos + 1;
        if (cls != 1) {
            while (next < end && charClass([raw characterAtIndex:next]) == cls) ++next;
        }
        const NSRange range = NSMakeRange(pos, next - pos);
        const QString piece = QString::fromNSString([raw substringWithRange:range]);
        QRectF box;
        if (cls != 0) {
            NSError* boxError = nil;
            VNRectangleObservation* rectObs = [candidate boundingBoxForRange:range error:&boxError];
            if (rectObs && !boxError) {
                const CGRect b = rectObs.boundingBox;
                box = toPixels.mapRect(QRectF(b.origin.x, 1.0 - CGRectGetMaxY(b), b.size.width, b.size.height));
            }
        }
        spans.append({piece, box});
        pos = next;
    }
    return spans;
}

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
            VNRecognizedText* candidate = [observation topCandidates:1].firstObject;
            NSString* line = candidate.string;
            if (!line.length) continue;
            const auto text = QString::fromNSString(line).trimmed();
            if (text.isEmpty()) continue;
            const CGRect box = observation.boundingBox;
            const auto bounds = toPixels.mapRect(QRectF(box.origin.x, 1 - CGRectGetMaxY(box),
                                                       box.size.width, box.size.height));
            lines.append(text);
            positions.append({text, bounds, bounds.height(), OcrTextAlignment::Left, false,
                              extractVisionSpans(candidate, toPixels)});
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
