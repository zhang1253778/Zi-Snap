#pragma once

#include <QImage>
#include <QString>

namespace ImageIO {

QImage read(const QString& path);
bool writePng(const QString& path, const QImage& image);
QString openFilter();
QString pngFilter();

} // namespace ImageIO
