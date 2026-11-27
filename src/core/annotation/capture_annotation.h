#pragma once

#include <QColor>
#include <QImage>
#include <QPolygonF>
#include <QPointF>
#include <QString>

class QPainter;
class QPainterPath;
class QFont;

enum class AnnotationTool { Rectangle, Arrow, Pen, Text, Number, Mosaic, Eraser };
enum class AnnotationShape { Rectangle, Ellipse, Polygon, Star };

struct CaptureAnnotation
{
    AnnotationTool tool;
    QPointF start;
    QPointF end;
    QColor color;
    int size;
    QString text;
    AnnotationShape shape = AnnotationShape::Rectangle;
    int sides = 5;
    int radius = 0;
    bool filled = false;
    bool dashed = false;
    bool bold = false;
    bool italic = false;
    bool letters = false;
    bool blurred = false;
    bool doubleArrow = false;
    QPolygonF points;
    int number = 0;
    QImage mosaic;
    bool erased = false;

    void paint(QPainter& painter) const;
    QPainterPath hitArea(const QFont& font) const;
};
