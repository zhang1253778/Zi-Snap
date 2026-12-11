#pragma once

#include <QRectF>

namespace CaptureSelection {

Qt::Edges edgesAt(QRectF selection, QPointF position, qreal grip);
Qt::CursorShape resizeCursor(Qt::Edges edges);
QPointF outsideWheelDirection(QRectF selection, QPointF position);
QRectF adjust(QRectF selection, QRectF bounds, QPointF delta, Qt::Edges edges = {}, bool lockAspect = false);

} // namespace CaptureSelection
