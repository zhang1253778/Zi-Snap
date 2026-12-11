#pragma once

#include <QImage>
#include <QTransform>

#include <QRect>

namespace CoordinateMapper {

QTransform between(QRectF source, QRectF target);
QImage cropImage(const QImage& image, QRect selection, QRect sourceBounds);
// A centered source rectangle that fills the viewport at the given magnification.
QRect centeredCrop(QSize imageSize, QSize viewport, qreal magnification = 1);

// The selection and source bounds use the same coordinate space.
QRect toImagePixels(QRect selection, QRect sourceBounds, QSize imageSize);
QRect toImagePixels(QRectF selection, QRectF sourceBounds, QSize imageSize);
// A pointer dragged beyond the display samples the nearest valid pixel.
QPoint toImagePixel(QPointF position, QRectF sourceBounds, QSize imageSize);

} // namespace CoordinateMapper
