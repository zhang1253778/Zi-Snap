#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>

namespace BrandIcons {

QIcon appIcon();
QPixmap appPixmap(int logicalSize, qreal dpr = 0.0);
QIcon monochromeMark(int logicalSize, QColor color, qreal dpr = 0.0);

QIcon trayMacTemplateIcon();
QIcon trayLightIcon();
QIcon trayDarkIcon();
QIcon trayLightAccentIcon();
QIcon trayDarkAccentIcon();
void releaseCaches();

} // namespace BrandIcons
