#include "collage_document.h"

#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

QRectF centered(QSizeF size, QRectF slot)
{
    size.scale(slot.size(), Qt::KeepAspectRatio);
    QRectF bounds(QPointF{}, size);
    bounds.moveCenter(slot.center());
    return bounds;
}

}

const std::array<CollageDocument::LayoutOption, 4>& CollageDocument::layouts()
{
    static const std::array<LayoutOption, 4> options{{
        {Layout::Free, QStringLiteral("自由摆放")},
        {Layout::Grid, QStringLiteral("网格")},
        {Layout::Horizontal, QStringLiteral("横排")},
        {Layout::Vertical, QStringLiteral("竖排")},
    }};
    return options;
}

const CollageDocument::Layer& CollageDocument::layer(quint64 id) const
{
    return *std::ranges::find(state_.layers, id, &Layer::id);
}

std::optional<quint64> CollageDocument::layerAt(QPointF point) const
{
    for (const auto& layer : state_.layers) {
        if (layer.bounds.contains(point)) return layer.id;
    }
    return std::nullopt;
}

QSet<quint64> CollageDocument::layersIn(QRectF area) const
{
    QSet<quint64> result;
    for (const auto& layer : state_.layers) {
        if (area.intersects(layer.bounds)) result.insert(layer.id);
    }
    return result;
}

QRect CollageDocument::canvasRect() const
{
    QRectF content;
    for (const auto& layer : state_.layers) content |= layer.bounds;
    const auto& properties = state_.properties;
    const auto size = properties.size;
    const auto margin = properties.margin;
    const auto padded = state_.layers.isEmpty() ? QRectF(0, 0, 1200, 800)
                                                 : content.adjusted(-margin, -margin, margin, margin);
    return QRectF(size.width() ? 0 : padded.left(), size.height() ? 0 : padded.top(),
                  size.width() ? size.width() : padded.width(), size.height() ? size.height() : padded.height()).toAlignedRect();
}

quint64 CollageDocument::add(QList<Asset> images, std::optional<QPointF> drop)
{
    auto before = state_;
    const auto firstId = nextId_;
    const auto size = state_.properties.size;
    const auto start = canvasRect().center();
    for (auto& image : images) {
        const QSizeF natural = image.image.size();
        QRectF bounds(QPointF{}, natural);
        if (size.width() || size.height()) {
            const QSizeF box(size.width() ? size.width() / 2.0 : natural.width(),
                             size.height() ? size.height() / 2.0 : natural.height());
            bounds = centered(natural, QRectF(QPointF{}, box));
        }
        const auto offset = 22.0 * qreal(nextId_ - firstId);
        bounds.moveCenter(drop.value_or(start) + QPointF(offset, offset));
        if (!drop && state_.layout == Layout::Free && !state_.layers.isEmpty()) {
            const QRectF board = canvasRect();
            if (!size.width()) bounds.moveLeft(board.right() + state_.properties.gap - state_.properties.margin);
            else if (!size.height()) bounds.moveTop(board.bottom() + state_.properties.gap - state_.properties.margin);
        }
        state_.layers.append({nextId_++, std::move(image), fitInCanvas(bounds)});
    }
    arrange(state_.layout);
    remember(std::move(before));
    return firstId;
}

bool CollageDocument::replace(quint64 id, Asset image)
{
    const auto& layers = state_.layers;
    const auto target = std::ranges::find(layers, id, &Layer::id);
    if (target == layers.cend()) return false;
    const auto index = target - layers.cbegin();
    auto before = state_;
    state_.layers[index].asset = std::move(image);
    remember(std::move(before));
    return true;
}

std::optional<quint64> CollageDocument::splitLayer(quint64 id, bool horizontal)
{
    if (state_.properties.layoutLocked) return std::nullopt;
    const auto& layers = state_.layers;
    const auto target = std::ranges::find(layers, id, &Layer::id);
    if (target == layers.cend()) return std::nullopt;
    const auto index = target - layers.cbegin();
    const Layer original = *target;
    const qreal gap = state_.properties.gap;
    if (horizontal && original.bounds.width() < gap + 8.0) return std::nullopt;
    if (!horizontal && original.bounds.height() < gap + 8.0) return std::nullopt;

    auto before = state_;
    state_.layout = Layout::Free;
    const QImage& img = original.asset.image;
    const int halfImgW = qMax(1, img.width() / 2);
    const int halfImgH = qMax(1, img.height() / 2);

    Layer first = original;
    Layer second = original;
    second.id = nextId_++;

    if (horizontal) {
        const qreal halfW = (original.bounds.width() - gap) * 0.5;
        first.bounds = QRectF(original.bounds.left(), original.bounds.top(), halfW, original.bounds.height());
        second.bounds = QRectF(original.bounds.left() + halfW + gap, original.bounds.top(), halfW, original.bounds.height());
        if (!img.isNull() && img.width() >= 2) {
            first.asset.image = img.copy(0, 0, halfImgW, img.height());
            second.asset.image = img.copy(halfImgW, 0, img.width() - halfImgW, img.height());
        }
    } else {
        const qreal halfH = (original.bounds.height() - gap) * 0.5;
        first.bounds = QRectF(original.bounds.left(), original.bounds.top(), original.bounds.width(), halfH);
        second.bounds = QRectF(original.bounds.left(), original.bounds.top() + halfH + gap, original.bounds.width(), halfH);
        if (!img.isNull() && img.height() >= 2) {
            first.asset.image = img.copy(0, 0, img.width(), halfImgH);
            second.asset.image = img.copy(0, halfImgH, img.width(), img.height() - halfImgH);
        }
    }
    first.asset.name = original.asset.name + QStringLiteral(" (1)");
    second.asset.name = original.asset.name + QStringLiteral(" (2)");

    state_.layers[index] = std::move(first);
    state_.layers.insert(index + 1, std::move(second));
    remember(std::move(before));
    return state_.layers[index + 1].id;
}

void CollageDocument::remove(const QSet<quint64>& ids)
{
    auto before = state_;
    state_.layers.removeIf([&ids](const Layer& layer) { return ids.contains(layer.id); });
    arrange(state_.layout);
    remember(std::move(before));
}

void CollageDocument::setLayout(Layout layout, const QSet<quint64>& selection)
{
    auto before = state_;
    state_.layout = selection.isEmpty() ? layout : Layout::Free;
    arrange(layout, selection);
    remember(std::move(before));
}

void CollageDocument::setProperties(const Properties& properties)
{
    auto before = state_;
    const auto origin = canvasRect().topLeft();
    state_.properties = properties;
    if (properties.size != before.properties.size && state_.layout == Layout::Free) {
        const QPointF offset(!before.properties.size.width() && properties.size.width() ? -origin.x() : 0,
                             !before.properties.size.height() && properties.size.height() ? -origin.y() : 0);
        for (auto& layer : state_.layers) layer.bounds = fitInCanvas(layer.bounds.translated(offset));
    }
    if (properties.size != before.properties.size || properties.margin != before.properties.margin
        || properties.gap != before.properties.gap
        || properties.gridRows != before.properties.gridRows
        || properties.gridCols != before.properties.gridCols) {
        arrange(state_.layout);
    }
    remember(std::move(before));
}

void CollageDocument::setLayerBounds(quint64 id, QRectF bounds)
{
    if (state_.properties.layoutLocked) return;
    auto before = state_;
    auto& entry = *std::ranges::find(state_.layers, id, &Layer::id);
    entry.bounds = fitInCanvas(bounds);
    state_.layout = Layout::Free;
    remember(std::move(before));
}

void CollageDocument::reorder(const QList<quint64>& order)
{
    if (state_.properties.layoutLocked) return;
    auto before = state_;
    QList<Layer> ordered;
    ordered.reserve(order.size());
    for (const auto id : order) ordered.append(layer(id));
    state_.layers = std::move(ordered);
    arrange(state_.layout);
    remember(std::move(before));
}

void CollageDocument::beginMove()
{
    beforeMove_ = state_;
}

void CollageDocument::previewMove(const QSet<quint64>& selection, QPointF delta)
{
    if (state_.properties.layoutLocked) return;
    annotationBase_ = {};
    state_ = *beforeMove_;
    QRectF bounds;
    for (const auto& layer : layers()) {
        if (selection.contains(layer.id)) bounds |= layer.bounds;
    }
    const auto size = state_.properties.size;
    if (size.width()) delta.setX(qBound(-bounds.left(), delta.x(), size.width() - bounds.right()));
    if (size.height()) delta.setY(qBound(-bounds.top(), delta.y(), size.height() - bounds.bottom()));
    if (delta.isNull()) return;
    for (auto& layer : state_.layers) {
        if (selection.contains(layer.id)) layer.bounds.translate(delta);
    }
    state_.layout = Layout::Free;
}

void CollageDocument::finishMove()
{
    remember(std::move(*beforeMove_));
    beforeMove_.reset();
}

qint64 CollageDocument::historyBytes() const
{
    QSet<const uchar*> seen;
    qint64 total = 0;
    const auto accumulate = [&](const QList<State>& states) {
        for (const auto& snapshot : states) {
            for (const auto& layer : snapshot.layers) {
                if (layer.asset.image.isNull()) continue;
                const uchar* bits = layer.asset.image.constBits();
                if (!seen.contains(bits)) {
                    seen.insert(bits);
                    total += layer.asset.image.sizeInBytes();
                }
            }
        }
    };
    accumulate(undo_);
    accumulate(redo_);
    return total;
}

void CollageDocument::setHistoryMemoryBudget(qint64 bytes)
{
    historyMemoryBudget_ = qMax<qint64>(1, bytes);
    trimHistory();
}

void CollageDocument::trimHistory()
{
    while (undo_.size() > kDefaultHistoryLimit) undo_.removeFirst();
    while (undo_.size() > 1 && historyBytes() > historyMemoryBudget_) {
        undo_.removeFirst();
    }
}

void CollageDocument::remember(State before)
{
    if (before == state_) return;
    annotationBase_ = {};
    undo_.append(std::move(before));
    redo_.clear();
    trimHistory();
}

bool CollageDocument::undo()
{
    if (!canUndo()) return false;
    annotationBase_ = {};
    redo_.append(std::exchange(state_, undo_.takeLast()));
    return true;
}

bool CollageDocument::redo()
{
    if (!canRedo()) return false;
    annotationBase_ = {};
    undo_.append(std::exchange(state_, redo_.takeLast()));
    return true;
}

QRectF CollageDocument::fitInCanvas(QRectF bounds) const
{
    const auto size = state_.properties.size;
    const QSizeF limits(size.width() ? size.width() : bounds.width(),
                        size.height() ? size.height() : bounds.height());
    if (bounds.width() > limits.width() || bounds.height() > limits.height()) {
        auto fitted = bounds.size();
        fitted.scale(limits, Qt::KeepAspectRatio);
        bounds.setSize(fitted);
    }
    if (size.width()) bounds.moveLeft(qBound(0.0, bounds.x(), qMax(0.0, size.width() - bounds.width())));
    if (size.height()) bounds.moveTop(qBound(0.0, bounds.y(), qMax(0.0, size.height() - bounds.height())));
    return bounds;
}

void CollageDocument::arrange(Layout layout, const QSet<quint64>& selection)
{
    if (state_.layers.isEmpty() || layout == Layout::Free) return;
    QList<Layer*> arranged;
    QRectF area;
    QSize naturalCell(1, 1);
    for (auto& layer : state_.layers) {
        if (!selection.isEmpty() && !selection.contains(layer.id)) continue;
        arranged.append(&layer);
        area |= layer.bounds;
        naturalCell = naturalCell.expandedTo(layer.asset.image.size());
    }
    const auto count = arranged.size();
    const auto& properties = state_.properties;
    qsizetype columns = 1;
    qsizetype rows = 1;
    if (layout == Layout::Horizontal) {
        columns = count;
        rows = 1;
    } else if (layout == Layout::Vertical) {
        columns = 1;
        rows = count;
    } else {
        if (properties.gridCols > 0) {
            columns = qMin<qsizetype>(count, properties.gridCols);
        } else if (properties.gridRows > 0) {
            columns = qMax<qsizetype>(1, (count + properties.gridRows - 1) / properties.gridRows);
        } else {
            columns = qCeil(qSqrt(qreal(count)));
        }
        rows = (count + columns - 1) / columns;
        if (properties.gridRows > 0) rows = qMax<qsizetype>(rows, properties.gridRows);
    }
    if (selection.isEmpty()) {
        const QSizeF fixed = properties.size;
        const qreal margin = properties.margin;
        const qreal gap = properties.gap;
        const auto naturalAxis = [gap, margin](qreal pitch, qsizetype cells) {
            return cells * pitch + (cells - 1) * gap + 2 * margin;
        };
        qreal scale = 1;
        if (fixed.width() && !fixed.height()) {
            scale = qMax(1.0, fixed.width() - (columns - 1) * gap - 2 * margin) / (columns * naturalCell.width());
        } else if (fixed.height() && !fixed.width()) {
            scale = qMax(1.0, fixed.height() - (rows - 1) * gap - 2 * margin) / (rows * naturalCell.height());
        }
        const qreal width = fixed.width() ? fixed.width() : naturalAxis(naturalCell.width() * scale, columns);
        const qreal height = fixed.height() ? fixed.height() : naturalAxis(naturalCell.height() * scale, rows);
        const qreal inset = qMin(margin, (qMin(width, height) - 1) / 2);
        area = QRectF(inset, inset, width - 2 * inset, height - 2 * inset);
    }
    const auto spacing = [&properties](qreal size, qsizetype cells) {
        return cells > 1 ? qMin(qreal(properties.gap), size / (2 * (cells - 1))) : 0.0;
    };
    const qreal gapX = spacing(area.width(), columns);
    const qreal gapY = spacing(area.height(), rows);
    const qreal cellWidth = (area.width() - gapX * (columns - 1)) / columns;
    const qreal cellHeight = (area.height() - gapY * (rows - 1)) / rows;
    for (qsizetype index = 0; index < count; ++index) {
        auto& layer = *arranged[index];
        const QRectF slot(area.x() + (index % columns) * (cellWidth + gapX),
                          area.y() + (index / columns) * (cellHeight + gapY), cellWidth, cellHeight);
        layer.bounds = centered(layer.asset.image.size(), slot);
    }
}

void CollageDocument::paint(QPainter& painter) const
{
    const auto board = canvasRect();
    painter.save();
    painter.setClipRect(board, Qt::IntersectClip);
    painter.fillRect(board, state_.properties.background);
    for (auto iterator = state_.layers.crbegin(); iterator != state_.layers.crend(); ++iterator) {
        const auto& layer = *iterator;
        const auto source = centered(layer.bounds.size(), QRectF(QPointF{}, layer.asset.image.size()));
        if (state_.properties.radius > 0) {
            painter.save();
            QPainterPath corners;
            const qreal radius = qMin(qreal(state_.properties.radius), qMin(layer.bounds.width(), layer.bounds.height()) / 2.0);
            corners.addRoundedRect(layer.bounds, radius, radius);
            painter.setClipPath(corners, Qt::IntersectClip);
            painter.drawImage(layer.bounds, layer.asset.image, source);
            painter.restore();
        } else {
            painter.drawImage(layer.bounds, layer.asset.image, source);
        }
    }
    painter.restore();
}

void CollageDocument::prepareAnnotationBase()
{
    if (annotationBase_.isNull()) annotationBase_ = render();
}

QImage CollageDocument::render() const
{
    if (!annotationBase_.isNull()) return annotationBase_;
    if (state_.layers.isEmpty()) return {};
    const auto board = canvasRect();
    if (board.isEmpty()) return {};
    QSize targetSize = board.size();
    qreal scale = 1.0;
    const qint64 pixels = qint64(targetSize.width()) * targetSize.height();
    if (pixels > kMaxRenderPixels) {
        scale = std::sqrt(double(kMaxRenderPixels) / double(pixels));
        targetSize = QSize(qMax(1, qRound(targetSize.width() * scale)),
                           qMax(1, qRound(targetSize.height() * scale)));
    }
    QImage image(targetSize, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return {};
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (scale < 1.0) painter.scale(scale, scale);
    painter.translate(-board.topLeft());
    paint(painter);
    return image;
}
