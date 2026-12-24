#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMap>
#include <QPainter>
#include <QRectF>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <vector>

namespace {

constexpr int appSizes[] = {16, 20, 24, 32, 40, 48, 64, 128, 256};
constexpr int traySizes[] = {16, 24, 32, 36, 44, 64};

void write(const QString& path, const QByteArray& data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush()) {
        qFatal("Cannot write %s: %s", qPrintable(path), qPrintable(file.errorString()));
    }
}

QImage loadMaster(const QString& path)
{
    QImage image(path);
    if (image.isNull()) {
        qFatal("Cannot read master icon %s", qPrintable(path));
    }
    return image.convertToFormat(QImage::Format_ARGB32);
}

QImage downscaleClean(const QImage& source, int size)
{
    QImage current = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    while (current.width() > size * 2 && current.height() > size * 2) {
        current = current.scaled(current.width() / 2, current.height() / 2,
                                 Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    if (current.width() != size || current.height() != size) {
        current = current.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return current.convertToFormat(QImage::Format_ARGB32);
}

QImage addSmoothMasterBorder(const QImage& master)
{
    QImage out = master.convertToFormat(QImage::Format_ARGB32);
    const int w = out.width();
    const int h = out.height();
    const int radius = std::max(4, w / 80); // ~12px on 1024 -> crisp ~0.5-1px hairline across all downscaled sizes

    std::vector<int> alpha(size_t(w) * h, 0);
    for (int y = 0; y < h; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(out.constScanLine(y));
        for (int x = 0; x < w; ++x) alpha[size_t(y) * w + x] = qAlpha(row[x]);
    }

    // Separable min-filter (erosion) on alpha to follow the exact squircle perimeter smoothly.
    std::vector<int> horiz(size_t(w) * h, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int mn = 255;
            for (int dx = -radius; dx <= radius; ++dx) {
                const int sx = x + dx;
                const int a = (sx < 0 || sx >= w) ? 0 : alpha[size_t(y) * w + sx];
                if (a < mn) mn = a;
            }
            horiz[size_t(y) * w + x] = mn;
        }
    }

    constexpr double kStrokeStrength = 0.14;
    for (int y = 0; y < h; ++y) {
        auto* row = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int a = alpha[size_t(y) * w + x];
            if (a == 0) continue;
            int eroded = 255;
            for (int dy = -radius; dy <= radius; ++dy) {
                const int sy = y + dy;
                const int v = (sy < 0 || sy >= h) ? 0 : horiz[size_t(sy) * w + x];
                if (v < eroded) eroded = v;
            }
            const double edge = std::clamp(double(a - eroded) / 255.0, 0.0, 1.0);
            if (edge <= 0.0) continue;
            const double keep = 1.0 - edge * kStrokeStrength;
            const QRgb px = row[x];
            row[x] = qRgba(int(std::lround(qRed(px) * keep)),
                           int(std::lround(qGreen(px) * keep)),
                           int(std::lround(qBlue(px) * keep)), a);
        }
    }
    return out;
}

QByteArray encode(const QImage& image, const char* format)
{
    QByteArray data;
    QBuffer buffer(&data);
    if (!image.save(&buffer, format)) qFatal("Cannot encode %s frame", format);
    return data;
}

QImage makeMacOsPaddedMaster(const QImage& fullBleedMaster)
{
    constexpr int canvas = 1024;
    // Standard macOS HIG icon safe-area (~9.2% margin on each side, 836x836 tile inside 1024x1024)
    // with a subtle soft drop shadow so the light-gray tile separates cleanly on light surfaces.
    constexpr int tileSize = 836;
    constexpr int inset = (canvas - tileSize) / 2;
    constexpr int shadowOffsetY = 12;
    constexpr int blurRadius = 18;
    constexpr double shadowAlphaScale = 0.22;

    const QImage tile = downscaleClean(fullBleedMaster, tileSize);

    // Extract tile alpha into a 1024x1024 shadow mask shifted down by shadowOffsetY.
    std::vector<float> alphaA(canvas * canvas, 0.0f);
    for (int y = 0; y < tileSize; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(tile.constScanLine(y));
        const int dstY = inset + y + shadowOffsetY;
        if (dstY < 0 || dstY >= canvas) continue;
        for (int x = 0; x < tileSize; ++x) {
            const int dstX = inset + x;
            alphaA[dstY * canvas + dstX] = float(qAlpha(row[x])) / 255.0f;
        }
    }

    // Separable Gaussian blur for the shadow alpha.
    std::vector<float> kernel(2 * blurRadius + 1);
    const float sigma = blurRadius * 0.5f;
    float sum = 0.0f;
    for (int i = -blurRadius; i <= blurRadius; ++i) {
        const float w = std::exp(-(i * i) / (2.0f * sigma * sigma));
        kernel[i + blurRadius] = w;
        sum += w;
    }
    for (float& w : kernel) w /= sum;

    std::vector<float> alphaB(canvas * canvas, 0.0f);
    for (int y = 0; y < canvas; ++y) {
        for (int x = 0; x < canvas; ++x) {
            float acc = 0.0f;
            for (int k = -blurRadius; k <= blurRadius; ++k) {
                const int sx = std::clamp(x + k, 0, canvas - 1);
                acc += alphaA[y * canvas + sx] * kernel[k + blurRadius];
            }
            alphaB[y * canvas + x] = acc;
        }
    }
    for (int y = 0; y < canvas; ++y) {
        for (int x = 0; x < canvas; ++x) {
            float acc = 0.0f;
            for (int k = -blurRadius; k <= blurRadius; ++k) {
                const int sy = std::clamp(y + k, 0, canvas - 1);
                acc += alphaB[sy * canvas + x] * kernel[k + blurRadius];
            }
            alphaA[y * canvas + x] = acc;
        }
    }

    QImage result(canvas, canvas, QImage::Format_ARGB32_Premultiplied);
    result.fill(Qt::transparent);
    for (int y = 0; y < canvas; ++y) {
        auto* row = reinterpret_cast<QRgb*>(result.scanLine(y));
        for (int x = 0; x < canvas; ++x) {
            const int a = std::clamp(int(std::lround(alphaA[y * canvas + x] * 255.0 * shadowAlphaScale)), 0, 255);
            row[x] = qRgba(0, 0, 0, a);
        }
    }

    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(inset, inset, tile);
    painter.end();
    return result.convertToFormat(QImage::Format_ARGB32);
}

QImage prepareTrayMask(const QImage& rawTemplate512)
{
    // Add subtle optical breathing room (~6.5% extra inset on top of source margin)
    // so the glyph aligns with native macOS/Windows tray optical size and leaves
    // clean separation for the top-right recording indicator dot at every size.
    constexpr int canvas = 512;
    constexpr qreal scale = 0.86;
    const int glyphSize = int(std::lround(canvas * scale));
    const qreal offset = (canvas - glyphSize) / 2.0;

    QImage mask(canvas, canvas, QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    QPainter painter(&mask);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRectF(offset, offset, glyphSize, glyphSize), rawTemplate512);
    painter.end();
    return mask.convertToFormat(QImage::Format_ARGB32);
}

QImage tintTray(const QImage& mask, const QColor& ink)
{
    QImage tinted(mask.size(), QImage::Format_ARGB32);
    const int r = ink.red();
    const int g = ink.green();
    const int b = ink.blue();
    for (int y = 0; y < mask.height(); ++y) {
        const auto* src = reinterpret_cast<const QRgb*>(mask.constScanLine(y));
        auto* dst = reinterpret_cast<QRgb*>(tinted.scanLine(y));
        for (int x = 0; x < mask.width(); ++x) {
            const int a = qAlpha(src[x]);
            dst[x] = a == 0 ? qRgba(0, 0, 0, 0) : qRgba(r, g, b, a);
        }
    }
    return tinted;
}

QImage addRecordingDot(const QImage& idleTray)
{
    const int size = idleTray.width();
    const int dotHeight = size / 4;
    QImage topStrip = idleTray.copy(0, 0, size, dotHeight).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&topStrip);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#FF5500")));
    const qreal cx = size * 7.0 / 8.0;
    const qreal cy = size / 8.0;
    const qreal radius = size * 0.10;
    painter.drawEllipse(QPointF(cx, cy), radius, radius);
    painter.end();

    const QImage topArgb = topStrip.convertToFormat(QImage::Format_ARGB32);
    QImage active = idleTray.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < dotHeight; ++y) {
        std::memcpy(active.scanLine(y), topArgb.constScanLine(y), size_t(size) * sizeof(QRgb));
    }
    return active;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    const QDir resources(app.arguments().at(1));
    const QImage appMaster = loadMaster(resources.filePath(QStringLiteral("icons/app/icon-1024.png")));
    const QImage trayMaster = prepareTrayMask(
        loadMaster(resources.filePath(QStringLiteral("icons/tray/menubar-template-512.png"))));

    // 1. Compact-margin app PNGs (in-app UI, window icons) & Windows multi-size ICO.
    QByteArray ico, icoFrames;
    QDataStream icoHeader(&ico, QIODevice::WriteOnly);
    icoHeader.setByteOrder(QDataStream::LittleEndian);
    icoHeader << quint16(0) << quint16(1) << quint16(std::size(appSizes));
    const QImage edgedAppMaster = addSmoothMasterBorder(appMaster);
    for (const int size : appSizes) {
        const QImage image = downscaleClean(edgedAppMaster, size);
        const QByteArray png = encode(image, "PNG");
        write(resources.filePath(QStringLiteral("icons/app/icon-%1.png").arg(size)), png);

        // Keep PNG compression at 256 and Qt's ICO DIB at smaller sizes.
        // A single-frame ICO has a 6-byte header and a 16-byte directory entry.
        const QByteArray frame = size == 256 ? png : encode(image, "ICO").mid(22);
        icoHeader << quint8(size % 256) << quint8(size % 256) << quint8(0) << quint8(0)
                  << quint16(1) << quint16(32) << quint32(frame.size())
                  << quint32(6 + 16 * std::size(appSizes) + icoFrames.size());
        icoFrames += frame;
    }
    write(resources.filePath(QStringLiteral("ZiSnap.ico")), ico + icoFrames);

    // 2. macOS HIG-padded ICNS with soft drop shadow for Dock/Finder visual parity.
    const QImage macMaster = makeMacOsPaddedMaster(appMaster);
    QMap<int, QByteArray> macPng;
    for (const int size : {16, 32, 64, 128, 256, 512, 1024}) {
        macPng.insert(size, encode(downscaleClean(macMaster, size), "PNG"));
    }
    constexpr struct { const char* type; int size; } icnsSlots[] = {
        {"icp4", 16}, {"icp5", 32}, {"icp6", 64}, {"ic07", 128}, {"ic08", 256}, {"ic09", 512},
        {"ic10", 1024}, {"ic11", 32}, {"ic12", 64}, {"ic13", 256}, {"ic14", 512},
    };
    QByteArray icns;
    QDataStream icnsStream(&icns, QIODevice::WriteOnly);
    icnsStream.writeRawData("icns", 4);
    icnsStream << quint32(0);
    for (const auto& [type, size] : icnsSlots) {
        const auto& png = macPng[size];
        icnsStream.writeRawData(type, 4);
        icnsStream << quint32(8 + png.size());
        icnsStream.writeRawData(png.constData(), png.size());
    }
    icnsStream.device()->seek(4);
    icnsStream << quint32(icns.size());
    write(resources.filePath(QStringLiteral("ZiSnap.icns")), icns);

    // 3. Tray / menu bar PNGs (two-tone alpha preserved across light/dark/template + recording dot).
    const QDir tray(resources.filePath(QStringLiteral("icons/tray")));
    for (const int size : traySizes) {
        const QImage mask = downscaleClean(trayMaster, size);
        const QImage lightIdle = tintTray(mask, QColor(QStringLiteral("#121926")));
        const QImage darkIdle = tintTray(mask, QColor(QStringLiteral("#fdfdfe")));
        write(tray.filePath(QStringLiteral("tray-light-%1.png").arg(size)), encode(lightIdle, "PNG"));
        write(tray.filePath(QStringLiteral("tray-dark-%1.png").arg(size)), encode(darkIdle, "PNG"));
        write(tray.filePath(QStringLiteral("tray-light-accent-%1.png").arg(size)),
              encode(addRecordingDot(lightIdle), "PNG"));
        write(tray.filePath(QStringLiteral("tray-dark-accent-%1.png").arg(size)),
              encode(addRecordingDot(darkIdle), "PNG"));
    }
    write(tray.filePath(QStringLiteral("ZiSnapTemplate.png")),
          encode(tintTray(downscaleClean(trayMaster, 22), Qt::black), "PNG"));
    write(tray.filePath(QStringLiteral("ZiSnapTemplate@2x.png")),
          encode(tintTray(downscaleClean(trayMaster, 44), Qt::black), "PNG"));
}
