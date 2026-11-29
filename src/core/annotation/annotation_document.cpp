#include "annotation_document.h"

#include "imaging/coordinate_mapper.h"

#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <utility>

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
    case AnnotationTool::Mosaic: return mosaicSize_;
    case AnnotationTool::Eraser: return eraserWidth_;
    default: return lineWidth_;
    }
}

void AnnotationDocument::begin(AnnotationTool tool, QPointF position)
{
    if (tool == AnnotationTool::Eraser) {
        eraseGesture_.emplace(EraseGesture{position, {}});
        eraseTo(position);
        return;
    }
    draft_ = style_;
    draft_->tool = tool;
    draft_->start = draft_->end = position;
    draft_->size = size(tool);
    draft_->dashed = tool == AnnotationTool::Rectangle && draft_->dashed;
    if (tool == AnnotationTool::Pen) draft_->points.append(position);
    if (tool == AnnotationTool::Number) {
        int number = 0;
        for (const auto& annotation : std::as_const(annotations_)) {
            if (!annotation.erased && annotation.tool == tool && annotation.letters == draft_->letters) {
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
    if (!dragging()) return;
    draft_->end = {qBound(clip_.left(), position.x(), clip_.right()),
                   qBound(clip_.top(), position.y(), clip_.bottom())};
    if (draft_->tool == AnnotationTool::Pen && draft_->points.back() != draft_->end) {
        draft_->points.append(draft_->end);
    }
    if (draft_->tool == AnnotationTool::Number) draft_->start = draft_->end;
}

void AnnotationDocument::end(QPointF position, const QImage& baseImage)
{
    if (!dragging()) return;
    move(position);
    if (eraseGesture_) {
        auto gesture = std::exchange(eraseGesture_, std::nullopt);
        if (!gesture->indices.isEmpty()) undo_.append(std::move(gesture->indices));
        return;
    }
    auto annotation = std::exchange(draft_, std::nullopt);
    const QRectF bounds = QRectF(annotation->start, annotation->end).normalized();
    constexpr qreal minimumDrag = 3;
    if ((annotation->tool == AnnotationTool::Rectangle || annotation->tool == AnnotationTool::Mosaic)
        && (bounds.width() < minimumDrag || bounds.height() < minimumDrag)) return;
    if (annotation->tool == AnnotationTool::Arrow && QLineF(annotation->start, annotation->end).length() < minimumDrag) return;
    if (annotation->tool == AnnotationTool::Mosaic) {
        const QRect source = CoordinateMapper::toImagePixels(bounds, imageBounds_, baseImage.size());
        if (source.isEmpty()) return;
        const QSize blocks(qBound(1, qCeil(bounds.width() / annotation->size), source.width()),
                           qBound(1, qCeil(bounds.height() / annotation->size), source.height()));
        annotation->mosaic = baseImage.copy(source).scaled(blocks, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    append(std::move(*annotation));
}

void AnnotationDocument::finishText(const QString& text)
{
    if (!editingText()) return;
    auto annotation = std::exchange(draft_, std::nullopt);
    if (text.trimmed().isEmpty()) return;
    annotation->text = text;
    append(std::move(*annotation));
}

void AnnotationDocument::append(CaptureAnnotation annotation)
{
    annotations_.append(std::move(annotation));
    undo_.emplaceBack();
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
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        auto& annotation = annotations_[index];
        if (!annotation.erased && annotation.hitArea(font_).intersects(sweep)) {
            annotation.erased = true;
            eraseGesture_->indices.append(index);
        }
    }
}

bool AnnotationDocument::undo()
{
    if (draft_ || eraseGesture_ || undo_.isEmpty()) return false;
    const auto erased = undo_.takeLast();
    if (erased.isEmpty()) annotations_.removeLast();
    else {
        for (qsizetype index : erased) annotations_[index].erased = false;
    }
    return true;
}

void AnnotationDocument::clear()
{
    draft_.reset();
    eraseGesture_.reset();
    undo_.clear();
    annotations_.clear();
}

void AnnotationDocument::paint(QPainter& painter, bool includeDraft) const
{
    if (clip_.isEmpty()) return;
    painter.save();
    painter.setClipRect(clip_, Qt::IntersectClip);
    painter.setFont(font_);
    for (const auto& annotation : annotations_) {
        if (!annotation.erased) annotation.paint(painter);
    }
    if (includeDraft && draft_ && !editingText()) draft_->paint(painter);
    painter.restore();
}

QImage AnnotationDocument::render(const QImage& baseImage) const
{
    if (annotations_.isEmpty()) return baseImage;
    return render(baseImage, imageBounds_);
}

QImage AnnotationDocument::render(const QImage& baseImage, QRectF region) const
{
    const auto crop = CoordinateMapper::toImagePixels(region, imageBounds_, baseImage.size());
    if (crop.isEmpty()) return {};
    auto image = crop == baseImage.rect() ? baseImage : baseImage.copy(crop);
    if (annotations_.isEmpty()) return image;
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
        paint(painter, false);
    }
    image.setDevicePixelRatio(dpr);
    return image;
}
