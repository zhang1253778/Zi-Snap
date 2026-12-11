#include "long_capture_review.h"

#include "annotation/annotation_canvas.h"
#include "config/capture_preferences.h"
#include "editor/editor_image_files.h"
#include "editor/image_editor_window.h"
#include "editor/workspace_picture.h"
#include "imaging/export_service.h"

#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>

#include <utility>

LongCaptureReviewWindow::LongCaptureReviewWindow(ImageEditDocument document)
    : QWidget(nullptr, Qt::Window), document_(std::move(document))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Zi-Snap · 长截图标注"));
    setObjectName(QStringLiteral("longCaptureReview"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);

    picture_ = new WorkspacePicture;
    picture_->installEventFilter(this);

    auto* tools = new QHBoxLayout;
    const auto add = [this, tools](const char* name, const QString& text, auto action) {
        auto* button = new QPushButton(text);
        button->setObjectName(QString::fromLatin1(name));
        tools->addWidget(button);
        connect(button, &QPushButton::clicked, this, action);
        return button;
    };
    tools->addStretch();
    undo_ = add("longReviewUndo", QStringLiteral("撤销标注"), [this] { canvas_->undo(); });
    add("longReviewCopy", QStringLiteral("复制长图"), &LongCaptureReviewWindow::copy);
    add("longReviewSave", QStringLiteral("保存图片"), &LongCaptureReviewWindow::save);
    add("longReviewEditor", QStringLiteral("打开编辑器"), [this] {
        if (canvas_->dragging()) return;
        canvas_->finishText();
        (new ImageEditorWindow(document_))->show();
        close();
    });
    layout->addLayout(tools);

    auto* annotationBar = new QWidget(this);
    auto* annotationTools = new QHBoxLayout(annotationBar);
    annotationTools->setContentsMargins(0, 0, 0, 0);
    auto* options = new QFrame(this);
    canvas_ = new AnnotationCanvas(*picture_, document_.image(), document_.annotations(), *options);
    canvas_->addToolButtons(*annotationTools);
    picture_->canvas = canvas_;
    picture_->setFocusPolicy(Qt::StrongFocus);
    annotationTools->addStretch();
    layout->addWidget(annotationBar);
    layout->addWidget(options);
    connect(canvas_, &AnnotationCanvas::changed, this, &LongCaptureReviewWindow::updateUndo);
    connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] { picture_->setCursor(canvas_->cursor()); });

    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("longCaptureScroll"));
    scroll->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    scroll->setWidget(picture_);
    layout->addWidget(scroll, 1);

    status_ = new QLabel;
    layout->addWidget(status_);

    new QShortcut(QKeySequence::Undo, this, [this] { canvas_->undo(); });
    new QShortcut(QKeySequence::Copy, this, [this] { copy(); });
    new QShortcut(QKeySequence::Save, this, [this] { save(); });

    resize(730, 650);
    refresh();
}

LongCaptureReviewWindow::~LongCaptureReviewWindow()
{
    delete canvas_;
}

bool LongCaptureReviewWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != picture_) return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        return mouse->button() == Qt::LeftButton && canvas_->press(mouse->position());
    }
    if (event->type() == QEvent::MouseMove) {
        return canvas_->move(static_cast<QMouseEvent*>(event)->position());
    }
    if (event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        return mouse->button() == Qt::LeftButton && canvas_->release(mouse->position());
    }
    return false;
}

void LongCaptureReviewWindow::refresh()
{
    const auto& image = document_.image();
    if (image.isNull()) {
        picture_->setText(QStringLiteral("打开图片以开始编辑"));
        picture_->setFixedSize(280, 150);
    } else {
        QSize size = image.deviceIndependentSize().toSize();
        const QSize limit(640, size.height());
        if (size.width() > limit.width() || size.height() > limit.height()) size.scale(limit, Qt::KeepAspectRatio);
        const QSize display = size.expandedTo(QSize(1, 1));
        auto preview = image.scaled(display, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        preview.setDevicePixelRatio(1);
        picture_->setPixmap(QPixmap::fromImage(std::move(preview)));
        picture_->setFixedSize(display);
    }
    canvas_->setViewport(QRectF(QPointF(), image.deviceIndependentSize()), picture_->rect(), picture_->rect());
    picture_->update();
    updateUndo();
    status_->setText(image.isNull() ? QString{} : QStringLiteral("%1 × %2").arg(image.width()).arg(image.height()));
}

void LongCaptureReviewWindow::updateUndo()
{
    undo_->setEnabled(document_.canUndo());
}

QImage LongCaptureReviewWindow::renderedImage()
{
    if (canvas_) {
        if (canvas_->dragging()) return {};
        canvas_->finishText();
    }
    return document_.renderedImage();
}

void LongCaptureReviewWindow::copy()
{
    if (ExportService::copyImage(renderedImage())) status_->setText(QStringLiteral("长图已复制"));
}

void LongCaptureReviewWindow::save()
{
    if (document_.image().isNull() || (canvas_ && canvas_->dragging())) return;
    auto* dialog = EditorImageFiles::imageSaveDialog(*this, QStringLiteral("保存图片"),
        CapturePreferences::loadOutput(CaptureOutputKind::Screenshot));
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) {
        const auto preferences = CapturePreferences::load();
        const bool saved = ExportService::saveImage(path, renderedImage(), preferences,
                                                    {.cornerRadius = preferences.screenshotCornerRadius});
        status_->setText(saved ? QStringLiteral("图片已保存") : QStringLiteral("无法保存图片"));
    });
    dialog->open();
}
