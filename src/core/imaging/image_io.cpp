#include "image_io.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QSaveFile>
#include <QStringList>

#include <algorithm>

namespace {

const QStringList imageSuffixes{
    QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("webp"), QStringLiteral("bmp")};

struct SaveFormat
{
    QByteArray encoding;
    QString label;
    QStringList suffixes;

    QString filter() const { return QStringLiteral("%1 (*.%2)").arg(label, suffixes.join(QStringLiteral(" *."))); }
};

const QList<SaveFormat>& saveFormats()
{
    static const auto formats = [] {
        QList<SaveFormat> result{
            {"PNG", QStringLiteral("PNG 图片"), {QStringLiteral("png")}},
            {"JPEG", QStringLiteral("JPEG 图片"), {QStringLiteral("jpg"), QStringLiteral("jpeg")}},
        };
        if (ImageIO::supportsWebp()) result.append({"WEBP", QStringLiteral("WebP 图片"), {QStringLiteral("webp")}});
        return result;
    }();
    return formats;
}

QImage readBounded(QImageReader& reader, QSize pixelLimit, QSize* sourceSize = nullptr)
{
    reader.setAutoTransform(true);
    const bool rotated = reader.transformation().testFlag(QImageIOHandler::TransformationRotate90);
    if (sourceSize) *sourceSize = rotated ? reader.size().transposed() : reader.size();
    if (!pixelLimit.isEmpty()) {
        auto sourceLimit = pixelLimit;
        if (rotated) sourceLimit.transpose();
        const auto size = reader.size();
        if (size.width() > sourceLimit.width() || size.height() > sourceLimit.height()) {
            reader.setScaledSize(size.scaled(sourceLimit, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
        }
    }
    auto image = reader.read();
    if (!pixelLimit.isEmpty() && (image.width() > pixelLimit.width() || image.height() > pixelLimit.height())) {
        image = image.scaled(image.size().scaled(pixelLimit, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    if (sourceSize && sourceSize->isEmpty()) *sourceSize = image.size();
    return image;
}

}

QImage ImageIO::read(const QString& path, QSize pixelLimit)
{
    QImageReader reader(path);
    return readBounded(reader, pixelLimit);
}

QImage ImageIO::read(QIODevice& source, const QByteArray& format, QSize pixelLimit)
{
    QImageReader reader(&source, format);
    return readBounded(reader, pixelLimit);
}

QList<ImageIO::FileImage> ImageIO::readFiles(const QStringList& paths, QSize pixelLimit, qsizetype maxImages)
{
    QList<FileImage> images;
    for (const auto& path : paths) {
        if (images.size() == maxImages) break;
        QImageReader reader(path);
        QSize sourceSize;
        auto image = readBounded(reader, pixelLimit, &sourceSize);
        if (!image.isNull()) images.append({path, std::move(image), sourceSize});
    }
    return images;
}

QByteArray ImageIO::encodeJpeg(const QImage& image, int quality)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    return buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "JPEG", quality) ? bytes : QByteArray{};
}

bool ImageIO::writePng(const QString& path, const QImage& image)
{
    return writeImage(path, image, "PNG");
}

bool ImageIO::writeImage(const QString& path, const QImage& image, const QByteArray& format, int quality)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && image.save(&file, format.constData(), quality) && file.commit();
}

bool ImageIO::supportsWebp()
{
    return QImageWriter::supportedImageFormats().contains("webp");
}

QByteArray ImageIO::formatForPath(const QString& path)
{
    const auto suffix = QFileInfo(path).suffix();
    for (const auto& format : saveFormats()) {
        if (format.suffixes.contains(suffix, Qt::CaseInsensitive)) return format.encoding;
    }
    return {};
}

QString ImageIO::openFilter()
{
    return QStringLiteral("图片 (*.%1)").arg(imageSuffixes.join(QStringLiteral(" *.")));
}

bool ImageIO::supportsFileSuffix(const QString& suffix)
{
    return imageSuffixes.contains(suffix, Qt::CaseInsensitive);
}

QString ImageIO::saveFilter()
{
    QStringList filters;
    for (const auto& format : saveFormats()) filters.append(format.filter());
    return filters.join(QStringLiteral(";;"));
}

QString ImageIO::pathForSaveFilter(QString path, const QString& filter)
{
    const auto& format = *std::ranges::find(saveFormats(), filter, &SaveFormat::filter);
    const QFileInfo file(path);
    const auto suffix = file.suffix();
    if (format.suffixes.contains(suffix, Qt::CaseInsensitive)) return path;
    if ((!suffix.isEmpty() && !file.completeBaseName().isEmpty()) || path.endsWith(u'.')) {
        path.chop(suffix.size() + 1);
    }
    return path + u'.' + format.suffixes.front();
}
