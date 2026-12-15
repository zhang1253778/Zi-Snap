#include "recording_annotation_overlay.h"

#include "annotation/annotation_canvas.h"
#include "common/popover_bubble.h"
#include "common/ui_helpers.h"
#include "config/capture_preferences.h"
#include "editor/editor_chrome.h"
#include "overlay/capture_toolbar_widgets.h"
#include "platform/screen_capture.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QShowEvent>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

RecordingAnnotationOverlay::RecordingAnnotationOverlay(const QRect& screenRegion, QWidget* anchorBar, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      blankBase_(screenRegion.size().expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied),
      anchorBar_(anchorBar)
{
    setObjectName(QStringLiteral("recordingAnnotationOverlay"));
    UiHelpers::configureFloatingToolWindow(*this, true);
    setMouseTracking(true);
    blankBase_.fill(Qt::transparent);
    setGeometry(screenRegion);

    toolBar_ = new QWidget;
    toolBar_->setObjectName(QStringLiteral("recordingAnnotationToolbar"));
    UiHelpers::configureFloatingToolWindow(*toolBar_, true);
    auto* hostLayout = new QVBoxLayout(toolBar_);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    hostLayout->setSizeConstraint(QLayout::SetFixedSize);
    toolBarFrame_ = new QFrame(toolBar_);
    toolBarLayout_ = CaptureToolbarWidgets::initialize(*toolBarFrame_);
    hostLayout->addWidget(toolBarFrame_);

    optionsBar_ = new PopoverBubble(nullptr, true, PopoverBubble::Surface::Toolbar);
    canvas_ = new AnnotationCanvas(*this, blankBase_, document_, *optionsBar_, false);
    canvas_->setViewport(QRectF(QPointF(), screenRegion.size()), QRectF(rect()), QRectF(rect()));
    rebuildToolBar();
    if (auto* themes = ThemeManager::active()) {
        connect(themes, &ThemeManager::toolbarLayoutsChanged, this, &RecordingAnnotationOverlay::rebuildToolBar);
        connect(themes, &ThemeManager::themeChanged, this, [this] {
            QTimer::singleShot(0, this, &RecordingAnnotationOverlay::placeToolBars);
        });
    }

    connect(canvas_, &AnnotationCanvas::toolChanged, this, &RecordingAnnotationOverlay::placeToolBars);
    canvas_->setTool(AnnotationTool::Pen);
    excludeCaptureControls(*toolBar_);
    excludeCaptureControls(*optionsBar_);
}

void RecordingAnnotationOverlay::rebuildToolBar()
{
    if (!toolBarFrame_ || !toolBarLayout_ || !canvas_) return;
    UiHelpers::clearLayout(toolBarFrame_, true);
    auto* themes = ThemeManager::active();
    const auto makeButton = [this, themes](CaptureToolbar::Item item, QAction* action = nullptr) {
        if (themes) {
            auto* button = CaptureToolbarWidgets::button(*themes, item, *toolBarFrame_, action);
            toolBarLayout_->addWidget(button, 0, Qt::AlignVCenter);
            return button;
        }
        const auto& data = CaptureToolbar::entry(item);
        auto* button = new QToolButton(toolBarFrame_);
        button->setFixedSize(32, 32);
        button->setAccessibleName(data.name);
        button->setToolTip(data.name);
        if (action) button->setDefaultAction(action);
        EditorChrome::icon(*button, data.glyph, 20, action);
        toolBarLayout_->addWidget(button, 0, Qt::AlignVCenter);
        return button;
    };

    using CaptureToolbar::Item;
    const auto layout = CapturePreferences::current().toolbarLayout(CaptureToolbar::Kind::Recording);
    bool pendingDivider = false;
    bool hasItem = false;
    const auto flushDivider = [&] {
        if (pendingDivider && hasItem) {
            toolBarLayout_->addWidget(CaptureToolbarWidgets::divider(*toolBarFrame_), 0, Qt::AlignVCenter);
        }
        pendingDivider = false;
    };
    for (const auto item : layout) {
        const auto& data = CaptureToolbar::entry(item);
        if (data.annotation) {
            flushDivider();
            canvas_->addFloatingToolButton(*toolBarLayout_, item, true);
            hasItem = true;
            continue;
        }
        switch (item) {
        case Item::Divider:
            pendingDivider = true;
            break;
        case Item::Undo:
            flushDivider();
            makeButton(item, canvas_->undoAction());
            hasItem = true;
            break;
        case Item::ClearAnnotations: {
            flushDivider();
            auto* clearBtn = makeButton(item);
            clearBtn->setAccessibleName(QStringLiteral("清空录屏标注"));
            clearBtn->setToolTip(clearBtn->accessibleName());
            connect(clearBtn, &QToolButton::clicked, this, &RecordingAnnotationOverlay::clearAnnotations);
            hasItem = true;
            break;
        }
        default:
            break;
        }
    }
    placeToolBars();
}

RecordingAnnotationOverlay::~RecordingAnnotationOverlay()
{
    if (canvas_) canvas_->dismissPopovers();
    if (toolBar_) toolBar_->deleteLater();
    if (optionsBar_) optionsBar_->deleteLater();
}

void RecordingAnnotationOverlay::setMouseThrough(bool enabled)
{
    mouseThrough_ = enabled;
    setWindowMouseThrough(*this, enabled);
    if (enabled || !isVisible()) {
        if (canvas_) canvas_->dismissPopovers();
        if (toolBar_) toolBar_->hide();
        if (optionsBar_) optionsBar_->hide();
        return;
    }
    placeToolBars();
}

void RecordingAnnotationOverlay::clearAnnotations()
{
    if (canvas_) canvas_->clear();
    update();
}

void RecordingAnnotationOverlay::repositionForAnchor()
{
    if (isVisible() && !mouseThrough_) placeToolBars();
}

void RecordingAnnotationOverlay::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    placeToolBars();
}

void RecordingAnnotationOverlay::hideEvent(QHideEvent* event)
{
    if (canvas_) canvas_->dismissPopovers();
    if (toolBar_) toolBar_->hide();
    if (optionsBar_) optionsBar_->hide();
    QWidget::hideEvent(event);
}

void RecordingAnnotationOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    if (canvas_) canvas_->paint(painter);
}

void RecordingAnnotationOverlay::mousePressEvent(QMouseEvent* event)
{
    if (!mouseThrough_ && event->button() == Qt::LeftButton && canvas_ && canvas_->press(event->position())) {
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void RecordingAnnotationOverlay::mouseMoveEvent(QMouseEvent* event)
{
    if (!mouseThrough_ && canvas_ && canvas_->move(event->position(), event->modifiers())) {
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void RecordingAnnotationOverlay::mouseReleaseEvent(QMouseEvent* event)
{
    if (!mouseThrough_ && event->button() == Qt::LeftButton && canvas_ && canvas_->release(event->position(), event->modifiers())) {
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void RecordingAnnotationOverlay::placeToolBars()
{
    if (!toolBar_) return;
    if (!isVisible() || mouseThrough_ || (toolBarLayout_ && toolBarLayout_->count() == 0)) {
        if (canvas_) canvas_->dismissPopovers();
        toolBar_->hide();
        if (optionsBar_) optionsBar_->hide();
        return;
    }
    const QRect region = geometry();
    const bool hasAnchor = anchorBar_ && anchorBar_->isVisible();
    const QRect anchorRect = hasAnchor ? anchorBar_->geometry() : QRect{};
    const QRect work = UiHelpers::screenWorkAreaFor(hasAnchor ? anchorRect.center() : region.center());

    toolBar_->adjustSize();
    const QSize barSize = toolBar_->sizeHint().expandedTo(toolBar_->size());
    const int maxX = qMax(work.left(), work.right() + 1 - barSize.width());
    const int maxY = qMax(work.top(), work.bottom() + 1 - barSize.height());
    const int centerX = hasAnchor ? anchorRect.center().x() : region.center().x();
    const int x = qBound(work.left(), centerX - barSize.width() / 2, maxX);

    constexpr int barGap = 6;
    int y = region.bottom() + 8;
    bool preferOptionsBelow = true;
    if (hasAnchor) {
        const bool anchorAboveRegion = anchorRect.bottom() <= region.top();
        const int belowAnchor = anchorRect.bottom() + 1 + barGap;
        const int aboveAnchor = anchorRect.top() - barGap - barSize.height();
        const int aboveRegion = region.top() - 8 - barSize.height();
        const int belowRegion = region.bottom() + 1 + 8;
        if (!anchorAboveRegion) {
            if (belowAnchor + barSize.height() - 1 <= work.bottom()) {
                y = belowAnchor;
                preferOptionsBelow = true;
            } else if (aboveRegion >= work.top()) {
                y = aboveRegion;
                preferOptionsBelow = false;
            } else {
                y = aboveAnchor;
                preferOptionsBelow = false;
            }
        } else {
            if (aboveAnchor >= work.top()) {
                y = aboveAnchor;
                preferOptionsBelow = false;
            } else if (belowRegion + barSize.height() - 1 <= work.bottom()) {
                y = belowRegion;
                preferOptionsBelow = true;
            } else {
                y = belowAnchor;
                preferOptionsBelow = true;
            }
        }
    } else {
        if (y + barSize.height() - 1 > work.bottom() && region.top() - 8 - barSize.height() >= work.top()) {
            y = region.top() - 8 - barSize.height();
            preferOptionsBelow = false;
        }
    }

    toolBar_->move(x, qBound(work.top(), y, maxY));
    toolBar_->show();
    toolBar_->raise();

    if (optionsBar_ && canvas_ && canvas_->hasOptions()) {
        canvas_->fitOptions(work.width());
        QRect optAnchor = toolBar_->geometry();
        if (toolBarFrame_) {
            for (auto* btn : toolBarFrame_->findChildren<QToolButton*>()) {
                if (btn->isCheckable() && btn->isChecked()) {
                    optAnchor = QRect(btn->mapToGlobal(QPoint(0, 0)), btn->size());
                    break;
                }
            }
        }
        optionsBar_->placeForAnchor(optAnchor, work, preferOptionsBelow, 4);
        optionsBar_->show();
        optionsBar_->raise();
    } else if (optionsBar_) {
        optionsBar_->hide();
    }
}
