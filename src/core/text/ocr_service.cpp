#include "ocr_service.h"

#include <QStringList>

const OcrBackend& tesseractOcrBackend();

OcrService::OcrService(const OcrBackend* native) : OcrService(native, tesseractOcrBackend())
{
}

OcrService::OcrService(const OcrBackend* native, const OcrBackend& tesseract) : backends_{native, &tesseract}
{
}

QString OcrService::engineName(OcrEngine engine)
{
    switch (engine) {
    case OcrEngine::Automatic: return QStringLiteral("自动");
    case OcrEngine::Vision: return QStringLiteral("Vision");
    case OcrEngine::Windows: return QStringLiteral("Windows OCR");
    case OcrEngine::Tesseract: return QStringLiteral("Tesseract");
    }
    Q_UNREACHABLE();
}

QList<OcrEngineStatus> OcrService::engines() const
{
    QList<OcrEngineStatus> statuses;
    for (const auto* backend : backends_) {
        if (!backend) continue;
        const auto reason = backend->unavailableReason();
        statuses.append({backend->engine(), reason.isEmpty(), reason});
    }
    return statuses;
}

TextRecognition OcrService::recognize(const QImage& image, OcrEngine preference) const
{
    QStringList errors;
    for (const auto* backend : backends_) {
        if (!backend || (preference != OcrEngine::Automatic && backend->engine() != preference)) continue;

        const auto name = engineName(backend->engine());
        auto result = backend->recognize(image);
        if (result.error.isEmpty()) {
            result.engineName = name;
            return result;
        }
        errors.append(QStringLiteral("%1：%2").arg(name, result.error));
    }
    if (errors.isEmpty()) return {.error = QStringLiteral("%1 在当前平台不可用。").arg(engineName(preference))};
    return {.error = errors.join(u'\n')};
}

QList<OcrTextBlock> OcrService::paragraphs(const QList<OcrTextBlock>& lines)
{
    QList<OcrTextBlock> result;
    QRectF previous;
    for (const auto& line : lines) {
        const auto bounds = line.bounds;
        if (bounds.isEmpty()) return {};
        if (!result.isEmpty()) {
            auto& paragraph = result.last();
            const auto height = paragraph.lineHeight;
            const auto gap = bounds.top() - previous.bottom();
            if (gap >= -0.25 * height && gap <= 0.55 * height
                && bounds.height() >= 0.75 * height && bounds.height() <= 1.33 * height
                && qAbs(bounds.left() - paragraph.bounds.left()) <= height
                && bounds.width() >= 2 * height && previous.width() >= 2 * height) {
                const QChar last = paragraph.text.back();
                const QChar first = line.text.front();
                if (last.script() != QChar::Script_Han || first.script() != QChar::Script_Han) paragraph.text += u' ';
                paragraph.text += line.text;
                paragraph.bounds = paragraph.bounds.united(bounds);
                previous = bounds;
                continue;
            }
        }
        result.append({line.text, bounds, bounds.height()});
        previous = bounds;
    }
    return result;
}
