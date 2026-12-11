#include "overlay/region_overlay.h"

#include "annotation/annotation_canvas.h"
#include "annotation/annotation_popovers.h"
#include "common/floating_tip.h"
#include "common/popover_bubble.h"
#include "common/prop_slider.h"
#include "common/qr_result_card.h"
#include "overlay/capture_toolbar_widgets.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScreen>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QtMath>

#include <algorithm>

namespace {

constexpr int toolbarGap = 4;
constexpr int toolbarInset = 15;

} // namespace

void RegionOverlay::buildSelectionInfo()
{
    shadow_ = CapturePreferences::loadScreenshotShadow();
    selectionInfo_ = new QFrame(this);
    selectionInfo_->setObjectName(QStringLiteral("captureSelectionInfo"));
    selectionInfo_->setAccessibleName(QStringLiteral("选区信息"));
    auto* row = new QHBoxLayout(selectionInfo_);
    row->setContentsMargins(12, 5, 10, 5);
    row->setSpacing(7);
    selectionInfo_->setMinimumHeight(36);
    selectionOrigin_ = new QLabel(selectionInfo_);
    selectionOrigin_->setObjectName(QStringLiteral("captureSelectionOrigin"));
    selectionOrigin_->setToolTip(QStringLiteral("选区左上角在当前屏幕图像中的像素坐标"));
    selectionSize_ = new QLabel(selectionInfo_);
    selectionSize_->setObjectName(QStringLiteral("captureSelectionSize"));
    const auto button = [this](const QString& title, const char* name, wchar_t icon) {
        auto* control = new QToolButton(selectionInfo_);
        control->setObjectName(QString::fromLatin1(name));
        control->setCheckable(true);
        control->setFixedSize(26, 26);
        control->setIconSize(QSize(20, 20));
        control->setToolTip(title);
        control->setAccessibleName(title);
        const auto refresh = [this, control, icon] {
            const QColor col = control->isChecked()
                ? themes_.iconColor(ThemeManager::IconRole::Active)
                : themes_.tokens().infoHudMuted;
            control->setIcon(snowAirIcon(icon, 20, col));
        };
        connect(control, &QToolButton::toggled, control, [refresh](bool) { refresh(); });
        connect(&themes_, &ThemeManager::themeChanged, control, refresh);
        refresh();
        return control;
    };
    aspectLock_ = button(QStringLiteral("锁定选区比例"), "captureAspectLock", SnowAirIcon::UnlockAspect);
    cornerToggle_ = button(QStringLiteral("本次截图圆角"), "captureCornerToggle", SnowAirIcon::RoundCorner);
    shadowToggle_ = button(QStringLiteral("截图阴影"), "captureShadowToggle", SnowAirIcon::Shadow);
    shadowToggle_->setChecked(shadow_.enabled);
    shadowSwatch_ = new QToolButton(selectionInfo_);
    shadowSwatch_->setObjectName(QStringLiteral("captureShadowColor"));
    shadowSwatch_->setFixedSize(24, 26);
    shadowSwatch_->setIconSize(QSize(18, 18));
    shadowSwatch_->setAccessibleName(QStringLiteral("选择截图阴影颜色"));
    shadowSwatch_->setToolTip(shadowSwatch_->accessibleName());
    shadowSwatch_->setCursor(Qt::PointingHandCursor);
    updateShadowSwatch();
    shadowSwatch_->setVisible(shadow_.enabled);
    cornerSize_ = new QSpinBox(selectionInfo_);
    cornerSize_->setObjectName(QStringLiteral("captureCornerSize"));
    cornerSize_->setAccessibleName(QStringLiteral("本次截图圆角半径"));
    cornerSize_->setRange(1, 128);
    cornerSize_->setValue(cornerRadius_ > 0 ? cornerRadius_ : 20);
    cornerSize_->setFixedWidth(49);
    cornerSize_->hide();
    cornerSlider_ = new PropSlider(1, 128, cornerSize_->value(), selectionInfo_, true, QStringLiteral("px"));
    cornerSlider_->setObjectName(QStringLiteral("captureCornerSlider"));
    cornerSlider_->setAccessibleName(QStringLiteral("本次截图圆角半径"));
    cornerSlider_->setSliderWidth(84);
    cornerToggle_->setChecked(cornerRadius_ > 0);
    cornerSlider_->setVisible(cornerToggle_->isChecked());
    row->addWidget(selectionOrigin_);
    row->addWidget(aspectLock_);
    row->addWidget(selectionSize_);
    row->addWidget(CaptureToolbarWidgets::divider(*selectionInfo_));
    row->addWidget(cornerToggle_);
    row->addWidget(cornerSlider_);
    row->addWidget(shadowToggle_);
    row->addWidget(shadowSwatch_);
    connect(aspectLock_, &QToolButton::clicked, this, [this] { setFocus(Qt::OtherFocusReason); });
    connect(cornerToggle_, &QToolButton::toggled, this, [this](bool enabled) {
        cornerRadius_ = enabled ? cornerSize_->value() : 0;
        cornerSlider_->setVisible(enabled);
        placeSelectionInfo();
        update();
    });
    connect(cornerSlider_, &PropSlider::valueChanged, this, [this](int radius) {
        if (cornerSize_->value() != radius) cornerSize_->setValue(radius);
    });
    connect(cornerSize_, &QSpinBox::valueChanged, this, [this](int radius) {
        if (cornerSlider_ && cornerSlider_->value() != radius) {
            const QSignalBlocker block(cornerSlider_);
            cornerSlider_->setValue(radius);
        }
        cornerRadius_ = radius;
        update();
    });
    connect(shadowToggle_, &QToolButton::toggled, this, [this](bool enabled) {
        shadow_.enabled = enabled;
        CapturePreferences::saveScreenshotShadow(shadow_);
        shadowSwatch_->setVisible(enabled);
        placeSelectionInfo();
        update();
    });
    connect(shadowSwatch_, &QToolButton::clicked, this, [this] {
        if (dismissShadowColorPopover()) return;
        canvas_->dismissPopovers();
        if (!shadowColorPopover_) {
            shadowColorPopover_ = new ColorPopover(this, shadowSwatch_->accessibleName());
            shadowColorPopover_->setObjectName(QStringLiteral("captureShadowColorPopover"));
            connect(shadowColorPopover_, &ColorPopover::colorPicked, this, [this](QColor color) {
                color.setAlphaF(shadow_.color.alphaF());
                if (color == shadow_.color) return;
                shadow_.color = color;
                CapturePreferences::saveScreenshotShadow(shadow_);
                updateShadowSwatch();
                update();
            });
        }
        shadowColorPopover_->openFor(shadowSwatch_, QColor::fromRgb(shadow_.color.rgb()), toolbarWorkArea());
    });
    selectionInfo_->hide();
}

void RegionOverlay::updateShadowSwatch()
{
    const qreal dpr = snowAirIconDpr();
    QPixmap chip(qRound(18 * dpr), qRound(18 * dpr));
    chip.setDevicePixelRatio(dpr);
    chip.fill(Qt::transparent);
    QPainter p(&chip);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
    p.setBrush(QColor::fromRgb(shadow_.color.rgb()));
    p.drawRoundedRect(QRectF(1.0, 1.0, 16.0, 16.0), 2.5, 2.5);
    shadowSwatch_->setIcon(QIcon(chip));
}

bool RegionOverlay::dismissShadowColorPopover()
{
    if (!shadowColorPopover_ || !shadowColorPopover_->isVisible()) return false;
    shadowColorPopover_->hide();
    return true;
}

void RegionOverlay::placeSelectionInfo()
{
    if (!selectionInfo_) return;
    dismissShadowColorPopover();
    if (confirmed_.isEmpty() || selectingNewRegion() || ocr_ || translation_) {
        selectionInfo_->hide();
        return;
    }
    const auto pixels = pixelBounds(confirmed_);
    selectionOrigin_->setText(QStringLiteral("%1, %2").arg(pixels.x()).arg(pixels.y()));
    selectionSize_->setText(QStringLiteral("%1 × %2 px").arg(pixels.width()).arg(pixels.height()));
    selectionInfo_->adjustSize();
    const int above = qFloor(confirmed_.top()) - toolbarGap - selectionInfo_->height();
    const int x = qRound(confirmed_.left()) + (above < 0 ? toolbarGap + 2 : 0);
    const int y = above < 0 ? qCeil(confirmed_.top()) + toolbarGap + 2 : above;
    selectionInfo_->move(qBound(0, x, qMax(0, width() - selectionInfo_->width())),
                         qBound(0, y, qMax(0, height() - selectionInfo_->height())));
    selectionInfo_->show();
    selectionInfo_->raise();
}

void RegionOverlay::addToolbarChrome()
{
    auto* grip = CaptureToolbarWidgets::dragHandle(themes_, *toolbar_, [this](QPoint position) {
        const auto area = toolbarWorkArea();
        toolbarPosition_ = position;
        moveToolbar(position, area);
        placeAnnotationOptions(area);
    });
    grip->setObjectName(QStringLiteral("captureToolbarGrip"));
    toolbarLayout_->insertWidget(0, grip);

    const auto key = ActionRegistry::overlayShortcuts()[int(OverlayShortcut::ToggleToolbar)].key.toString();
    const auto control = [this, &key](QWidget* parent, const char* name, const QString& title, wchar_t icon) {
        auto* button = new QToolButton(parent);
        button->setCursor(Qt::PointingHandCursor);
        button->setObjectName(QString::fromLatin1(name));
        button->setAccessibleName(title);
        button->setToolTip(QStringLiteral("%1（%2）").arg(title, key));
        button->setFixedSize(26, 30);
        button->setIconSize(QSize(17, 17));
        themes_.bindIcon(button, icon, 17, ThemeManager::IconRole::Secondary);
        connect(button, &QToolButton::clicked, this, &RegionOverlay::toggleToolbar);
        return button;
    };
    collapseToolbar_ = control(toolbar_, "captureToolbarCollapse", QStringLiteral("收起截图工具栏"), L'\ue650');
    toolbarLayout_->addWidget(collapseToolbar_);
    expandToolbar_ = control(this, "captureToolbarExpand", QStringLiteral("展开截图工具栏"), L'\ue651');
    expandToolbar_->hide();
}

QRect RegionOverlay::toolbarWorkArea() const
{
    QRect workArea = rect();
    if (const auto* display = screen()) {
        const QRect available = display->availableGeometry().translated(-geometry().topLeft()).intersected(rect());
        if (!available.isEmpty()) workArea = available;
    }
    return workArea;
}

void RegionOverlay::moveToolbar(QPoint position, const QRect& workArea)
{
    const auto barSize = toolbar_->size();
    const QPoint last(workArea.right() + 1 - barSize.width(), workArea.bottom() + 1 - barSize.height());
    position = {qBound(workArea.left(), position.x(), qMax(workArea.left(), last.x())),
                qBound(workArea.top(), position.y(), qMax(workArea.top(), last.y()))};
    if (demo_ && toolbarPosition_ && preferences_.demoEdgeBehavior != 2) {
        constexpr int snapMargin = 24;
        if (position.x() - workArea.left() <= snapMargin) position.setX(workArea.left());
        else if (last.x() - position.x() <= snapMargin) position.setX(last.x());
        if (position.y() - workArea.top() <= snapMargin) position.setY(workArea.top());
        else if (last.y() - position.y() <= snapMargin) position.setY(last.y());
    }
    toolbar_->move(position);
    demoShownPos_ = position;
    demoEdgeHidden_ = false;
    if (toolbarPosition_) toolbarPosition_ = position;
    if (expandToolbar_) expandToolbar_->move(position);
}

void RegionOverlay::updateDemoAutoHide(bool hovered)
{
    if (!demo_ || preferences_.demoEdgeBehavior != 1 || !toolbar_->isVisible() || !demoEdgeAnim_) return;
    const auto area = toolbarWorkArea();
    const auto barSize = toolbar_->size();
    const QPoint shown = demoShownPos_;
    constexpr int peek = 10;
    QPoint hidden = shown;
    if (shown.x() <= area.left() + 4) {
        hidden.setX(area.left() - barSize.width() + peek);
    } else if (shown.x() + barSize.width() >= area.right() - 3) {
        hidden.setX(area.right() + 1 - peek);
    } else if (shown.y() <= area.top() + 4) {
        hidden.setY(area.top() - barSize.height() + peek);
    } else if (shown.y() + barSize.height() >= area.bottom() - 3) {
        hidden.setY(area.bottom() + 1 - peek);
    } else {
        return; // Not docked at any edge.
    }
    const bool wantHidden = !hovered;
    if (demoEdgeHidden_ == wantHidden) return;
    demoEdgeHidden_ = wantHidden;
    demoEdgeAnim_->stop();
    demoEdgeAnim_->setStartValue(toolbar_->pos());
    demoEdgeAnim_->setEndValue(wantHidden ? hidden : shown);
    demoEdgeAnim_->start();
}

void RegionOverlay::persistToolStyle()
{
    if (!preferences_.rememberToolStyle || !toolStyleTouched_) return;
    const auto& s = annotations_.style();
    CapturePreferences::saveLastToolStyle({
        .valid = true,
        .color = s.color,
        .rectShape = s.shape,
        .arrowForm = s.arrowForm,
        .lineForm = s.lineForm,
        .penForm = s.penForm,
        .numberForm = s.effectiveNumberForm(),
        .lineWidth = annotations_.size(AnnotationTool::Rectangle),
        .textSize = annotations_.size(AnnotationTool::Text),
        .numberSize = annotations_.size(AnnotationTool::Number),
        .mosaicSize = s.mosaicBlockSize,
        .mosaicBrushWidth = annotations_.size(AnnotationTool::Mosaic),
    });
}

void RegionOverlay::toggleToolbar()
{
    if (confirmed_.isEmpty() || pressed_ || translation_ || saveDialog_) return;
    toolbarCollapsed_ = !toolbarCollapsed_;
    setFocus(Qt::OtherFocusReason);
    placeToolbar();
}

void RegionOverlay::hideToolbar()
{
    canvas_->dismissPopovers();
    dismissShadowColorPopover();
    canvas_->updateTextHover(std::nullopt);
    if (demoBoardPopover_) demoBoardPopover_->closePopover();
    if (toolPicker_) toolPicker_->hide();
    if (floatingTip_) floatingTip_->hideFor();
    toolbar_->hide();
    annotationOptions_->hide();
    if (expandToolbar_) expandToolbar_->hide();
}

bool RegionOverlay::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Enter && (watched == toolbar_ || watched == annotationOptions_ || watched == toolPicker_)) {
        canvas_->updateTextHover(std::nullopt);
    }
    if (demo_ && watched == toolbar_ && preferences_.demoEdgeBehavior == 1) {
        if (event->type() == QEvent::Enter) updateDemoAutoHide(true);
        else if (event->type() == QEvent::Leave) updateDemoAutoHide(false);
    }
    if (toolPicker_ && !demo_ && toolbar_->isVisible()) {
        auto* button = qobject_cast<QToolButton*>(watched);
        if (button && button->parentWidget() == toolbar_) {
            const auto item = static_cast<CaptureToolbar::Item>(button->property("toolbarItem").toInt());
            if (event->type() == QEvent::Enter) {
                const auto selected = CaptureToolbar::entry(item).annotation
                    ? std::optional(static_cast<AnnotationTool>(button->defaultAction()->data().toInt())) : std::nullopt;
                auto entries = ToolPickerPopover::annotationEntries(item, selected, true);
                if (item == CaptureToolbar::Item::Ocr) {
                    entries = {
                        {QStringLiteral("ocr"),    QStringLiteral("OCR 文字识别"), L'\ue61d', ocr_ != nullptr},
                        {QStringLiteral("qrcode"), QStringLiteral("扫描二维码"),   L'\ue604', qrCard_ && qrCard_->isVisible()},
                    };
                }
                if (!entries.isEmpty()) {
                    if (floatingTip_) floatingTip_->hideFor();
                    toolPicker_->openFor(button, entries, toolbarWorkArea());
                } else {
                    toolPicker_->scheduleHide();
                }
            } else if (event->type() == QEvent::Leave) {
                if (toolPicker_->anchorWidget() == button) toolPicker_->scheduleHide();
            } else if (event->type() == QEvent::MouseButtonPress) {
                toolPicker_->hide();
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void RegionOverlay::placeToolbar()
{
    if (translation_ || confirmed_.isEmpty() || pressed_) return;
    placeSelectionInfo();
    const auto workArea = toolbarWorkArea();
    CaptureToolbarWidgets::fit(*toolbarLayout_, workArea.width());
    toolbar_->adjustSize();
    const QSize size = toolbar_->size();
    const int centeredX = qRound(confirmed_.center().x() - size.width() / 2.0);
    const int maxY = qMax(workArea.y(), workArea.y() + workArea.height() - size.height());
    int x = qRound(confirmed_.left());
    using Alignment = CapturePreferences::ToolbarAlignment;
    if (toolbarAlignment_ == Alignment::Right) x = qRound(confirmed_.right()) - size.width();
    if (toolbarAlignment_ == Alignment::Center) x = centeredX;

    const int below = qCeil(confirmed_.bottom()) + toolbarGap;
    const int above = qFloor(confirmed_.top()) - toolbarGap - size.height();
    int y = below;
    if (below > maxY) {
        y = above;
        if (above < workArea.y()) {
            x = centeredX;
            y = qMin(qFloor(confirmed_.bottom()) - size.height(), maxY) - toolbarInset;
        }
    }
    if (demo_) {
        x = workArea.center().x() - size.width() / 2;
        y = workArea.y() + toolbarInset;
    }
    moveToolbar(toolbarPosition_.value_or(QPoint(x, y)), workArea);
    if (toolbarCollapsed_) {
        hideToolbar();
        expandToolbar_->show();
        expandToolbar_->raise();
    } else {
        if (expandToolbar_) expandToolbar_->hide();
        toolbar_->show();
        toolbar_->raise();
        placeAnnotationOptions(workArea);
    }
    update();
}

void RegionOverlay::placeAnnotationOptions(const QRect& workArea)
{
    if (!canvas_->hasOptions() || ocr_) {
        annotationOptions_->hide();
        return;
    }

    canvas_->fitOptions(workArea.width());
    const QRect bar = toolbar_->geometry();
    const auto buttons = toolbar_->findChildren<QToolButton*>();
    const auto active = std::find_if(buttons.begin(), buttons.end(), [](const auto* button) {
        return button->isChecked();
    });
    const QRect anchor = active == buttons.end()
        ? QRect(bar.center().x() - 16, bar.top(), 32, bar.height())
        : QRect(bar.topLeft() + (*active)->geometry().topLeft(), (*active)->size());

    if (auto* bubble = qobject_cast<PopoverBubble*>(annotationOptions_)) {
        const QSize size = bubble->sizeHint();
        const int above = bar.y() - toolbarGap - size.height();
        const int below = bar.y() + bar.height() + toolbarGap;
        const int maxY = workArea.y() + workArea.height() - size.height();
        bool preferBelow = true;
        if (above >= workArea.y()) {
            const int ax = qBound(workArea.x(), anchor.center().x() - size.width() / 2,
                                  qMax(workArea.x(), workArea.x() + workArea.width() - size.width()));
            const QRectF overlapAbove = confirmed_.intersected(QRectF(QPoint(ax, above), size));
            const QRectF overlapBelow = confirmed_.intersected(QRectF(QPoint(ax, below), size));
            if (below > maxY || overlapAbove.height() < overlapBelow.height()) preferBelow = false;
        }
        bubble->placeForAnchor(anchor, workArea, preferBelow, 4);
        bubble->show();
        bubble->raise();
        return;
    }

    const QSize size = annotationOptions_->size();
    int x = bar.x();
    if (size.width() < bar.width()) {
        x = qBound(bar.x(), anchor.center().x() - size.width() / 2, bar.x() + bar.width() - size.width());
    }
    x = qBound(workArea.x(), x, qMax(workArea.x(), workArea.x() + workArea.width() - size.width()));

    const int above = bar.y() - toolbarGap - size.height();
    const int below = bar.y() + bar.height() + toolbarGap;
    const int maxY = workArea.y() + workArea.height() - size.height();
    int y = below;
    if (above >= workArea.y()) {
        const QRectF overlapAbove = confirmed_.intersected(QRectF(QPoint(x, above), size));
        const QRectF overlapBelow = confirmed_.intersected(QRectF(QPoint(x, below), size));
        if (below > maxY || overlapAbove.height() < overlapBelow.height()) y = above;
    }
    annotationOptions_->move(x, qBound(workArea.y(), y, qMax(workArea.y(), maxY)));
    annotationOptions_->show();
    annotationOptions_->raise();
}
