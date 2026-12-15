#include "capture_annotation.h"

#include <QFontMetricsF>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

struct ArrowGeometry
{
    QPointF shaftEnd;
    QPolygonF head;
};

ArrowGeometry arrowGeometry(QPointF start, QPointF end, int size, qreal headScale = 3.5, qreal widthRatio = 0.45)
{
    const qreal length = QLineF(start, end).length();
    if (length < 1) return {};

    const QPointF direction = (end - start) / length;
    const QPointF perpendicular(-direction.y(), direction.x());
    const qreal headLength = qMin(length * 0.55, qMax(11.0, size * headScale));
    const QPointF base = end - direction * headLength;
    const QPointF halfWidth = perpendicular * (headLength * widthRatio);
    return {base + direction * (headLength / 4), {end, base + halfWidth, base - halfWidth}};
}

QRectF circleAt(QPointF center, qreal diameter)
{
    return {center - QPointF(diameter / 2, diameter / 2), QSizeF(diameter, diameter)};
}

QPainterPath roundStroke(const QPainterPath& outline, qreal width)
{
    QPainterPathStroker stroke;
    stroke.setWidth(width);
    stroke.setCapStyle(Qt::RoundCap);
    stroke.setJoinStyle(Qt::RoundJoin);
    return stroke.createStroke(outline);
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

QPainterPath wavePath(QPointF start, QPointF end, int size)
{
    QPainterPath path;
    const QLineF line(start, end);
    const qreal len = line.length();
    if (len < 1.0) return path;

    const QPointF dir = (end - start) / len;
    const QPointF perp(-dir.y(), dir.x());
    const qreal halfWave = qMax<qreal>(20.0, size * 4.5);
    const qreal amp = qMax<qreal>(4.0, size * 1.4);
    const qreal ramp = qMin(len * 0.18, halfWave * 0.5);
    const int steps = qMax(16, int(std::ceil(len / 3.0)));

    path.moveTo(start);
    for (int i = 1; i <= steps; ++i) {
        const qreal d = len * qreal(i) / qreal(steps);
        qreal env = 1.0;
        if (ramp > 0.5) {
            if (d < ramp) env = d / ramp;
            else if (len - d < ramp) env = (len - d) / ramp;
        }
        const qreal offset = std::sin(d / halfWave * std::numbers::pi) * amp * env;
        path.lineTo(start + dir * d + perp * offset);
    }
    return path;
}

QPainterPath bubblePath(QRectF rect)
{
    QPainterPath path;
    if (rect.width() < 4.0 || rect.height() < 4.0) return path;
    const qreal tailH = qBound(8.0, rect.height() * 0.22, 24.0);
    const QRectF body(rect.left(), rect.top(), rect.width(), qMax(8.0, rect.height() - tailH));
    const qreal r = std::min({12.0, body.width() * 0.25, body.height() * 0.35});
    const qreal tailStart = body.left() + qMin(body.width() * 0.28, r + 18.0);
    const qreal tailEnd = qMin(body.right() - r, tailStart + qBound(10.0, body.width() * 0.14, 24.0));
    const QPointF tip(body.left() + qMin(body.width() * 0.18, r + 6.0), rect.bottom());

    path.moveTo(body.left() + r, body.top());
    path.lineTo(body.right() - r, body.top());
    path.arcTo(QRectF(body.right() - 2 * r, body.top(), 2 * r, 2 * r), 90, -90);
    path.lineTo(body.right(), body.bottom() - r);
    path.arcTo(QRectF(body.right() - 2 * r, body.bottom() - 2 * r, 2 * r, 2 * r), 0, -90);
    path.lineTo(tailEnd, body.bottom());
    path.lineTo(tip);
    path.lineTo(tailStart, body.bottom());
    path.lineTo(body.left() + r, body.bottom());
    path.arcTo(QRectF(body.left(), body.bottom() - 2 * r, 2 * r, 2 * r), -90, -90);
    path.lineTo(body.left(), body.top() + r);
    path.arcTo(QRectF(body.left(), body.top(), 2 * r, 2 * r), 180, -90);
    path.closeSubpath();
    return path;
}

QPainterPath burstPath(QRectF rect)
{
    QPainterPath path;
    if (rect.width() < 4.0 || rect.height() < 4.0) return path;
    constexpr int spikes = 12;
    QPolygonF poly;
    const QPointF center = rect.center();
    const qreal rx = rect.width() * 0.5;
    const qreal ry = rect.height() * 0.5;
    for (int i = 0; i < spikes * 2; ++i) {
        const double angle = std::numbers::pi * 2.0 * i / (spikes * 2) - std::numbers::pi * 0.5;
        const qreal scale = (i % 2 == 0) ? 1.0 : 0.68;
        poly.append(center + QPointF(std::cos(angle) * rx * scale, std::sin(angle) * ry * scale));
    }
    path.addPolygon(poly);
    path.closeSubpath();
    return path;
}

QPainterPath softPenPath(const QPolygonF& pts, qreal baseWidth)
{
    QPainterPath path;
    if (pts.isEmpty()) return path;
    if (pts.size() == 1) {
        path.addEllipse(pts.front(), baseWidth * 0.5, baseWidth * 0.5);
        return path;
    }

    QList<QPointF> leftEdge;
    QList<QPointF> rightEdge;
    leftEdge.reserve(pts.size());
    rightEdge.reserve(pts.size());

    qreal pressure = 0.55;
    const qreal refPx = qMax<qreal>(4.0, baseWidth * 2.0);
    for (qsizetype i = 0; i < pts.size(); ++i) {
        QPointF tangent;
        if (i == 0) tangent = pts[1] - pts[0];
        else if (i == pts.size() - 1) tangent = pts[i] - pts[i - 1];
        else tangent = pts[i + 1] - pts[i - 1];

        const qreal dist = i > 0 ? QLineF(pts[i - 1], pts[i]).length() : 0.0;
        const qreal sp = qMin<qreal>(1.0, dist / refPx);
        const qreal rp = 1.0 - sp;
        pressure = std::clamp(pressure + (rp - pressure) * (0.28 + sp * 0.45), 0.15, 1.0);
        // Slight taper at start and end of stroke
        const qreal endTaper = (i == 0 || i == pts.size() - 1) ? 0.55 : 1.0;
        const qreal r = qMax<qreal>(0.75, baseWidth * 0.68 * (0.35 + 0.65 * pressure) * endTaper);

        const qreal len = std::hypot(tangent.x(), tangent.y());
        const QPointF perp = len > 1e-4 ? QPointF(-tangent.y() / len, tangent.x() / len) : QPointF(0, 1);
        leftEdge.append(pts[i] + perp * r);
        rightEdge.append(pts[i] - perp * r);
    }

    path.moveTo(leftEdge.front());
    for (qsizetype i = 1; i < leftEdge.size(); ++i) path.lineTo(leftEdge[i]);
    for (qsizetype i = rightEdge.size(); i > 0; --i) path.lineTo(rightEdge[i - 1]);
    path.closeSubpath();
    return path;
}

void drawMeasuredLabel(QPainter& painter, QPointF center, const QString& text, const QColor& color, int size)
{
    QFont font = painter.font();
    font.setPixelSize(qBound(11, size * 2 + 6, 22));
    font.setWeight(QFont::Medium);
    painter.setFont(font);
    const QFontMetricsF fm(font, painter.device());
    const QRectF box(center.x() - fm.horizontalAdvance(text) * 0.5 - 5,
                     center.y() - fm.height() * 0.5 - 2,
                     fm.horizontalAdvance(text) + 10,
                     fm.height() + 4);
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(box, 4, 4);
    painter.setPen(color.lightness() >= 195 ? Qt::black : Qt::white);
    painter.drawText(box, Qt::AlignCenter, text);
    painter.restore();
}

} // namespace

// ─── LaserTrail ───────────────────────────────────────────────────────────────

void LaserTrail::addPoint(QPointF point, qint64 nowMs)
{
    prune(nowMs);
    if (lastRaw && QLineF(*lastRaw, point).length() < 1.5) return;
    lastRaw = point;

    QPointF smoothed = point;
    bool connected = false;
    if (!points.isEmpty() && points.back().connected) {
        smoothed = points.back().position + (point - points.back().position) * kFollow;
        connected = true;
    } else if (!points.isEmpty() && (nowMs - points.back().timestamp) < 120) {
        connected = true;
    }
    points.append({smoothed, nowMs, connected});
    while (points.size() > kMaxPoints) points.removeFirst();
}

void LaserTrail::breakStroke()
{
    lastRaw.reset();
    if (!points.isEmpty()) points.back().connected = false;
}

void LaserTrail::prune(qint64 nowMs)
{
    while (!points.isEmpty() && (nowMs - points.front().timestamp) > kLifeMs) {
        points.removeFirst();
    }
}

bool LaserTrail::visible(qint64 nowMs) const
{
    if (points.size() < 2) return false;
    return (nowMs - points.back().timestamp) <= kLifeMs;
}

void LaserTrail::clear()
{
    points.clear();
    lastRaw.reset();
}

void LaserTrail::paint(QPainter& painter, const QColor& color, qreal width, qint64 nowMs) const
{
    if (!visible(nowMs)) return;

    QPainterPath trailPath;
    trailPath.setFillRule(Qt::WindingFill);

    for (qsizetype i = 1; i < points.size(); ++i) {
        const auto& a = points[i - 1];
        const auto& b = points[i];
        if (!b.connected) continue;
        const qreal lifeA = std::clamp(1.0 - qreal(nowMs - a.timestamp) / kLifeMs, 0.0, 1.0);
        const qreal lifeB = std::clamp(1.0 - qreal(nowMs - b.timestamp) / kLifeMs, 0.0, 1.0);
        if (lifeA <= 0.0 && lifeB <= 0.0) continue;

        const qreal rA = qMax<qreal>(0.4, width * 0.5 * lifeA);
        const qreal rB = qMax<qreal>(0.4, width * 0.5 * lifeB);
        const QPointF d = b.position - a.position;
        const qreal len = std::hypot(d.x(), d.y());
        if (len < 0.5) {
            trailPath.addEllipse(b.position, rB, rB);
            continue;
        }
        const QPointF perp(-d.y() / len, d.x() / len);
        QPolygonF quad{
            a.position - perp * rA,
            b.position - perp * rB,
            b.position + perp * rB,
            a.position + perp * rA,
            a.position - perp * rA,
        };
        trailPath.addPolygon(quad);
        trailPath.closeSubpath();
        trailPath.addEllipse(b.position, rB, rB);
    }
    if (trailPath.isEmpty()) return;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    QColor glow = color;
    glow.setAlpha(72);
    painter.setBrush(glow);
    painter.drawPath(trailPath);
    painter.setBrush(color);
    painter.drawPath(trailPath.simplified());
    painter.restore();
}

// ─── CaptureAnnotation ────────────────────────────────────────────────────────

const QStringList& CaptureAnnotation::serialEmojis()
{
    static const QStringList list{
        QStringLiteral("🙂"), QStringLiteral("🙄"), QStringLiteral("😅"), QStringLiteral("🤪"),
        QStringLiteral("😏"), QStringLiteral("😘"), QStringLiteral("😍"), QStringLiteral("😩"),
        QStringLiteral("😭"), QStringLiteral("😱"), QStringLiteral("🤬"), QStringLiteral("💩"),
        QStringLiteral("🌚"), QStringLiteral("🌝"), QStringLiteral("🔴"), QStringLiteral("🟢"),
        QStringLiteral("㊙️"), QStringLiteral("❤️"), QStringLiteral("💀"), QStringLiteral("⭕"),
        QStringLiteral("❌"), QStringLiteral("❄"),  QStringLiteral("🔗"), QStringLiteral("📌"),
        QStringLiteral("💥"), QStringLiteral("✨"), QStringLiteral("❗"), QStringLiteral("❓"),
    };
    return list;
}

ArrowForm CaptureAnnotation::effectiveArrowForm() const
{
    if (arrowForm == ArrowForm::Default && doubleArrow) return ArrowForm::Double;
    return arrowForm;
}

NumberForm CaptureAnnotation::effectiveNumberForm() const
{
    if (numberForm == NumberForm::Digits && letters) return NumberForm::Letters;
    return numberForm;
}

bool CaptureAnnotation::hasBoxHandles() const
{
    if (tool == AnnotationTool::Rectangle || (tool == AnnotationTool::Mosaic && points.isEmpty())) {
        return true;
    }
    return tool == AnnotationTool::Line && (lineForm == LineForm::Bubble || lineForm == LineForm::Burst);
}

QPainterPath CaptureAnnotation::areaPath() const
{
    if (tool == AnnotationTool::Line) {
        const auto box = QRectF(start, end).normalized();
        if (lineForm == LineForm::Bubble) return bubblePath(box);
        if (lineForm == LineForm::Burst) return burstPath(box);
    }
    return shapePath(*this);
}

QPainterPath CaptureAnnotation::mosaicPath() const
{
    QPainterPath path;
    if (points.isEmpty()) path.addRect(QRectF(start, end).normalized());
    else if (points.size() == 1) path.addEllipse(circleAt(points.front(), size));
    else {
        path.addPolygon(points);
        return roundStroke(path, size);
    }
    return path;
}

QRectF CaptureAnnotation::mosaicBounds() const
{
    if (points.isEmpty()) return QRectF(start, end).normalized();
    const qreal radius = size / 2.0;
    const auto bounds = points.boundingRect().adjusted(-radius, -radius, radius, radius);
    const qreal cell = mosaicBlockSize;
    // Keep the pixel blocks aligned as the stroke's bounds grow.
    return {QPointF(std::floor(bounds.left() / cell) * cell, std::floor(bounds.top() / cell) * cell),
            QPointF(std::ceil(bounds.right() / cell) * cell, std::ceil(bounds.bottom() / cell) * cell)};
}

QPointF CaptureAnnotation::edgeToward(QPointF point) const
{
    const auto box = QRectF(start, end).normalized();
    const auto center = box.center();
    const qreal halfWidth = box.width() / 2;
    const qreal halfHeight = box.height() / 2;
    auto ray = placement.inverted().map(point) - center;
    const qreal length = std::hypot(ray.x(), ray.y());
    ray = length > 0 ? ray / length : QPointF(1, 0);
    if (shape == AnnotationShape::Ellipse) {
        const auto scale = std::hypot(ray.x() / halfWidth, ray.y() / halfHeight);
        return placement.map(center + ray / scale);
    }

    // Intersect the rounded corner only when the straight edge hit falls inside that corner.
    const qreal scale = 1 / qMax(qAbs(ray.x()) / halfWidth, qAbs(ray.y()) / halfHeight);
    auto edge = ray * scale;
    const qreal rx = qMin(qreal(radius), halfWidth);
    const qreal ry = qMin(qreal(radius), halfHeight);
    if (radius > 0 && qAbs(edge.x()) > halfWidth - rx && qAbs(edge.y()) > halfHeight - ry) {
        const QPointF arc(std::copysign((halfWidth - rx) / rx, edge.x()), std::copysign((halfHeight - ry) / ry, edge.y()));
        const QPointF scaledRay(ray.x() / rx, ray.y() / ry);
        const qreal a = QPointF::dotProduct(scaledRay, scaledRay);
        const qreal b = QPointF::dotProduct(scaledRay, arc);
        const qreal c = QPointF::dotProduct(arc, arc) - 1;
        edge = ray * ((b + std::sqrt(qMax(0.0, b * b - a * c))) / a);
    }
    return placement.map(center + edge);
}

void CaptureAnnotation::paintWatermark(QPainter& painter, QRectF area) const
{
    if (watermarkOpacity == 0) return;
    painter.save();
    painter.setClipRect(area, Qt::IntersectClip);
    painter.setRenderHint(QPainter::TextAntialiasing);
    auto font = painter.font();
    font.setPixelSize(size);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    auto ink = color;
    ink.setAlphaF(watermarkOpacity / 100.0);
    painter.setPen(ink);
    const QFontMetricsF metrics(font, painter.device());
    const qreal textWidth = metrics.horizontalAdvance(text);
    const qreal stepX = textWidth + size * 1.6;
    const qreal stepY = size * 2.1;
    const auto center = area.center();
    painter.translate(center);
    painter.rotate(-watermarkAngle);
    const auto extent = QTransform().rotate(watermarkAngle).mapRect(area.translated(-center));
    const int firstRow = int(std::floor(extent.top() / stepY));
    for (int row = firstRow; row * stepY < extent.bottom() + metrics.height(); ++row) {
        const qreal offset = (row % 2 ? stepX / 2 : 0) - textWidth / 2;
        const qreal first = std::floor((extent.left() - offset) / stepX) * stepX + offset;
        for (qreal x = first; x < extent.right(); x += stepX) painter.drawText(QPointF(x, row * stepY), text);
    }
    painter.restore();
}

namespace {

std::pair<QPointF, QPointF> unitAxis(QPointF start, QPointF end, qreal len)
{
    const QPointF dir = (end - start) / len;
    return {dir, QPointF(-dir.y(), dir.x())};
}

void drawMeasuredTicks(QPainter& painter, QPointF start, QPointF end, QPointF perp, int size)
{
    const qreal tick = qMax<qreal>(7.0, size * 2.2);
    painter.drawLine(start - perp * tick, start + perp * tick);
    painter.drawLine(end - perp * tick, end + perp * tick);
}

void paintLineAnnotation(QPainter& painter, const CaptureAnnotation& a)
{
    switch (a.lineForm) {
    case LineForm::Plain:
        painter.drawLine(a.start, a.end);
        break;
    case LineForm::Dimension: {
        const qreal len = QLineF(a.start, a.end).length();
        if (len < 1.0) break;
        const auto [dir, perp] = unitAxis(a.start, a.end, len);
        painter.drawLine(a.start, a.end);
        drawMeasuredTicks(painter, a.start, a.end, perp, a.size);
        drawMeasuredLabel(painter, (a.start + a.end) * 0.5, QString::number(qRound(len)) + QStringLiteral(" px"), a.color, a.size);
        break;
    }
    case LineForm::Bubble:
    case LineForm::Burst:
        painter.drawPath(a.areaPath());
        break;
    case LineForm::Angle: {
        const qreal len = QLineF(a.start, a.end).length();
        if (len < 1.0) break;
        painter.drawLine(a.start, a.end);
        QPen refPen = painter.pen();
        refPen.setStyle(Qt::DashLine);
        painter.setPen(refPen);
        painter.drawLine(a.start, QPointF(a.start.x() + len, a.start.y()));
        painter.setPen(QPen(a.color, a.size, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const qreal arcR = qMin(len * 0.45, 36.0);
        const qreal deg = std::atan2(-(a.end.y() - a.start.y()), a.end.x() - a.start.x()) * 180.0 / std::numbers::pi;
        painter.drawArc(QRectF(a.start.x() - arcR, a.start.y() - arcR, arcR * 2, arcR * 2), 0, qRound(deg * 16.0));
        const qreal midRad = (deg * 0.5) * std::numbers::pi / 180.0;
        const QPointF labelPos = a.start + QPointF(std::cos(midRad), -std::sin(midRad)) * (arcR + 18.0);
        drawMeasuredLabel(painter, labelPos, QString::number(qRound(qAbs(deg))) + QStringLiteral("°"), a.color, a.size);
        break;
    }
    case LineForm::Wave:
        painter.drawPath(wavePath(a.start, a.end, a.size));
        break;
    }
}

void paintArrowAnnotation(QPainter& painter, const CaptureAnnotation& a)
{
    const ArrowForm form = a.effectiveArrowForm();
    const qreal len = QLineF(a.start, a.end).length();
    if (len < 1.0) return;
    if (form == ArrowForm::Big) {
        const auto arrow = arrowGeometry(a.start, a.end, a.size, 5.2, 0.52);
        if (arrow.head.isEmpty()) return;
        const auto [dir, perp] = unitAxis(a.start, a.end, len);
        const qreal startW = qMax<qreal>(1.0, a.size * 0.45);
        const qreal endW = qMax<qreal>(a.size * 1.15, 4.0);
        const QPolygonF body{
            a.start + perp * startW, arrow.shaftEnd + perp * endW,
            arrow.shaftEnd - perp * endW, a.start - perp * startW,
        };
        painter.setPen(Qt::NoPen);
        painter.setBrush(a.color);
        painter.drawPolygon(body);
        painter.drawPolygon(arrow.head);
        return;
    }
    if (form == ArrowForm::Fun) {
        const auto [dir, perp] = unitAxis(a.start, a.end, len);
        const QPointF ctrl = (a.start + a.end) * 0.5 + perp * qMin(len * 0.22, 48.0);
        QPainterPath curve(a.start);
        curve.quadTo(ctrl, a.end);
        painter.drawPath(curve);
        const auto head = arrowGeometry(ctrl, a.end, a.size, 4.0, 0.52);
        if (!head.head.isEmpty()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(a.color);
            painter.drawPolygon(head.head);
        }
        return;
    }
    if (form == ArrowForm::Annot) {
        const auto fwd = arrowGeometry(a.start, a.end, a.size, 3.2, 0.42);
        const auto rev = arrowGeometry(a.end, a.start, a.size, 3.2, 0.42);
        if (fwd.head.isEmpty() || rev.head.isEmpty()) return;
        const auto [dir, perp] = unitAxis(a.start, a.end, len);
        painter.drawLine(rev.shaftEnd, fwd.shaftEnd);
        drawMeasuredTicks(painter, a.start, a.end, perp, a.size);
        painter.setPen(Qt::NoPen);
        painter.setBrush(a.color);
        painter.drawPolygon(fwd.head);
        painter.drawPolygon(rev.head);
        drawMeasuredLabel(painter, (a.start + a.end) * 0.5, QString::number(qRound(len)) + QStringLiteral(" px"), a.color, a.size);
        return;
    }
    const bool both = form == ArrowForm::Double;
    const auto arrow = arrowGeometry(a.start, a.end, a.size);
    if (arrow.head.isEmpty()) return;
    const auto reverse = both ? arrowGeometry(a.end, a.start, a.size) : ArrowGeometry{};
    painter.drawLine(both ? reverse.shaftEnd : a.start, arrow.shaftEnd);
    painter.setPen(Qt::NoPen);
    painter.setBrush(a.color);
    painter.drawPolygon(arrow.head);
    if (both) painter.drawPolygon(reverse.head);
}

void paintPenAnnotation(QPainter& painter, const CaptureAnnotation& a)
{
    if (a.penForm == PenForm::Marker) {
        QColor ink = a.color;
        ink.setAlpha(qRound(255.0 * qBound(10, a.penOpacity, 100) / 100.0));
        painter.setPen(QPen(ink, qMax(6.0, a.size * 2.2),
                            a.penDashed ? Qt::DashLine : Qt::SolidLine,
                            Qt::SquareCap, Qt::RoundJoin));
        if (a.points.size() == 1) painter.drawPoint(a.points.front());
        else painter.drawPolyline(a.points);
    } else if (a.penForm == PenForm::Soft) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(a.color);
        painter.drawPath(softPenPath(a.points, a.size));
    } else {
        painter.setPen(QPen(a.color, a.size, a.penDashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (a.points.size() == 1) painter.drawPoint(a.points.front());
        else painter.drawPolyline(a.points);
    }
}

void paintTextAnnotation(QPainter& painter, const CaptureAnnotation& a)
{
    QFont font = painter.font();
    font.setPixelSize(a.size);
    font.setBold(a.bold);
    font.setItalic(a.italic);
    painter.setFont(font);
    const QFontMetricsF metrics(font, painter.device());
    const QPointF baseline = a.start + QPointF(0, metrics.ascent());
    if (a.textStroke.enabled && a.textStroke.width > 0) {
        QPainterPath textPath;
        textPath.addText(baseline, font, a.text);
        painter.setPen(QPen(a.textStroke.color, a.textStroke.width * 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(textPath);
        painter.setPen(Qt::NoPen);
        painter.setBrush(a.color);
        painter.drawPath(textPath);
    } else {
        painter.drawText(baseline, a.text);
    }
}

void paintNumberAnnotation(QPainter& painter, const CaptureAnnotation& a)
{
    const QRectF badge = circleAt(a.start, a.size);
    if (a.effectiveNumberForm() == NumberForm::Emoji) {
        QFont font = painter.font();
        font.setPixelSize(qMax(12, qRound(a.size * 0.85)));
        painter.setFont(font);
        painter.setPen(a.color);
        painter.drawText(badge, Qt::AlignCenter, a.numberEmoji.isEmpty() ? QStringLiteral("🤪") : a.numberEmoji);
        return;
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(a.color);
    painter.drawEllipse(badge);
    QFont font = painter.font();
    font.setBold(true);
    const QString label = badgeText(a.number, a.effectiveNumberForm() == NumberForm::Letters);
    font.setPixelSize(qMax(1, qRound(a.size * (label.size() > 2 ? 0.36 : 0.56))));
    painter.setFont(font);
    painter.setPen(a.color.lightness() >= 195 ? Qt::black : Qt::white);
    painter.drawText(badge, Qt::AlignCenter, label);
}

void paintMosaicAnnotation(QPainter& painter, const CaptureAnnotation& a)
{
    const auto mask = a.mosaicPath();
    if (a.mosaic.isNull()) {
        painter.fillPath(mask, QColor(52, 199, 89, 89));
    } else {
        painter.setClipPath(mask, Qt::IntersectClip);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, a.blurred);
        painter.drawImage(a.mosaicBounds(), a.mosaic);
    }
}

} // namespace

void CaptureAnnotation::paint(QPainter& painter) const
{
    painter.save();
    painter.setWorldTransform(placement, true);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setPen(QPen(color, size, dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    switch (tool) {
    case AnnotationTool::Rectangle:
        if (filled) painter.setBrush(color);
        painter.drawPath(areaPath());
        break;
    case AnnotationTool::Line:      paintLineAnnotation(painter, *this); break;
    case AnnotationTool::Arrow:     paintArrowAnnotation(painter, *this); break;
    case AnnotationTool::Pen:       paintPenAnnotation(painter, *this); break;
    case AnnotationTool::Text:      paintTextAnnotation(painter, *this); break;
    case AnnotationTool::Number:    paintNumberAnnotation(painter, *this); break;
    case AnnotationTool::Mosaic:    paintMosaicAnnotation(painter, *this); break;
    case AnnotationTool::Eraser:
    case AnnotationTool::Watermark:
    case AnnotationTool::Laser:
        break;
    }
    painter.restore();
}

QPainterPath CaptureAnnotation::hitArea(const QFont& font) const
{
    QPainterPath outline;
    QPainterPath fill;
    qreal strokeWidth = size;
    switch (tool) {
    case AnnotationTool::Rectangle:
        outline = areaPath();
        if (filled) fill = outline;
        break;
    case AnnotationTool::Line:
        if (lineForm == LineForm::Bubble || lineForm == LineForm::Burst) {
            outline = areaPath();
        } else if (lineForm == LineForm::Wave) {
            outline = wavePath(start, end, size);
        } else {
            outline.moveTo(start);
            outline.lineTo(end);
        }
        break;
    case AnnotationTool::Arrow: {
        const ArrowForm form = effectiveArrowForm();
        const auto arrow = arrowGeometry(start, end, size);
        if (arrow.head.isEmpty()) break;
        outline.moveTo(start);
        outline.lineTo(arrow.shaftEnd);
        fill.addPolygon(arrow.head);
        fill.closeSubpath();
        if (form == ArrowForm::Double || form == ArrowForm::Annot) {
            fill.addPolygon(arrowGeometry(end, start, size).head);
            fill.closeSubpath();
        }
        break;
    }
    case AnnotationTool::Pen:
        if (penForm == PenForm::Marker) strokeWidth = qMax<qreal>(6.0, size * 2.2);
        if (points.size() == 1) fill.addEllipse(circleAt(points.front(), strokeWidth));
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
        fill = mosaicPath();
        break;
    case AnnotationTool::Eraser:
    case AnnotationTool::Watermark:
    case AnnotationTool::Laser:
        break;
    }

    if (outline.isEmpty()) return placement.map(fill);
    return placement.map(fill.united(roundStroke(outline, strokeWidth)));
}
