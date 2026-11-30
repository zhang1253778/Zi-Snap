#include "image_workspace.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "imaging/export_service.h"
#include "imaging/image_edit_document.h"
#include "imaging/image_io.h"
#include "text_tools.h"
#include "widgets/annotation_canvas.h"
#include "widgets/qr_result_card.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QFileDialog>
#include <QFrame>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRubberBand>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <utility>

namespace {

class WorkspacePicture final : public QLabel
{
public:
    AnnotationCanvas* canvas = nullptr;

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QLabel::paintEvent(event);
        if (canvas) {
            QPainter painter(this);
            canvas->paint(painter);
        }
    }
};

class ImageWorkspace final : public QWidget
{
public:
    ImageWorkspace(QImage image, QRectF screenRegion, bool pin)
        : QWidget(nullptr, pin ? Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint : Qt::Window),
          document_(std::move(image)), pin_(pin)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(pin_ ? QStringLiteral("Zi-Snap · 贴图") : QStringLiteral("Zi-Snap · 图片编辑"));
        setObjectName(pin_ ? QStringLiteral("pinnedImage") : QStringLiteral("imageEditor"));
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(pin_ ? 0 : 12, pin_ ? 0 : 12, pin_ ? 0 : 12, pin_ ? 0 : 12);
        picture_ = new WorkspacePicture;
        picture_->setObjectName(QStringLiteral("workspaceImage"));
        picture_->setAlignment(Qt::AlignCenter);
        picture_->setAccessibleName(QStringLiteral("图像预览"));
        picture_->installEventFilter(this);
        if (pin_) {
            layout->addWidget(picture_);
            const QRect work = QApplication::screenAt(screenRegion.center().toPoint())
                ? QApplication::screenAt(screenRegion.center().toPoint())->availableGeometry()
                : QApplication::primaryScreen()->availableGeometry();
            baseSize_ = screenRegion.size().toSize();
            if (baseSize_.width() > work.width() || baseSize_.height() > work.height()) {
                baseSize_.scale(work.size(), Qt::KeepAspectRatio);
            }
            refresh();
            move(qBound(work.left(), qRound(screenRegion.x()), qMax(work.left(), work.right() - width() + 1)),
                 qBound(work.top(), qRound(screenRegion.y()), qMax(work.top(), work.bottom() - height() + 1)));
        } else {
            auto* tools = new QHBoxLayout;
            const auto add = [&](const QString& label, auto handler) {
                auto* button = new QPushButton(label);
                tools->addWidget(button);
                connect(button, &QPushButton::clicked, this, handler);
                return button;
            };
            add(QStringLiteral("打开"), [this] { chooseFile(false); });
            cropButton_ = add(QStringLiteral("裁剪"), [this] { setCropping(!cropping_); });
            cropButton_->setCheckable(true);
            add(QStringLiteral("旋转 90°"), [this] {
                edit([this] { return document_.rotateClockwise(); });
            });
            add(QStringLiteral("水平翻转"), [this] {
                edit([this] { return document_.flipHorizontally(); });
            });
            undo_ = add(QStringLiteral("撤销"), &ImageWorkspace::undo);
            new QShortcut(QKeySequence::Undo, this, [this] { undo(); }, Qt::WidgetWithChildrenShortcut);
            tools->addStretch();
            ocr_ = add(QStringLiteral("OCR 文字识别"), [this] {
                auto image = renderedImage();
                if (!image.isNull()) showTextTools(std::move(image), false);
            });
            qrScan_ = add(QStringLiteral("识别二维码"), [this] {
                qrCard_->setResults({});
                status_->setText(QStringLiteral("正在识别二维码…"));
                qrScanner_.scan(document_.image());
            });
            qrScan_->setObjectName(QStringLiteral("scanQrCode"));
            add(QStringLiteral("复制"), [this] { copy(); });
            add(QStringLiteral("保存"), [this] { chooseFile(true); });
            layout->addLayout(tools);
            auto* annotationBar = new QWidget(this);
            auto* annotationTools = new QHBoxLayout(annotationBar);
            annotationTools->setContentsMargins(0, 0, 0, 0);
            auto* options = new QFrame(this);
            canvas_ = new AnnotationCanvas(*picture_, document_.image(), document_.annotations(), *annotationTools, *options);
            picture_->canvas = canvas_;
            picture_->setFocusPolicy(Qt::StrongFocus);
            annotationTools->addStretch();
            layout->addWidget(annotationBar);
            layout->addWidget(options);
            connect(canvas_, &AnnotationCanvas::changed, this, &ImageWorkspace::updateUndo);
            connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] { setCropping(false); });
            auto* scroll = new QScrollArea;
            scroll->setAlignment(Qt::AlignCenter);
            scroll->setWidget(picture_);
            layout->addWidget(scroll, 1);
            status_ = new QLabel;
            layout->addWidget(status_);
            qrCard_ = new QrResultCard(this);
            layout->addWidget(qrCard_);
            connect(&qrScanner_, &QrCodeService::resultsReady, this, [this](const QList<QrCodeResult>& results) {
                qrCard_->setResults(results);
                qrCard_->setVisible(!results.isEmpty());
                status_->setText(results.isEmpty() ? QStringLiteral("未识别到二维码。")
                                                  : QStringLiteral("识别到 %1 个二维码。").arg(results.size()));
            });
            resize(850, 600);
            refresh();
        }
        new QShortcut(QKeySequence::Copy, this, [this] { copy(); });
        new QShortcut(QKeySequence::Save, this, [this] { chooseFile(true); });
        if (pin_) new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] { close(); });
    }

    ~ImageWorkspace() override { delete canvas_; }

protected:
    void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (!pin_) return;
        auto* menu = new QMenu(this);
        menu->addAction(QStringLiteral("复制图片"), this, [this] { copy(); });
        menu->addAction(QStringLiteral("保存 PNG"), this, [this] { chooseFile(true); });
        menu->addAction(QStringLiteral("在图片编辑器中打开"), this, [this] { showImageEditor(document_.image()); });
        auto* opacity = menu->addMenu(QStringLiteral("不透明度"));
        for (const int percent : {100, 80, 60, 40}) {
            opacity->addAction(QString::number(percent) + '%', this, [this, percent] {
                setWindowOpacity(percent / 100.0);
            });
        }
        menu->addSeparator();
        menu->addAction(QStringLiteral("关闭贴图"), this, &QWidget::close);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->popup(event->globalPos());
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != picture_) return QWidget::eventFilter(watched, event);
        if (pin_ && event->type() == QEvent::Wheel) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            if (!wheel->angleDelta().y()) return false;
            const qreal factor = wheel->angleDelta().y() > 0 ? 1.15 : 1 / 1.15;
            zoom_ = qBound(0.15, zoom_ * factor, 4.0);
            refresh();
            return true;
        }
        if (!pin_ && !cropping_) {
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
            if (pin_) {
                dragOffset_ = mouse->globalPosition().toPoint() - pos();
            } else {
                cropStart_ = mouse->position().toPoint();
                if (!cropBand_) cropBand_ = new QRubberBand(QRubberBand::Rectangle, picture_);
                cropBand_->setGeometry(QRect(cropStart_, QSize()));
                cropBand_->show();
            }
            return true;
        }
        if (event->type() == QEvent::MouseMove) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (!mouse->buttons().testFlag(Qt::LeftButton)) return false;
            if (pin_) move(mouse->globalPosition().toPoint() - dragOffset_);
            else if (cropBand_) cropBand_->setGeometry(QRect(cropStart_, mouse->position().toPoint()).normalized());
            return true;
        }
        if (event->type() == QEvent::MouseButtonRelease && !pin_ && cropBand_ && cropBand_->isVisible()) {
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

private:
    void setCropping(bool active)
    {
        if (active && canvas_->tool()) canvas_->setTool(std::nullopt);
        cropping_ = active && !document_.image().isNull();
        cropButton_->setChecked(cropping_);
        picture_->setCursor(cropping_ ? Qt::CrossCursor : canvas_->cursor());
        if (cropBand_) cropBand_->hide();
    }

    void refresh()
    {
        const auto& image = document_.image();
        if (image.isNull()) {
            picture_->setText(QStringLiteral("打开图片以开始编辑"));
            picture_->setFixedSize(400, 250);
        } else {
            QSize size = pin_ ? baseSize_ * zoom_ : image.size();
            if (!pin_ && (size.width() > 1300 || size.height() > 900)) size.scale(1300, 900, Qt::KeepAspectRatio);
            const QSize display(qMax(size.width(), 1), qMax(size.height(), 1));
            auto preview = image.scaled(display, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            preview.setDevicePixelRatio(1);
            picture_->setPixmap(QPixmap::fromImage(std::move(preview)));
            picture_->setFixedSize(display);
        }
        if (pin_) adjustSize();
        else {
            qrScanner_.invalidate();
            qrCard_->setResults({});
            canvas_->setViewport(QRectF(QPointF(), image.deviceIndependentSize()), picture_->rect(), picture_->rect());
            picture_->update();
            updateUndo();
            cropButton_->setEnabled(!image.isNull());
            ocr_->setEnabled(!image.isNull());
            qrScan_->setEnabled(!image.isNull());
            status_->setText(image.isNull() ? QString{} : QStringLiteral("%1 × %2").arg(image.width()).arg(image.height()));
        }
    }

    void updateUndo()
    {
        undo_->setEnabled(document_.canUndo());
    }

    template <typename Edit>
    void edit(Edit operation)
    {
        canvas_->finishText();
        if (operation()) refresh();
    }

    QImage renderedImage()
    {
        if (canvas_) {
            if (canvas_->dragging()) return {};
            canvas_->finishText();
        }
        return document_.renderedImage();
    }

    void copy()
    {
        ExportService::copyImage(renderedImage());
    }

    void undo()
    {
        if (document_.undo()) refresh();
    }

    void chooseFile(bool save)
    {
        if (save && (document_.image().isNull() || (canvas_ && canvas_->dragging()))) return;
        auto* dialog = new QFileDialog(this, save ? QStringLiteral("保存图片") : QStringLiteral("打开图片"), screenshotDirectory());
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setNameFilter(save ? ImageIO::pngFilter() : ImageIO::openFilter());
        if (save) {
            dialog->setAcceptMode(QFileDialog::AcceptSave);
            dialog->setDefaultSuffix(QStringLiteral("png"));
        } else {
            dialog->setFileMode(QFileDialog::ExistingFile);
        }
        connect(dialog, &QFileDialog::fileSelected, this, [this, save](const QString& path) {
            if (save) {
                const auto preferences = CapturePreferences::load();
                if (ExportService::savePng(path, renderedImage(), preferences, {.cornerRadius = preferences.screenshotCornerRadius})) {
                    if (status_) status_->setText(QStringLiteral("图片已保存"));
                    return;
                }
                if (status_) status_->setText(QStringLiteral("无法保存图片"));
                else picture_->setToolTip(QStringLiteral("无法保存图片"));
            } else {
                auto image = ImageIO::read(path);
                if (image.isNull()) {
                    status_->setText(QStringLiteral("无法打开图片"));
                    return;
                }
                canvas_->finishText(false);
                document_.setImage(std::move(image));
                setCropping(false);
                refresh();
            }
        });
        dialog->open();
    }

    ImageEditDocument document_;
    bool pin_;
    WorkspacePicture* picture_;
    AnnotationCanvas* canvas_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* cropButton_ = nullptr;
    QPushButton* undo_ = nullptr;
    QPushButton* ocr_ = nullptr;
    QPushButton* qrScan_ = nullptr;
    QrResultCard* qrCard_ = nullptr;
    QrCodeService qrScanner_{this};
    QRubberBand* cropBand_ = nullptr;
    QSize baseSize_;
    QPoint dragOffset_;
    QPoint cropStart_;
    qreal zoom_ = 1;
    bool cropping_ = false;
};

} // namespace

void showPinnedImage(QImage image, QRectF screenRegion)
{
    if (!image.isNull()) (new ImageWorkspace(std::move(image), screenRegion, true))->show();
}

void showImageEditor(QImage image)
{
    (new ImageWorkspace(std::move(image), {}, false))->show();
}
