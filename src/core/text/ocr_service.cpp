#include "ocr_service.h"
#include "imaging/coordinate_mapper.h"
#include "ppocr_engine.h"

#include <QHash>
#include <QPainter>
#include <QRegularExpression>
#include <QStringList>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

const OcrBackend& tesseractOcrBackend();

namespace {

bool startsWithListMarker(QStringView text)
{
    const auto trimmed = text.trimmed();
    if (trimmed.isEmpty()) return false;
    const QChar first = trimmed.front();
    static constexpr std::array<char16_t, 14> bullets{
        u'•', u'·', u'▪', u'▫', u'▸', u'▹', u'◦', u'●', u'○', u'✓', u'✔', u'✗', u'✘', u'‣'
    };
    if (std::ranges::find(bullets, first.unicode()) != bullets.end()) return true;
    if ((first == u'-' || first == u'*' || first == u'+' || first == u'–' || first == u'—')
        && trimmed.size() >= 2 && trimmed.at(1).isSpace()) {
        return true;
    }
    qsizetype i = 0;
    if (first == u'(' || first == u'（' || first == u'[') {
        ++i;
        const qsizetype startDigits = i;
        while (i < trimmed.size() && trimmed.at(i).isDigit()) ++i;
        if (i > startDigits && i - startDigits <= 3 && i < trimmed.size()) {
            const QChar close = trimmed.at(i);
            if (close == u')' || close == u'）' || close == u']') return true;
        }
        return false;
    }
    while (i < trimmed.size() && trimmed.at(i).isDigit()) ++i;
    if (i > 0 && i <= 3 && i < trimmed.size()) {
        const QChar sep = trimmed.at(i);
        if (sep == u'、') return true;
        if ((sep == u'.' || sep == u')' || sep == u'）') && i + 1 < trimmed.size() && trimmed.at(i + 1).isSpace()) {
            return true;
        }
    }
    return false;
}

bool looksLikeMonospaceCode(QStringView text)
{
    const auto trimmed = text.trimmed();
    if (trimmed.size() < 4) return false;
    qsizetype nonSpace = 0;
    qsizetype asciiCount = 0;
    qsizetype codePunct = 0;
    qsizetype cjkCount = 0;
    for (const QChar ch : trimmed) {
        if (ch.isSpace()) continue;
        ++nonSpace;
        if (ch.unicode() < 128) ++asciiCount;
        if (ch.script() == QChar::Script_Han || ch.script() == QChar::Script_Hiragana
            || ch.script() == QChar::Script_Katakana || ch.script() == QChar::Script_Hangul) {
            ++cjkCount;
        }
        switch (ch.unicode()) {
        case u'{': case u'}': case u'[': case u']': case u'(': case u')':
        case u';': case u'=': case u'<': case u'>': case u'_': case u'\\': case u'/': case u'$': case u'-': case u':':
            ++codePunct;
            break;
        default: break;
        }
    }
    // Never mark mixed CJK prose as whole-paragraph monospace.
    if (cjkCount > 0 || nonSpace < 4 || asciiCount * 10 < nonSpace * 9) return false;

    const auto tokens = trimmed.toString().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    qsizetype plainWords = 0;
    for (const auto& token : tokens) {
        bool alphaOnly = token.size() >= 2;
        for (const QChar ch : token) {
            if (!ch.isLetter() && ch != u',' && ch != u'.') {
                alphaOnly = false;
                break;
            }
        }
        if (alphaOnly) ++plainWords;
    }
    // A normal English prose sentence with many plain words is not a code block even if it mentions an identifier.
    if (tokens.size() >= 6 && plainWords * 10 >= tokens.size() * 6) return false;

    static const QStringList cliPrefixes{
        QStringLiteral("#include"), QStringLiteral("cmake "), QStringLiteral("git "), QStringLiteral("npm "),
        QStringLiteral("curl "), QStringLiteral("sudo "), QStringLiteral("http://"), QStringLiteral("https://"),
        QStringLiteral("$ "), QStringLiteral("{"), QStringLiteral("["), QStringLiteral("//"), QStringLiteral("/*"),
    };
    for (const auto& prefix : cliPrefixes) {
        if (trimmed.startsWith(prefix)) return true;
    }
    static const QStringList strongOps{
        QStringLiteral("::"), QStringLiteral("->"), QStringLiteral("=>"),
        QStringLiteral("!="), QStringLiteral("=="), QStringLiteral("<="), QStringLiteral(">="),
        QStringLiteral("&&"), QStringLiteral("||"), QStringLiteral("--"),
    };
    for (const auto& op : strongOps) {
        if (trimmed.contains(op)) return true;
    }
    return nonSpace >= 6 && codePunct >= 2 && codePunct * 100 >= nonSpace * 18;
}

OcrTextAlignment inferParagraphAlignment(const QList<QRectF>& lineBounds, qreal lineHeight)
{
    if (lineBounds.size() < 2 || lineHeight <= 0) return OcrTextAlignment::Left;
    qreal minLeft = lineBounds.first().left(), maxLeft = minLeft;
    qreal minCenter = lineBounds.first().center().x(), maxCenter = minCenter;
    qreal minRight = lineBounds.first().right(), maxRight = minRight;
    qreal minWidth = lineBounds.first().width(), maxWidth = minWidth;
    for (const auto& box : lineBounds) {
        minLeft = qMin(minLeft, box.left());
        maxLeft = qMax(maxLeft, box.left());
        minCenter = qMin(minCenter, box.center().x());
        maxCenter = qMax(maxCenter, box.center().x());
        minRight = qMin(minRight, box.right());
        maxRight = qMax(maxRight, box.right());
        minWidth = qMin(minWidth, box.width());
        maxWidth = qMax(maxWidth, box.width());
    }
    if (maxWidth - minWidth < lineHeight * 0.6) return OcrTextAlignment::Left;
    const qreal leftSpread = maxLeft - minLeft;
    const qreal centerSpread = maxCenter - minCenter;
    const qreal rightSpread = maxRight - minRight;
    const qreal tol = lineHeight * 0.6;
    if (centerSpread + 2.0 < leftSpread && centerSpread <= rightSpread && centerSpread <= tol) {
        return OcrTextAlignment::Center;
    }
    if (rightSpread + 2.0 < leftSpread && rightSpread < centerSpread && rightSpread <= tol) {
        return OcrTextAlignment::Right;
    }
    return OcrTextAlignment::Left;
}

int colorDistanceSq(const QColor& a, const QColor& b)
{
    const int dr = a.red() - b.red();
    const int dg = a.green() - b.green();
    const int db = a.blue() - b.blue();
    return dr * dr + dg * dg + db * db;
}

int medianInt(QList<int>& values)
{
    const auto mid = values.begin() + values.size() / 2;
    std::ranges::nth_element(values, mid);
    return *mid;
}

QColor modeColor(const QList<QColor>& samples, int shift = 3)
{
    if (samples.isEmpty()) return {};
    struct Bucket {
        int count = 0;
        QList<int> rs;
        QList<int> gs;
        QList<int> bs;
    };
    QHash<quint32, Bucket> buckets;
    quint32 bestKey = 0;
    int bestCount = 0;
    for (const QColor& c : samples) {
        const quint32 key = (quint32(c.red() >> shift) << 16)
            | (quint32(c.green() >> shift) << 8)
            | quint32(c.blue() >> shift);
        auto& bucket = buckets[key];
        ++bucket.count;
        bucket.rs.append(c.red());
        bucket.gs.append(c.green());
        bucket.bs.append(c.blue());
        if (bucket.count > bestCount) {
            bestCount = bucket.count;
            bestKey = key;
        }
    }
    auto& winner = buckets[bestKey];
    return QColor(medianInt(winner.rs), medianInt(winner.gs), medianInt(winner.bs));
}

QColor sampleOuterBackground(const QImage& image, const QRect& area)
{
    QList<QColor> samples;
    const QRect imgRect = image.rect();
    const QRect outer = area.adjusted(-2, -2, 2, 2).intersected(imgRect);
    const auto pushLine = [&](int x0, int y0, int x1, int y1, int count) {
        for (int i = 0; i < count; ++i) {
            const qreal t = count > 1 ? qreal(i) / (count - 1) : 0.5;
            const int x = qBound(imgRect.left(), qRound(x0 + (x1 - x0) * t), imgRect.right());
            const int y = qBound(imgRect.top(), qRound(y0 + (y1 - y0) * t), imgRect.bottom());
            samples.append(image.pixelColor(x, y));
        }
    };
    const int horiz = qBound(4, area.width() / 16, 12);
    const int vert = qBound(2, area.height() / 12, 6);
    if (outer.top() < area.top()) pushLine(outer.left(), outer.top(), outer.right(), outer.top(), horiz);
    if (outer.bottom() > area.bottom()) pushLine(outer.left(), outer.bottom(), outer.right(), outer.bottom(), horiz);
    if (outer.left() < area.left()) pushLine(outer.left(), outer.top(), outer.left(), outer.bottom(), vert);
    if (outer.right() > area.right()) pushLine(outer.right(), outer.top(), outer.right(), outer.bottom(), vert);
    if (samples.size() < 4) {
        const auto center = area.center();
        for (const QPoint pt : {area.topLeft(), area.topRight(), area.bottomLeft(), area.bottomRight(),
                                QPoint(center.x(), area.top()), QPoint(center.x(), area.bottom()),
                                QPoint(area.left(), center.y()), QPoint(area.right(), center.y())}) {
            samples.append(image.pixelColor(pt));
        }
    }
    return modeColor(samples, 3);
}

struct InkAnalysis {
    QColor dominantInk;
    int peakDistSq = 0;
    int coreCount = 0;
};

InkAnalysis analyzeInkInRect(const QImage& image, const QRect& area, const QColor& background, int maxSamplesX, int maxSamplesY)
{
    InkAnalysis result;
    constexpr int minInkDistSq = 36 * 36;
    const int stepX = qMax(1, area.width() / maxSamplesX);
    const int stepY = qMax(1, area.height() / maxSamplesY);
    struct Sample { int distSq; QColor color; };
    QList<Sample> samples;
    for (int y = area.top(); y <= area.bottom(); y += stepY) {
        for (int x = area.left(); x <= area.right(); x += stepX) {
            const QColor px = image.pixelColor(x, y);
            const int d = colorDistanceSq(px, background);
            if (d >= minInkDistSq) {
                samples.append({d, px});
                if (d > result.peakDistSq) result.peakDistSq = d;
            }
        }
    }
    if (samples.isEmpty()) return result;
    const int coreCutoff = qMax(minInkDistSq, int(result.peakDistSq * 0.35));
    QList<QColor> coreColors;
    coreColors.reserve(samples.size());
    for (const auto& s : samples) {
        if (s.distSq >= coreCutoff) coreColors.append(s.color);
    }
    if (coreColors.size() < 3) {
        for (const auto& s : samples) coreColors.append(s.color);
    }
    result.coreCount = int(coreColors.size());
    // Use coarser quantization (shift = 4) so anti-aliased strokes of one color cluster cleanly.
    result.dominantInk = modeColor(coreColors, 4);
    return result;
}

qreal measureStrokeRatio(const QImage& image, const QRect& area, const QColor& background, qreal lineHeight, int peakDistSq, int minRuns)
{
    constexpr int minInkDistSq = 36 * 36;
    if (lineHeight < 12.0 || peakDistSq < minInkDistSq || area.width() < 8 || area.height() < 6) return 0.0;
    const int coreThreshold = qMax(minInkDistSq, int(peakDistSq * 0.45));
    const int maxStem = qMax(2, qCeil(lineHeight * 0.40));
    const int rowStep = qMax(1, area.height() / 36);
    const int topMargin = area.height() > lineHeight * 1.4 ? 0 : qRound(area.height() * 0.15);
    const int yStart = area.top() + topMargin;
    const int yEnd = area.bottom() - topMargin;
    QList<int> stemRuns;
    for (int y = yStart; y <= yEnd; y += rowStep) {
        int run = 0;
        for (int x = area.left(); x <= area.right(); ++x) {
            const bool isInk = colorDistanceSq(image.pixelColor(x, y), background) >= coreThreshold;
            if (isInk) {
                ++run;
            } else if (run > 0) {
                if (run <= maxStem) stemRuns.append(run);
                run = 0;
            }
        }
        if (run > 0 && run <= maxStem) stemRuns.append(run);
    }
    if (stemRuns.size() < minRuns) return 0.0;
    return qreal(medianInt(stemRuns)) / lineHeight;
}

bool hasGoodContrast(const QColor& fg, const QColor& bg)
{
    const int lumaDiff = qAbs(qGray(fg.rgb()) - qGray(bg.rgb()));
    return lumaDiff >= 50 || colorDistanceSq(fg, bg) >= 85 * 85;
}

QColor detectInlineChipBackground(const QImage& image, const QRect& spanArea, const QColor& paragraphBg)
{
    if (spanArea.width() < 10 || spanArea.height() < 8) return {};
    const QRect padded = spanArea.adjusted(-1, -1, 1, 1).intersected(image.rect());
    const int stepX = qMax(1, padded.width() / 24);
    const int stepY = qMax(1, padded.height() / 16);
    QList<QColor> nonInk;
    for (int y = padded.top(); y <= padded.bottom(); y += stepY) {
        for (int x = padded.left(); x <= padded.right(); x += stepX) {
            const QColor px = image.pixelColor(x, y);
            // Exclude actual text ink (far from page background) while keeping subtle code-chip fills.
            if (qAbs(qGray(px.rgb()) - qGray(paragraphBg.rgb())) <= 55
                && colorDistanceSq(px, paragraphBg) <= 75 * 75) {
                nonInk.append(px);
            }
        }
    }
    if (nonInk.size() < 12) return {};
    const QColor candidate = modeColor(nonInk, 2);
    if (colorDistanceSq(candidate, paragraphBg) < 8 * 8) return {};
    int matching = 0;
    for (const QColor& px : nonInk) {
        if (colorDistanceSq(px, candidate) <= 14 * 14) ++matching;
    }
    if (matching * 100 < nonInk.size() * 55) return {};
    return candidate;
}

QString hexColor(const QColor& color)
{
    return QStringLiteral("#%1%2%3")
        .arg(color.red(), 2, 16, QLatin1Char('0'))
        .arg(color.green(), 2, 16, QLatin1Char('0'))
        .arg(color.blue(), 2, 16, QLatin1Char('0'));
}

QColor defaultCodeChipBackground(const QColor& baseBg)
{
    const bool light = qGray(baseBg.rgb()) >= 145;
    if (light) {
        return QColor(qMax(0, baseBg.red() - 14), qMax(0, baseBg.green() - 12), qMax(0, baseBg.blue() - 10));
    }
    return QColor(qMin(255, baseBg.red() + 22), qMin(255, baseBg.green() + 24), qMin(255, baseBg.blue() + 28));
}

} // namespace

OcrService::OcrService(const OcrBackend* native)
    : backends_{native, &PpOcrEngine::backend(), &tesseractOcrBackend()}
{
}

OcrService::OcrService(const OcrBackend* native, const OcrBackend& tesseract)
    : backends_{native, nullptr, &tesseract}
{
}

OcrService::OcrService(const OcrBackend* native, const OcrBackend* ppOcr, const OcrBackend* tesseract)
    : backends_{native, ppOcr, tesseract}
{
}

QString OcrService::tidyCjkSpaces(const QString& text)
{
    const auto isCjk = [](QChar ch) {
        const char16_t u = ch.unicode();
        return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
            || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF00 && u <= 0xFFEF);
    };
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch == u' ' || ch == u'\u3000') {
            const bool prevCjk = !out.isEmpty() && isCjk(out.back());
            const bool nextCjk = (i + 1 < text.size()) && isCjk(text.at(i + 1));
            if (prevCjk && nextCjk) continue;
        }
        out.append(ch);
    }
    return out;
}

PreparedOcrImage OcrService::prepareImageForSystemOcr(const QImage& image, int maxDimension)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) return {};
    QImage base = image.convertToFormat(QImage::Format_RGB32);
    if (base.isNull()) return {};

    const int limit = maxDimension > 0 ? maxDimension : 2600;
    const int pad = limit >= 128 ? 20 : qMax(0, (limit - 1) / 8);
    const int innerLimit = qMax(1, limit - 2 * pad);

    const int w = base.width();
    const int h = base.height();
    const int maxDim = qMax(w, h);
    const int minDim = qMin(w, h);
    double scale = 1.0;
    if (w > innerLimit || h > innerLimit) {
        scale = qMin(double(innerLimit) / double(w), double(innerLimit) / double(h));
    } else if (!(w >= 1800 && h >= 1200)) {
        const double targetScale = (minDim <= 64 && maxDim <= 800) ? 3.0 : 2.0;
        const double maxByDim = double(innerLimit) / double(maxDim);
        const double maxByArea = std::sqrt(16'000'000.0 / (double(w) * double(h)));
        const double candidate = std::min({targetScale, maxByDim, maxByArea});
        if (candidate >= 1.25) scale = candidate;
    }

    const int scaledW = qBound(1, qRound(w * scale), innerLimit);
    const int scaledH = qBound(1, qRound(h * scale), innerLimit);
    QImage scaled = (scaledW != w || scaledH != h)
        ? base.scaled(scaledW, scaledH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
              .convertToFormat(QImage::Format_RGB32)
        : base;
    if (scaled.isNull()) return {};

    if (pad <= 0) {
        return {std::move(scaled), CoordinateMapper::between(QRectF(0, 0, scaledW, scaledH), QRectF(image.rect()))};
    }

    QList<QColor> edgeSamples;
    const int xStep = qMax(1, w / 16);
    const int yStep = qMax(1, h / 16);
    for (int x = 0; x < w; x += xStep) {
        edgeSamples.append(base.pixelColor(x, 0));
        edgeSamples.append(base.pixelColor(x, h - 1));
    }
    for (int y = 0; y < h; y += yStep) {
        edgeSamples.append(base.pixelColor(0, y));
        edgeSamples.append(base.pixelColor(w - 1, y));
    }
    const QColor borderColor = edgeSamples.isEmpty() ? QColor(Qt::white) : modeColor(edgeSamples, 3);

    QImage padded(scaledW + 2 * pad, scaledH + 2 * pad, QImage::Format_RGB32);
    padded.fill(borderColor);
    QPainter painter(&padded);
    painter.drawImage(pad, pad, scaled);
    painter.end();

    return {std::move(padded), CoordinateMapper::between(QRectF(pad, pad, scaledW, scaledH), QRectF(image.rect()))};
}

QString OcrService::engineName(OcrEngine engine)
{
    switch (engine) {
    case OcrEngine::Automatic: return QStringLiteral("自动");
    case OcrEngine::Vision: return QStringLiteral("Vision");
    case OcrEngine::Windows: return QStringLiteral("Windows OCR");
    case OcrEngine::Tesseract: return QStringLiteral("Tesseract");
    case OcrEngine::PpOcr: return QStringLiteral("PP-OCRv6（离线增强）");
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
    std::optional<TextRecognition> emptyWindowsResult;
    for (const auto* backend : backends_) {
        if (!backend || (preference != OcrEngine::Automatic && backend->engine() != preference)) continue;
        if (emptyWindowsResult) {
            if (backend->engine() != OcrEngine::PpOcr || !backend->unavailableReason().isEmpty()) continue;
        }

        const auto name = engineName(backend->engine());
        auto result = backend->recognize(image);
        if (result.error.isEmpty()) {
            result.engineName = name;
            if (preference == OcrEngine::Automatic && backend->engine() == OcrEngine::Windows
                && result.text.trimmed().isEmpty()) {
                emptyWindowsResult = std::move(result);
                continue;
            }
            if (emptyWindowsResult && result.text.trimmed().isEmpty()) {
                return *emptyWindowsResult;
            }
            return result;
        }
        if (emptyWindowsResult) continue;
        errors.append(QStringLiteral("%1：%2").arg(name, result.error));
    }
    if (emptyWindowsResult) return *emptyWindowsResult;
    if (errors.isEmpty()) return {.error = QStringLiteral("%1 在当前平台不可用。").arg(engineName(preference))};
    return {.error = errors.join(u'\n')};
}

QList<OcrTextBlock> OcrService::paragraphs(const QList<OcrTextBlock>& lines)
{
    QList<OcrTextBlock> result;
    QList<QList<QRectF>> groupedLines;
    QRectF previous;
    bool previousWasList = false;
    for (const auto& line : lines) {
        const auto bounds = line.bounds;
        if (bounds.isEmpty()) return {};
        const bool isList = startsWithListMarker(line.text);
        if (!result.isEmpty() && !isList && !previousWasList) {
            auto& paragraph = result.last();
            const auto height = paragraph.lineHeight;
            const auto gap = bounds.top() - previous.bottom();
            const bool alignedLeft = qAbs(bounds.left() - paragraph.bounds.left()) <= height;
            const bool alignedCenter = qAbs(bounds.center().x() - paragraph.bounds.center().x()) <= height * 0.8;
            const bool alignedRight = qAbs(bounds.right() - paragraph.bounds.right()) <= height * 0.8;
            const bool horizOverlap = bounds.left() < paragraph.bounds.right() && bounds.right() > paragraph.bounds.left();
            if (gap >= -0.25 * height && gap <= 0.55 * height
                && bounds.height() >= 0.75 * height && bounds.height() <= 1.33 * height
                && horizOverlap && (alignedLeft || alignedCenter || alignedRight)
                && bounds.width() >= 2 * height && previous.width() >= 2 * height) {
                const QChar last = paragraph.text.back();
                const QChar first = line.text.front();
                const bool insertSpace = last.script() != QChar::Script_Han || first.script() != QChar::Script_Han;
                if (insertSpace) paragraph.text += u' ';
                paragraph.text += line.text;
                paragraph.bounds = paragraph.bounds.united(bounds);
                if (!paragraph.spans.isEmpty() && !line.spans.isEmpty()) {
                    if (insertSpace) paragraph.spans.append({QStringLiteral(" "), {}});
                    paragraph.spans.append(line.spans);
                } else {
                    paragraph.spans.clear();
                }
                groupedLines.last().append(bounds);
                previous = bounds;
                continue;
            }
        }
        result.append({line.text, bounds, bounds.height(), OcrTextAlignment::Left, false, line.spans});
        groupedLines.append({bounds});
        previous = bounds;
        previousWasList = isList;
    }
    for (qsizetype i = 0; i < result.size(); ++i) {
        result[i].alignment = inferParagraphAlignment(groupedLines.at(i), result.at(i).lineHeight);
        result[i].monospace = looksLikeMonospaceCode(result.at(i).text);
    }
    return result;
}

QColor OcrService::dominantBackground(const QImage& image, const QRect& region)
{
    if (image.isNull()) return {};
    const QRect area = (region.isEmpty() ? image.rect() : region).intersected(image.rect());
    if (area.isEmpty()) return {};
    const int stepX = qMax(1, area.width() / 16);
    const int stepY = qMax(1, area.height() / 16);
    QList<QColor> samples;
    samples.reserve(289);
    for (int y = area.top(); y <= area.bottom(); y += stepY) {
        for (int x = area.left(); x <= area.right(); x += stepX) {
            samples.append(image.pixelColor(x, y));
        }
    }
    return modeColor(samples, 3);
}

OcrTextStyle OcrService::analyzeStyle(const QImage& image, const OcrTextBlock& block,
                                      const QRectF& imageBounds, const QColor& pageBackground)
{
    OcrTextStyle style;
    style.alignment = block.alignment;
    style.monospace = block.monospace || looksLikeMonospaceCode(block.text);
    const QRectF rawBounds = imageBounds.isEmpty() ? block.bounds : imageBounds;
    const QRect area = rawBounds.toAlignedRect().intersected(image.rect());
    if (area.isEmpty() || image.isNull()) return style;

    const QColor outerBg = sampleOuterBackground(image, area);
    if (pageBackground.isValid() && colorDistanceSq(outerBg, pageBackground) <= 28 * 28) {
        style.background = pageBackground;
    } else {
        style.background = outerBg;
    }
    const QColor fallbackFg = qGray(style.background.rgb()) >= 145 ? QColor(Qt::black) : QColor(Qt::white);
    style.foreground = fallbackFg;

    const InkAnalysis ink = analyzeInkInRect(image, area, style.background, 64, 48);
    if (ink.coreCount >= 4 && ink.dominantInk.isValid() && hasGoodContrast(ink.dominantInk, style.background)) {
        style.foreground = ink.dominantInk;
    }

    const qreal effectiveLineHeight = block.lineHeight > 0 ? block.lineHeight : qreal(area.height());
    const qreal paragraphStrokeRatio = measureStrokeRatio(image, area, style.background, effectiveLineHeight, ink.peakDistSq, 6);
    style.bold = paragraphStrokeRatio >= 0.115;

    if (block.spans.size() < 2) return style;

    // Analyze inline spans for code chips, local colored links/status text, and local bold labels.
    const QPointF offset = imageBounds.isEmpty() ? QPointF() : (imageBounds.topLeft() - block.bounds.topLeft());
    struct StyledRun {
        QString text;
        bool whitespace = false;
        bool code = false;
        bool bold = false;
        QColor foreground;
        QColor codeBg;
    };
    QList<StyledRun> runs;
    runs.reserve(block.spans.size());
    QList<QColor> chipBgs;
    QList<QColor> chipFgs;
    bool hasAnyInlineStyle = false;

    for (const auto& span : block.spans) {
        StyledRun run{.text = span.text, .whitespace = span.text.trimmed().isEmpty()};
        if (!run.whitespace && !span.bounds.isEmpty()) {
            const QRect spanArea = span.bounds.translated(offset).toAlignedRect().intersected(image.rect());
            if (!spanArea.isEmpty()) {
                const QColor chipBg = detectInlineChipBackground(image, spanArea, style.background);
                if (chipBg.isValid()) {
                    run.code = true;
                    run.codeBg = chipBg;
                    chipBgs.append(chipBg);
                    hasAnyInlineStyle = true;
                }
                const QColor localBg = chipBg.isValid() ? chipBg : style.background;
                const InkAnalysis spanInk = analyzeInkInRect(image, spanArea, localBg, 28, 20);
                if (spanInk.coreCount >= 3 && spanInk.dominantInk.isValid() && hasGoodContrast(spanInk.dominantInk, localBg)) {
                    if (run.code) chipFgs.append(spanInk.dominantInk);
                    if (!run.code && colorDistanceSq(spanInk.dominantInk, style.foreground) >= 50 * 50) {
                        run.foreground = spanInk.dominantInk;
                        hasAnyInlineStyle = true;
                    }
                }
                if (!run.code && !style.bold && spanArea.width() >= 14 && span.text.trimmed().size() >= 2) {
                    const qreal spanStroke = measureStrokeRatio(image, spanArea, localBg, effectiveLineHeight, spanInk.peakDistSq, 4);
                    const qreal minBold = paragraphStrokeRatio > 0.0 ? qMax(0.125, paragraphStrokeRatio * 1.25) : 0.125;
                    if (spanStroke >= minBold) {
                        run.bold = true;
                        hasAnyInlineStyle = true;
                    }
                }
            }
        }
        runs.append(std::move(run));
    }

    if (!hasAnyInlineStyle) return style;

    if (!chipBgs.isEmpty()) style.codeBackground = modeColor(chipBgs, 2);
    if (!chipFgs.isEmpty()) style.codeForeground = modeColor(chipFgs, 3);

    // Bridge whitespace between adjacent runs sharing the same inline style (e.g. multi-word code chip or bold title).
    const auto sameStyle = [](const StyledRun& a, const StyledRun& b) {
        if (a.code != b.code || a.bold != b.bold) return false;
        if (a.foreground.isValid() != b.foreground.isValid()) return false;
        if (a.foreground.isValid() && colorDistanceSq(a.foreground, b.foreground) > 36 * 36) return false;
        return true;
    };
    for (qsizetype i = 1; i + 1 < runs.size(); ++i) {
        if (!runs[i].whitespace) continue;
        if (sameStyle(runs[i - 1], runs[i + 1])
            && (runs[i - 1].code || runs[i - 1].bold || runs[i - 1].foreground.isValid())) {
            runs[i].code = runs[i - 1].code;
            runs[i].bold = runs[i - 1].bold;
            runs[i].foreground = runs[i - 1].foreground;
        }
    }

    // Merge consecutive runs with identical style into compact markup.
    QList<StyledRun> merged;
    for (const auto& run : runs) {
        if (!merged.isEmpty() && sameStyle(merged.last(), run)) {
            merged.last().text += run.text;
        } else {
            merged.append(run);
        }
    }

    QString markup;
    for (const auto& run : merged) {
        QString piece = run.text;
        if (run.code) {
            const auto trimmed = piece.trimmed();
            const qsizetype lead = piece.indexOf(trimmed);
            const qsizetype trail = piece.size() - lead - trimmed.size();
            markup += piece.left(lead) + u'`' + trimmed + u'`' + piece.right(trail);
            continue;
        }
        if (run.foreground.isValid()) {
            piece = QStringLiteral("<c%1>%2</c>").arg(hexColor(run.foreground), piece);
        }
        if (run.bold) {
            piece = QStringLiteral("**%1**").arg(piece);
        }
        markup += piece;
    }
    style.styledMarkup = markup;
    return style;
}

bool OcrService::hasStyledMarkup(const QString& text)
{
    return text.contains(u'`') || text.contains(QStringLiteral("**")) || text.contains(QStringLiteral("<c#"));
}

QString OcrService::stripStyledMarkup(const QString& text)
{
    if (!hasStyledMarkup(text)) return text;
    QString out = text;
    static const QRegularExpression colorTag(QStringLiteral("<c#[0-9a-fA-F]{6}>(.*?)</c>"),
                                             QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression boldTag(QStringLiteral(R"(\*\*(.+?)\*\*)"),
                                            QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression codeTag(QStringLiteral("`([^`]+)`"));
    out.replace(colorTag, QStringLiteral("\\1"));
    out.replace(boldTag, QStringLiteral("\\1"));
    out.replace(codeTag, QStringLiteral("\\1"));
    return out;
}

QString OcrService::renderRichHtml(const QString& markup, const OcrTextStyle& style)
{
    const QColor bg = style.background.isValid() ? style.background : QColor(Qt::white);
    const QColor fg = style.foreground.isValid() ? style.foreground : QColor(Qt::black);
    const QColor codeBg = style.codeBackground.isValid() ? style.codeBackground : defaultCodeChipBackground(bg);
    const QColor codeFg = style.codeForeground.isValid() ? style.codeForeground : fg;
    const QString codeBgHex = hexColor(codeBg);
    const QString codeFgHex = hexColor(codeFg);

    // Escape raw HTML first, then expand our safe inline markers.
    QString html = markup.toHtmlEscaped();
    static const QRegularExpression codeRe(QStringLiteral("`([^`]+)`"));
    html.replace(codeRe, QStringLiteral(
        "<code style=\"background-color:%1; color:%2; font-family:Menlo,Consolas,monospace;\">&nbsp;\\1&nbsp;</code>")
        .arg(codeBgHex, codeFgHex));

    static const QRegularExpression colorRe(QStringLiteral("&lt;c(#[0-9a-fA-F]{6})&gt;(.*?)&lt;/c&gt;"),
                                            QRegularExpression::DotMatchesEverythingOption);
    html.replace(colorRe, QStringLiteral("<span style=\"color:\\1;\">\\2</span>"));

    static const QRegularExpression boldRe(QStringLiteral(R"(\*\*(.+?)\*\*)"),
                                           QRegularExpression::DotMatchesEverythingOption);
    html.replace(boldRe, QStringLiteral("<b>\\1</b>"));

    html.replace(u'\n', QStringLiteral("<br/>"));
    return html;
}
