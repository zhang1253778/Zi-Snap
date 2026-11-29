#pragma once

#include "capture_annotation.h"

#include <QFont>
#include <QList>

#include <optional>

class AnnotationDocument
{
public:
    void setGeometry(QRectF imageBounds, QRectF clip);
    void setFont(const QFont& font) { font_ = font; }

    CaptureAnnotation& style() { return style_; }
    int& size(AnnotationTool tool);
    const QList<CaptureAnnotation>& annotations() const { return annotations_; }
    bool editingText() const { return draft_ && draft_->tool == AnnotationTool::Text; }
    bool dragging() const { return eraseGesture_ || (draft_ && !editingText()); }
    bool canUndo() const { return !undo_.isEmpty(); }

    void begin(AnnotationTool tool, QPointF position);
    void move(QPointF position);
    void end(QPointF position, const QImage& baseImage);
    void finishText(const QString& text);
    bool undo();
    void clear();

    void paint(QPainter& painter, bool includeDraft = true) const;
    QImage render(const QImage& baseImage) const;
    QImage render(const QImage& baseImage, QRectF region) const;

private:
    void append(CaptureAnnotation annotation);
    void eraseTo(QPointF position);

    QRectF imageBounds_;
    QRectF clip_;
    QFont font_;
    CaptureAnnotation style_{.color = QColor(255, 61, 65)};
    int lineWidth_ = 4;
    int eraserWidth_ = 10;
    int textSize_ = 24;
    int numberSize_ = 32;
    int mosaicSize_ = 16;
    QList<CaptureAnnotation> annotations_;
    // Empty entries are additions. Other entries restore the marks erased in one gesture.
    QList<QList<qsizetype>> undo_;
    std::optional<CaptureAnnotation> draft_;
    struct EraseGesture {
        QPointF position;
        QList<qsizetype> indices;
    };
    std::optional<EraseGesture> eraseGesture_;
};
