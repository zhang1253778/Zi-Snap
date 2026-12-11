#include "editor/image_workspace.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_edit_document.h"
#include "imaging/image_io.h"
#include "text/text_tools.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"
#include "annotation/annotation_canvas.h"
#include "text/capture_ocr_view.h"
#include "editor/collage_workspace.h"
#include "editor/editor_chrome.h"
#include "editor/editor_image_files.h"
#include "editor/document_merge_workspace.h"
#include "common/popup_menu.h"
#include "common/qr_result_card.h"
#include "settings/settings_controls.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QToolButton>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QRubberBand>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <optional>
#include <utility>

namespace {

QRect workAreaAt(QPoint point)
{
    const auto* screen = QApplication::screenAt(point);
    return (screen ? screen : QApplication::primaryScreen())->availableGeometry();
}

class WorkspacePicture final : public QLabel
{
public:
    enum class PinHover { None, Lock, Edit, Close };

    AnnotationCanvas* canvas = nullptr;
    bool pinBorder = false;
    bool pinChromeVisible = false;
    bool pinLocked = false;
    PinHover pinHover = PinHover::None;
    QString pinPillText;

    static constexpr int kPinBtnSize = 32;
    static constexpr int kPinBtnInset = 10;
    static constexpr int kPinBtnGap = 8;

    QRectF pinLockRect() const { return QRectF(kPinBtnInset, kPinBtnInset, kPinBtnSize, kPinBtnSize); }
    QRectF pinCloseRect() const { return QRectF(width() - kPinBtnInset - kPinBtnSize, kPinBtnInset, kPinBtnSize, kPinBtnSize); }
    QRectF pinEditRect() const { return QRectF(width() - kPinBtnInset - kPinBtnSize * 2 - kPinBtnGap, kPinBtnInset, kPinBtnSize, kPinBtnSize); }

    PinHover hitPinButton(QPointF pos) const
    {
        if (!pinChromeVisible || width() < 90 || height() < 48) return PinHover::None;
        if (pinLockRect().contains(pos)) return PinHover::Lock;
        if (pinLocked) return PinHover::None;
        if (pinEditRect().contains(pos)) return PinHover::Edit;
        if (pinCloseRect().contains(pos)) return PinHover::Close;
        return PinHover::None;
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (pinBorder) {
            QPainter painter(this);
            auto preferences = CapturePreferences::load();
            preferences.pinBorder = true;
            paintPinnedImage(painter, rect(), pixmap(), preferences);
            if (canvas) {
                painter.save();
                QPainterPath clip;
                const qreal r = preferences.pinBorderRadius;
                clip.addRoundedRect(QRectF(rect()), r, r);
                painter.setClipPath(clip);
                canvas->paint(painter);
                painter.restore();
            }
            paintPinChrome(painter);
            return;
        }
        QLabel::paintEvent(event);
        QPainter painter(this);
        if (canvas) canvas->paint(painter);
        paintPinChrome(painter);
    }

private:
    void paintPinChrome(QPainter& painter) const
    {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        if (pinChromeVisible && width() >= 90 && height() >= 48) {
            const auto drawBtn = [&](const QRectF& r, wchar_t glyph, const QColor& fg, bool hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(0, 0, 0, hovered ? 153 : 115));
                painter.drawEllipse(r);
                const auto icon = snowAirIcon(glyph, 18, fg);
                icon.paint(&painter, r.toRect(), Qt::AlignCenter);
            };
            drawBtn(pinLockRect(), pinLocked ? SnowAirIcon::Lock : SnowAirIcon::Unlock,
                    pinLocked ? QColor("#34c759") : Qt::white, pinHover == PinHover::Lock);
            if (!pinLocked) {
                drawBtn(pinEditRect(), SnowAirIcon::Pen, Qt::white, pinHover == PinHover::Edit);
                drawBtn(pinCloseRect(), SnowAirIcon::Cancel, QColor("#ff383c"), pinHover == PinHover::Close);
            }
        }
        if (!pinPillText.isEmpty()) {
            auto f = font();
            f.setPixelSize(12);
            painter.setFont(f);
            const QFontMetrics fm(f);
            const int w = fm.horizontalAdvance(pinPillText) + 14;
            const int h = fm.height() + 6;
            const QRectF pill(5, height() - h - 5, w, h);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 117));
            painter.drawRoundedRect(pill, h * 0.5, h * 0.5);
            painter.setPen(Qt::white);
            painter.drawText(pill, Qt::AlignCenter, pinPillText);
        }
        painter.restore();
    }
};

class ImageWorkspace final : public QWidget
{
public:
    enum class Mode { Pin, Editor, LongCapture };

    static void showPin(QImage image, QRectF region)
    {
        auto* pin = new ImageWorkspace(ImageEditDocument(std::move(image)), Mode::Pin, region);
        pin->show();
        if (CapturePreferences::load().pinAutoOcr) {
            QTimer::singleShot(0, pin, [pin] { pin->startPinOcr(); });
        }
    }

    ImageWorkspace(ImageEditDocument document, Mode mode, QRectF screenRegion = {})
        : QWidget(nullptr, mode == Mode::Pin ? Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint : Qt::Window),
          document_(std::move(document)), mode_(mode)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(pinned() ? QStringLiteral("Zi-Snap · 贴图") : reviewing() ? QStringLiteral("Zi-Snap · 长截图标注")
                                                                             : QStringLiteral("Zi-Snap · 图片编辑"));
        setObjectName(pinned() ? QStringLiteral("pinnedImage") : reviewing() ? QStringLiteral("longCaptureReview")
                                                                          : QStringLiteral("imageEditor"));
        auto* layout = new QVBoxLayout(this);
        const int margin = pinned() ? 0 : 16;
        layout->setContentsMargins(margin, margin, margin, margin);
        picture_ = new WorkspacePicture;
        picture_->setObjectName(QStringLiteral("workspaceImage"));
        picture_->setAlignment(Qt::AlignCenter);
        picture_->setAccessibleName(QStringLiteral("图像预览"));
        picture_->installEventFilter(this);
        if (pinned()) {
            setAttribute(Qt::WA_TranslucentBackground);
#ifdef Q_OS_MACOS
            setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
            const auto preferences = CapturePreferences::load();
            picture_->pinBorder = preferences.pinBorder;
            picture_->setMouseTracking(true);
            cropZoomMode_ = preferences.pinWheel == CapturePreferences::PinWheel::Crop;
            opacityWheel_ = preferences.pinWheel == CapturePreferences::PinWheel::Opacity;
            pinStatusTimer_.setSingleShot(true);
            pinStatusTimer_.setInterval(800);
            connect(&pinStatusTimer_, &QTimer::timeout, this, [this] {
                picture_->pinPillText.clear();
                picture_->update();
            });
            layout->addWidget(picture_);
            const auto work = workAreaAt(screenRegion.center().toPoint());
            baseSize_ = screenRegion.size().toSize();
            if (preferences.pinAutoFit && (baseSize_.width() > work.width() || baseSize_.height() > work.height())) {
                baseSize_.scale(work.size(), Qt::KeepAspectRatio);
            }
            refresh();
            placePin(screenRegion.topLeft().toPoint(), work);
        } else if (reviewing()) {
            buildLongReview(*layout);
        } else {
            buildEditor(*layout);
        }
        new QShortcut(QKeySequence::Copy, this, [this] { copy(); });
        new QShortcut(QKeySequence::Save, this, [this] {
            if (merge_ && pages_->currentWidget() == merge_) merge_->save();
            else chooseFile(true);
        });
        if (pinned()) {
            new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] {
                if (dismissPinOcr()) return;
                if (pinEditing_) {
                    setPinEditing(false, false);
                    return;
                }
                close();
            });
        }
    }

    ~ImageWorkspace() override
    {
        leavePinFocus();
        if (pinEditBar_) pinEditBar_->deleteLater();
        if (pinEditOptions_) pinEditOptions_->deleteLater();
        delete canvas_;
    }

protected:
    void closeEvent(QCloseEvent* event) override
    {
        dismissPinOcr();
        setPinEditing(false, false);
        leavePinFocus();
        QWidget::closeEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (!pinned()) return;
        QList<PopupMenu::Item> items;
        items.append({.text = QStringLiteral("复制图片"), .action = [this] { copy(); }});
        items.append({.text = QStringLiteral("保存图片"), .action = [this] { chooseFile(true); }});
        items.append({.text = QStringLiteral("识别文字"), .action = [this] { startPinOcr(); }});
        items.append({.text = QStringLiteral("原位编辑"), .action = [this] {
            if (thumbnailRestore_) toggleThumbnail(rect().center());
            setPinEditing(!pinEditing_, true);
        }});
        items.append({.text = QStringLiteral("在图片编辑器中打开"), .action = [this] { showImageEditor(document_.renderedImage()); }});
        items.append({.separator = true});
        items.append({.text = QStringLiteral("变换"), .submenu = {
            {.text = QStringLiteral("向左旋转 90°"), .action = [this] { transformPin([this] { return document_.rotateCounterClockwise(); }); }},
            {.text = QStringLiteral("向右旋转 90°"), .action = [this] { transformPin([this] { return document_.rotateClockwise(); }); }},
            {.text = QStringLiteral("水平翻转"), .action = [this] { transformPin([this] { return document_.flipHorizontally(); }); }},
            {.text = QStringLiteral("垂直翻转"), .action = [this] { transformPin([this] { return document_.flipVertically(); }); }},
        }});
        items.append({.text = QStringLiteral("缩略图"), .checkable = true, .checked = thumbnailRestore_.has_value(),
                      .action = [this] { toggleThumbnail(rect().center()); }});
        items.append({.text = QStringLiteral("专注模式"), .checkable = true, .checked = focusedPin_ == this,
                      .action = [this] { setPinFocus(focusedPin_ != this); }});
        items.append({.text = QStringLiteral("置顶"), .checkable = true, .checked = windowFlags().testFlag(Qt::WindowStaysOnTopHint),
                      .action = [this] { setPinOnTop(!windowFlags().testFlag(Qt::WindowStaysOnTopHint)); }});
        items.append({.text = QStringLiteral("锁定位置"), .checkable = true, .checked = picture_->pinLocked,
                      .action = [this] {
            picture_->pinLocked = !picture_->pinLocked;
            picture_->update();
        }});
        items.append({.text = QStringLiteral("显示边框"), .checkable = true, .checked = picture_->pinBorder,
                      .action = [this] {
            picture_->pinBorder = !picture_->pinBorder;
            picture_->update();
        }});
        items.append({.separator = true});
        items.append({.text = QStringLiteral("不透明度"), .slider = true,
                      .sliderMin = 10, .sliderMax = 100, .sliderValue = qBound(10, qRound(windowOpacity() * 100), 100),
                      .sliderSuffix = QStringLiteral("%"),
                      .onSlide = [this](int percent) {
            setWindowOpacity(percent / 100.0);
            showPinPill(QStringLiteral("透明度 %1%").arg(percent));
        }});
        items.append({.text = QStringLiteral("缩放模式"), .submenu = {
            {.text = QStringLiteral("直接缩放"), .checkable = true, .checked = !cropZoomMode_,
             .action = [this] { setCropZoomMode(false); }},
            {.text = QStringLiteral("裁切缩放"), .checkable = true, .checked = cropZoomMode_,
             .action = [this] { setCropZoomMode(true); }},
        }});
        items.append({.separator = true});
        items.append({.text = QStringLiteral("关闭贴图"), .action = [this] { close(); }});

        auto* menu = PopupMenu::popup(std::move(items), event->globalPos(), this);
        menu->setObjectName(QStringLiteral("pinnedImageMenu"));
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (imageScroll_ && watched == imageScroll_->viewport() && event->type() == QEvent::Resize) {
            refreshImageView();
        }
        if (watched != picture_) return QWidget::eventFilter(watched, event);
        if (pinned()) return pinEvent(event);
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

private:
    bool pinned() const { return mode_ == Mode::Pin; }
    bool reviewing() const { return mode_ == Mode::LongCapture; }
    bool singleActive() const { return pages_ && pages_->currentWidget() == single_; }
    bool collageActive() const { return collage_ && pages_->currentWidget() == collage_; }

    bool pinEvent(QEvent* event)
    {
        if (pinEditing_ && canvas_) {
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
        switch (event->type()) {
        case QEvent::Enter:
            if (!thumbnailRestore_) {
                picture_->pinChromeVisible = true;
                picture_->update();
            }
            return false;
        case QEvent::Leave:
            if (picture_->pinChromeVisible || picture_->pinHover != WorkspacePicture::PinHover::None) {
                picture_->pinChromeVisible = false;
                picture_->pinHover = WorkspacePicture::PinHover::None;
                picture_->unsetCursor();
                picture_->update();
            }
            return false;
        case QEvent::Wheel:
            return zoomPin(*static_cast<QWheelEvent*>(event));
        case QEvent::MouseButtonPress: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton) return false;
            const auto hit = picture_->hitPinButton(mouse->position());
            if (hit == WorkspacePicture::PinHover::Lock) {
                picture_->pinLocked = !picture_->pinLocked;
                picture_->update();
                return true;
            }
            if (hit == WorkspacePicture::PinHover::Edit) {
                setPinEditing(true, true);
                return true;
            }
            if (hit == WorkspacePicture::PinHover::Close) {
                close();
                return true;
            }
            if (picture_->pinLocked) return true;
            pinResizeEdges_ = (!thumbnailRestore_ && !cropZoomMode_) ? pinEdgeAt(mouse->position()) : Qt::Edges{};
            if (pinResizeEdges_) {
                pinResizeOrigin_ = mouse->globalPosition().toPoint();
                pinResizeStartZoom_ = zoom_;
                pinResizeStartRect_ = geometry();
                return true;
            }
            dragOffset_ = mouse->globalPosition().toPoint() - pos();
            return true;
        }
        case QEvent::MouseMove: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (!mouse->buttons().testFlag(Qt::LeftButton)) {
                if (!thumbnailRestore_) {
                    picture_->pinChromeVisible = true;
                    const auto hit = picture_->hitPinButton(mouse->position());
                    if (hit != picture_->pinHover) {
                        picture_->pinHover = hit;
                        picture_->update();
                    }
                    if (hit != WorkspacePicture::PinHover::None) {
                        picture_->setCursor(Qt::PointingHandCursor);
                    } else if (!picture_->pinLocked && !cropZoomMode_) {
                        const auto edges = pinEdgeAt(mouse->position());
                        if ((edges.testFlag(Qt::LeftEdge) && edges.testFlag(Qt::TopEdge))
                            || (edges.testFlag(Qt::RightEdge) && edges.testFlag(Qt::BottomEdge))) {
                            picture_->setCursor(Qt::SizeFDiagCursor);
                        } else if ((edges.testFlag(Qt::RightEdge) && edges.testFlag(Qt::TopEdge))
                                   || (edges.testFlag(Qt::LeftEdge) && edges.testFlag(Qt::BottomEdge))) {
                            picture_->setCursor(Qt::SizeBDiagCursor);
                        } else if (edges.testFlag(Qt::LeftEdge) || edges.testFlag(Qt::RightEdge)) {
                            picture_->setCursor(Qt::SizeHorCursor);
                        } else if (edges.testFlag(Qt::TopEdge) || edges.testFlag(Qt::BottomEdge)) {
                            picture_->setCursor(Qt::SizeVerCursor);
                        } else {
                            picture_->setCursor(Qt::SizeAllCursor);
                        }
                    } else {
                        picture_->unsetCursor();
                    }
                }
                return false;
            }
            if (picture_->pinLocked) return true;
            if (pinResizeEdges_) {
                const QPoint delta = mouse->globalPosition().toPoint() - pinResizeOrigin_;
                qreal scaleDelta = 0;
                if (pinResizeEdges_.testFlag(Qt::RightEdge)) scaleDelta = qreal(delta.x()) / qMax(1, baseSize_.width());
                else if (pinResizeEdges_.testFlag(Qt::LeftEdge)) scaleDelta = qreal(-delta.x()) / qMax(1, baseSize_.width());
                else if (pinResizeEdges_.testFlag(Qt::BottomEdge)) scaleDelta = qreal(delta.y()) / qMax(1, baseSize_.height());
                else if (pinResizeEdges_.testFlag(Qt::TopEdge)) scaleDelta = qreal(-delta.y()) / qMax(1, baseSize_.height());
                zoom_ = qBound(0.1, pinResizeStartZoom_ + scaleDelta, 10.0);
                refreshPin();
                showPinPill(QStringLiteral("%1%").arg(qRound(zoom_ * 100)));
                return true;
            }
            move(mouse->globalPosition().toPoint() - dragOffset_);
            return true;
        }
        case QEvent::MouseButtonRelease:
            pinResizeEdges_ = {};
            return false;
        case QEvent::MouseButtonDblClick: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton) return false;
            if (picture_->hitPinButton(mouse->position()) != WorkspacePicture::PinHover::None) return true;
            if (CapturePreferences::load().pinCloseOnDoubleClick) close();
            else toggleThumbnail(mouse->position().toPoint());
            return true;
        }
        default:
            return false;
        }
    }

    Qt::Edges pinEdgeAt(QPointF pos) const
    {
        constexpr qreal edge = 6.0;
        Qt::Edges edges;
        if (pos.x() <= edge) edges |= Qt::LeftEdge;
        else if (pos.x() >= picture_->width() - edge) edges |= Qt::RightEdge;
        if (pos.y() <= edge) edges |= Qt::TopEdge;
        else if (pos.y() >= picture_->height() - edge) edges |= Qt::BottomEdge;
        return edges;
    }

    void showPinPill(const QString& text)
    {
        picture_->pinPillText = text;
        picture_->update();
        pinStatusTimer_.start();
    }

    template <typename Op>
    void transformPin(Op operation)
    {
        if (!operation()) return;
        const auto size = document_.image().deviceIndependentSize().toSize();
        baseSize_ = size;
        refreshPin();
    }

    void setPinEditing(bool editing, bool commit)
    {
        if (!pinned() || pinEditing_ == editing) return;
        if (editing) {
            dismissPinOcr();
            pinEditing_ = true;
            picture_->pinChromeVisible = false;
            picture_->pinHover = WorkspacePicture::PinHover::None;
            if (!pinEditBar_) {
                pinEditBar_ = new QFrame(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
                pinEditBar_->setObjectName(QStringLiteral("captureToolbar"));
                pinEditBar_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
                pinEditBar_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
                auto* row = new QHBoxLayout(pinEditBar_);
                row->setContentsMargins(8, 4, 8, 4);
                row->setSpacing(4);
                pinEditOptions_ = new QFrame(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
                pinEditOptions_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
                pinEditOptions_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
                canvas_ = new AnnotationCanvas(*picture_, document_.image(), document_.annotations(), *pinEditOptions_, false);
                const auto pinLayout = CapturePreferences::load().toolbarLayout(CaptureToolbar::Kind::Pin);
                canvas_->addToolButtons(*row, Qt::ToolButtonIconOnly, &pinLayout, true);
                auto* undoBtn = new QToolButton(pinEditBar_);
                undoBtn->setObjectName(QStringLiteral("pinEditUndo"));
                undoBtn->setDefaultAction(canvas_->undoAction());
                undoBtn->setFixedSize(32, 32);
                EditorChrome::icon(*undoBtn, L'\ue63f', 20, canvas_->undoAction());
                row->addWidget(undoBtn);
                auto* cancelBtn = new QToolButton(pinEditBar_);
                cancelBtn->setObjectName(QStringLiteral("pinEditCancel"));
                cancelBtn->setAccessibleName(QStringLiteral("取消贴图标注"));
                cancelBtn->setToolTip(cancelBtn->accessibleName());
                cancelBtn->setFixedSize(32, 32);
                cancelBtn->setIcon(snowAirIcon(L'\ue624', 20, QColor("#e84a4d")));
                connect(cancelBtn, &QToolButton::clicked, this, [this] { setPinEditing(false, false); });
                row->addWidget(cancelBtn);
                auto* doneBtn = new QToolButton(pinEditBar_);
                doneBtn->setObjectName(QStringLiteral("pinEditDone"));
                doneBtn->setAccessibleName(QStringLiteral("完成贴图标注"));
                doneBtn->setToolTip(doneBtn->accessibleName());
                doneBtn->setFixedSize(32, 32);
                doneBtn->setIcon(snowAirIcon(L'\ue616', 20, QColor("#24a749")));
                connect(doneBtn, &QToolButton::clicked, this, [this] { setPinEditing(false, true); });
                row->addWidget(doneBtn);
                connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] { placePinEditBars(); });
            }
            picture_->canvas = canvas_;
            canvas_->setViewport(QRectF(QPointF(), document_.image().deviceIndependentSize()), picture_->rect(), picture_->rect());
            canvas_->setTool(AnnotationTool::Rectangle);
            placePinEditBars();
            picture_->update();
        } else {
            pinEditing_ = false;
            if (canvas_) {
                canvas_->finishText(commit);
                if (!commit) {
                    canvas_->clear();
                } else if (document_.annotations().canUndo()) {
                    document_.setImage(document_.renderedImage());
                }
                canvas_->setTool(std::nullopt);
            }
            picture_->canvas = nullptr;
            if (pinEditBar_) pinEditBar_->hide();
            if (pinEditOptions_) pinEditOptions_->hide();
            refreshPin();
        }
    }

    void placePinEditBars()
    {
        if (!pinEditBar_ || !pinEditing_) return;
        pinEditBar_->adjustSize();
        const QRect work = workAreaAt(geometry().center());
        const int bx = qBound(work.left(), geometry().center().x() - pinEditBar_->width() / 2,
                              qMax(work.left(), work.right() - pinEditBar_->width() + 1));
        int by = geometry().bottom() + 8;
        if (by + pinEditBar_->height() > work.bottom()) by = geometry().top() - 8 - pinEditBar_->height();
        pinEditBar_->move(bx, qBound(work.top(), by, qMax(work.top(), work.bottom() - pinEditBar_->height() + 1)));
        pinEditBar_->show();
        pinEditBar_->raise();
        if (pinEditOptions_ && canvas_ && canvas_->hasOptions()) {
            canvas_->fitOptions(work.width());
            const int ox = qBound(work.left(), bx, qMax(work.left(), work.right() - pinEditOptions_->width() + 1));
            int oy = pinEditBar_->geometry().bottom() + 4;
            if (oy + pinEditOptions_->height() > work.bottom()) oy = pinEditBar_->geometry().top() - 4 - pinEditOptions_->height();
            pinEditOptions_->move(ox, qBound(work.top(), oy, qMax(work.top(), work.bottom() - pinEditOptions_->height() + 1)));
            pinEditOptions_->show();
            pinEditOptions_->raise();
        } else if (pinEditOptions_) {
            pinEditOptions_->hide();
        }
    }

    void startPinOcr()
    {
        if (!pinned() || document_.image().isNull()) return;
        if (pinOcr_) {
            dismissPinOcr();
            return;
        }
        auto* themes = ThemeManager::active();
        if (!themes) return;
        const auto preferences = CapturePreferences::load();
        const QImage img = document_.renderedImage();
        const QTransform toView = CoordinateMapper::between(QRectF(img.rect()), QRectF(picture_->rect()));
        pinOcr_ = new CaptureOcrView(*this, *themes, picture_->rect(), img, toView, preferences.ocrEngine);
        connect(pinOcr_, &CaptureOcrView::dismissRequested, this, [this] { dismissPinOcr(); });
        connect(pinOcr_, &CaptureOcrView::finishRequested, this, [this] { dismissPinOcr(); });
    }

    bool dismissPinOcr()
    {
        if (!pinOcr_) return false;
        auto* view = pinOcr_.data();
        pinOcr_.clear();
        view->hide();
        view->deleteLater();
        return true;
    }

    void placePin(QPoint position, QRect work)
    {
        move(qBound(work.left(), position.x(), qMax(work.left(), work.right() - width() + 1)),
             qBound(work.top(), position.y(), qMax(work.top(), work.bottom() - height() + 1)));
    }

    void toggleThumbnail(QPoint anchor)
    {
        const auto previous = std::exchange(thumbnailRestore_, std::nullopt);
        if (previous) {
            refreshPin();
            move(previous->topLeft());
        } else {
            const auto global = mapToGlobal(anchor);
            thumbnailRestore_ = geometry();
            refreshPin();
            placePin(global - rect().center(), workAreaAt(global));
        }
    }

    void setPinFocus(bool enabled)
    {
        if (!enabled) {
            leavePinFocus();
            return;
        }
        if (focusedPin_) focusedPin_->leavePinFocus();
        focusedPin_ = this;
        for (auto* pin : visiblePinnedImages()) {
            if (pin == this) continue;
            hiddenPins_.append(pin);
            pin->hide();
        }
    }

    void leavePinFocus()
    {
        if (focusedPin_ != this) return;
        focusedPin_ = nullptr;
        const auto hidden = std::exchange(hiddenPins_, {});
        if (QCoreApplication::closingDown()) return;
        for (const auto& pin : hidden) {
            if (pin) pin->show();
        }
    }

    void setPinOnTop(bool enabled)
    {
        const auto previous = geometry();
        const auto opacity = windowOpacity();
#ifdef Q_OS_MACOS
        // A Qt::Tool is an NSPanel, which floats even without WindowStaysOnTopHint.
        setWindowFlags(Qt::FramelessWindowHint
            | (enabled ? Qt::Tool | Qt::WindowStaysOnTopHint : Qt::WindowFlags(Qt::Window)));
#else
        setWindowFlag(Qt::WindowStaysOnTopHint, enabled);
#endif
        setGeometry(previous);
        setWindowOpacity(opacity);
        show();
    }

    void setCropZoomMode(bool crop)
    {
        opacityWheel_ = false;
        if (cropZoomMode_ == crop) return;
        cropZoomMode_ = crop;
        cropZoom_ = 1;
        refreshPin();
    }

    bool zoomPin(const QWheelEvent& wheel)
    {
        const auto angle = wheel.angleDelta().y();
        const auto steps = angle ? angle / 120.0 : wheel.pixelDelta().y() / 40.0;
        if (steps == 0) return false;
        if (opacityWheel_) {
            setWindowOpacity(qBound(0.1, windowOpacity() + steps * 0.05, 1.0));
            showPinPill(QStringLiteral("透明度 %1%").arg(qRound(windowOpacity() * 100)));
            return true;
        }
        if (thumbnailRestore_) return true;
        const auto factor = std::pow(1.1, steps);
        if (cropZoomMode_) {
            cropZoom_ = qBound(1.0, cropZoom_ * factor, 10.0);
            refreshPin();
            showPinPill(QStringLiteral("%1%").arg(qRound(cropZoom_ * 100)));
        } else {
            const auto before = picture_->rect();
            const auto origin = pos();
            zoom_ = qBound(0.1, zoom_ * factor, 10.0);
            refreshPin();
            const auto after = CoordinateMapper::between(before, picture_->rect()).map(wheel.position());
            move(origin + (wheel.position() - after).toPoint());
            showPinPill(QStringLiteral("%1%").arg(qRound(zoom_ * 100)));
        }
        return true;
    }

    void refreshPin()
    {
        const bool thumbnail = thumbnailRestore_.has_value();
        const auto size = thumbnail ? QSize(50, 50) : (baseSize_ * zoom_).expandedTo(QSize(1, 1));
        auto preview = document_.image();
        if (thumbnail || cropZoomMode_) {
            const auto crop = CoordinateMapper::centeredCrop(preview.size(), size, thumbnail ? 1 : cropZoom_);
            if (crop != preview.rect()) preview = CoordinateMapper::cropImage(preview, crop, preview.rect());
        }
        preview = preview.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        preview.setDevicePixelRatio(1);
        picture_->setPixmap(QPixmap::fromImage(std::move(preview)));
        picture_->setFixedSize(size);
        setFixedSize(size);
    }

    void buildEditor(QVBoxLayout& outer)
    {
        auto* deck = new QGridLayout;
        deck->setContentsMargins(0, 0, 0, 0);
        outer.addLayout(deck, 1);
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
        connect(canvas_, &AnnotationCanvas::changed, this, &ImageWorkspace::updateUndo);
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
        undo_ = make(*annotationTools, QStringLiteral("撤销"), &ImageWorkspace::undo);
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
        copyButton_ = make(*actions, QStringLiteral("复制"), &ImageWorkspace::copy);
        saveButton_ = make(*actions, QStringLiteral("保存"), [this] { chooseFile(true); });
        saveButton_->setProperty("editorPrimary", true);
        saveButton_->setToolTip(QStringLiteral("保存图片"));

        collage_ = new CollageWorkspace(pages_);
        pages_->addWidget(collage_);
        merge_ = new DocumentMergeWorkspace(pages_);
        pages_->addWidget(merge_);
        connect(merge_, &DocumentMergeWorkspace::closeRequested, this, &QWidget::close);
        connect(collage_, &CollageWorkspace::copyRequested, this, &ImageWorkspace::copy);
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
        resize(1040, 720);
        setMinimumSize(920, 620);
        refresh();
    }

    void addAnnotationView(QVBoxLayout& layout)
    {
        auto* annotationBar = new QWidget(layout.parentWidget());
        auto* tools = new QHBoxLayout(annotationBar);
        tools->setContentsMargins(0, 0, 0, 0);
        auto* options = new QFrame(layout.parentWidget());
        canvas_ = new AnnotationCanvas(*picture_, document_.image(), document_.annotations(), *options);
        canvas_->addToolButtons(*tools);
        picture_->canvas = canvas_;
        picture_->setFocusPolicy(Qt::StrongFocus);
        tools->addStretch();
        layout.addWidget(annotationBar);
        layout.addWidget(options);
        connect(canvas_, &AnnotationCanvas::changed, this, &ImageWorkspace::updateUndo);

        auto* scroll = new QScrollArea;
        if (reviewing()) scroll->setObjectName(QStringLiteral("longCaptureScroll"));
        scroll->setAlignment(reviewing() ? Qt::AlignHCenter | Qt::AlignTop : Qt::AlignCenter);
        scroll->setWidget(picture_);
        layout.addWidget(scroll, 1);
        status_ = new QLabel;
        layout.addWidget(status_);
    }

    void buildLongReview(QVBoxLayout& layout)
    {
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
        add("longReviewCopy", QStringLiteral("复制长图"), &ImageWorkspace::copy);
        add("longReviewSave", QStringLiteral("保存图片"), [this] { chooseFile(true); });
        add("longReviewEditor", QStringLiteral("打开编辑器"), [this] {
            if (canvas_->dragging()) return;
            canvas_->finishText();
            (new ImageWorkspace(document_, Mode::Editor))->show();
            close();
        });
        layout.addLayout(tools);
        addAnnotationView(layout);
        connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] { picture_->setCursor(canvas_->cursor()); });
        new QShortcut(QKeySequence::Undo, this, [this] { canvas_->undo(); });
        resize(730, 650);
        refresh();
    }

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
        if (pinned()) {
            refreshPin();
            return;
        }
        refreshImageView();
        const auto& image = document_.image();
        if (!reviewing()) {
            qrScanner_.invalidate();
            qrCard_->setResults({});
            for (auto* button : {cropButton_, rotate_, flip_, ocr_, qrScan_, copyButton_, saveButton_}) {
                button->setEnabled(!image.isNull());
            }
            imageSize_->setText(image.isNull() ? QStringLiteral("—") : QStringLiteral("%1 × %2 px").arg(image.width()).arg(image.height()));
        }
        updateUndo();
        status_->setText(!reviewing() || image.isNull() ? QString{} : QStringLiteral("%1 × %2").arg(image.width()).arg(image.height()));
    }

    void refreshImageView()
    {
        const auto& image = document_.image();
        if (image.isNull()) {
            picture_->setText(QStringLiteral("打开图片以开始编辑"));
            picture_->setFixedSize(280, 150);
        } else {
            QSize size = reviewing() ? image.deviceIndependentSize().toSize() : image.size();
            const QSize limit = reviewing() ? QSize(640, size.height()) : fitImage_
                ? (imageScroll_->viewport()->size() - QSize(24, 24)).expandedTo(QSize(140, 110)) : QSize(8192, 8192);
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
        if (collageActive()) {
            if (ExportService::copyImage(collage_->renderedImage())) collage_->showStatus(QStringLiteral("已复制拼图"));
        } else if (!pages_ || singleActive()) {
            const bool copied = ExportService::copyImage(renderedImage());
            if (copied && reviewing()) status_->setText(QStringLiteral("长图已复制"));
        }
    }

    void undo()
    {
        if (document_.undo()) refresh();
    }

    void chooseFile(bool save)
    {
        if (pages_ && !singleActive() && !collageActive()) return;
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
                    else if (status_) status_->setText(message);
                    else if (!saved) picture_->setToolTip(message);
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

    ImageEditDocument document_;
    const Mode mode_;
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
    QrResultCard* qrCard_ = nullptr;
    QrCodeService qrScanner_{this};
    QRubberBand* cropBand_ = nullptr;
    QSize baseSize_;
    QPoint dragOffset_;
    QPoint cropStart_;
    qreal zoom_ = 1;
    qreal cropZoom_ = 1;
    std::optional<QRect> thumbnailRestore_;
    bool cropZoomMode_ = false;
    bool opacityWheel_ = false;
    bool pinEditing_ = false;
    Qt::Edges pinResizeEdges_;
    QPoint pinResizeOrigin_;
    qreal pinResizeStartZoom_ = 1.0;
    QRect pinResizeStartRect_;
    QTimer pinStatusTimer_;
    QPointer<QFrame> pinEditBar_;
    QPointer<QFrame> pinEditOptions_;
    QPointer<CaptureOcrView> pinOcr_;
    inline static ImageWorkspace* focusedPin_ = nullptr;
    QList<QPointer<QWidget>> hiddenPins_;
    bool cropping_ = false;
};

} // namespace

void showPinnedImage(QImage image, QRectF screenRegion)
{
    if (!image.isNull()) ImageWorkspace::showPin(std::move(image), screenRegion);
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
    (new ImageWorkspace(ImageEditDocument(std::move(image)), ImageWorkspace::Mode::Editor))->show();
}

void showLongCaptureReview(QImage image)
{
    (new ImageWorkspace(ImageEditDocument(std::move(image)), ImageWorkspace::Mode::LongCapture))->show();
}

void paintPinnedImage(QPainter& painter, QRectF bounds, const QPixmap& image, const CapturePreferences& preferences)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    const qreal radius = preferences.pinBorder ? preferences.pinBorderRadius : 0;
    clip.addRoundedRect(bounds, radius, radius);
    painter.setClipPath(clip);
    painter.drawPixmap(bounds.toRect(), image);
    painter.setClipping(false);
    if (preferences.pinBorder && preferences.pinBorderWidth > 0) {
        const qreal inset = preferences.pinBorderWidth / 2.0;
        painter.setPen(QPen(preferences.pinBorderColor, preferences.pinBorderWidth));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds.adjusted(inset, inset, -inset, -inset), qMax(0.0, radius - inset), qMax(0.0, radius - inset));
    }
    painter.restore();
}
