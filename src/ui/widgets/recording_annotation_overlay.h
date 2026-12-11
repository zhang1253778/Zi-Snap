#pragma once

#include "annotation/annotation_document.h"

#include <QImage>
#include <QPointer>
#include <QRect>
#include <QWidget>

class AnnotationCanvas;
class QFrame;

class RecordingAnnotationOverlay final : public QWidget
{
    Q_OBJECT

public:
    explicit RecordingAnnotationOverlay(const QRect& screenRegion, QWidget* parent = nullptr);
    ~RecordingAnnotationOverlay() override;

    void setMouseThrough(bool enabled);
    bool mouseThrough() const { return mouseThrough_; }
    void clearAnnotations();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void placeToolBars();

    QImage blankBase_;
    AnnotationDocument document_;
    AnnotationCanvas* canvas_ = nullptr;
    QPointer<QFrame> toolBar_;
    QPointer<QFrame> optionsBar_;
    bool mouseThrough_ = false;
};
