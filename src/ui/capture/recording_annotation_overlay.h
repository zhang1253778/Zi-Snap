#pragma once

#include "annotation/annotation_document.h"

#include <QImage>
#include <QPointer>
#include <QRect>
#include <QWidget>

class AnnotationCanvas;
class PopoverBubble;
class QFrame;
class QHBoxLayout;

class RecordingAnnotationOverlay final : public QWidget
{
    Q_OBJECT

public:
    explicit RecordingAnnotationOverlay(const QRect& screenRegion, QWidget* anchorBar = nullptr,
                                        QWidget* parent = nullptr);
    ~RecordingAnnotationOverlay() override;

    void setMouseThrough(bool enabled);
    bool mouseThrough() const { return mouseThrough_; }
    void clearAnnotations();
    void repositionForAnchor();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void rebuildToolBar();
    void placeToolBars();

    QImage blankBase_;
    AnnotationDocument document_;
    AnnotationCanvas* canvas_ = nullptr;
    QPointer<QWidget> anchorBar_;
    QPointer<QWidget> toolBar_;
    QPointer<QFrame> toolBarFrame_;
    QHBoxLayout* toolBarLayout_ = nullptr;
    QPointer<PopoverBubble> optionsBar_;
    bool mouseThrough_ = false;
};
