#include "editor/image_workspace.h"

#include "editor/image_editor_window.h"
#include "editor/long_capture_review.h"
#include "editor/pinned_image_window.h"
#include "imaging/image_edit_document.h"

#include <QApplication>
#include <QWidget>

#include <utility>

void showPinnedImage(QImage image, QRectF screenRegion)
{
    if (!image.isNull()) PinnedImageWindow::open(std::move(image), screenRegion);
}

QList<QWidget*> visiblePinnedImages()
{
    auto windows = QApplication::topLevelWidgets();
    windows.removeIf([](const QWidget* window) {
        return window->objectName() != QStringLiteral("pinnedImage") || !window->isVisible() || window->isMinimized();
    });
    return windows;
}

void showImageEditor(QImage image)
{
    (new ImageEditorWindow(ImageEditDocument(std::move(image))))->show();
}

void showLongCaptureReview(QImage image)
{
    (new LongCaptureReviewWindow(ImageEditDocument(std::move(image))))->show();
}
