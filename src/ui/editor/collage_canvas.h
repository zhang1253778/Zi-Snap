#pragma once

#include "editor/collage_workspace.h"

#include <QFrame>
#include <QPointF>
#include <QRectF>
#include <QTransform>

#include <optional>

class CollageWorkspace::Canvas final : public QFrame
{
public:
    explicit Canvas(CollageWorkspace& workspace);

    void placePanels(QFrame& tools, QFrame& layers, QFrame& bottom, QFrame& annotOptions);
    void updatePanels();
    void syncAnnotationViewport();
    void fitToView();
    QRectF artboard() const;
    bool dragging() const { return motion_.has_value(); }
    QPointF toCanvas(QPointF position) const { return mapping().inverted().map(position); }
    void refreshSummary();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    void paintGrid(QPainter& painter, const QColor& lineColor) const;
    void paintArtboard(QPainter& painter, const QTransform& transform, const QRectF& board,
                       const QColor& boardHint, const QColor& boardEdge);
    void paintSelectionAndGuides(QPainter& painter, const QTransform& transform, const QRectF& board,
                                 const QColor& accent, const QColor& snapGuide) const;
    void updateHoverCursor(QPointF point, Qt::KeyboardModifiers modifiers);
    void positionPanels();
    QTransform mapping() const;

    CollageWorkspace& workspace_;
    std::optional<QTransform> motion_;
    std::optional<QRectF> marquee_;
    QPointF press_;
    qreal zoom_ = 1;
    QPointF pan_;
    std::optional<QPointF> panAnchor_;
    bool panFromBlank_ = false;
    bool panned_ = false;
    bool spaceHeld_ = false;
    QFrame* canvasTools_ = nullptr;
    QFrame* layerPanel_ = nullptr;
    QFrame* bottomTools_ = nullptr;
    QFrame* annotOptions_ = nullptr;
    bool additive_ = false;
    bool moved_ = false;
};
