#pragma once

#include <QFont>
#include <QFontDatabase>
#include <QIcon>
#include <QPainter>

inline QFont snowAirIconFont(int size)
{
    static const auto family = [] {
        const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/snowair/SnowAirIcons.ttf"));
        return QFontDatabase::applicationFontFamilies(id).value(0);
    }();
    QFont font(family);
    font.setPixelSize(size);
    return font;
}

inline QIcon snowAirIcon(wchar_t glyph, int size, QColor color)
{
    QPixmap pixmap(size * 2, size * 2);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setPen(color);
    painter.setFont(snowAirIconFont(size - 2));
    painter.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QString(QChar(glyph)));
    painter.end();
    return QIcon(pixmap);
}
