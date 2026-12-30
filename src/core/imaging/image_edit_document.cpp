#include "image_edit_document.h"

#include "coordinate_mapper.h"

#include <utility>

ImageEditDocument::ImageEditDocument(QImage image)
{
    setBaseImage(std::move(image));
}

void ImageEditDocument::setBaseImage(QImage image)
{
    image_ = std::move(image);
    const QRectF bounds(QPointF(), image_.deviceIndependentSize());
    annotations_.setGeometry(bounds, bounds);
}

void ImageEditDocument::setHistoryMemoryBudget(qint64 bytes)
{
    historyBudgetBytes_ = qMax<qint64>(0, bytes);
    trimHistory();
}

void ImageEditDocument::setImage(QImage image)
{
    history_.clear();
    historyBytes_ = 0;
    annotations_.clear();
    setBaseImage(std::move(image));
}

void ImageEditDocument::remember(const QImage& image)
{
    history_.append(image);
    historyBytes_ += image.sizeInBytes();
    trimHistory();
}

void ImageEditDocument::trimHistory()
{
    while (history_.size() > kDefaultHistoryLimit
           || (history_.size() > 1 && historyBytes_ > historyBudgetBytes_)) {
        historyBytes_ -= history_.first().sizeInBytes();
        history_.removeFirst();
    }
}

template <typename Operation>
bool ImageEditDocument::transform(Operation operation)
{
    if (image_.isNull() || annotations_.editingText() || annotations_.dragging()) return false;
    const bool bake = annotations_.hasRenderableAnnotations();
    const QImage baked = bake ? renderedImage() : image_;
    auto transformed = operation(baked);
    if (transformed.isNull()) return false;
    transformed.setDevicePixelRatio(baked.devicePixelRatio());
    if (bake) remember(image_);
    remember(baked);
    annotations_.clear();
    setBaseImage(std::move(transformed));
    return true;
}

bool ImageEditDocument::crop(QRect selection, QRect previewBounds)
{
    return transform([=](const QImage& image) { return CoordinateMapper::cropImage(image, selection, previewBounds); });
}

bool ImageEditDocument::rotateClockwise()
{
    return transform([](const QImage& image) { return image.transformed(QTransform().rotate(90)); });
}

bool ImageEditDocument::rotateCounterClockwise()
{
    return transform([](const QImage& image) { return image.transformed(QTransform().rotate(-90)); });
}

bool ImageEditDocument::flipHorizontally()
{
    return transform([](const QImage& image) { return image.transformed(QTransform().scale(-1, 1)); });
}

bool ImageEditDocument::flipVertically()
{
    return transform([](const QImage& image) { return image.transformed(QTransform().scale(1, -1)); });
}

bool ImageEditDocument::undo()
{
    if (annotations_.editingText() || annotations_.dragging()) return false;
    if (annotations_.undo()) return true;
    if (history_.isEmpty()) return false;
    auto restored = history_.takeLast();
    historyBytes_ -= restored.sizeInBytes();
    setBaseImage(std::move(restored));
    return true;
}
