#include "platform/ocr_backend.h"

#if defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
#include "config/app_logger.h"
#include "imaging/coordinate_mapper.h"
#include "text/ocr_service.h"

#include <QScopeGuard>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cstring>
#include <exception>
#include <thread>
#include <vector>
#include <winerror.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {

template <typename Fn>
auto runInMta(Fn&& fn) -> decltype(fn())
{
    using Result = decltype(fn());
    bool initialized = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        initialized = true;
    } catch (const winrt::hresult_error& err) {
        if (err.code() != RPC_E_CHANGED_MODE) throw;
        // Current thread is STA; WinRT synchronous .get() is disallowed on STA threads,
        // so hop to a short-lived MTA worker thread.
        Result output{};
        std::exception_ptr pending;
        std::thread worker([&] {
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                const auto guard = qScopeGuard([] { winrt::uninit_apartment(); });
                output = fn();
            } catch (...) {
                pending = std::current_exception();
            }
        });
        worker.join();
        if (pending) std::rethrow_exception(pending);
        return output;
    }
    const auto guard = qScopeGuard([initialized] {
        if (initialized) winrt::uninit_apartment();
    });
    return fn();
}

QString toQString(const winrt::hstring& text)
{
    return QString::fromWCharArray(text.c_str(), int(text.size()));
}

bool isCjkChar(QChar ch)
{
    const char16_t u = ch.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
        || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF00 && u <= 0xFFEF);
}

QStringList availableLanguageTags()
{
    QStringList tags;
    for (const auto& lang : winrt::Windows::Media::Ocr::OcrEngine::AvailableRecognizerLanguages()) {
        const QString tag = toQString(lang.LanguageTag()).trimmed();
        if (!tag.isEmpty()) tags.append(tag);
    }
    return tags;
}

std::vector<winrt::Windows::Media::Ocr::OcrEngine> candidateEngines()
{
    using winrt::Windows::Globalization::Language;
    using winrt::Windows::Media::Ocr::OcrEngine;

    std::vector<OcrEngine> engines;
    QSet<QString> seenTags;

    const auto appendEngine = [&](OcrEngine engine) {
        if (!engine) return;
        const QString tag = toQString(engine.RecognizerLanguage().LanguageTag()).toLower();
        if (tag.isEmpty() || seenTags.contains(tag)) return;
        seenTags.insert(tag);
        engines.push_back(std::move(engine));
    };

    const auto tryTag = [&](const wchar_t* tag) {
        try {
            const Language lang(tag);
            if (OcrEngine::IsLanguageSupported(lang)) {
                appendEngine(OcrEngine::TryCreateFromLanguage(lang));
            }
        } catch (...) {
        }
    };

    // Prioritize Simplified Chinese (which also reads Latin/digits well), then user profile,
    // then Traditional Chinese / English, and finally any other installed OCR pack.
    for (const wchar_t* tag : {L"zh-Hans-CN", L"zh-CN", L"zh-Hans"}) {
        tryTag(tag);
    }
    try {
        appendEngine(OcrEngine::TryCreateFromUserProfileLanguages());
    } catch (...) {
    }
    for (const wchar_t* tag : {L"zh-Hant-TW", L"zh-Hant-HK", L"en-US", L"en"}) {
        tryTag(tag);
    }
    try {
        for (const auto& lang : OcrEngine::AvailableRecognizerLanguages()) {
            appendEngine(OcrEngine::TryCreateFromLanguage(lang));
        }
    } catch (...) {
    }
    return engines;
}

TextRecognition extractRecognition(const winrt::Windows::Media::Ocr::OcrResult& result,
                                   const QTransform& toPixels, const QRectF& imageRect)
{
    QStringList lines;
    QList<OcrTextBlock> positions;
    for (const auto& line : result.Lines()) {
        const QString content = OcrService::tidyCjkSpaces(toQString(line.Text())).trimmed();
        if (content.isEmpty()) continue;

        QRectF rawBounds;
        QList<OcrTextSpan> spans;
        QChar lastChar;
        for (const auto& word : line.Words()) {
            const QString wordText = OcrService::tidyCjkSpaces(toQString(word.Text())).trimmed();
            const auto box = word.BoundingRect();
            const QRectF wordRect(box.X, box.Y, box.Width, box.Height);
            if (!wordRect.isEmpty()) rawBounds = rawBounds.united(wordRect);
            if (wordText.isEmpty()) continue;

            if (!spans.isEmpty() && (!isCjkChar(lastChar) || !isCjkChar(wordText.front()))) {
                spans.append({QStringLiteral(" "), {}});
            }
            const QRectF mappedWord = wordRect.isEmpty() ? QRectF{} : toPixels.mapRect(wordRect).intersected(imageRect);
            spans.append({wordText, mappedWord});
            lastChar = wordText.back();
        }

        QRectF mapped = rawBounds.isEmpty() ? QRectF{} : toPixels.mapRect(rawBounds);
        if (!mapped.isEmpty()) {
            // Windows OCR bounding boxes hug glyph contours tightly; expand slightly to match PP-OCR/Vision overlay coverage.
            const qreal pad = mapped.height() * 0.12;
            mapped = mapped.adjusted(-pad, -pad, pad, pad).intersected(imageRect);
        }

        lines.append(content);
        positions.append({content, mapped, mapped.height(), OcrTextAlignment::Left, false, std::move(spans)});
    }
    return {.text = lines.join(u'\n'), .lines = std::move(positions)};
}

class WindowsOcrBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Windows; }

    QString unavailableReason() const override
    {
        try {
            return runInMta([]() -> QString {
                const QStringList tags = availableLanguageTags();
                qCInfo(logPlatform) << "Windows OCR available languages:" << tags;
                if (tags.isEmpty()) {
                    return QStringLiteral("未安装可用的 Windows OCR 语言（请在系统「设置 → 时间和语言 → 语言」中安装中文或英文语言包）。");
                }
                if (candidateEngines().empty()) {
                    return QStringLiteral("无法初始化已安装的 Windows OCR 语言（%1）。").arg(tags.join(QStringLiteral(", ")));
                }
                return {};
            });
        } catch (const winrt::hresult_error& err) {
            qCWarning(logPlatform) << "Windows OCR probe failed: hresult=" << Qt::hex << err.code().value
                                   << toQString(err.message());
            return QStringLiteral("此 Windows 环境无法调用系统 OCR（0x%1）。")
                .arg(quint32(err.code().value), 8, 16, QLatin1Char('0'));
        } catch (const std::exception& err) {
            qCWarning(logPlatform) << "Windows OCR probe exception:" << err.what();
            return QStringLiteral("此 Windows 环境无法调用系统 OCR。");
        } catch (...) {
            qCWarning(logPlatform) << "Windows OCR probe failed with unknown exception";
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

    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        return {.error = QStringLiteral("输入图像为空。")};
    }

    try {
        return runInMta([&image]() -> TextRecognition {
            const auto engines = candidateEngines();
            if (engines.empty()) {
                const QStringList tags = availableLanguageTags();
                qCWarning(logPlatform) << "Windows OCR has no usable engine. Available tags:" << tags;
                return {.error = QStringLiteral("未安装可用的 Windows OCR 语言（请在系统「设置 → 时间和语言 → 语言」中安装中文或英文语言包）。")};
            }

            const int limit = int(OcrEngine::MaxImageDimension());
            QImage pixels = image.convertToFormat(QImage::Format_RGB32);
            if (pixels.isNull()) return {.error = QStringLiteral("无法转换 OCR 图片。")};

            // Upscale small captures 2x so Windows OCR can read small UI/CJK fonts reliably.
            const int maxDim = qMax(pixels.width(), pixels.height());
            if (maxDim > 0 && maxDim < 1000 && maxDim * 2 <= limit
                && qint64(pixels.width()) * 2 * pixels.height() * 2 <= 16'000'000) {
                pixels = pixels.scaled(pixels.width() * 2, pixels.height() * 2,
                                       Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB32);
            } else if (pixels.width() > limit || pixels.height() > limit) {
                pixels = pixels.scaled(limit, limit, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB32);
            }
            if (pixels.isNull()) return {.error = QStringLiteral("无法转换 OCR 图片。")};

            const uint32_t rowBytes = static_cast<uint32_t>(pixels.width()) * 4U;
            const uint32_t bytes = rowBytes * static_cast<uint32_t>(pixels.height());
            Buffer buffer(bytes);
            buffer.Length(bytes);
            if (pixels.bytesPerLine() == int(rowBytes)) {
                std::memcpy(buffer.data(), pixels.constBits(), bytes);
            } else {
                auto* dst = buffer.data();
                for (int y = 0; y < pixels.height(); ++y) {
                    std::memcpy(dst + size_t(y) * rowBytes, pixels.constScanLine(y), rowBytes);
                }
            }

            // BitmapAlphaMode::Ignore avoids zeroed alpha bytes in screen grabs from turning text black.
            SoftwareBitmap bitmap(BitmapPixelFormat::Bgra8, pixels.width(), pixels.height(), BitmapAlphaMode::Ignore);
            bitmap.CopyFromBuffer(buffer);

            const auto toPixels = CoordinateMapper::between(QRectF(pixels.rect()), QRectF(image.rect()));
            const QRectF imageRect(image.rect());
            const size_t maxAttempts = std::min<size_t>(engines.size(), 2);
            TextRecognition best;
            for (size_t i = 0; i < maxAttempts; ++i) {
                const auto ocrResult = engines[i].RecognizeAsync(bitmap).get();
                if (!ocrResult) continue;
                auto candidate = extractRecognition(ocrResult, toPixels, imageRect);
                if (!candidate.text.trimmed().isEmpty()) {
                    return candidate;
                }
                if (best.text.isEmpty()) best = std::move(candidate);
            }
            return best;
        });
    } catch (const winrt::hresult_error& err) {
        qCWarning(logPlatform) << "Windows OCR recognize failed: hresult=" << Qt::hex << err.code().value
                               << toQString(err.message());
        return {.error = QStringLiteral("此 Windows 环境无法调用系统 OCR（0x%1）。")
                    .arg(quint32(err.code().value), 8, 16, QLatin1Char('0'))};
    } catch (const std::exception& err) {
        qCWarning(logPlatform) << "Windows OCR recognize exception:" << err.what();
        return {.error = QStringLiteral("此 Windows 环境无法调用系统 OCR。")};
    } catch (...) {
        qCWarning(logPlatform) << "Windows OCR recognize failed with unknown exception";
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
