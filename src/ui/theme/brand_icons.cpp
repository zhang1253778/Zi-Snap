#include "theme/brand_icons.h"

#include "theme/snowair_icons.h"

#include <QCoreApplication>
#include <QPainter>
#include <QPixmapCache>

#include <initializer_list>
#include <optional>

static void initZiSnapBrandResources()
{
    Q_INIT_RESOURCE(zisnap_brand);
}

namespace BrandIcons {
namespace {

struct IconCache
{
    std::optional<QIcon> app;
    std::optional<QIcon> trayMacTemplate;
    std::optional<QIcon> trayLight;
    std::optional<QIcon> trayDark;
    std::optional<QIcon> trayLightAccent;
    std::optional<QIcon> trayDarkAccent;
    bool cleanupRegistered = false;

    void clear()
    {
        app.reset();
        trayMacTemplate.reset();
        trayLight.reset();
        trayDark.reset();
        trayLightAccent.reset();
        trayDarkAccent.reset();
        cleanupRegistered = false;
    }
};

IconCache& cache()
{
    static IconCache instance;
    return instance;
}

void cleanupIconCache()
{
    cache().clear();
}

void ensureResources()
{
    static const bool initialized = [] {
        initZiSnapBrandResources();
        return true;
    }();
    (void)initialized;

    auto& state = cache();
    if (!state.cleanupRegistered && QCoreApplication::instance()) {
        state.cleanupRegistered = true;
        qAddPostRoutine(cleanupIconCache);
    }
}

QIcon loadMultiSizeIcon(const QString& pattern, std::initializer_list<int> sizes)
{
    ensureResources();
    QIcon icon;
    for (const int size : sizes) {
        icon.addFile(pattern.arg(size), QSize(size, size));
    }
    return icon;
}

constexpr std::initializer_list<int> kAppSizes = {16, 20, 24, 32, 40, 48, 64, 128, 256};
constexpr std::initializer_list<int> kTraySizes = {16, 24, 32, 36, 44, 64};

} // namespace

QIcon appIcon()
{
    ensureResources();
    auto& slot = cache().app;
    if (!slot) slot = loadMultiSizeIcon(QStringLiteral(":/zisnap/icons/app/icon-%1.png"), kAppSizes);
    return *slot;
}

QPixmap appPixmap(int logicalSize, qreal dpr)
{
    ensureResources();
    if (logicalSize <= 0) return {};
    if (dpr <= 0.0) dpr = snowAirIconDpr();

    const QString key = QStringLiteral("zb:app:%1:%2").arg(logicalSize).arg(qRound(dpr * 100));
    QPixmap cached;
    if (QPixmapCache::find(key, &cached)) return cached;

    const int pixelSize = qRound(logicalSize * dpr);
    QPixmap pixmap = appIcon().pixmap(QSize(logicalSize, logicalSize), dpr);
    if (!pixmap.isNull() && pixmap.size() != QSize(pixelSize, pixelSize)) {
        pixmap = pixmap.scaled(pixelSize, pixelSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        pixmap.setDevicePixelRatio(dpr);
    }
    if (!pixmap.isNull()) QPixmapCache::insert(key, pixmap);
    return pixmap;
}

QIcon monochromeMark(int logicalSize, QColor color, qreal dpr)
{
    ensureResources();
    if (logicalSize <= 0) return {};
    if (dpr <= 0.0) dpr = snowAirIconDpr();
    const QString key = QStringLiteral("zb:mono:%1:%2:%3")
        .arg(logicalSize).arg(color.rgba()).arg(qRound(dpr * 100));
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap)) return QIcon(pixmap);

    const int pixelSize = qRound(logicalSize * dpr);
    QPixmap mask = trayLightIcon().pixmap(QSize(logicalSize, logicalSize), dpr);
    if (mask.isNull()) return {};
    if (mask.size() != QSize(pixelSize, pixelSize)) {
        mask = mask.scaled(pixelSize, pixelSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        mask.setDevicePixelRatio(dpr);
    }

    pixmap = QPixmap(pixelSize, pixelSize);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawPixmap(QRect(0, 0, logicalSize, logicalSize), mask);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(QRect(0, 0, logicalSize, logicalSize), color);
    painter.end();
    QPixmapCache::insert(key, pixmap);
    return QIcon(pixmap);
}

QIcon trayMacTemplateIcon()
{
    ensureResources();
    auto& slot = cache().trayMacTemplate;
    if (!slot) {
        QIcon result;
        result.addFile(QStringLiteral(":/zisnap/icons/tray/ZiSnapTemplate.png"), QSize(22, 22));
        result.addFile(QStringLiteral(":/zisnap/icons/tray/tray-light-36.png"), QSize(36, 36));
        result.addFile(QStringLiteral(":/zisnap/icons/tray/ZiSnapTemplate@2x.png"), QSize(44, 44));
        slot = std::move(result);
    }
    return *slot;
}

QIcon trayLightIcon()
{
    ensureResources();
    auto& slot = cache().trayLight;
    if (!slot) slot = loadMultiSizeIcon(QStringLiteral(":/zisnap/icons/tray/tray-light-%1.png"), kTraySizes);
    return *slot;
}

QIcon trayDarkIcon()
{
    ensureResources();
    auto& slot = cache().trayDark;
    if (!slot) slot = loadMultiSizeIcon(QStringLiteral(":/zisnap/icons/tray/tray-dark-%1.png"), kTraySizes);
    return *slot;
}

QIcon trayLightAccentIcon()
{
    ensureResources();
    auto& slot = cache().trayLightAccent;
    if (!slot) slot = loadMultiSizeIcon(QStringLiteral(":/zisnap/icons/tray/tray-light-accent-%1.png"), kTraySizes);
    return *slot;
}

QIcon trayDarkAccentIcon()
{
    ensureResources();
    auto& slot = cache().trayDarkAccent;
    if (!slot) slot = loadMultiSizeIcon(QStringLiteral(":/zisnap/icons/tray/tray-dark-accent-%1.png"), kTraySizes);
    return *slot;
}

void releaseCaches()
{
    auto& state = cache();
    state.app.reset();
    state.trayMacTemplate.reset();
    state.trayLight.reset();
    state.trayDark.reset();
    state.trayLightAccent.reset();
    state.trayDarkAccent.reset();
}

} // namespace BrandIcons
