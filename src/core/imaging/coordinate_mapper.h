#pragma once

#include <QRect>

namespace CoordinateMapper {

// The selection and source bounds use the same coordinate space.
QRect toImagePixels(QRect selection, QRect sourceBounds, QSize imageSize);
QRect toImagePixels(QRectF selection, QRectF sourceBounds, QSize imageSize);

} // namespace CoordinateMapper
