#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

class QIODevice;

namespace ImageIO {

struct FileImage { QString path; QImage image; QSize sourceSize; };

QImage read(const QString& path, QSize pixelLimit = {});
QImage read(QIODevice& source, const QByteArray& format, QSize pixelLimit);
QList<FileImage> readFiles(const QStringList& paths, QSize pixelLimit = {}, qsizetype maxImages = -1);
QByteArray encodeJpeg(const QImage& image, int quality);
bool writePng(const QString& path, const QImage& image);
bool writeImage(const QString& path, const QImage& image, const QByteArray& format = "PNG", int quality = -1);
bool supportsWebp();
bool supportsFileSuffix(const QString& suffix);
QByteArray formatForPath(const QString& path);
QString openFilter();
QString saveFilter();
QString pathForSaveFilter(QString path, const QString& filter);

} // namespace ImageIO
