#include "pinned_image_window.h"

#include "annotation/annotation_canvas.h"
#include "annotation/annotation_popovers.h"
#include "common/popup_menu.h"
#include "common/ui_helpers.h"
#include "config/app_logger.h"
#include "config/capture_preferences.h"
#include "editor/editor_chrome.h"
#include "editor/editor_image_files.h"
#include "editor/image_workspace.h"
#include "editor/workspace_picture.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "overlay/capture_toolbar_widgets.h"
#include "platform/screen_capture.h"
#include "text/capture_ocr_view.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <utility>

namespace {

constexpr int kPinShadowMargin = 20;
const QColor kDefaultPinShadowColor{0, 0, 0, 96};

} // namespace

void PinnedImageWindow::open(QImage image, QRectF screenRegion)
{
    ImageEditDocument document(std::move(image));
    document.setHistoryMemoryBudget(64LL * 1024 * 1024);
    auto* pin = new PinnedImageWindow(std::move(document), screenRegion);
    pin->show();
#ifdef Q_OS_WIN
    // Complete the handoff from the capture overlay before the first drag.
    pin->raise();
    pin->activateWindow();
#endif
    setWindowShadowEnabled(*pin, false);
    if (CapturePreferences::current().pinAutoOcr) {
        QTimer::singleShot(0, pin, [pin] { pin->startPinOcr(); });
    }
}

PinnedImageWindow::PinnedImageWindow(ImageEditDocument document, QRectF screenRegion)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      document_(std::move(document))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);
#ifndef Q_OS_WIN
    setAttribute(Qt::WA_ShowWithoutActivating);
#endif
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    setWindowTitle(QStringLiteral("Zi-Snap · 贴图"));
    setObjectName(QStringLiteral("pinnedImage"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    picture_ = new WorkspacePicture(this);
    picture_->installEventFilter(this);

    const auto preferences = CapturePreferences::current();
    const auto screenshotShadow = CapturePreferences::currentScreenshotShadow();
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

    const auto work = UiHelpers::screenWorkAreaFor(screenRegion.center().toPoint());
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
        if (dismissPinOpacityPopover()) return;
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
    if (pinOpacityPopover_) pinOpacityPopover_->deleteLater();
    if (pinEditBar_) pinEditBar_->deleteLater();
    if (pinEditOptions_) pinEditOptions_->deleteLater();
    delete canvas_;
}

void PinnedImageWindow::paintEvent(QPaintEvent*)
{
    if (!pinShadow_.enabled || thumbnailRestore_) return;
    QPainter painter(this);
    const int radius = picture_->pinBorder ? CapturePreferences::current().pinBorderRadius : 0;
    ExportService::paintSelectionShadow(painter, QRectF(picture_->geometry()), radius, pinShadow_.color);
}

void PinnedImageWindow::closeEvent(QCloseEvent* event)
{
    dismissPinOcr();
    setPinEditing(false, false);
    leavePinFocus();
    document_.setImage({});
    if (picture_) picture_->clear();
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
                  .onSlide = [this](int percent) { setPinOpacityPercent(percent); }});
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

bool PinnedImageWindow::handlePinPress(const QMouseEvent& mouse)
{
    if (mouse.button() != Qt::LeftButton) return false;
    const auto hit = picture_->hitPinButton(mouse.position());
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
    pinResizeEdges_ = (!thumbnailRestore_ && !cropZoomMode_) ? pinEdgeAt(mouse.position()) : Qt::Edges{};
    if (pinResizeEdges_) {
        pinResizeOrigin_ = mouse.globalPosition().toPoint();
        pinResizeStartZoom_ = zoom_;
        return true;
    }
    dragOffset_ = mouse.globalPosition().toPoint() - pos();
    return true;
}

void PinnedImageWindow::updatePinHoverCursor(QPointF position)
{
    if (thumbnailRestore_) return;
    picture_->pinChromeVisible = true;
    const auto hit = picture_->hitPinButton(position);
    if (hit != picture_->pinHover) {
        picture_->pinHover = hit;
        picture_->update();
    }
    if (hit != WorkspacePicture::PinHover::None) {
        picture_->setCursor(Qt::PointingHandCursor);
    } else if (!picture_->pinLocked && !cropZoomMode_) {
        const auto edges = pinEdgeAt(position);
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

bool PinnedImageWindow::handlePinDrag(const QMouseEvent& mouse)
{
    if (picture_->pinLocked) return true;
    if (pinResizeEdges_) {
        const QPoint delta = mouse.globalPosition().toPoint() - pinResizeOrigin_;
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
#ifdef Q_OS_WIN
    if (dragOffset_) move(mouse.globalPosition().toPoint() - *dragOffset_);
#else
    move(mouse.globalPosition().toPoint() - dragOffset_);
#endif
    return true;
}

bool PinnedImageWindow::handlePictureEvent(QEvent* event)
{
    if (pinEditing_ && canvas_) return canvas_->handleMouseEvent(event);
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
    case QEvent::MouseButtonPress:
        return handlePinPress(*static_cast<QMouseEvent*>(event));
    case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!mouse->buttons().testFlag(Qt::LeftButton)) {
            updatePinHoverCursor(mouse->position());
            return false;
        }
        return handlePinDrag(*mouse);
    }
    case QEvent::MouseButtonRelease:
#ifdef Q_OS_WIN
        if (static_cast<QMouseEvent*>(event)->button() != Qt::LeftButton) return false;
        dragOffset_.reset();
#endif
        pinResizeEdges_ = {};
        return false;
    case QEvent::MouseButtonDblClick: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) return false;
        if (picture_->hitPinButton(mouse->position()) != WorkspacePicture::PinHover::None) return true;
        if (thumbnailRestore_) toggleThumbnail(mouse->position().toPoint());
        else if (CapturePreferences::current().pinCloseOnDoubleClick) close();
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
            pinEditBar_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
            pinEditBar_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
            pinEditBarLayout_ = CaptureToolbarWidgets::initialize(*pinEditBar_);

            pinEditOptions_ = new QFrame(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
            pinEditOptions_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
            pinEditOptions_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
            canvas_ = new AnnotationCanvas(*picture_, document_.image(), document_.annotations(), *pinEditOptions_, false);
            connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] {
                if (canvas_ && canvas_->tool()) dismissPinOpacityPopover();
                placePinEditBars();
            });
            if (auto* themes = ThemeManager::active()) {
                connect(themes, &ThemeManager::toolbarLayoutsChanged, this, &PinnedImageWindow::rebuildPinEditBar);
                connect(themes, &ThemeManager::themeChanged, this, [this] {
                    QTimer::singleShot(0, this, [this] { if (pinEditing_) placePinEditBars(); });
                });
            }
        }
        if (pinEditLayout_ != CapturePreferences::current().toolbarLayout(CaptureToolbar::Kind::Pin)) {
            rebuildPinEditBar();
        }
        if (pinEditShadow_) {
            const QSignalBlocker block(pinEditShadow_);
            pinEditShadow_->setChecked(pinShadow_.enabled);
        }
        dismissPinOpacityPopover();
        pinEditBarPos_.reset();
        picture_->canvas = canvas_;
        canvas_->setViewport(QRectF(QPointF(), document_.image().deviceIndependentSize()), picture_->rect(), picture_->rect());
        canvas_->resetDefaults();
        placePinEditBars();
        picture_->update();
    } else {
        pinEditing_ = false;
        dismissPinOpacityPopover();
        pinEditBarPos_.reset();
        if (canvas_) {
            canvas_->finishText(commit);
            if (!commit) {
                canvas_->clear();
            } else if (document_.annotations().hasRenderableAnnotations()) {
                document_.setImage(document_.renderedImage());
            } else {
                canvas_->clear();
            }
            canvas_->setTool(std::nullopt);
        }
        picture_->canvas = nullptr;
        if (pinEditBar_) pinEditBar_->hide();
        if (pinEditOptions_) pinEditOptions_->hide();
        refreshPin();
    }
}

void PinnedImageWindow::rebuildPinEditBar()
{
    if (!pinEditBar_ || !pinEditBarLayout_ || !canvas_) return;
    dismissPinOpacityPopover();
    pinEditShadow_ = nullptr;
    pinEditOpacity_ = nullptr;
    UiHelpers::clearLayout(pinEditBar_, true);

    auto* themes = ThemeManager::active();
    if (themes) {
        auto* grip = CaptureToolbarWidgets::dragHandle(*themes, *pinEditBar_, [this](QPoint position) {
            pinEditBarPos_ = position;
            placePinEditBars();
        });
        pinEditBarLayout_->addWidget(grip, 0, Qt::AlignVCenter);
    }

    const auto makeButton = [this, themes](CaptureToolbar::Item item, QAction* action = nullptr) {
        if (themes) {
            auto* button = CaptureToolbarWidgets::button(*themes, item, *pinEditBar_, action);
            pinEditBarLayout_->addWidget(button, 0, Qt::AlignVCenter);
            return button;
        }
        const auto& data = CaptureToolbar::entry(item);
        auto* button = new QToolButton(pinEditBar_);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(32, 32);
        button->setAccessibleName(data.name);
        button->setToolTip(data.name);
        if (action) button->setDefaultAction(action);
        EditorChrome::icon(*button, data.glyph, 20, action);
        pinEditBarLayout_->addWidget(button, 0, Qt::AlignVCenter);
        return button;
    };

    using CaptureToolbar::Item;
    pinEditLayout_ = CapturePreferences::current().toolbarLayout(CaptureToolbar::Kind::Pin);
    for (const auto item : pinEditLayout_) {
        const auto& data = CaptureToolbar::entry(item);
        if (data.annotation) {
            canvas_->addFloatingToolButton(*pinEditBarLayout_, item, true);
            continue;
        }
        switch (item) {
        case Item::PinShadow:
            pinEditShadow_ = makeButton(item);
            pinEditShadow_->setObjectName(QStringLiteral("pinEditShadow"));
            pinEditShadow_->setCheckable(true);
            pinEditShadow_->setChecked(pinShadow_.enabled);
            connect(pinEditShadow_, &QToolButton::toggled, this, [this](bool enabled) { setPinShadow(enabled); });
            break;
        case Item::PinOpacity:
            pinEditOpacity_ = makeButton(item);
            pinEditOpacity_->setObjectName(QStringLiteral("pinEditOpacity"));
            pinEditOpacity_->setCheckable(true);
            connect(pinEditOpacity_, &QToolButton::clicked, this, [this](bool checked) { togglePinOpacityPopover(checked); });
            break;
        case Item::Divider:
            pinEditBarLayout_->addWidget(CaptureToolbarWidgets::divider(*pinEditBar_), 0, Qt::AlignVCenter);
            break;
        case Item::Undo: {
            auto* undoBtn = makeButton(item, canvas_->undoAction());
            undoBtn->setObjectName(QStringLiteral("pinEditUndo"));
            break;
        }
        case Item::Cancel: {
            auto* cancelBtn = makeButton(item);
            cancelBtn->setObjectName(QStringLiteral("pinEditCancel"));
            cancelBtn->setAccessibleName(QStringLiteral("取消贴图标注"));
            cancelBtn->setToolTip(cancelBtn->accessibleName());
            connect(cancelBtn, &QToolButton::clicked, this, [this] { setPinEditing(false, false); });
            break;
        }
        case Item::PinDone: {
            auto* doneBtn = makeButton(item);
            doneBtn->setObjectName(QStringLiteral("pinEditDone"));
            doneBtn->setAccessibleName(QStringLiteral("完成贴图标注"));
            doneBtn->setToolTip(doneBtn->accessibleName());
            connect(doneBtn, &QToolButton::clicked, this, [this] { setPinEditing(false, true); });
            break;
        }
        default:
            break;
        }
    }
    if (pinEditing_) placePinEditBars();
}

void PinnedImageWindow::placePinEditBars()
{
    if (!pinEditBar_ || !pinEditing_) return;
    pinEditBar_->adjustSize();
    const QRect imageRect(mapToGlobal(picture_->pos()), picture_->size());
    const QRect work = UiHelpers::screenWorkAreaFor(pinEditBarPos_.value_or(imageRect.center()));
    const int maxX = qMax(work.left(), work.right() - pinEditBar_->width() + 1);
    const int maxY = qMax(work.top(), work.bottom() - pinEditBar_->height() + 1);
    int bx = qBound(work.left(), imageRect.center().x() - pinEditBar_->width() / 2, maxX);
    int by = imageRect.bottom() + 8;
    if (by + pinEditBar_->height() > work.bottom()) by = imageRect.top() - 8 - pinEditBar_->height();
    by = qBound(work.top(), by, maxY);
    if (pinEditBarPos_) {
        bx = qBound(work.left(), pinEditBarPos_->x(), maxX);
        by = qBound(work.top(), pinEditBarPos_->y(), maxY);
        pinEditBarPos_ = QPoint(bx, by);
    }
    pinEditBar_->move(bx, by);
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
    if (pinOpacityPopover_ && pinOpacityPopover_->isVisible() && pinEditOpacity_) {
        const QRect anchor(pinEditOpacity_->mapToGlobal(QPoint(0, 0)), pinEditOpacity_->size());
        pinOpacityPopover_->placeForAnchor(anchor, work, true, PopoverBubble::kDefaultGap);
        pinOpacityPopover_->raise();
    }
}

void PinnedImageWindow::togglePinOpacityPopover(bool open)
{
    if (!open || !pinEditOpacity_ || !pinEditBar_) {
        dismissPinOpacityPopover();
        return;
    }
    if (canvas_ && canvas_->tool()) canvas_->setTool(std::nullopt);
    if (!pinOpacityPopover_) {
        pinOpacityPopover_ = new NestedPropPopover(nullptr);
        pinOpacityPopover_->setObjectName(QStringLiteral("pinOpacityPopover"));
    }
    const int percent = qBound(10, qRound(windowOpacity() * 100), 100);
    const QRect work = UiHelpers::screenWorkAreaFor(pinEditBar_->geometry().center());
    pinOpacityPopover_->openSlider(
        NestedPropPopover::Kind::PinOpacity, pinEditOpacity_, work,
        10, 100, percent, QStringLiteral("%"),
        [this](int value) { setPinOpacityPercent(value); });
    const QSignalBlocker block(pinEditOpacity_);
    pinEditOpacity_->setChecked(pinOpacityPopover_->isVisible());
}

bool PinnedImageWindow::dismissPinOpacityPopover()
{
    const bool wasOpen = pinOpacityPopover_ && pinOpacityPopover_->isVisible();
    if (pinOpacityPopover_) pinOpacityPopover_->closePopover();
    if (pinEditOpacity_) {
        const QSignalBlocker block(pinEditOpacity_);
        pinEditOpacity_->setChecked(false);
    }
    return wasOpen;
}

void PinnedImageWindow::setPinOpacityPercent(int percent)
{
    const int clamped = qBound(10, percent, 100);
    setWindowOpacity(clamped / 100.0);
    showPinPill(QStringLiteral("透明度 %1%").arg(clamped));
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
    const auto preferences = CapturePreferences::current();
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
        placePin(global - rect().center(), UiHelpers::screenWorkAreaFor(global));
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
    if (pinEditShadow_) {
        const QSignalBlocker block(pinEditShadow_);
        pinEditShadow_->setChecked(enabled);
    }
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
    const auto steps = UiHelpers::wheelSteps(wheel);
    if (steps == 0) return false;
    if (opacityWheel_) {
        setPinOpacityPercent(qRound((windowOpacity() + steps * 0.05) * 100));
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
    constexpr qint64 kMaxPreviewPixels = 16'000'000;
    QSize targetPixels = size;
    const qint64 requestedPixels = qint64(targetPixels.width()) * targetPixels.height();
    if (requestedPixels > kMaxPreviewPixels) {
        const qreal scale = std::sqrt(double(kMaxPreviewPixels) / double(requestedPixels));
        targetPixels = QSize(qMax(1, qRound(targetPixels.width() * scale)),
                             qMax(1, qRound(targetPixels.height() * scale)));
    }
    preview = preview.scaled(targetPixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    preview.setDevicePixelRatio(1);
    picture_->setScaledContents(targetPixels != size);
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
    EditorImageFiles::saveImage(*this, [this] { return renderedImage(); }, true, [this](bool saved) {
        if (!saved) {
            qCWarning(logCapture) << "Pinned image save failed";
            picture_->setToolTip(QStringLiteral("无法保存图片"));
            showPinPill(QStringLiteral("保存失败"));
        }
    });
}
