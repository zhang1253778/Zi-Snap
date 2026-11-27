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
