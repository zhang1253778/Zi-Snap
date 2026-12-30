#include "coordinate_mapper.h"

#include <QtMath>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

qreal pixelBoundary(qreal edge, qreal origin, qreal scale)
{
    const qreal pixel = (edge - origin) * scale;
    const qreal nearest = std::round(pixel);
    // Subtracting a screen origin does not remove the rounding error in the global coordinates.
    const qreal magnitude = std::max({qreal(1), qAbs(pixel), qMax(qAbs(edge), qAbs(origin)) * scale});
    const qreal tolerance = 4 * std::numeric_limits<qreal>::epsilon() * magnitude;
    return qAbs(pixel - nearest) <= tolerance ? nearest : pixel;
}

}

QTransform CoordinateMapper::between(QRectF source, QRectF target)
{
    const qreal sx = target.width() / source.width();
    const qreal sy = target.height() / source.height();
    return {sx, 0, 0, sy, target.x() - source.x() * sx, target.y() - source.y() * sy};
}

QImage CoordinateMapper::cropImage(const QImage& image, QRect selection, QRect sourceBounds)
{
    const auto pixels = toImagePixels(selection, sourceBounds, image.size());
    if (pixels == image.rect()) return image;
    return pixels.isEmpty() ? QImage{} : image.copy(pixels);
}

QRect CoordinateMapper::centeredCrop(QSize imageSize, QSize viewport, qreal magnification)
{
    const auto fitted = QSizeF(viewport).scaled(QSizeF(imageSize), Qt::KeepAspectRatio) / magnification;
    const QSize size = fitted.toSize().expandedTo(QSize(1, 1)).boundedTo(imageSize);
    return QRect(QPoint((imageSize.width() - size.width()) / 2, (imageSize.height() - size.height()) / 2), size);
}

QRect CoordinateMapper::toImagePixels(QRect selection, QRect sourceBounds, QSize imageSize)
{
    const auto local = selection.intersected(sourceBounds).translated(-sourceBounds.topLeft());
    if (local.isEmpty() || imageSize.isEmpty()) return {};

    const int left = qint64(local.x()) * imageSize.width() / sourceBounds.width();
    const int top = qint64(local.y()) * imageSize.height() / sourceBounds.height();
    const int right = (qint64(local.x() + local.width()) * imageSize.width() + sourceBounds.width() - 1)
        / sourceBounds.width();
    const int bottom = (qint64(local.y() + local.height()) * imageSize.height() + sourceBounds.height() - 1)
        / sourceBounds.height();
    return QRect(left, top, right - left, bottom - top);
}

QRect CoordinateMapper::toImagePixels(QRectF selection, QRectF sourceBounds, QSize imageSize)
{
    if (selection.isEmpty() || sourceBounds.isEmpty() || imageSize.isEmpty()) return {};
    const auto clipped = selection.intersected(sourceBounds);
    if (clipped.isEmpty()) return {};

    const qreal sx = imageSize.width() / sourceBounds.width();
    const qreal sy = imageSize.height() / sourceBounds.height();
    const int left = qFloor(pixelBoundary(clipped.left(), sourceBounds.left(), sx));
    const int top = qFloor(pixelBoundary(clipped.top(), sourceBounds.top(), sy));
    const int right = qCeil(pixelBoundary(clipped.right(), sourceBounds.left(), sx));
    const int bottom = qCeil(pixelBoundary(clipped.bottom(), sourceBounds.top(), sy));
    return QRect(left, top, right - left, bottom - top).intersected(QRect(QPoint(), imageSize));
}

QPoint CoordinateMapper::toImagePixel(QPointF position, QRectF sourceBounds, QSize imageSize)
{
    const qreal x = pixelBoundary(position.x(), sourceBounds.left(), imageSize.width() / sourceBounds.width());
    const qreal y = pixelBoundary(position.y(), sourceBounds.top(), imageSize.height() / sourceBounds.height());
    return {qFloor(qBound(0.0, x, qreal(imageSize.width() - 1))),
            qFloor(qBound(0.0, y, qreal(imageSize.height() - 1)))};
}
