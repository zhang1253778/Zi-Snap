#pragma once

#include <QImage>
#include <QTransform>

#include <QRect>

namespace CoordinateMapper {

QTransform between(QRectF source, QRectF target);
QImage cropImage(const QImage& image, QRect selection, QRect sourceBounds);

// The selection and source bounds use the same coordinate space.
QRect toImagePixels(QRect selection, QRect sourceBounds, QSize imageSize);
QRect toImagePixels(QRectF selection, QRectF sourceBounds, QSize imageSize);

} // namespace CoordinateMapper
