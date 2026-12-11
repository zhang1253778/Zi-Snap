#pragma once

#include "annotation/annotation_document.h"

class ImageEditDocument
{
public:
    explicit ImageEditDocument(QImage image = {});

    const QImage& image() const { return image_; }
    AnnotationDocument& annotations() { return annotations_; }
    QImage renderedImage() const { return annotations_.render(image_); }
    bool canUndo() const { return annotations_.canUndo() || !history_.isEmpty(); }

    void setImage(QImage image);
    bool crop(QRect selection, QRect previewBounds);
    bool rotateClockwise();
    bool rotateCounterClockwise();
    bool flipHorizontally();
    bool flipVertically();
    bool undo();

private:
    template <typename Operation> bool transform(Operation operation);
    void remember(const QImage& image);
    void setBaseImage(QImage image);

    QImage image_;
    AnnotationDocument annotations_;
    QList<QImage> history_;
};
