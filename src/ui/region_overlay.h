#pragma once

#include "annotation/capture_annotation.h"
#include "config/capture_preferences.h"
#include "platform/screen_capture.h"

#include <QFutureWatcher>
#include <QImage>
#include <QList>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <optional>
#include <utility>

class QScreen;
class QFrame;
class QBoxLayout;
class QHBoxLayout;
class QToolButton;
class QAction;
class QLabel;
class QLineEdit;
class QSpinBox;
class QFileDialog;
class ThemeManager;
struct ExportContext;

enum class CaptureTool { Pin, Long, Record, Ocr, Translate, Editor };

class RegionOverlay final : public QWidget
{
public:
    RegionOverlay(ThemeManager& themes, QScreen& screen, QImage image, QList<QRectF> windows,
                  const CapturePreferences& preferences, std::function<void()> finished,
                  ElementLookup findElement = {}, bool demo = false);
    void selectRegion(QRectF region);
    using ToolHandler = std::function<void(CaptureTool, QImage, QRectF)>;
    void enableTools(ToolHandler handler);
    void selectForTool(CaptureTool tool) { nextTool_ = tool; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QRectF dragSelection() const;
    QRectF windowAt(QPointF position) const;
    qsizetype windowIndexAt(QPointF position) const;
    QString selectionHint() const;
    void updateHover(QPointF position);
    void probeHoverElement();
    void applyHoverElement();
    QRect pixelBounds(QRectF selection) const;
    Qt::Edges edgesAt(QPointF position) const;
    void adjustSelection(QPointF position);
    void confirmSelection();
    QToolButton* makeToolbarButton(const QString& name);
    void buildAnnotationControls();
    void showAnnotationStyles();
    void arrangeToolbar(int availableWidth);
    void placeToolbar();
    void placeAnnotationOptions(const QRect& workArea);
    void useTool(CaptureTool tool);
    void paintAnnotations(QPainter& painter, bool includeDraft) const;
    QImage selectionImage() const;
    ExportContext exportContext() const;
    int& currentAnnotationSize();
    void startAnnotation(QPointF position);
    void updateAnnotation(QPointF position);
    void finishAnnotation();
    void finishText(bool commit = true);
    void appendAnnotation(CaptureAnnotation annotation);
    void eraseAnnotationsTo(QPointF position);
    void undoAnnotation();
    void annotationsChanged();
    void copySelection();
    void saveSelection();
    void writeSelection(const QString& path);

    ThemeManager& themes_;
    QImage screenImage_;
    QList<QRectF> windows_;
    ElementLookup findElement_;
    std::function<void()> finished_;
    ToolHandler toolHandler_;
    std::optional<CaptureTool> nextTool_;
    QTimer hoverTimer_;
    QFutureWatcher<QRectF> hoverProbe_;
    QPointF hoverPosition_;
    QPointF probePosition_;
    qsizetype hoverWindow_ = -1;
    qsizetype probeWindow_ = -1;
    QFrame* toolbar_;
    QHBoxLayout* toolbarLayout_;
    QFrame* toolbarDivider_;
    QFrame* annotationOptions_;
    QBoxLayout* annotationOptionsLayout_;
    QWidget* annotationColors_;
    QWidget* annotationSizeControls_;
    CapturePreferences::ToolbarAlignment toolbarAlignment_;
    QAction* undoAction_;
    QLabel* sizeLabel_;
    QSpinBox* annotationSize_;
    QToolButton* annotationStyleButton_;
    QLineEdit* textEditor_;
    QPointer<QFileDialog> saveDialog_;
    std::optional<AnnotationTool> annotationTool_;
    CaptureAnnotation annotationStyle_{};
    QList<CaptureAnnotation> annotations_;
    // Empty entries are additions. Nonempty entries record the indices erased by one gesture.
    QList<QList<qsizetype>> annotationUndo_;
    std::optional<CaptureAnnotation> draft_;
    struct EraseGesture {
        QPointF position;
        QList<qsizetype> indices;
    };
    std::optional<EraseGesture> eraseGesture_;
    QColor annotationColor_ = QColor(255, 61, 65);
    int lineWidth_ = 4;
    int eraserWidth_ = 10;
    int textSize_ = 24;
    int numberSize_ = 32;
    int mosaicSize_ = 16;
    CapturePreferences preferences_;
    bool demo_;
    QPointF start_;
    QPointF end_;
    QRectF hovered_;
    QRectF confirmed_;
    QRectF adjustmentStart_;
    Qt::Edges activeEdges_;
    bool pressed_ = false;
    bool dragging_ = false;
};
