#pragma once

#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>

#include <array>

namespace SnowAirIcon {

inline constexpr wchar_t DragHandle = L'\ue640';
inline constexpr wchar_t Lock = L'\ue641';
inline constexpr wchar_t Unlock = L'\ue643';
inline constexpr wchar_t UnlockAlt = L'\ue642';
inline constexpr wchar_t Top = L'\ue695';
inline constexpr wchar_t Artboard = L'\ue696';
inline constexpr wchar_t Layer = L'\ue697';
inline constexpr wchar_t Play = L'\ue646';
inline constexpr wchar_t Pause = L'\ue645';
inline constexpr wchar_t ScrollStart = L'\ue678';
inline constexpr wchar_t ScrollPause = L'\ue679';
inline constexpr wchar_t Audio = L'\ue644';
inline constexpr wchar_t Rect = L'\ue632';
inline constexpr wchar_t Ellipse = L'\ue605';
inline constexpr wchar_t Arrow = L'\ue637';
inline constexpr wchar_t ArrowBig = L'\ue63d';
inline constexpr wchar_t Number = L'\ue618';
inline constexpr wchar_t NumberLetter = L'\ue607';
inline constexpr wchar_t NumberEmoji = L'\ue638';
inline constexpr wchar_t Line = L'\ue60d';
inline constexpr wchar_t Text = L'\ue622';
inline constexpr wchar_t Mosaic = L'\ue628';
inline constexpr wchar_t Eraser = L'\ue606';
inline constexpr wchar_t Undo = L'\ue63f';
inline constexpr wchar_t Redo = L'\ue60a';
inline constexpr wchar_t Refresh = L'\ue60a';
inline constexpr wchar_t LongShot = L'\ue608';
inline constexpr wchar_t Video = L'\ue630';
inline constexpr wchar_t Ocr = L'\ue61d';
inline constexpr wchar_t Qrcode = L'\ue604';
inline constexpr wchar_t Save = L'\ue635';
inline constexpr wchar_t Cancel = L'\ue624';
inline constexpr wchar_t Done = L'\ue616';
inline constexpr wchar_t Copy = L'\ue647';
inline constexpr wchar_t CopyOk = L'\ue648';
inline constexpr wchar_t Success = L'\ue693';
inline constexpr wchar_t SuccessTip = L'\ue694';
inline constexpr wchar_t Pin = L'\ue612';
inline constexpr wchar_t More = L'\u22ef';
inline constexpr wchar_t Fill = L'\ue629';
inline constexpr wchar_t Bold = L'\ue62e';
inline constexpr wchar_t Italic = L'\ue625';
inline constexpr wchar_t Stroke = L'\ue687';
inline constexpr wchar_t Pierce = L'\ue634';
inline constexpr wchar_t Opacity = L'\ue66b';
inline constexpr wchar_t MicOn = L'\ue63b';
inline constexpr wchar_t MicOff = L'\ue62a';
inline constexpr wchar_t Hand = L'\ue614';
inline constexpr wchar_t Shadow = L'\ue61b';
inline constexpr wchar_t Gif = L'\ue688';
inline constexpr wchar_t RoundCorner = L'\ue61e';
inline constexpr wchar_t ArrowBoth = L'\ue61f';
inline constexpr wchar_t AnnotBoth = L'\ue621';
inline constexpr wchar_t Angle = L'\ue683';
inline constexpr wchar_t Blur = L'\ue627';
inline constexpr wchar_t Blur2 = L'\ue633';
inline constexpr wchar_t Translate = L'\ue631';
inline constexpr wchar_t SoftPen = L'\ue64f';
inline constexpr wchar_t Cursor = L'\ue634';
inline constexpr wchar_t Dash = L'\ue60c';
inline constexpr wchar_t Watermark = L'\ue60e';
inline constexpr wchar_t UnlockAspect = L'\ue611';
inline constexpr wchar_t GreenScreen = L'\ue613';
inline constexpr wchar_t DashRect = L'\ue615';
inline constexpr wchar_t FadePen = L'\ue619';
inline constexpr wchar_t Pen = L'\ue61a';
inline constexpr wchar_t Folder = L'\ue61c';
inline constexpr wchar_t Plugin = L'\ue649';
inline constexpr wchar_t Dropdown = L'\ue64a';
inline constexpr wchar_t Appearance = L'\ue64b';
inline constexpr wchar_t Function = L'\ue64c';
inline constexpr wchar_t Hotkey = L'\ue64d';
inline constexpr wchar_t Quick = L'\ue64e';
inline constexpr wchar_t Collapse = L'\ue650';
inline constexpr wchar_t Expand = L'\ue651';
inline constexpr wchar_t SystemKeys = L'\ue66f';
inline constexpr wchar_t Loading1 = L'\ue663';
inline constexpr wchar_t Loading2 = L'\ue662';
inline constexpr wchar_t Loading3 = L'\ue661';
inline constexpr wchar_t Loading4 = L'\ue660';
inline constexpr wchar_t Loading5 = L'\ue65f';
inline constexpr wchar_t Loading6 = L'\ue65e';
inline constexpr wchar_t Loading7 = L'\ue65d';
inline constexpr wchar_t Loading8 = L'\ue65c';
inline constexpr wchar_t Swap = L'\ue664';
inline constexpr wchar_t Add = L'\ue652';
inline constexpr wchar_t Send = L'\ue654';
inline constexpr wchar_t Send2 = L'\ue655';
inline constexpr wchar_t Problem = L'\ue657';
inline constexpr wchar_t Download = L'\ue65a';
inline constexpr wchar_t Remove = L'\ue65b';
inline constexpr wchar_t Board = L'\ue671';
inline constexpr wchar_t Forbid = L'\ue672';
inline constexpr wchar_t NoColor = L'\ue673';
inline constexpr wchar_t AdjustBackground = L'\ue674';
inline constexpr wchar_t ImageBackground = L'\ue675';
inline constexpr wchar_t FunArrow = L'\ue676';
inline constexpr wchar_t Compare = L'\ue677';
inline constexpr wchar_t Mirror = L'\ue66c';
inline constexpr wchar_t Filter = L'\ue66d';
inline constexpr wchar_t Crop = L'\ue66e';
inline constexpr wchar_t Github = L'\ue67b';
inline constexpr wchar_t Polygon = L'\ue680';
inline constexpr wchar_t Star = L'\ue681';
inline constexpr wchar_t Bubble = L'\ue682';
inline constexpr wchar_t WaveLine = L'\ue684';
inline constexpr wchar_t Marker = L'\ue685';
inline constexpr wchar_t Dimension = L'\ue67c';
inline constexpr wchar_t ExplosionCloud = L'\ue67d';
inline constexpr wchar_t ClipLink = L'\ue67e';
inline constexpr wchar_t ClipMusic = L'\ue67f';
inline constexpr wchar_t ClipVideo = L'\ue686';
inline constexpr wchar_t LayoutFree = L'\ue68c';
inline constexpr wchar_t LayoutLR = L'\ue68d';
inline constexpr wchar_t LayoutTB = L'\ue68e';
inline constexpr wchar_t Layout = L'\ue689';
inline constexpr wchar_t Split = L'\ue68b';
inline constexpr wchar_t RotateLeft = L'\ue68f';
inline constexpr wchar_t MirrorVertical = L'\ue690';
inline constexpr wchar_t MirrorHorizontal = L'\ue691';
inline constexpr wchar_t RotateRight = L'\ue692';

inline constexpr std::array<wchar_t, 8> LoadingFrames = {
    Loading1, Loading2, Loading3, Loading4, Loading5, Loading6, Loading7, Loading8,
};

} // namespace SnowAirIcon

inline QFont snowAirIconFont(int size)
{
    static const auto family = [] {
        const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/snowair/SnowAirIcons.ttf"));
        const QString loaded = QFontDatabase::applicationFontFamilies(id).value(0);
        if (id < 0 || loaded.isEmpty()) {
            qWarning("Zi-Snap: failed to load :/snowair/SnowAirIcons.ttf (font id=%d)", id);
        }
        return loaded;
    }();
    QFont font(family);
    font.setPixelSize(size);
    return font;
}

inline qreal snowAirIconDpr()
{
    const qreal appDpr = qApp ? qApp->devicePixelRatio() : 2.0;
    return qMax<qreal>(2.0, appDpr);
}

inline qreal snowAirIconDprForWindow(qreal windowDpr)
{
    return windowDpr > 0.0 ? qMax<qreal>(1.0, windowDpr) : snowAirIconDpr();
}

inline QIcon snowAirIcon(wchar_t glyph, int size, QColor color)
{
    const qreal dpr = snowAirIconDpr();
    const QString key = QStringLiteral("sa:%1:%2:%3:%4")
        .arg(quint32(glyph)).arg(size).arg(color.rgba()).arg(qRound(dpr * 100));
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap)) return QIcon(pixmap);

    const int pixelSize = qRound(size * dpr);
    pixmap = QPixmap(pixelSize, pixelSize);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setPen(color);
    auto font = glyph == SnowAirIcon::More ? QGuiApplication::font() : snowAirIconFont(size);
    font.setPixelSize(qMax(8, size - 1));
    painter.setFont(font);
    painter.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QString(QChar(glyph)));
    painter.end();
    QPixmapCache::insert(key, pixmap);
    return QIcon(pixmap);
}

inline QIcon snowAirCompositeIcon(wchar_t baseGlyph, wchar_t overlayGlyph, qreal overlayAlpha, int size, QColor color)
{
    const qreal dpr = snowAirIconDpr();
    const QString key = QStringLiteral("sac:%1:%2:%3:%4:%5:%6")
        .arg(quint32(baseGlyph)).arg(quint32(overlayGlyph)).arg(qRound(overlayAlpha * 1000))
        .arg(size).arg(color.rgba()).arg(qRound(dpr * 100));
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap)) return QIcon(pixmap);

    const int pixelSize = qRound(size * dpr);
    pixmap = QPixmap(pixelSize, pixelSize);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setFont(snowAirIconFont(qMax(8, size - 1)));
    painter.setPen(color);
    painter.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QString(QChar(baseGlyph)));
    QColor overlayColor = color;
    overlayColor.setAlphaF(color.alphaF() * overlayAlpha);
    painter.setPen(overlayColor);
    painter.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QString(QChar(overlayGlyph)));
    painter.end();
    QPixmapCache::insert(key, pixmap);
    return QIcon(pixmap);
}
