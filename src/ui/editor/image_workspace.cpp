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

QWidget* showImageEditor(QImage image)
{
    if (image.isNull()) {
        for (auto* top : QApplication::topLevelWidgets()) {
            auto* editor = dynamic_cast<ImageEditorWindow*>(top);
            if (!editor || editor->isHidden() || !editor->isEmpty()) continue;
            if (editor->isMinimized()) editor->showNormal();
            editor->raise();
            editor->activateWindow();
            return editor;
        }
    }
    auto* editor = new ImageEditorWindow(std::move(image));
    editor->show();
    editor->raise();
    editor->activateWindow();
    return editor;
}

QWidget* showLongCaptureReview(QImage image)
{
    auto* review = new LongCaptureReviewWindow(ImageEditDocument(std::move(image)));
    review->show();
    review->raise();
    review->activateWindow();
    return review;
}
