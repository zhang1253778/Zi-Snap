#include "annotation_document.h"

#include "capture/capture_selection.h"
#include "imaging/coordinate_mapper.h"

#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace {

std::array<int, 3> gaussianBoxRadii(qreal sigma)
{
    const qreal wIdeal = std::sqrt((12.0 * sigma * sigma) / 3.0 + 1.0);
    int wl = int(std::floor(wIdeal));
    if (wl % 2 == 0) --wl;
    wl = qMax(1, wl);
    const int wu = wl + 2;
    const qreal mIdeal = (12.0 * sigma * sigma - 3.0 * wl * wl - 12.0 * wl - 9.0) / (-4.0 * wl - 4.0);
    const int m = qBound(0, qRound(mIdeal), 3);
    return {
        ((0 < m ? wl : wu) - 1) / 2,
        ((1 < m ? wl : wu) - 1) / 2,
        ((2 < m ? wl : wu) - 1) / 2,
    };
}

void boxBlurHorizontalInPlace(QImage& image, int radius, std::vector<uchar>& lineBuf)
{
    const int w = image.width();
    const int h = image.height();
    const int div = 2 * radius + 1;
    const int half = div / 2;
    const size_t rowBytes = size_t(w) * 4;
    if (lineBuf.size() < rowBytes) lineBuf.resize(rowBytes);
    const uchar* s = lineBuf.data();
    for (int y = 0; y < h; ++y) {
        uchar* d = image.scanLine(y);
        std::memcpy(lineBuf.data(), d, rowBytes);
        std::array<int, 4> sum{0, 0, 0, 0};
        for (int c = 0; c < 4; ++c) sum[c] = int(s[c]) * (radius + 1);
        for (int i = 1; i <= radius; ++i) {
            const int sx = qMin(i, w - 1) * 4;
            for (int c = 0; c < 4; ++c) sum[c] += int(s[sx + c]);
        }
        for (int x = 0; x < w; ++x) {
            const int dx = x * 4;
            for (int c = 0; c < 4; ++c) d[dx + c] = uchar((sum[c] + half) / div);
            const int addX = qMin(x + radius + 1, w - 1) * 4;
            const int subX = qMax(x - radius, 0) * 4;
            for (int c = 0; c < 4; ++c) sum[c] += int(s[addX + c]) - int(s[subX + c]);
        }
    }
}

void boxBlurVerticalInPlace(QImage& image, int radius, std::vector<uchar>& colBuf, std::vector<uchar*>& rows)
{
    const int w = image.width();
    const int h = image.height();
    const int div = 2 * radius + 1;
    const int half = div / 2;
    const size_t colBytes = size_t(h) * 4;
    if (colBuf.size() < colBytes) colBuf.resize(colBytes);
    rows.resize(size_t(h));
    for (int y = 0; y < h; ++y) rows[size_t(y)] = image.scanLine(y);
    const uchar* s = colBuf.data();
    for (int x = 0; x < w; ++x) {
        const int off = x * 4;
        for (int y = 0; y < h; ++y) {
            std::memcpy(&colBuf[size_t(y) * 4], rows[size_t(y)] + off, 4);
        }
        std::array<int, 4> sum{0, 0, 0, 0};
        for (int c = 0; c < 4; ++c) sum[c] = int(s[c]) * (radius + 1);
        for (int i = 1; i <= radius; ++i) {
            const int sy = qMin(i, h - 1) * 4;
            for (int c = 0; c < 4; ++c) sum[c] += int(s[sy + c]);
        }
        for (int y = 0; y < h; ++y) {
            uchar* out = rows[size_t(y)] + off;
            for (int c = 0; c < 4; ++c) out[c] = uchar((sum[c] + half) / div);
            const int addY = qMin(y + radius + 1, h - 1) * 4;
            const int subY = qMax(y - radius, 0) * 4;
            for (int c = 0; c < 4; ++c) sum[c] += int(s[addY + c]) - int(s[subY + c]);
        }
    }
}

QImage gaussianBlur(QImage source, qreal sigma, int* appliedDownscale = nullptr)
{
    if (appliedDownscale) *appliedDownscale = 1;
    if (source.isNull() || sigma <= 0.3 || (source.width() < 2 && source.height() < 2)) return source;

    int factor = 1;
    if (sigma > 12.0 && source.width() >= 32 && source.height() >= 32) factor = 4;
    else if (sigma > 4.0 && source.width() >= 16 && source.height() >= 16) factor = 2;
    if (factor > 1) {
        source = source.scaled(qMax(1, source.width() / factor), qMax(1, source.height() / factor),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        sigma /= factor;
    }
    if (appliedDownscale) *appliedDownscale = factor;

    QImage current = source.format() == QImage::Format_ARGB32_Premultiplied
        ? std::move(source)
        : source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    std::vector<uchar> lineBuf;
    std::vector<uchar> colBuf;
    std::vector<uchar*> rows;
    for (const int radius : gaussianBoxRadii(sigma)) {
        if (radius <= 0) continue;
        boxBlurHorizontalInPlace(current, radius, lineBuf);
        boxBlurVerticalInPlace(current, radius, colBuf, rows);
    }
    return current;
}

QImage sampleTransformedArea(const QImage& baseImage, QRectF imageBounds, QRectF area,
                             const QTransform& placement, QImage::Format format)
{
    const QRectF pixels(baseImage.rect());
    const auto toPixels = CoordinateMapper::between(imageBounds, pixels);
    const auto extent = toPixels.mapRect(area).size().toSize().expandedTo(QSize(1, 1));
    QImage sample(extent, format);
    sample.fill(Qt::black);
    QPainter painter(&sample);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto intoSample = CoordinateMapper::between(area, QRectF(sample.rect()));
    painter.setWorldTransform(toPixels.inverted() * placement.inverted() * intoSample);
    painter.drawImage(pixels, baseImage);
    return sample;
}

} // namespace

void AnnotationDocument::setGeometry(QRectF imageBounds, QRectF clip)
{
    imageBounds_ = imageBounds;
    clip_ = clip.intersected(imageBounds);
}

int& AnnotationDocument::size(AnnotationTool tool)
{
    switch (tool) {
    case AnnotationTool::Text: return textSize_;
    case AnnotationTool::Number: return numberSize_;
    case AnnotationTool::Mosaic: return mosaicBrushWidth_;
    case AnnotationTool::Eraser: return eraserWidth_;
    case AnnotationTool::Watermark: return watermarkSize_;
    default: return lineWidth_;
    }
}

void AnnotationDocument::begin(AnnotationTool tool, QPointF position, bool allowLinks)
{
    if (tool == AnnotationTool::Laser) return;
    if (tool == AnnotationTool::Eraser) {
        eraseGesture_.emplace(EraseGesture{position, {}});
        eraseTo(position);
        return;
    }
    draft_ = style_;
    draft_->tool = tool;
    draft_->start = draft_->end = position;
    draft_->size = size(tool);
    draft_->dashed = tool == AnnotationTool::Line ? draft_->lineDashed : tool == AnnotationTool::Rectangle && draft_->dashed;
    const bool plainConnector = tool == AnnotationTool::Arrow
        || (tool == AnnotationTool::Line && draft_->lineForm == LineForm::Plain);
    linkDraft_ = allowLinks && plainConnector;
    if (linkDraft_) {
        if (const auto target = linkTarget(position, true)) draft_->startAnchor = CaptureAnnotation::Anchor{*target};
    }
    if (tool == AnnotationTool::Pen || tool == AnnotationTool::Mosaic) draft_->points.append(position);
    if (tool == AnnotationTool::Number) {
        int number = 0;
        const auto form = draft_->effectiveNumberForm();
        for (const auto& annotation : std::as_const(annotations_)) {
            if (!annotation.erased && annotation.tool == tool && annotation.effectiveNumberForm() == form) {
                number = qMax(number, annotation.number);
            }
        }
        draft_->number = number + 1;
    }
}

void AnnotationDocument::move(QPointF position)
{
    if (eraseGesture_) {
        eraseTo(position);
        return;
    }
    if (!draft_ || editingText()) return;
    draft_->end = {qBound(clip_.left(), position.x(), clip_.right()),
                   qBound(clip_.top(), position.y(), clip_.bottom())};
    if (!draft_->points.isEmpty() && draft_->points.back() != draft_->end) {
        draft_->points.append(draft_->end);
    }
    if (draft_->tool == AnnotationTool::Number) draft_->start = draft_->end;
    if (linkDraft_) {
        const auto startTarget = draft_->startAnchor ? std::optional(draft_->startAnchor->target) : std::nullopt;
        const auto target = linkTarget(draft_->end, !startTarget, startTarget);
        draft_->endAnchor = target ? std::optional(CaptureAnnotation::Anchor{*target}) : std::nullopt;
    }
}

void AnnotationDocument::end(QPointF position, const QImage& baseImage)
{
    if (!eraseGesture_ && (!draft_ || editingText())) return;
    move(position);
    if (eraseGesture_) {
        auto gesture = std::exchange(eraseGesture_, std::nullopt);
        if (!gesture->indices.isEmpty()) {
            record({.type = Step::Erase,
                    .indices = std::move(gesture->indices),
                    .snapshots = std::move(gesture->detached),
                    .erasedImages = std::move(gesture->erasedImages)});
        }
        return;
    }
    auto annotation = std::exchange(draft_, std::nullopt);
    const QRectF bounds = QRectF(annotation->start, annotation->end).normalized();
    constexpr qreal minimumDrag = 3;
    if (annotation->hasBoxHandles() && (bounds.width() < minimumDrag || bounds.height() < minimumDrag)) return;
    if (isConnectorTool(annotation->tool)) {
        if (QLineF(annotation->start, annotation->end).length() < minimumDrag) return;
        *annotation = resolved(std::move(*annotation));
        if (QLineF(annotation->start, annotation->end).length() < minimumDrag) return;
    }
    if (annotation->tool == AnnotationTool::Mosaic && !sampleMosaic(*annotation, baseImage)) return;
    append(std::move(*annotation));
}

bool AnnotationDocument::sampleMosaic(CaptureAnnotation& annotation, const QImage& baseImage) const
{
    const auto area = annotation.mosaicBounds();
    const auto blockSize = annotation.points.isEmpty() ? annotation.size : annotation.mosaicBlockSize;

    if (annotation.blurred) {
        const qreal dprScale = (area.width() > 0 && imageBounds_.width() > 0)
            ? qMax<qreal>(1.0, baseImage.width() / imageBounds_.width()) : 1.0;
        const qreal sigma = qBound<qreal>(1.5, blockSize * 0.45 * dprScale, 48.0);
        if (annotation.placement.isIdentity() && imageBounds_.contains(area)) {
            const auto source = CoordinateMapper::toImagePixels(area, imageBounds_, baseImage.size());
            if (source.isEmpty()) return false;
            const int pad = qCeil(sigma * 2.0);
            const QRect padded = source.adjusted(-pad, -pad, pad, pad).intersected(baseImage.rect());
            int factor = 1;
            QImage blurred = gaussianBlur(baseImage.copy(padded), sigma, &factor);
            if (padded != source && !blurred.isNull()) {
                const QRect rel = source.translated(-padded.topLeft());
                const QRect scaledCrop(
                    qBound(0, qRound(rel.x() / qreal(factor)), qMax(0, blurred.width() - 1)),
                    qBound(0, qRound(rel.y() / qreal(factor)), qMax(0, blurred.height() - 1)),
                    qMax(1, qRound(rel.width() / qreal(factor))),
                    qMax(1, qRound(rel.height() / qreal(factor))));
                blurred = blurred.copy(scaledCrop.intersected(blurred.rect()));
            }
            annotation.mosaic = std::move(blurred);
            return !annotation.mosaic.isNull();
        }
        QImage sample = sampleTransformedArea(baseImage, imageBounds_, area, annotation.placement,
                                              QImage::Format_ARGB32_Premultiplied);
        annotation.mosaic = gaussianBlur(std::move(sample), sigma);
        return !annotation.mosaic.isNull();
    }

    QImage sample;
    if (annotation.placement.isIdentity() && imageBounds_.contains(area)) {
        const auto source = CoordinateMapper::toImagePixels(area, imageBounds_, baseImage.size());
        if (source.isEmpty()) return false;
        sample = baseImage.copy(source);
    } else {
        sample = sampleTransformedArea(baseImage, imageBounds_, area, annotation.placement, QImage::Format_RGB32);
    }
    const QSize blocks(qBound(1, qCeil(area.width() / blockSize), sample.width()),
                       qBound(1, qCeil(area.height() / blockSize), sample.height()));
    annotation.mosaic = sample.scaled(blocks, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return true;
}

void AnnotationDocument::finishText(const QString& text)
{
    if (!editingText()) return;
    auto annotation = std::exchange(draft_, std::nullopt);
    if (text.trimmed().isEmpty()) return;
    annotation->text = text;
    append(std::move(*annotation));
}

std::optional<QColor> AnnotationDocument::textDraftColor() const
{
    if (editingText()) return draft_->color;
    return {};
}

void AnnotationDocument::setTextDraftColor(const QColor& color)
{
    if (editingText()) draft_->color = color;
}

std::optional<int> AnnotationDocument::textDraftSize() const
{
    if (editingText()) return draft_->size;
    return {};
}

void AnnotationDocument::setTextDraftSize(int size)
{
    if (editingText()) draft_->size = size;
}

void AnnotationDocument::setTextDraftBold(bool bold)
{
    if (editingText()) draft_->bold = bold;
}

void AnnotationDocument::setTextDraftItalic(bool italic)
{
    if (editingText()) draft_->italic = italic;
}

void AnnotationDocument::append(CaptureAnnotation annotation)
{
    annotations_.append(std::move(annotation));
    record({Step::Add});
}

bool AnnotationDocument::hasVisibleAnnotations() const
{
    return std::ranges::any_of(annotations_, [](const auto& annotation) {
        return !annotation.erased && annotation.tool != AnnotationTool::Watermark;
    });
}

bool AnnotationDocument::hasRenderableAnnotations() const
{
    return hasVisibleAnnotations() || watermark() != nullptr;
}

const CaptureAnnotation* AnnotationDocument::watermark() const
{
    const auto mark = std::ranges::find_if(annotations_, [](const auto& annotation) {
        return !annotation.erased && annotation.tool == AnnotationTool::Watermark;
    });
    return mark == annotations_.end() ? nullptr : &*mark;
}

bool AnnotationDocument::setWatermark(const QString& text, const QColor& color, int size, int angle, int opacity)
{
    const auto* existing = watermark();
    if (!existing) {
        if (text.trimmed().isEmpty()) return false;
        append({.tool = AnnotationTool::Watermark, .color = color, .size = size, .text = text,
                .watermarkAngle = angle, .watermarkOpacity = opacity});
        return true;
    }
    const qsizetype index = existing - annotations_.constData();
    if (text.trimmed().isEmpty()) {
        remove(index);
        return true;
    }
    if (existing->text == text && existing->color == color && existing->size == size
        && existing->watermarkAngle == angle && existing->watermarkOpacity == opacity) return false;
    auto before = snapshot({index});
    auto& mark = annotations_[index];
    mark.text = text;
    mark.color = color;
    mark.size = size;
    mark.watermarkAngle = angle;
    mark.watermarkOpacity = opacity;
    record({.type = Step::Edit, .snapshots = std::move(before)});
    return true;
}

std::optional<qsizetype> AnnotationDocument::linkTarget(QPointF position, bool edgeOnly, std::optional<qsizetype> except) const
{
    if (!clip_.contains(position)) return {};
    constexpr qreal anchorGrip = 9;
    for (qsizetype index = annotations_.size(); index > 0;) {
        --index;
        const auto& target = annotations_.at(index);
        if (index == except || target.erased || target.tool != AnnotationTool::Rectangle
            || (target.shape != AnnotationShape::Rectangle && target.shape != AnnotationShape::Ellipse)) continue;
        if (QLineF(position, target.edgeToward(position)).length() <= anchorGrip
            || (!edgeOnly && target.areaPath().contains(target.placement.inverted().map(position)))) return index;
    }
    return {};
}

std::optional<QPointF> AnnotationDocument::linkAnchorAt(QPointF position) const
{
    const auto target = linkTarget(position, true);
    return target ? std::optional(annotations_.at(*target).edgeToward(position)) : std::nullopt;
}

std::optional<qsizetype> AnnotationDocument::linkDeleteHandleAt(QPointF position) const
{
    if (!clip_.contains(position)) return {};
    qreal bestDistance = 11;
    std::optional<qsizetype> best;
    for (qsizetype index = annotations_.size(); index > 0;) {
        --index;
        const auto& mark = annotations_.at(index);
        if (mark.erased || (!mark.startAnchor && !mark.endAnchor)) continue;
        const auto line = resolved(mark);
        const auto middle = line.placement.map((line.start + line.end) / 2);
        const qreal distance = QLineF(middle, position).length();
        if (distance >= bestDistance) continue;
        best = index;
        bestDistance = distance;
    }
    return best;
}

CaptureAnnotation AnnotationDocument::resolved(CaptureAnnotation annotation) const
{
    if (!annotation.startAnchor && !annotation.endAnchor) return annotation;
    const auto center = [](const CaptureAnnotation& mark) {
        return QRectF(mark.start, mark.end).center();
    };
    const auto reference = [this, &annotation, &center](const auto& anchor, QPointF point) {
        if (!anchor) return annotation.placement.map(point);
        const auto& mark = annotations_.at(anchor->target);
        return anchor->direction ? mark.edgeToward(mark.placement.map(center(mark) + *anchor->direction))
                                 : mark.placement.map(center(mark));
    };
    const auto placementInverse = annotation.placement.inverted();
    const auto place = [&](const auto& anchor, QPointF toward, QPointF& point) {
        if (!anchor) return;
        const auto& mark = annotations_.at(anchor->target);
        if (anchor->direction) toward = mark.placement.map(center(mark) + *anchor->direction);
        point = placementInverse.map(mark.edgeToward(toward));
    };
    const auto start = reference(annotation.startAnchor, annotation.start);
    const auto end = reference(annotation.endAnchor, annotation.end);
    place(annotation.startAnchor, end, annotation.start);
    place(annotation.endAnchor, start, annotation.end);
    return annotation;
}

CaptureAnnotation AnnotationDocument::resolvedAnnotation(qsizetype index) const
{
    return resolved(annotations_.at(index));
}

std::optional<qsizetype> AnnotationDocument::hitTest(QPointF position) const
{
    return hitTestPoint(position, nullptr);
}

std::optional<qsizetype> AnnotationDocument::hitTestForSelection(QPointF position, const QTransform& documentToView) const
{
    return hitTestPoint(position, &documentToView);
}

std::optional<qsizetype> AnnotationDocument::hitTestPoint(QPointF position, const QTransform* textFrameView) const
{
    if (!clip_.contains(position)) return {};
    QPainterPath probe;
    probe.addEllipse(position, 3, 3);
    for (qsizetype i = annotations_.size(); i > 0; --i) {
        const auto& annotation = annotations_.at(i - 1);
        if (annotation.erased) continue;
        if (textFrameView && annotation.tool == AnnotationTool::Text) {
            if (CaptureSelection::edgesAt(selectionFrame(i - 1, *textFrameView), textFrameView->map(position), 3)) return i - 1;
        } else if (resolved(annotation).hitArea(font_).intersects(probe)) {
            return i - 1;
        }
    }
    return {};
}

QList<qsizetype> AnnotationDocument::hitTest(QRectF area) const
{
    area = area.intersected(clip_);
    QList<qsizetype> hit;
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        if (!annotations_.at(index).erased && area.intersects(bounds(index))) hit.append(index);
    }
    return hit;
}

QRectF AnnotationDocument::bounds(qsizetype index) const
{
    const auto& annotation = annotations_.at(index);
    if (annotation.hasBoxHandles()) {
        return annotation.placement.mapRect(QRectF(annotation.start, annotation.end).normalized());
    }
    return resolved(annotation).hitArea(font_).boundingRect();
}

QRectF AnnotationDocument::bounds(const QList<qsizetype>& indices) const
{
    QRectF united;
    for (const auto index : indices) united = united.united(bounds(index));
    return united;
}

QRectF AnnotationDocument::selectionFrame(qsizetype index, const QTransform& documentToView) const
{
    return documentToView.mapRect(bounds(index)).adjusted(-3, -3, 3, 3);
}

QList<qsizetype> AnnotationDocument::expandGroups(const QList<qsizetype>& indices) const
{
    if (indices.isEmpty()) return {};
    QSet<quint64> groups;
    for (const auto index : indices) {
        if (index < annotations_.size() && !annotations_.at(index).erased && annotations_.at(index).group) {
            groups.insert(annotations_.at(index).group);
        }
    }
    const QSet<qsizetype> explicitSelection(indices.cbegin(), indices.cend());
    QList<qsizetype> result;
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        const auto& annotation = annotations_.at(index);
        if (!annotation.erased && (explicitSelection.contains(index) || groups.contains(annotation.group))) result.append(index);
    }
    return result;
}

bool AnnotationDocument::isGroup(const QList<qsizetype>& indices) const
{
    if (indices.size() < 2) return false;
    const auto group = annotations_.at(indices.first()).group;
    return group && std::ranges::all_of(indices, [this, group](qsizetype index) { return annotations_.at(index).group == group; });
}

bool AnnotationDocument::setGrouped(const QList<qsizetype>& indices, bool grouped)
{
    const auto members = expandGroups(indices);
    if (grouped && (members.size() < 2 || isGroup(members))) return false;
    const auto group = grouped ? nextGroup_++ : 0;
    QList<Snapshot> before;
    for (const auto index : members) {
        auto& annotation = annotations_[index];
        if (annotation.group == group) continue;
        before.append({index, annotation});
        annotation.group = group;
    }
    if (before.isEmpty()) return false;
    record({.type = Step::Edit, .snapshots = std::move(before)});
    return true;
}

QList<AnnotationDocument::Snapshot> AnnotationDocument::snapshot(const QList<qsizetype>& indices) const
{
    QList<Snapshot> copies;
    copies.reserve(indices.size());
    for (const auto index : indices) copies.append({index, annotations_.at(index)});
    return copies;
}

void AnnotationDocument::beginEdit(qsizetype index)
{
    beginEdit(QList<qsizetype>{index});
}

void AnnotationDocument::beginEdit(const QList<qsizetype>& indices)
{
    edit_ = snapshot(indices);
}

void AnnotationDocument::moveEdit(QPointF delta, const QImage& baseImage, Qt::Edges edges, std::optional<bool> arrowEnd)
{
    for (const auto& [index, original] : *edit_) {
        auto updated = original;
        const auto inverse = original.placement.inverted();
        auto localDelta = inverse.map(delta) - inverse.map(QPointF{});
        const auto oldRect = QRectF(original.start, original.end).normalized();
        if (arrowEnd) {
            auto& point = *arrowEnd ? updated.end : updated.start;
            auto& anchor = *arrowEnd ? updated.endAnchor : updated.startAnchor;
            if (!anchor) point += localDelta;
            else if (QLineF(QPointF{}, delta).length() >= 3) {
                const auto& target = annotations_.at(anchor->target);
                const auto pose = resolved(original);
                const auto start = *arrowEnd ? pose.end : pose.start;
                anchor->direction = target.placement.inverted().map(updated.placement.map(start + localDelta))
                    - QRectF(target.start, target.end).center();
            }
            const auto pose = resolved(updated);
            if (QLineF(pose.start, pose.end).length() < 3) continue;
        } else if (edges) {
            const auto resized = CaptureSelection::adjust(oldRect, inverse.mapRect(imageBounds_).united(oldRect), localDelta, edges);
            const auto transform = CoordinateMapper::between(oldRect, resized);
            updated.start = transform.map(original.start);
            updated.end = transform.map(original.end);
        } else {
            if (original.tool == AnnotationTool::Mosaic && original.hasBoxHandles() && original.placement.isIdentity()
                && edit_->size() == 1 && imageBounds_.contains(oldRect)) {
                localDelta = CaptureSelection::adjust(oldRect, imageBounds_, localDelta).topLeft() - oldRect.topLeft();
            }
            if (!updated.startAnchor) updated.start += localDelta;
            if (!updated.endAnchor) updated.end += localDelta;
            updated.points.translate(localDelta);
        }
        if (updated.tool == AnnotationTool::Mosaic && !sampleMosaic(updated, baseImage)) continue;
        annotations_[index] = std::move(updated);
    }
}

void AnnotationDocument::transformEdit(const QTransform& transform, const QImage& baseImage)
{
    for (const auto& [index, original] : *edit_) {
        auto updated = original;
        updated.placement *= transform;
        if (!transform.isIdentity() && updated.tool == AnnotationTool::Mosaic && !sampleMosaic(updated, baseImage)) continue;
        annotations_[index] = std::move(updated);
    }
}

void AnnotationDocument::finishEdit(bool commit)
{
    auto edit = std::exchange(edit_, std::nullopt);
    if (!commit) {
        for (auto& [index, original] : *edit) annotations_[index] = std::move(original);
        return;
    }
    edit->removeIf([this](const Snapshot& entry) {
        const auto& current = annotations_.at(entry.index);
        const auto& original = entry.annotation;
        return current.start == original.start && current.end == original.end && current.placement == original.placement
            && current.startAnchor == original.startAnchor && current.endAnchor == original.endAnchor;
    });
    if (!edit->isEmpty()) record({.type = Step::Edit, .snapshots = std::move(*edit)});
}

bool AnnotationDocument::setAnnotationSize(qsizetype index, int size)
{
    return updateAnnotationField(index, &CaptureAnnotation::size, size);
}

bool AnnotationDocument::setAnnotationColor(qsizetype index, const QColor& color)
{
    return updateAnnotationField(index, &CaptureAnnotation::color, color);
}

bool AnnotationDocument::setAnnotationBold(qsizetype index, bool bold)
{
    return updateAnnotationField(index, &CaptureAnnotation::bold, bold);
}

bool AnnotationDocument::setAnnotationItalic(qsizetype index, bool italic)
{
    return updateAnnotationField(index, &CaptureAnnotation::italic, italic);
}

bool AnnotationDocument::setAnnotationBlurred(qsizetype index, bool blurred, const QImage& baseImage)
{
    const auto& current = annotations_.at(index);
    if (current.tool != AnnotationTool::Mosaic || current.blurred == blurred) return false;
    auto updated = current;
    updated.blurred = blurred;
    if (!sampleMosaic(updated, baseImage)) return false;
    auto before = snapshot({index});
    annotations_[index] = std::move(updated);
    record({.type = Step::Edit, .snapshots = std::move(before)});
    return true;
}

const TextStrokeStyle& AnnotationDocument::textStroke(std::optional<qsizetype> index) const
{
    if (index) return annotations_.at(*index).textStroke;
    return editingText() ? draft_->textStroke : style_.textStroke;
}

bool AnnotationDocument::setTextStroke(std::optional<qsizetype> index, const TextStrokeStyle& stroke)
{
    if (textStroke(index) == stroke) return false;
    if (index) {
        auto before = snapshot({*index});
        annotations_[*index].textStroke = stroke;
        record({.type = Step::Edit, .snapshots = std::move(before)});
    } else if (editingText()) {
        draft_->textStroke = stroke;
    } else {
        style_.textStroke = stroke;
    }
    return true;
}

void AnnotationDocument::replaceText(qsizetype index, const QString& text)
{
    if (text.trimmed().isEmpty() || annotations_.at(index).text == text) return;
    auto before = snapshot({index});
    annotations_[index].text = text;
    record({.type = Step::Edit, .snapshots = std::move(before)});
}

void AnnotationDocument::remove(qsizetype index)
{
    remove(QList<qsizetype>{index});
}

void AnnotationDocument::remove(const QList<qsizetype>& indices)
{
    QList<Snapshot> detached;
    QList<ErasedImage> erasedImages;
    erase(indices, detached, erasedImages);
    record({.type = Step::Erase,
            .indices = indices,
            .snapshots = std::move(detached),
            .erasedImages = std::move(erasedImages)});
}

void AnnotationDocument::erase(const QList<qsizetype>& indices, QList<Snapshot>& detached, QList<ErasedImage>& erasedImages)
{
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        auto& line = annotations_[index];
        if (line.erased || indices.contains(index)) continue;
        const bool detachStart = line.startAnchor && indices.contains(line.startAnchor->target);
        const bool detachEnd = line.endAnchor && indices.contains(line.endAnchor->target);
        if (!detachStart && !detachEnd) continue;
        if (std::ranges::find(detached, index, &Snapshot::index) == detached.end()) detached.append({index, line});
        const auto pose = resolved(line);
        if (detachStart) {
            line.start = pose.start;
            line.startAnchor.reset();
        }
        if (detachEnd) {
            line.end = pose.end;
            line.endAnchor.reset();
        }
    }
    for (const auto index : indices) {
        auto& target = annotations_[index];
        if (target.erased) continue;
        target.erased = true;
        if (!target.mosaic.isNull()) {
            erasedImages.append({index, std::exchange(target.mosaic, {})});
        }
    }
}

void AnnotationDocument::eraseTo(QPointF position)
{
    const QPointF previous = std::exchange(eraseGesture_->position, position);
    QPainterPath sweep;
    if (previous == position) {
        sweep.addEllipse(position, eraserWidth_ / 2.0, eraserWidth_ / 2.0);
    } else {
        QPainterPath line(previous);
        line.lineTo(position);
        QPainterPathStroker eraser;
        eraser.setWidth(eraserWidth_);
        eraser.setCapStyle(Qt::RoundCap);
        sweep = eraser.createStroke(line);
    }
    QPainterPath clip;
    clip.addRect(clip_);
    sweep = sweep.intersected(clip);
    QList<qsizetype> hits;
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        const auto& annotation = annotations_.at(index);
        if (!annotation.erased && resolved(annotation).hitArea(font_).intersects(sweep)) hits.append(index);
    }
    if (hits.isEmpty()) return;
    erase(hits, eraseGesture_->detached, eraseGesture_->erasedImages);
    eraseGesture_->indices.append(hits);
}

qint64 AnnotationDocument::imageHistoryBytes() const
{
    QSet<const uchar*> seen;
    for (const auto& annotation : annotations_) {
        if (!annotation.erased && !annotation.mosaic.isNull()) seen.insert(annotation.mosaic.constBits());
    }
    qint64 total = 0;
    const auto account = [&](const QImage& image) {
        if (image.isNull()) return;
        const uchar* bits = image.constBits();
        if (!bits || seen.contains(bits)) return;
        seen.insert(bits);
        total += image.sizeInBytes();
    };
    const auto accountSteps = [&](const QList<Step>& steps) {
        for (const auto& step : steps) {
            account(step.addition.mosaic);
            for (const auto& entry : step.snapshots) account(entry.annotation.mosaic);
            for (const auto& erased : step.erasedImages) account(erased.image);
        }
    };
    accountSteps(undo_);
    accountSteps(redo_);
    return total;
}

void AnnotationDocument::setImageHistoryMemoryBudget(qint64 bytes)
{
    imageHistoryBudgetBytes_ = qMax<qint64>(0, bytes);
    trimImageHistory();
}

void AnnotationDocument::trimImageHistory(bool preserveLatestRedo)
{
    while (imageHistoryBytes() > imageHistoryBudgetBytes_) {
        if (preserveLatestRedo) {
            if (redo_.size() > 1) {
                redo_.removeFirst();
            } else if (undo_.size() > 1) {
                undo_.removeFirst();
            } else if (!undo_.isEmpty() && !redo_.isEmpty()) {
                undo_.removeFirst();
            } else {
                break;
            }
        } else {
            if (!redo_.isEmpty()) {
                redo_.removeFirst();
            } else if (undo_.size() > 1) {
                undo_.removeFirst();
            } else {
                break;
            }
        }
    }
}

void AnnotationDocument::record(Step step)
{
    undo_.append(std::move(step));
    redo_.clear();
    trimImageHistory(false);
}

bool AnnotationDocument::replay(bool forward)
{
    auto& source = forward ? redo_ : undo_;
    auto& destination = forward ? undo_ : redo_;
    if (draft_ || dragging() || source.isEmpty()) return false;
    auto step = source.takeLast();
    switch (step.type) {
    case Step::Add:
        if (forward) annotations_.append(std::move(step.addition));
        else step.addition = annotations_.takeLast();
        break;
    case Step::Erase:
        for (auto& [index, original] : step.snapshots) std::swap(annotations_[index], original);
        for (auto& [index, image] : step.erasedImages) std::swap(annotations_[index].mosaic, image);
        for (const auto index : step.indices) annotations_[index].erased = forward;
        break;
    case Step::Edit:
        for (auto& [index, original] : step.snapshots) std::swap(annotations_[index], original);
        break;
    }
    destination.append(std::move(step));
    trimImageHistory(!forward);
    return true;
}

bool AnnotationDocument::undo() { return replay(false); }
bool AnnotationDocument::redo() { return replay(true); }

void AnnotationDocument::clear()
{
    draft_.reset();
    linkDraft_ = false;
    eraseGesture_.reset();
    edit_.reset();
    undo_.clear();
    redo_.clear();
    annotations_.clear();
    nextGroup_ = 1;
}

void AnnotationDocument::paint(QPainter& painter, const QImage& baseImage, bool includeDraft) const
{
    if (clip_.isEmpty()) return;
    painter.save();
    painter.setClipRect(clip_, Qt::IntersectClip);
    painter.setFont(font_);
    for (const auto& annotation : annotations_) {
        if (annotation.erased) continue;
        if (annotation.tool == AnnotationTool::Watermark) annotation.paintWatermark(painter, clip_);
        else resolved(annotation).paint(painter);
    }
    if (includeDraft && draft_ && !editingText()) {
        auto preview = resolved(*draft_);
        if (preview.tool == AnnotationTool::Mosaic) sampleMosaic(preview, baseImage);
        preview.paint(painter);
    }
    painter.restore();
}

QImage AnnotationDocument::render(const QImage& baseImage) const
{
    if (!hasRenderableAnnotations()) return baseImage;
    return render(baseImage, imageBounds_);
}

QImage AnnotationDocument::render(const QImage& baseImage, QRectF region) const
{
    const auto crop = CoordinateMapper::toImagePixels(region, imageBounds_, baseImage.size());
    if (crop.isEmpty()) return {};
    auto image = crop == baseImage.rect() ? baseImage : baseImage.copy(crop);
    if (!hasRenderableAnnotations()) return image;
    if (image.format() == QImage::Format_Grayscale16) {
        image.convertTo(QImage::Format_RGBA64_Premultiplied);
    } else if (image.depth() <= 8 || image.pixelFormat().colorModel() == QPixelFormat::CMYK) {
        image.convertTo(QImage::Format_ARGB32_Premultiplied);
    }
    const qreal dpr = baseImage.devicePixelRatio();
    image.setDevicePixelRatio(1);
    {
        QPainter painter(&image);
        painter.setWorldTransform(CoordinateMapper::between(imageBounds_, QRectF(baseImage.rect()).translated(-crop.topLeft())));
        paint(painter, baseImage, false);
    }
    image.setDevicePixelRatio(dpr);
    return image;
}
