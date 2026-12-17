#pragma once

#include <QImage>
#include <QWidget>

class CollageWorkspace;
class DocumentMergeWorkspace;
class QStackedWidget;

class ImageEditorWindow final : public QWidget
{
public:
    explicit ImageEditorWindow(QImage initialImage = {});
    ~ImageEditorWindow() override = default;
    bool isEmpty() const;

private:
    bool collageActive() const;
    void copy();
    void saveCollage();

    QStackedWidget* pages_ = nullptr;
    CollageWorkspace* collage_ = nullptr;
    DocumentMergeWorkspace* merge_ = nullptr;
};
