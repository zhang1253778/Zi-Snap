#pragma once

#include "annotation/annotation_document.h"

class ImageEditDocument
{
public:
    static constexpr int kDefaultHistoryLimit = 12;
    static constexpr qint64 kDefaultHistoryMemoryBudget = 384LL * 1024 * 1024;

    explicit ImageEditDocument(QImage image = {});

    const QImage& image() const { return image_; }
    AnnotationDocument& annotations() { return annotations_; }
    QImage renderedImage() const { return annotations_.render(image_); }
    bool canUndo() const { return annotations_.canUndo() || !history_.isEmpty(); }
    qsizetype historyCount() const { return history_.size(); }
    qint64 historyBytes() const { return historyBytes_; }
    qint64 historyMemoryBudget() const { return historyBudgetBytes_; }
    void setHistoryMemoryBudget(qint64 bytes);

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
    void trimHistory();
    void setBaseImage(QImage image);

    QImage image_;
    AnnotationDocument annotations_;
    QList<QImage> history_;
    qint64 historyBytes_ = 0;
    qint64 historyBudgetBytes_ = kDefaultHistoryMemoryBudget;
};
