#pragma once

#include "imaging/image_edit_document.h"
#include "vision/qrcode_service.h"

#include <QPoint>
#include <QWidget>

class AnnotationCanvas;
class CollageWorkspace;
class DocumentMergeWorkspace;
class QLabel;
class QPushButton;
class QRubberBand;
class QScrollArea;
class QStackedWidget;
class WorkspacePicture;

class ImageEditorWindow final : public QWidget
{
public:
    explicit ImageEditorWindow(ImageEditDocument document);
    ~ImageEditorWindow() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool singleActive() const;
    bool collageActive() const;
    void setCropping(bool active);
    void refresh();
    void refreshImageView();
    void updateUndo();
    template <typename Edit>
    void edit(Edit operation);
    QImage renderedImage();
    void copy();
    void undo();
    void chooseFile(bool save);

    ImageEditDocument document_;
    WorkspacePicture* picture_;
    AnnotationCanvas* canvas_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QWidget* single_ = nullptr;
    QScrollArea* imageScroll_ = nullptr;
    QLabel* imageSize_ = nullptr;
    QPushButton* rotate_ = nullptr;
    QPushButton* flip_ = nullptr;
    QPushButton* copyButton_ = nullptr;
    QPushButton* saveButton_ = nullptr;
    bool fitImage_ = true;
    CollageWorkspace* collage_ = nullptr;
    DocumentMergeWorkspace* merge_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* cropButton_ = nullptr;
    QPushButton* undo_ = nullptr;
    QPushButton* ocr_ = nullptr;
    QPushButton* qrScan_ = nullptr;
    class QrResultCard* qrCard_ = nullptr;
    QrCodeService qrScanner_{this};
    QRubberBand* cropBand_ = nullptr;
    QPoint cropStart_;
    bool cropping_ = false;
};
