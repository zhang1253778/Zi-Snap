#pragma once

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
class QHBoxLayout;
class QToolButton;
class QFileDialog;
class ThemeManager;
class AnnotationCanvas;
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

private:
    bool selectingNewRegion() const { return pressed_ && adjustmentStart_.isEmpty(); }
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
    void arrangeToolbar(int availableWidth);
    void placeToolbar();
    void placeAnnotationOptions(const QRect& workArea);
    void syncCanvasViewport();
    void useTool(CaptureTool tool);
    QImage selectionImage() const;
    ExportContext exportContext() const;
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
    AnnotationCanvas* canvas_;
    CapturePreferences::ToolbarAlignment toolbarAlignment_;
    QPointer<QFileDialog> saveDialog_;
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
