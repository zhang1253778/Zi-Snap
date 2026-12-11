#include "capture_selection.h"

#include <QtMath>

Qt::Edges CaptureSelection::edgesAt(QRectF selection, QPointF position, qreal grip)
{
    if (selection.isEmpty() || !selection.adjusted(-grip, -grip, grip, grip).contains(position)) return {};
    const qreal left = qAbs(position.x() - selection.left());
    const qreal right = qAbs(position.x() - selection.right());
    const qreal top = qAbs(position.y() - selection.top());
    const qreal bottom = qAbs(position.y() - selection.bottom());
    Qt::Edges edges;
    if (qMin(left, right) <= grip) edges |= left <= right ? Qt::LeftEdge : Qt::RightEdge;
    if (qMin(top, bottom) <= grip) edges |= top <= bottom ? Qt::TopEdge : Qt::BottomEdge;
    return edges;
}

Qt::CursorShape CaptureSelection::resizeCursor(Qt::Edges edges)
{
    const bool horizontal = edges.testAnyFlags(Qt::LeftEdge | Qt::RightEdge);
    const bool vertical = edges.testAnyFlags(Qt::TopEdge | Qt::BottomEdge);
    if (horizontal && vertical) return edges.testFlag(Qt::LeftEdge) == edges.testFlag(Qt::TopEdge)
        ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
    return horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor;
}

QPointF CaptureSelection::outsideWheelDirection(QRectF selection, QPointF position)
{
    if (position.x() >= selection.left() && position.x() <= selection.right()) {
        if (position.y() < selection.top()) return {0, 1};
        if (position.y() > selection.bottom()) return {0, -1};
    }
    if (position.y() >= selection.top() && position.y() <= selection.bottom()) {
        if (position.x() < selection.left()) return {1, 0};
        if (position.x() > selection.right()) return {-1, 0};
    }
    return {};
}

QRectF CaptureSelection::adjust(QRectF selection, QRectF bounds, QPointF delta, Qt::Edges edges, bool lockAspect)
{
    if (!edges) {
        selection.moveTopLeft({qBound(bounds.left(), selection.left() + delta.x(), bounds.right() - selection.width()),
                               qBound(bounds.top(), selection.top() + delta.y(), bounds.bottom() - selection.height())});
        return selection;
    }

    constexpr qreal minimum = 3;
    const int x = edges.testFlag(Qt::LeftEdge) ? -1 : edges.testFlag(Qt::RightEdge) ? 1 : 0;
    const int y = edges.testFlag(Qt::TopEdge) ? -1 : edges.testFlag(Qt::BottomEdge) ? 1 : 0;
    if (!lockAspect) {
        if (x < 0) selection.setLeft(qBound(bounds.left(), selection.left() + delta.x(), selection.right() - minimum));
        if (x > 0) selection.setRight(qBound(selection.left() + minimum, selection.right() + delta.x(), bounds.right()));
        if (y < 0) selection.setTop(qBound(bounds.top(), selection.top() + delta.y(), selection.bottom() - minimum));
        if (y > 0) selection.setBottom(qBound(selection.top() + minimum, selection.bottom() + delta.y(), bounds.bottom()));
        return selection;
    }

    const QPointF anchor(x < 0 ? selection.right() : x > 0 ? selection.left() : selection.center().x(),
                         y < 0 ? selection.bottom() : y > 0 ? selection.top() : selection.center().y());
    const qreal maxWidth = x < 0 ? anchor.x() - bounds.left() : x > 0 ? bounds.right() - anchor.x()
        : 2 * qMin(anchor.x() - bounds.left(), bounds.right() - anchor.x());
    const qreal maxHeight = y < 0 ? anchor.y() - bounds.top() : y > 0 ? bounds.bottom() - anchor.y()
        : 2 * qMin(anchor.y() - bounds.top(), bounds.bottom() - anchor.y());
    const qreal changeX = x * delta.x() / selection.width();
    const qreal changeY = y * delta.y() / selection.height();
    const qreal scale = qBound(qMax(minimum / selection.width(), minimum / selection.height()),
        1 + (qAbs(changeX) >= qAbs(changeY) ? changeX : changeY),
        qMin(maxWidth / selection.width(), maxHeight / selection.height()));
    const QSizeF size = selection.size() * scale;
    return {{anchor.x() - size.width() * (1 - x) / 2, anchor.y() - size.height() * (1 - y) / 2}, size};
}
