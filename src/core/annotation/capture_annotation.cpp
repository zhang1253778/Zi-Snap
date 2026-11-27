#include "capture_annotation.h"

#include <QFontMetricsF>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>

#include <cmath>
#include <numbers>

namespace {

struct ArrowGeometry
{
    QPointF shaftEnd;
    QPolygonF head;
};

ArrowGeometry arrowGeometry(QPointF start, QPointF end, int size)
{
    const qreal length = QLineF(start, end).length();
    if (length < 1) return {};

    const QPointF direction = (end - start) / length;
    const QPointF perpendicular(-direction.y(), direction.x());
    const qreal headLength = qMin(length * 0.5, qMax(11.0, size * 3.5));
    const QPointF base = end - direction * headLength;
    const QPointF halfWidth = perpendicular * (headLength * 0.45);
    return {base + direction * (headLength / 4), {end, base + halfWidth, base - halfWidth}};
}

QRectF circleAt(QPointF center, qreal diameter)
{
    return {center - QPointF(diameter / 2, diameter / 2), QSizeF(diameter, diameter)};
}

QPainterPath shapePath(const CaptureAnnotation& annotation)
{
    const auto rectangle = QRectF(annotation.start, annotation.end).normalized();
    QPainterPath path;
    if (annotation.shape == AnnotationShape::Ellipse) path.addEllipse(rectangle);
    else if (annotation.shape == AnnotationShape::Rectangle) {
        path.addRoundedRect(rectangle, annotation.radius, annotation.radius);
    } else {
        const bool star = annotation.shape == AnnotationShape::Star;
        const int vertices = qBound(3, annotation.sides, 20) * (star ? 2 : 1);
        QPolygonF polygon;
        for (int index = 0; index < vertices; ++index) {
            const double angle = std::numbers::pi * (2.0 * index / vertices - 0.5);
            const qreal radius = star && index % 2 ? 0.44 : 1;
            polygon.append(rectangle.center() + QPointF(std::cos(angle) * rectangle.width() * radius / 2,
                                                        std::sin(angle) * rectangle.height() * radius / 2));
        }
        path.addPolygon(polygon);
        path.closeSubpath();
    }
    return path;
}

QString badgeText(int number, bool letters)
{
    if (!letters) return QString::number(number);
    QString label;
    for (int value = number; value > 0; value = (value - 1) / 26) {
        label.prepend(QChar(char16_t(u'A' + (value - 1) % 26)));
    }
    return label;
}

} // namespace

void CaptureAnnotation::paint(QPainter& painter) const
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setPen(QPen(color, size, dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    switch (tool) {
    case AnnotationTool::Rectangle:
        if (filled) painter.setBrush(color);
        painter.drawPath(shapePath(*this));
        break;
    case AnnotationTool::Arrow: {
        const auto arrow = arrowGeometry(start, end, size);
        if (arrow.head.isEmpty()) break;
        const auto reverse = doubleArrow ? arrowGeometry(end, start, size) : ArrowGeometry{};
        painter.drawLine(doubleArrow ? reverse.shaftEnd : start, arrow.shaftEnd);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawPolygon(arrow.head);
        if (doubleArrow) painter.drawPolygon(reverse.head);
        break;
    }
    case AnnotationTool::Pen:
        if (points.size() == 1) painter.drawPoint(points.front());
        else painter.drawPolyline(points);
        break;
    case AnnotationTool::Text: {
        QFont font = painter.font();
        font.setPixelSize(size);
        font.setBold(bold);
        font.setItalic(italic);
        painter.setFont(font);
        const QFontMetricsF metrics(font, painter.device());
        painter.drawText(start + QPointF(0, metrics.ascent()), text);
        break;
    }
    case AnnotationTool::Number: {
        const QRectF badge = circleAt(start, size);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(badge);
        QFont font = painter.font();
        font.setBold(true);
        const QString label = badgeText(number, letters);
        font.setPixelSize(qMax(1, qRound(size * (label.size() > 2 ? 0.36 : 0.56))));
        painter.setFont(font);
        painter.setPen(color.lightness() >= 195 ? Qt::black : Qt::white);
        painter.drawText(badge, Qt::AlignCenter, label);
        break;
    }
    case AnnotationTool::Mosaic: {
        const QRectF bounds = QRectF(start, end).normalized();
        if (mosaic.isNull()) {
            painter.fillRect(bounds, QColor(52, 199, 89, 89));
        } else {
            painter.setRenderHint(QPainter::SmoothPixmapTransform, blurred);
            painter.drawImage(bounds, mosaic);
        }
        break;
    }
    case AnnotationTool::Eraser:
        break;
    }
    painter.restore();
}

QPainterPath CaptureAnnotation::hitArea(const QFont& font) const
{
    QPainterPath outline;
    QPainterPath fill;
    switch (tool) {
    case AnnotationTool::Rectangle:
        outline = shapePath(*this);
        if (filled) fill = outline;
        break;
    case AnnotationTool::Arrow: {
        const auto arrow = arrowGeometry(start, end, size);
        if (arrow.head.isEmpty()) break;
        outline.moveTo(start);
        outline.lineTo(arrow.shaftEnd);
        fill.addPolygon(arrow.head);
        fill.closeSubpath();
        if (doubleArrow) {
            fill.addPolygon(arrowGeometry(end, start, size).head);
            fill.closeSubpath();
        }
        break;
    }
    case AnnotationTool::Pen:
        if (points.size() == 1) fill.addEllipse(circleAt(points.front(), size));
        else outline.addPolygon(points);
        break;
    case AnnotationTool::Text: {
        QFont textFont = font;
        textFont.setPixelSize(size);
        textFont.setBold(bold);
        textFont.setItalic(italic);
        const QFontMetricsF metrics(textFont);
        fill.addRect(QRectF(start, QSizeF(metrics.horizontalAdvance(text), metrics.height())));
        break;
    }
    case AnnotationTool::Number:
        fill.addEllipse(circleAt(start, size));
        break;
    case AnnotationTool::Mosaic:
        fill.addRect(QRectF(start, end).normalized());
        break;
    case AnnotationTool::Eraser:
        break;
    }

    if (outline.isEmpty()) return fill;
    QPainterPathStroker stroke;
    stroke.setWidth(size);
    stroke.setCapStyle(Qt::RoundCap);
    stroke.setJoinStyle(Qt::RoundJoin);
    return fill.united(stroke.createStroke(outline));
}
