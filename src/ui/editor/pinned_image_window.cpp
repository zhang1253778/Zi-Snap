#include "pinned_image_window.h"

#include "annotation/annotation_canvas.h"
#include "common/popup_menu.h"
#include "config/capture_preferences.h"
#include "editor/editor_chrome.h"
#include "editor/editor_image_files.h"
#include "editor/image_workspace.h"
#include "editor/workspace_picture.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "platform/screen_capture.h"
#include "text/capture_ocr_view.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <utility>

namespace {

constexpr int kPinShadowMargin = 20;
const QColor kDefaultPinShadowColor{0, 0, 0, 96};

QRect workAreaAt(QPoint point)
{
    const auto* screen = QApplication::screenAt(point);
    return (screen ? screen : QApplication::primaryScreen())->availableGeometry();
}

} // namespace

void PinnedImageWindow::open(QImage image, QRectF screenRegion)
{
    auto* pin = new PinnedImageWindow(ImageEditDocument(std::move(image)), screenRegion);
    pin->show();
    setWindowShadowEnabled(*pin, false);
    if (CapturePreferences::load().pinAutoOcr) {
        QTimer::singleShot(0, pin, [pin] { pin->startPinOcr(); });
    }
}

PinnedImageWindow::PinnedImageWindow(ImageEditDocument document, QRectF screenRegion)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      document_(std::move(document))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    setWindowTitle(QStringLiteral("Zi-Snap · 贴图"));
    setObjectName(QStringLiteral("pinnedImage"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    picture_ = new WorkspacePicture(this);
    picture_->installEventFilter(this);

    const auto preferences = CapturePreferences::load();
    const auto screenshotShadow = CapturePreferences::loadScreenshotShadow();
    pinShadow_.enabled = true;
    pinShadow_.color = screenshotShadow.enabled ? screenshotShadow.color : kDefaultPinShadowColor;
    picture_->pinBorder = preferences.pinBorder;
    picture_->pinShadowEnabled = pinShadow_.enabled;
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
    refreshPin();
    placePin(screenRegion.topLeft().toPoint() - QPoint(shadowMargin(), shadowMargin()), work);

    new QShortcut(QKeySequence::Copy, this, [this] { copy(); });
    new QShortcut(QKeySequence::Save, this, [this] { save(); });
    new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] {
        if (dismissPinOcr()) return;
        if (pinEditing_) {
            setPinEditing(false, false);
            return;
        }
        close();
    });
}

PinnedImageWindow::~PinnedImageWindow()
{
    leavePinFocus();
    if (pinEditBar_) pinEditBar_->deleteLater();
    if (pinEditOptions_) pinEditOptions_->deleteLater();
    delete canvas_;
}

void PinnedImageWindow::paintEvent(QPaintEvent*)
{
    if (!pinShadow_.enabled || thumbnailRestore_) return;
    QPainter painter(this);
    const int radius = picture_->pinBorder ? CapturePreferences::load().pinBorderRadius : 0;
    ExportService::paintSelectionShadow(painter, QRectF(picture_->geometry()), radius, pinShadow_.color);
}

void PinnedImageWindow::closeEvent(QCloseEvent* event)
{
    dismissPinOcr();
    setPinEditing(false, false);
    leavePinFocus();
    QWidget::closeEvent(event);
}

void PinnedImageWindow::contextMenuEvent(QContextMenuEvent* event)
{
    QList<PopupMenu::Item> items;
    items.append({.text = QStringLiteral("复制图片"), .action = [this] { copy(); }});
    items.append({.text = QStringLiteral("保存图片"), .action = [this] { save(); }});
    items.append({.text = QStringLiteral("识别文字"), .action = [this] { startPinOcr(); }});
    items.append({.text = QStringLiteral("原位编辑"), .action = [this] {
        if (thumbnailRestore_) toggleThumbnail(picture_->rect().center());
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
                  .action = [this] { toggleThumbnail(picture_->rect().center()); }});
    items.append({.text = QStringLiteral("专注模式"), .checkable = true, .checked = focusedPin_ == this,
                  .action = [this] { setPinFocus(focusedPin_ != this); }});
    items.append({.text = QStringLiteral("置顶"), .checkable = true, .checked = windowFlags().testFlag(Qt::WindowStaysOnTopHint),
                  .action = [this] { setPinOnTop(!windowFlags().testFlag(Qt::WindowStaysOnTopHint)); }});
    items.append({.text = QStringLiteral("锁定位置"), .checkable = true, .checked = picture_->pinLocked,
                  .action = [this] {
        picture_->pinLocked = !picture_->pinLocked;
        picture_->update();
    }});
    items.append({.text = QStringLiteral("显示阴影"), .checkable = true, .checked = pinShadow_.enabled,
                  .action = [this] { setPinShadow(!pinShadow_.enabled); }});
    items.append({.text = QStringLiteral("显示边框"), .checkable = true, .checked = picture_->pinBorder,
                  .action = [this] {
        picture_->pinBorder = !picture_->pinBorder;
        picture_->update();
        update();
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

bool PinnedImageWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != picture_) return QWidget::eventFilter(watched, event);
    return handlePictureEvent(event);
}

bool PinnedImageWindow::handlePictureEvent(QEvent* event)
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
        if (hit == WorkspacePicture::PinHover::Shadow) {
            setPinShadow(!pinShadow_.enabled);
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
        if (thumbnailRestore_) toggleThumbnail(mouse->position().toPoint());
        else if (CapturePreferences::load().pinCloseOnDoubleClick) close();
        else toggleThumbnail(mouse->position().toPoint());
        return true;
    }
    default:
        return false;
    }
}

Qt::Edges PinnedImageWindow::pinEdgeAt(QPointF pos) const
{
    constexpr qreal edge = 6.0;
    Qt::Edges edges;
    if (pos.x() <= edge) edges |= Qt::LeftEdge;
    else if (pos.x() >= picture_->width() - edge) edges |= Qt::RightEdge;
    if (pos.y() <= edge) edges |= Qt::TopEdge;
    else if (pos.y() >= picture_->height() - edge) edges |= Qt::BottomEdge;
    return edges;
}

void PinnedImageWindow::showPinPill(const QString& text)
{
    picture_->pinPillText = text;
    picture_->update();
    pinStatusTimer_.start();
}

template <typename Op>
void PinnedImageWindow::transformPin(Op operation)
{
    if (!operation()) return;
    baseSize_ = document_.image().deviceIndependentSize().toSize();
    refreshPin();
}

void PinnedImageWindow::setPinEditing(bool editing, bool commit)
{
    if (pinEditing_ == editing) return;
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
        canvas_->resetDefaults();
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

void PinnedImageWindow::placePinEditBars()
{
    if (!pinEditBar_ || !pinEditing_) return;
    pinEditBar_->adjustSize();
    const QRect imageRect(mapToGlobal(picture_->pos()), picture_->size());
    const QRect work = workAreaAt(imageRect.center());
    const int bx = qBound(work.left(), imageRect.center().x() - pinEditBar_->width() / 2,
                          qMax(work.left(), work.right() - pinEditBar_->width() + 1));
    int by = imageRect.bottom() + 8;
    if (by + pinEditBar_->height() > work.bottom()) by = imageRect.top() - 8 - pinEditBar_->height();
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

void PinnedImageWindow::startPinOcr()
{
    if (document_.image().isNull()) return;
    if (pinOcr_) {
        dismissPinOcr();
        return;
    }
    auto* themes = ThemeManager::active();
    if (!themes) return;
    const auto preferences = CapturePreferences::load();
    const QImage img = document_.renderedImage();
    const QTransform toView = CoordinateMapper::between(QRectF(img.rect()), QRectF(picture_->geometry()));
    pinOcr_ = new CaptureOcrView(*this, *themes, picture_->geometry(), img, toView, preferences.ocrEngine);
    connect(pinOcr_, &CaptureOcrView::dismissRequested, this, [this] { dismissPinOcr(); });
    connect(pinOcr_, &CaptureOcrView::finishRequested, this, [this] { dismissPinOcr(); });
}

bool PinnedImageWindow::dismissPinOcr()
{
    if (!pinOcr_) return false;
    auto* view = pinOcr_.data();
    pinOcr_.clear();
    view->hide();
    view->deleteLater();
    return true;
}

void PinnedImageWindow::placePin(QPoint position, QRect work)
{
    move(qBound(work.left(), position.x(), qMax(work.left(), work.right() - width() + 1)),
         qBound(work.top(), position.y(), qMax(work.top(), work.bottom() - height() + 1)));
}

void PinnedImageWindow::toggleThumbnail(QPoint anchor)
{
    const auto previous = std::exchange(thumbnailRestore_, std::nullopt);
    if (previous) {
        refreshPin();
        move(previous->topLeft() - QPoint(shadowMargin(), shadowMargin()));
    } else {
        const auto global = picture_->mapToGlobal(anchor);
        thumbnailRestore_ = QRect(mapToGlobal(picture_->pos()), picture_->size());
        refreshPin();
        placePin(global - rect().center(), workAreaAt(global));
    }
}

int PinnedImageWindow::shadowMargin() const
{
    return (pinShadow_.enabled && !thumbnailRestore_) ? kPinShadowMargin : 0;
}

void PinnedImageWindow::setPinShadow(bool enabled)
{
    if (pinShadow_.enabled == enabled) return;
    const QPoint pictureTopLeft = mapToGlobal(picture_->pos());
    pinShadow_.enabled = enabled;
    picture_->pinShadowEnabled = enabled;
    refreshPin();
    move(pictureTopLeft - QPoint(shadowMargin(), shadowMargin()));
    update();
    picture_->update();
    showPinPill(enabled ? QStringLiteral("阴影已开启") : QStringLiteral("阴影已关闭"));
}

void PinnedImageWindow::setPinFocus(bool enabled)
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

void PinnedImageWindow::leavePinFocus()
{
    if (focusedPin_ != this) return;
    focusedPin_ = nullptr;
    const auto hidden = std::exchange(hiddenPins_, {});
    if (QCoreApplication::closingDown()) return;
    for (const auto& pin : hidden) {
        if (pin) pin->show();
    }
}

void PinnedImageWindow::setPinOnTop(bool enabled)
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
    setWindowShadowEnabled(*this, false);
}

void PinnedImageWindow::setCropZoomMode(bool crop)
{
    opacityWheel_ = false;
    if (cropZoomMode_ == crop) return;
    cropZoomMode_ = crop;
    cropZoom_ = 1;
    refreshPin();
}

bool PinnedImageWindow::zoomPin(const QWheelEvent& wheel)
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

void PinnedImageWindow::refreshPin()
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
    const int margin = shadowMargin();
    if (auto* box = layout()) box->setContentsMargins(margin, margin, margin, margin);
    setFixedSize(size + QSize(margin * 2, margin * 2));
    if (isVisible()) setWindowShadowEnabled(*this, false);
}

QImage PinnedImageWindow::renderedImage()
{
    if (canvas_) {
        if (canvas_->dragging()) return {};
        canvas_->finishText();
    }
    return document_.renderedImage();
}

void PinnedImageWindow::copy()
{
    ExportService::copyImage(renderedImage());
}

void PinnedImageWindow::save()
{
    if (document_.image().isNull() || (canvas_ && canvas_->dragging())) return;
    auto* dialog = EditorImageFiles::imageSaveDialog(*this, QStringLiteral("保存图片"),
        CapturePreferences::loadOutput(CaptureOutputKind::Screenshot));
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) {
        const auto preferences = CapturePreferences::load();
        const bool saved = ExportService::saveImage(path, renderedImage(), preferences,
                                                    {.cornerRadius = preferences.screenshotCornerRadius});
        if (!saved) picture_->setToolTip(QStringLiteral("无法保存图片"));
    });
    dialog->open();
}
