#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QPolygonF>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QTransform>

#include <array>
#include <optional>

class QPainter;
class QPainterPath;
class QFont;

enum class AnnotationTool { Rectangle, Arrow, Pen, Text, Number, Mosaic, Eraser, Watermark, Line, Laser };
enum class AnnotationShape { Rectangle, Ellipse, Polygon, Star };
enum class ArrowForm { Default, Big, Fun, Double, Annot };
enum class LineForm { Plain, Dimension, Bubble, Burst, Angle, Wave };
enum class PenForm { Regular, Marker, Soft };
enum class NumberForm { Digits, Letters, Emoji };

inline constexpr QColor defaultAnnotationColor{255, 39, 44};
inline constexpr std::array mosaicBrushWidths{8, 16, 32};

inline bool isConnectorTool(AnnotationTool tool) { return tool == AnnotationTool::Arrow || tool == AnnotationTool::Line; }

struct LaserTrail
{
    static constexpr qint64 kLifeMs = 600;
    static constexpr int kMaxPoints = 512;
    static constexpr qreal kFollow = 0.6;

    struct Point
    {
        QPointF position;
        qint64 timestamp = 0;
        bool connected = false;
    };

    QList<Point> points;
    std::optional<QPointF> lastRaw;

    void addPoint(QPointF point, qint64 nowMs);
    void breakStroke();
    void prune(qint64 nowMs);
    bool visible(qint64 nowMs) const;
    void clear();
    void paint(QPainter& painter, const QColor& color, qreal width, qint64 nowMs) const;
};

struct TextStrokeStyle
{
    bool enabled = false;
    QColor color = Qt::white;
    int width = 2;
    bool operator==(const TextStrokeStyle&) const = default;
};

struct CaptureAnnotation
{
    static constexpr int kDefaultWatermarkOpacity = 20;

    AnnotationTool tool = AnnotationTool::Rectangle;
    QPointF start;
    QPointF end;
    QColor color;
    int size = 4;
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
    ArrowForm arrowForm = ArrowForm::Default;
    LineForm lineForm = LineForm::Plain;
    PenForm penForm = PenForm::Regular;
    int penOpacity = 45;
    bool penDashed = false;
    NumberForm numberForm = NumberForm::Digits;
    QString numberEmoji = QStringLiteral("🤪");
    TextStrokeStyle textStroke;
    QPolygonF points;
    int number = 0;
    QImage mosaic;
    int mosaicBlockSize = 16;
    bool erased = false;
    quint64 group = 0;
    QTransform placement;
    bool lineDashed = false;
    int watermarkAngle = 45;
    int watermarkOpacity = kDefaultWatermarkOpacity;
    struct Anchor {
        qsizetype target;
        std::optional<QPointF> direction; // Fixed direction in the target's local space, when set.
        bool operator==(const Anchor&) const = default;
    };
    std::optional<Anchor> startAnchor;
    std::optional<Anchor> endAnchor;

    static const QStringList& serialEmojis();

    ArrowForm effectiveArrowForm() const;
    NumberForm effectiveNumberForm() const;
    bool hasBoxHandles() const;
    QPainterPath areaPath() const;
    QPainterPath mosaicPath() const;
    QRectF mosaicBounds() const;
    QPointF edgeToward(QPointF point) const;
    void paint(QPainter& painter) const;
    void paintWatermark(QPainter& painter, QRectF area) const;
    QPainterPath hitArea(const QFont& font) const;
};
