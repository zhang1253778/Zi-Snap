#pragma once

#include "capture_annotation.h"

#include <QFont>
#include <QList>

#include <optional>

class AnnotationDocument
{
public:
    static constexpr qint64 kDefaultImageHistoryMemoryBudget = 48LL * 1024 * 1024;

    void setGeometry(QRectF imageBounds, QRectF clip);
    void setFont(const QFont& font) { font_ = font; }

    CaptureAnnotation& style() { return style_; }
    int& size(AnnotationTool tool);
    const QList<CaptureAnnotation>& annotations() const { return annotations_; }
    bool editingText() const { return draft_ && draft_->tool == AnnotationTool::Text; }
    bool dragging() const { return edit_ || eraseGesture_ || (draft_ && !editingText()); }
    bool canUndo() const { return !undo_.isEmpty(); }
    bool canRedo() const { return !redo_.isEmpty(); }
    qsizetype undoCount() const { return undo_.size(); }
    qint64 imageHistoryBytes() const;
    void setImageHistoryMemoryBudget(qint64 bytes);
    bool hasVisibleAnnotations() const;
    bool hasRenderableAnnotations() const;
    CaptureAnnotation resolvedAnnotation(qsizetype index) const;
    std::optional<QPointF> linkAnchorAt(QPointF position) const;
    std::optional<qsizetype> linkDeleteHandleAt(QPointF position) const;
    std::optional<qsizetype> hitTest(QPointF position) const;
    std::optional<qsizetype> hitTestForSelection(QPointF position, const QTransform& documentToView) const;
    QList<qsizetype> hitTest(QRectF area) const;
    QRectF bounds(qsizetype index) const;
    QRectF bounds(const QList<qsizetype>& indices) const;
    QRectF selectionFrame(qsizetype index, const QTransform& documentToView) const;
    QList<qsizetype> expandGroups(const QList<qsizetype>& indices) const;
    bool isGroup(const QList<qsizetype>& indices) const;
    bool setGrouped(const QList<qsizetype>& indices, bool grouped);

    const CaptureAnnotation* watermark() const;
    bool setWatermark(const QString& text, const QColor& color, int size, int angle,
                      int opacity = CaptureAnnotation::kDefaultWatermarkOpacity);
    void begin(AnnotationTool tool, QPointF position, bool allowLinks = true);
    void move(QPointF position);
    void end(QPointF position, const QImage& baseImage);
    void finishText(const QString& text);
    std::optional<QColor> textDraftColor() const;
    void setTextDraftColor(const QColor& color);
    std::optional<int> textDraftSize() const;
    void setTextDraftSize(int size);
    void setTextDraftBold(bool bold);
    void setTextDraftItalic(bool italic);
    void beginEdit(qsizetype index);
    void beginEdit(const QList<qsizetype>& indices);
    void moveEdit(QPointF delta, const QImage& baseImage, Qt::Edges edges = {}, std::optional<bool> arrowEnd = {});
    void transformEdit(const QTransform& transform, const QImage& baseImage);
    void finishEdit(bool commit = true);
    bool setAnnotationSize(qsizetype index, int size);
    bool setAnnotationColor(qsizetype index, const QColor& color);
    bool setAnnotationBold(qsizetype index, bool bold);
    bool setAnnotationItalic(qsizetype index, bool italic);
    bool setAnnotationBlurred(qsizetype index, bool blurred, const QImage& baseImage);
    const TextStrokeStyle& textStroke(std::optional<qsizetype> index) const;
    bool setTextStroke(std::optional<qsizetype> index, const TextStrokeStyle& stroke);
    void replaceText(qsizetype index, const QString& text);
    void remove(qsizetype index);
    void remove(const QList<qsizetype>& indices);
    bool undo();
    bool redo();
    void clear();

    void paint(QPainter& painter, const QImage& baseImage, bool includeDraft = true) const;
    QImage render(const QImage& baseImage) const;
    QImage render(const QImage& baseImage, QRectF region) const;

private:
    struct Snapshot { qsizetype index; CaptureAnnotation annotation; };
    struct ErasedImage { qsizetype index; QImage image; };
    struct Step {
        enum Type { Add, Erase, Edit } type;
        QList<qsizetype> indices;
        QList<Snapshot> snapshots;
        CaptureAnnotation addition;
        QList<ErasedImage> erasedImages;
    };
    QList<Snapshot> snapshot(const QList<qsizetype>& indices) const;
    std::optional<qsizetype> hitTestPoint(QPointF position, const QTransform* textFrameView) const;
    std::optional<qsizetype> linkTarget(QPointF position, bool edgeOnly, std::optional<qsizetype> except = {}) const;
    CaptureAnnotation resolved(CaptureAnnotation annotation) const;
    void erase(const QList<qsizetype>& indices, QList<Snapshot>& detached, QList<ErasedImage>& erasedImages);
    void append(CaptureAnnotation annotation);
    bool sampleMosaic(CaptureAnnotation& annotation, const QImage& baseImage) const;
    void eraseTo(QPointF position);
    void record(Step step);
    void trimImageHistory(bool preserveLatestRedo = false);
    bool replay(bool forward);
    template <typename T>
    bool updateAnnotationField(qsizetype index, T CaptureAnnotation::* member, const T& value)
    {
        if (annotations_.at(index).*member == value) return false;
        auto before = snapshot({index});
        annotations_[index].*member = value;
        record({.type = Step::Edit, .snapshots = std::move(before)});
        return true;
    }

    QRectF imageBounds_;
    QRectF clip_;
    QFont font_;
    CaptureAnnotation style_{.color = defaultAnnotationColor};
    int lineWidth_ = 4;
    int eraserWidth_ = 10;
    int textSize_ = 24;
    int numberSize_ = 32;
    int mosaicBrushWidth_ = mosaicBrushWidths[1];
    int watermarkSize_ = 25;
    QList<CaptureAnnotation> annotations_;
    QList<Step> undo_;
    QList<Step> redo_;
    qint64 imageHistoryBudgetBytes_ = kDefaultImageHistoryMemoryBudget;
    std::optional<QList<Snapshot>> edit_;
    quint64 nextGroup_ = 1;
    std::optional<CaptureAnnotation> draft_;
    bool linkDraft_ = false;
    struct EraseGesture {
        QPointF position;
        QList<qsizetype> indices;
        QList<Snapshot> detached;
        QList<ErasedImage> erasedImages;
    };
    std::optional<EraseGesture> eraseGesture_;
};
