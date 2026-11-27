#include "text/text_recognition.h"

#if defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
#include <QScopeGuard>
#include <QStringList>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <cstring>
#endif

namespace {

#if defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
TextRecognition recognizeWithWindows(const QImage& image)
{
    using namespace winrt::Windows::Graphics::Imaging;
    using winrt::Windows::Media::Ocr::OcrEngine;
    using winrt::Windows::Storage::Streams::Buffer;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        const auto apartment = qScopeGuard([] { winrt::uninit_apartment(); });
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
        for (const auto& line : result.Lines()) {
            const auto text = line.Text();
            lines.append(QString::fromWCharArray(text.c_str(), text.size()));
        }
        return {.text = lines.join(u'\n')};
    } catch (const winrt::hresult_error&) {
        return {.error = QStringLiteral("此 Windows 环境无法调用系统 OCR。")};
    }
}
#endif

} // namespace

TextRecognition recognizeImageText(const QImage& image)
{
#if defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
    const auto result = recognizeWithWindows(image);
    if (result.error.isEmpty()) return result;
    auto fallback = recognizeWithTesseract(image);
    if (!fallback.error.isEmpty()) fallback.error.prepend(result.error + u'\n');
    return fallback;
#else
    return recognizeWithTesseract(image);
#endif
}
