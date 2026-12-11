#pragma once

#include "imaging/image_edit_document.h"

#include <QWidget>

class AnnotationCanvas;
class QLabel;
class QPushButton;
class WorkspacePicture;

class LongCaptureReviewWindow final : public QWidget
{
public:
    explicit LongCaptureReviewWindow(ImageEditDocument document);
    ~LongCaptureReviewWindow() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();
    void updateUndo();
    QImage renderedImage();
    void copy();
    void save();

    ImageEditDocument document_;
    WorkspacePicture* picture_;
    AnnotationCanvas* canvas_ = nullptr;
    QPushButton* undo_ = nullptr;
    QLabel* status_ = nullptr;
};
