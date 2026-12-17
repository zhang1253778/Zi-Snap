#include "platform/ocr_backend.h"

#if defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
#include "config/app_logger.h"
#include "imaging/coordinate_mapper.h"
#include <QScopeGuard>
#include <QStringList>
#include <winerror.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <cstring>

namespace {

struct WinRtApartment
{
    bool initialized = false;
    WinRtApartment()
    {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            initialized = true;
        } catch (const winrt::hresult_error& err) {
            if (err.code() != RPC_E_CHANGED_MODE) throw;
        }
    }
    ~WinRtApartment()
    {
        if (initialized) winrt::uninit_apartment();
    }
};

class WindowsOcrBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Windows; }
    QString unavailableReason() const override
    {
        try {
            const WinRtApartment apartment;
            return winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages()
                ? QString{} : QStringLiteral("未安装可用的 Windows OCR 语言。");
        } catch (const winrt::hresult_error& err) {
            qCWarning(logPlatform) << "Windows OCR probe failed: hresult=" << Qt::hex << err.code().value
                                   << QString::fromStdWString(std::wstring(err.message()));
            return QStringLiteral("此 Windows 环境无法调用系统 OCR。");
        }
    }
    TextRecognition recognize(const QImage& image) const override;
};

TextRecognition WindowsOcrBackend::recognize(const QImage& image) const
{
    using namespace winrt::Windows::Graphics::Imaging;
    using winrt::Windows::Media::Ocr::OcrEngine;
    using winrt::Windows::Storage::Streams::Buffer;
    try {
        const WinRtApartment apartment;
        const auto engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) return {.error = QStringLiteral("未安装可用的 Windows OCR 语言。")};
        const int limit = int(OcrEngine::MaxImageDimension());
        auto pixels = image.convertToFormat(QImage::Format_RGB32);
        if (pixels.width() > limit || pixels.height() > limit) {
            pixels = pixels.scaled(limit, limit, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        if (pixels.isNull()) return {.error = QStringLiteral("无法转换 OCR 图片。")};
        const auto bytes = static_cast<uint32_t>(pixels.sizeInBytes());
        Buffer buffer(bytes);
        buffer.Length(bytes);
        std::memcpy(buffer.data(), pixels.constBits(), bytes);
        SoftwareBitmap bitmap(BitmapPixelFormat::Bgra8, pixels.width(), pixels.height(), BitmapAlphaMode::Ignore);
        bitmap.CopyFromBuffer(buffer);
        const auto result = engine.RecognizeAsync(bitmap).get();
        QStringList lines;
        QList<OcrTextBlock> positions;
        const auto toPixels = CoordinateMapper::between(QRectF(pixels.rect()), QRectF(image.rect()));
        for (const auto& line : result.Lines()) {
            const auto text = line.Text();
            const auto content = QString::fromWCharArray(text.c_str(), text.size()).trimmed();
            if (content.isEmpty()) continue;
            QRectF bounds;
            for (const auto& word : line.Words()) {
                const auto box = word.BoundingRect();
                bounds = bounds.united(QRectF(box.X, box.Y, box.Width, box.Height));
            }
            lines.append(content);
            positions.append({content, toPixels.mapRect(bounds)});
        }
        return {.text = lines.join(u'\n'), .lines = std::move(positions)};
    } catch (const winrt::hresult_error& err) {
        qCWarning(logPlatform) << "Windows OCR recognize failed: hresult=" << Qt::hex << err.code().value
                               << QString::fromStdWString(std::wstring(err.message()));
        return {.error = QStringLiteral("此 Windows 环境无法调用系统 OCR。")};
    }
}

} // namespace
#endif

const OcrBackend* nativeOcrBackend()
{
#if defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
    static const WindowsOcrBackend backend;
    return &backend;
#else
    return nullptr;
#endif
}
