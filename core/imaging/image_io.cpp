#include "image_io.h"

#include <QImageReader>
#include <QSaveFile>

QImage ImageIO::read(const QString& path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    return reader.read();
}

bool ImageIO::writePng(const QString& path, const QImage& image)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit();
}

QString ImageIO::openFilter()
{
    return QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp)");
}

QString ImageIO::pngFilter()
{
    return QStringLiteral("PNG 图片 (*.png)");
}
