#include "image_editor_window.h"

#include "annotation/annotation_canvas.h"
#include "common/qr_result_card.h"
#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "editor/collage_workspace.h"
#include "editor/document_merge_workspace.h"
#include "editor/editor_chrome.h"
#include "editor/editor_image_files.h"
#include "editor/workspace_picture.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "settings/settings_controls.h"
#include "text/text_tools.h"

#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QRubberBand>
#include <QScrollArea>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <utility>

ImageEditorWindow::ImageEditorWindow(ImageEditDocument document)
    : QWidget(nullptr, Qt::Window), document_(std::move(document))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Zi-Snap · 图片编辑"));
    setObjectName(QStringLiteral("imageEditor"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 16, 16, 16);

    picture_ = new WorkspacePicture;
    picture_->installEventFilter(this);

    auto* deck = new QGridLayout;
    deck->setContentsMargins(0, 0, 0, 0);
    outer->addLayout(deck, 1);
    pages_ = new QStackedWidget(this);
    deck->addWidget(pages_, 0, 0);

    auto* modes = new SegmentedTabBar(SegmentedTabBar::TrackStyle::Card, this);
    modes->setObjectName(QStringLiteral("imageEditorMode"));
    modes->setAccessibleName(QStringLiteral("图片编辑模式"));
    modes->setFixedSize(EditorChrome::inspectorWidth, EditorChrome::modeHeight);
    modes->addTab(QStringLiteral("单图编辑"));
    modes->addTab(QStringLiteral("拼图"));
    modes->addTab(QStringLiteral("合并文档"));

    single_ = new QWidget;
    pages_->addWidget(single_);
    auto* columns = EditorChrome::columns(*single_);
    auto* canvasHost = new QFrame;
    canvasHost->setObjectName(QStringLiteral("editorCanvas"));
    auto* left = new QVBoxLayout(canvasHost);
    left->setContentsMargins(10, 10, 10, 12);
    left->setSpacing(6);
    columns->addWidget(canvasHost, 1);
    auto* right = EditorChrome::inspector(*columns);

    auto make = [this](QLayout& layout, const QString& label, auto handler) {
        auto* button = new QPushButton(label);
        button->setMinimumHeight(30);
        layout.addWidget(button);
        connect(button, &QPushButton::clicked, this, handler);
        return button;
    };

    auto* top = new QFrame;
    auto* topTools = EditorChrome::toolbar(*top);
    make(*topTools, QStringLiteral("打开"), [this] { chooseFile(false); });
    auto* fit = make(*topTools, QStringLiteral("适应画布"), [this](bool checked) {
        fitImage_ = checked;
        refreshImageView();
    });
    fit->setObjectName(QStringLiteral("editorFitImage"));
    fit->setCheckable(true);
    fit->setChecked(true);
    fit->setToolTip(QStringLiteral("关闭后按实际像素大小预览"));
    left->addWidget(top, 0, Qt::AlignLeft);

    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("editorImageScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setAlignment(Qt::AlignCenter);
    scroll->setWidget(picture_);
    scroll->viewport()->installEventFilter(this);
    imageScroll_ = scroll;
    left->addWidget(scroll, 1);

    auto* tools = new QFrame;
    auto* annotationTools = EditorChrome::toolbar(*tools);
    auto* options = new QFrame(canvasHost);
    canvas_ = new AnnotationCanvas(*picture_, document_.image(), document_.annotations(), *options);
    canvas_->setPopoversBorderless(true);
    canvas_->addToolButtons(*annotationTools, Qt::ToolButtonIconOnly, nullptr, true);
    picture_->canvas = canvas_;
    picture_->setFocusPolicy(Qt::StrongFocus);
    left->addWidget(options, 0, Qt::AlignHCenter);
    left->addWidget(tools, 0, Qt::AlignHCenter);
    connect(canvas_, &AnnotationCanvas::changed, this, &ImageEditorWindow::updateUndo);
    connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] { setCropping(false); });

    const auto section = [right](const QString& title) {
        auto* label = new QLabel(title);
        label->setProperty("editorSection", true);
        right->addWidget(label);
    };
    section(QStringLiteral("尺寸"));
    imageSize_ = new QLabel;
    imageSize_->setObjectName(QStringLiteral("editorImageSize"));
    right->addWidget(imageSize_);
    section(QStringLiteral("变换"));
    cropButton_ = make(*right, QStringLiteral("裁剪"), [this] { setCropping(!cropping_); });
    cropButton_->setCheckable(true);
    auto* transform = new QHBoxLayout;
    right->addLayout(transform);
    rotate_ = make(*transform, QStringLiteral("旋转 90°"), [this] { edit([this] { return document_.rotateClockwise(); }); });
    flip_ = make(*transform, QStringLiteral("水平翻转"), [this] { edit([this] { return document_.flipHorizontally(); }); });
    undo_ = make(*annotationTools, QStringLiteral("撤销"), &ImageEditorWindow::undo);
    EditorChrome::icon(*undo_, L'\ue63f');
    section(QStringLiteral("识别"));
    ocr_ = make(*right, QStringLiteral("OCR 文字识别"), [this] {
        auto image = renderedImage();
        if (!image.isNull()) showTextTools(std::move(image), false);
    });
    qrScan_ = make(*right, QStringLiteral("识别二维码"), [this] {
        qrCard_->setResults({});
        status_->setText(QStringLiteral("正在识别二维码…"));
        qrScanner_.scan(document_.image());
    });
    qrScan_->setObjectName(QStringLiteral("scanQrCode"));
    qrCard_ = new QrResultCard(single_);
    left->insertWidget(2, qrCard_);
    connect(&qrScanner_, &QrCodeService::resultsReady, this, [this](const QList<QrCodeResult>& results) {
        qrCard_->setResults(results);
        qrCard_->setVisible(!results.isEmpty());
        status_->setText(results.isEmpty() ? QStringLiteral("未识别到二维码。")
                                          : QStringLiteral("识别到 %1 个二维码。").arg(results.size()));
    });
    right->addStretch();
    status_ = new QLabel;
    status_->setProperty("editorStatus", true);
    status_->setWordWrap(true);
    right->addWidget(status_);
    auto* actions = new QHBoxLayout;
    right->addLayout(actions);
    make(*actions, QStringLiteral("关闭"), &QWidget::close);
    copyButton_ = make(*actions, QStringLiteral("复制"), &ImageEditorWindow::copy);
    saveButton_ = make(*actions, QStringLiteral("保存"), [this] { chooseFile(true); });
    saveButton_->setProperty("editorPrimary", true);
    saveButton_->setToolTip(QStringLiteral("保存图片"));

    collage_ = new CollageWorkspace(pages_);
    pages_->addWidget(collage_);
    merge_ = new DocumentMergeWorkspace(pages_);
    pages_->addWidget(merge_);
    connect(merge_, &DocumentMergeWorkspace::closeRequested, this, &QWidget::close);
    connect(collage_, &CollageWorkspace::copyRequested, this, &ImageEditorWindow::copy);
    connect(collage_, &CollageWorkspace::saveRequested, this, [this] { chooseFile(true); });
    connect(collage_, &CollageWorkspace::closeRequested, this, &QWidget::close);
    connect(modes, &QTabBar::currentChanged, this, [this](int index) {
        canvas_->finishText();
        pages_->setCurrentIndex(index);
    });

    auto* modeRail = new QVBoxLayout;
    modeRail->setContentsMargins(0, EditorChrome::modeInset, 0, 0);
    modeRail->addWidget(modes, 0, Qt::AlignRight);
    deck->addLayout(modeRail, 0, 0, Qt::AlignTop | Qt::AlignRight);
    modes->raise();

    new QShortcut(QKeySequence::Undo, this, [this] {
        if (collageActive()) collage_->undo();
        else if (singleActive()) undo();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence::Redo, collage_, [this] { collage_->redo(); }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence::Copy, this, [this] { copy(); });
    new QShortcut(QKeySequence::Save, this, [this] {
        if (merge_ && pages_->currentWidget() == merge_) merge_->save();
        else chooseFile(true);
    });

    resize(1040, 720);
    setMinimumSize(920, 620);
    refresh();
}

ImageEditorWindow::~ImageEditorWindow()
{
    delete canvas_;
}

bool ImageEditorWindow::singleActive() const
{
    return pages_ && pages_->currentWidget() == single_;
}

bool ImageEditorWindow::collageActive() const
{
    return collage_ && pages_->currentWidget() == collage_;
}

bool ImageEditorWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (imageScroll_ && watched == imageScroll_->viewport() && event->type() == QEvent::Resize) {
        refreshImageView();
    }
    if (watched != picture_) return QWidget::eventFilter(watched, event);
    if (!cropping_) {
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
    if (event->type() == QEvent::MouseButtonPress) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) return false;
        cropStart_ = mouse->position().toPoint();
        if (!cropBand_) cropBand_ = new QRubberBand(QRubberBand::Rectangle, picture_);
        cropBand_->setGeometry(QRect(cropStart_, QSize()));
        cropBand_->show();
        return true;
    }
    if (event->type() == QEvent::MouseMove) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!mouse->buttons().testFlag(Qt::LeftButton)) return false;
        if (cropBand_) cropBand_->setGeometry(QRect(cropStart_, mouse->position().toPoint()).normalized());
        return true;
    }
    if (event->type() == QEvent::MouseButtonRelease && cropBand_ && cropBand_->isVisible()) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) return false;
        const QRect crop = QRect(cropStart_, mouse->position().toPoint()).normalized().intersected(picture_->rect());
        if (crop.width() >= 3 && crop.height() >= 3) {
            edit([this, crop] { return document_.crop(crop, picture_->rect()); });
        }
        setCropping(false);
        return true;
    }
    return false;
}

void ImageEditorWindow::setCropping(bool active)
{
    if (active && canvas_->tool()) canvas_->setTool(std::nullopt);
    cropping_ = active && !document_.image().isNull();
    cropButton_->setChecked(cropping_);
    picture_->setCursor(cropping_ ? Qt::CrossCursor : canvas_->cursor());
    if (cropBand_) cropBand_->hide();
}

void ImageEditorWindow::refresh()
{
    refreshImageView();
    const auto& image = document_.image();
    qrScanner_.invalidate();
    qrCard_->setResults({});
    for (auto* button : {cropButton_, rotate_, flip_, ocr_, qrScan_, copyButton_, saveButton_}) {
        button->setEnabled(!image.isNull());
    }
    imageSize_->setText(image.isNull() ? QStringLiteral("—") : QStringLiteral("%1 × %2 px").arg(image.width()).arg(image.height()));
    updateUndo();
    status_->setText({});
}

void ImageEditorWindow::refreshImageView()
{
    const auto& image = document_.image();
    if (image.isNull()) {
        picture_->setText(QStringLiteral("打开图片以开始编辑"));
        picture_->setFixedSize(280, 150);
    } else {
        QSize size = image.size();
        const QSize limit = fitImage_
            ? (imageScroll_->viewport()->size() - QSize(24, 24)).expandedTo(QSize(140, 110))
            : QSize(8192, 8192);
        if (size.width() > limit.width() || size.height() > limit.height()) size.scale(limit, Qt::KeepAspectRatio);
        const QSize display = size.expandedTo(QSize(1, 1));
        auto preview = image.scaled(display, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        preview.setDevicePixelRatio(1);
        picture_->setPixmap(QPixmap::fromImage(std::move(preview)));
        picture_->setFixedSize(display);
    }
    canvas_->setViewport(QRectF(QPointF(), image.deviceIndependentSize()), picture_->rect(), picture_->rect());
    picture_->update();
}

void ImageEditorWindow::updateUndo()
{
    undo_->setEnabled(document_.canUndo());
}

template <typename Edit>
void ImageEditorWindow::edit(Edit operation)
{
    canvas_->finishText();
    if (operation()) refresh();
}

QImage ImageEditorWindow::renderedImage()
{
    if (canvas_) {
        if (canvas_->dragging()) return {};
        canvas_->finishText();
    }
    return document_.renderedImage();
}

void ImageEditorWindow::copy()
{
    if (collageActive()) {
        if (ExportService::copyImage(collage_->renderedImage())) collage_->showStatus(QStringLiteral("已复制拼图"));
    } else if (singleActive()) {
        ExportService::copyImage(renderedImage());
    }
}

void ImageEditorWindow::undo()
{
    if (document_.undo()) refresh();
}

void ImageEditorWindow::chooseFile(bool save)
{
    if (!singleActive() && !collageActive()) return;
    const bool collage = collageActive();
    const bool hasImage = collage ? collage_->hasImages() : !document_.image().isNull() && !(canvas_ && canvas_->dragging());
    if (save && !hasImage) return;
    if (save) {
        auto* dialog = EditorImageFiles::imageSaveDialog(*this, QStringLiteral("保存图片"),
            CapturePreferences::loadOutput(CaptureOutputKind::Screenshot));
        connect(dialog, &QFileDialog::fileSelected, this,
            [this, collage](const QString& path) {
                const auto preferences = CapturePreferences::load();
                auto image = collage ? collage_->renderedImage() : renderedImage();
                const bool saved = ExportService::saveImage(path, std::move(image), preferences,
                                                            {.cornerRadius = collage ? 0 : preferences.screenshotCornerRadius});
                const auto message = saved ? QStringLiteral("图片已保存") : QStringLiteral("无法保存图片");
                if (collage) collage_->showStatus(message);
                else status_->setText(message);
            });
        dialog->open();
        return;
    }
    auto* dialog = new QFileDialog(this, QStringLiteral("打开图片"), screenshotDirectory());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setNameFilter(ImageIO::openFilter());
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) {
        auto image = ImageIO::read(path);
        if (image.isNull()) {
            status_->setText(QStringLiteral("无法打开图片"));
            return;
        }
        canvas_->finishText(false);
        document_.setImage(std::move(image));
        setCropping(false);
        refresh();
    });
    dialog->open();
}
