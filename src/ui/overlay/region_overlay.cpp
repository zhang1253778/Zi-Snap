#include "overlay/region_overlay.h"
#include "capture/capture_selection.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "theme/theme_manager.h"
#include "annotation/annotation_canvas.h"
#include "annotation/annotation_popovers.h"
#include "text/capture_ocr_view.h"
#include "text/capture_translation_view.h"
#include "overlay/capture_toolbar_widgets.h"
#include "editor/editor_image_files.h"
#include "common/floating_tip.h"
#include "overlay/pixel_magnifier.h"
#include "common/popover_bubble.h"
#include "common/prop_slider.h"
#include "common/qr_result_card.h"

#include <QCloseEvent>
#include <QCursor>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QSpinBox>
#include <QToolButton>
#include <QWheelEvent>
#include <QtConcurrentRun>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr qreal minimumDrag = 3;
constexpr qreal edgeGrip = 6;
constexpr int toolbarGap = 4;
constexpr int toolbarInset = 15;
constexpr int qrBadgeSize = 36;

} // namespace

RegionOverlay::RegionOverlay(ThemeManager& themes, QScreen& screen, QImage image, QList<QRectF> windows,
                             const CapturePreferences& preferences, std::function<void()> finished,
                             ElementLookup findElement, bool demo)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      themes_(themes), screenImage_(std::move(image)), windows_(std::move(windows)), findElement_(std::move(findElement)),
      finished_(std::move(finished)),
      toolbar_(new QFrame(this)),
      annotationOptions_(new PopoverBubble(this, false, PopoverBubble::Surface::Toolbar)),
      toolbarAlignment_(preferences.toolbarAlignment),
      preferences_(preferences), cornerRadius_(preferences.screenshotCornerRadius), demo_(demo)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(demo_ ? Qt::WA_TranslucentBackground : Qt::WA_OpaquePaintEvent);
    setWindowTitle(demo_ ? QStringLiteral("演示画布") : QStringLiteral("框选截图区域"));
    setAccessibleName(selectionHint());
    setCursor(Qt::CrossCursor);
    setFocusPolicy(Qt::StrongFocus);
    setScreen(&screen);
    setGeometry(screen.geometry());
    connect(&screen, &QScreen::geometryChanged, this, &RegionOverlay::close);
    connect(&screen, &QObject::destroyed, this, &RegionOverlay::close);
    connect(&screen, &QScreen::availableGeometryChanged, this, [this] {
        if (toolbar_->isVisible() || (expandToolbar_ && expandToolbar_->isVisible())) placeToolbar();
    });
    setMouseTracking(true);
    hoverTimer_.setSingleShot(true);
    hoverTimer_.setInterval(65);
    connect(&hoverTimer_, &QTimer::timeout, this, &RegionOverlay::probeHoverElement);
    connect(&hoverProbe_, &QFutureWatcher<QRectF>::finished, this, &RegionOverlay::applyHoverElement);
    updateHover(QCursor::pos() - geometry().topLeft());

    toolbar_->setAccessibleName(QStringLiteral("截图工具条"));
    toolbarLayout_ = CaptureToolbarWidgets::initialize(*toolbar_);
    annotations_.style().shape = preferences_.initialTools.rectShape;
    annotations_.style().arrowForm = preferences_.initialTools.arrowForm;
    annotations_.style().doubleArrow = (preferences_.initialTools.arrowForm == ArrowForm::Double);
    annotations_.style().lineForm = preferences_.initialTools.lineForm;
    annotations_.style().penForm = preferences_.initialTools.penForm;
    annotations_.style().numberForm = preferences_.initialTools.numberForm;
    annotations_.style().letters = (preferences_.initialTools.numberForm == NumberForm::Letters);
    annotations_.size(AnnotationTool::Rectangle) = preferences_.initialTools.lineWidth;
    annotations_.size(AnnotationTool::Text) = preferences_.initialTools.textSize;
    annotations_.size(AnnotationTool::Number) = preferences_.initialTools.numberSize;
    annotations_.style().mosaicBlockSize = preferences_.initialTools.mosaicSize;
    if (preferences_.rememberToolStyle) {
        const auto remembered = CapturePreferences::loadLastToolStyle();
        if (remembered.valid) {
            annotations_.style().color = remembered.color;
            annotations_.style().shape = remembered.rectShape;
            annotations_.style().arrowForm = remembered.arrowForm;
            annotations_.style().doubleArrow = (remembered.arrowForm == ArrowForm::Double);
            annotations_.style().lineForm = remembered.lineForm;
            annotations_.style().penForm = remembered.penForm;
            annotations_.style().numberForm = remembered.numberForm;
            annotations_.style().letters = (remembered.numberForm == NumberForm::Letters);
            annotations_.size(AnnotationTool::Rectangle) = remembered.lineWidth;
            annotations_.size(AnnotationTool::Text) = remembered.textSize;
            annotations_.size(AnnotationTool::Number) = remembered.numberSize;
            annotations_.style().mosaicBlockSize = remembered.mosaicSize;
            annotations_.size(AnnotationTool::Mosaic) = remembered.mosaicBrushWidth;
        }
    }
    canvas_ = new AnnotationCanvas(*this, screenImage_, annotations_, *annotationOptions_, !demo_);
    floatingTip_ = new FloatingTip(this);
    if (!demo_) {
        toolPicker_ = new ToolPickerPopover(this);
        toolbar_->installEventFilter(this);
        annotationOptions_->installEventFilter(this);
        toolPicker_->installEventFilter(this);
        floatingTip_->setSuppressed([this] { return toolPicker_ && toolPicker_->isVisible(); });
        connect(toolPicker_, &ToolPickerPopover::entrySelected, this, [this](const QString& id) {
            if (const auto* tool = CaptureToolbar::find(id); tool && tool->annotation) {
                const auto slot = tool->parentSlot.value_or(tool->id);
                auto* button = static_cast<QToolButton*>(toolbarItems_.value(slot));
                auto* action = canvas_->drawingAction(*tool->annotation);
                if (button->defaultAction() != action) {
                    button->removeAction(button->defaultAction());
                    button->setDefaultAction(action);
                    button->setAccessibleName(tool->name);
                }
                canvas_->setTool(tool->annotation);
            } else if (id == QStringLiteral("ocr")) startOcr();
            else if (id == QStringLiteral("qrcode")) scanQrManually();
        });
    }
    connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] {
        toolStyleTouched_ = true;
        if (toolPicker_) toolPicker_->hide();
        if (demoLaser_) demoLaser_->setChecked(canvas_->tool() == AnnotationTool::Laser);
        if (canvas_->tool()) dismissOcr();
        placeToolbar();
        scanQrSelection();
    });
    connect(canvas_, &AnnotationCanvas::changed, this, [this] { toolStyleTouched_ = true; });
    if (!demo_) {
        connect(canvas_, &AnnotationCanvas::selectionChanged, this, &RegionOverlay::placeToolbar);
        buildSelectionInfo();
        magnifier_ = new PixelMagnifier(*this, screenImage_);
        qrCard_ = new QrResultCard(this, QrResultCard::Presentation::Bubble);
        connect(&qrScanner_, &QrCodeService::resultsReady, this, &RegionOverlay::showQrResults);
    }
    using CaptureToolbar::Item;
    const auto addTool = [this](Item item, auto action, const QString& demoName) {
        auto* button = addToolbarButton(item);
        if (demo_) {
            button->setAccessibleName(demoName);
            button->setToolTip(demoName);
        }
        connect(button, &QToolButton::clicked, this, std::move(action));
    };
    for (const auto item : demo_ ? preferences_.toolbarLayout(CaptureToolbar::Kind::Demo) : preferences_.captureToolbar) {
        const auto& data = CaptureToolbar::entry(item);
        if (demo_ && data.screenshotOnly) continue;
        if (data.annotation) {
            addToolbarButton(item, canvas_->drawingAction(*data.annotation));
            continue;
        }
        switch (item) {
        case Item::Undo: addToolbarButton(item, canvas_->undoAction()); break;
        case Item::Divider: {
            auto* divider = CaptureToolbarWidgets::divider(*toolbar_);
            toolbarItems_.insert(item, divider);
            toolbarLayout_->addWidget(divider, 0, Qt::AlignVCenter);
            break;
        }
        case Item::Save:
            addTool(item, [this] { if (demo_) selectRegion(rect()); else saveSelection(); }, QStringLiteral("清空画布"));
            break;
        case Item::Cancel:
            addTool(item, [this] {
                if (!demo_ && preferences_.cancelConfirmDialog && annotations_.hasVisibleAnnotations()) {
                    const auto answer = QMessageBox::question(this, QStringLiteral("取消截图"),
                        QStringLiteral("当前截图包含未保存的标注，确定放弃吗？"),
                        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                    if (answer != QMessageBox::Yes) return;
                }
                close();
            }, QStringLiteral("退出演示画布"));
            break;
        case Item::Copy: addTool(item, &RegionOverlay::copySelection, QStringLiteral("复制画布")); break;
        default: break;
        }
    }
    if (demo_) {
        const auto addDemoToggle = [this](const char* objectName, const QString& title, wchar_t glyph) {
            auto* btn = new QToolButton(toolbar_);
            btn->setObjectName(QString::fromLatin1(objectName));
            btn->setCheckable(true);
            btn->setAccessibleName(title);
            btn->setToolTip(title);
            btn->setCursor(Qt::PointingHandCursor);
            themes_.bindIcon(btn, glyph, themes_.toolbarIconSize());
            btn->setFixedSize(themes_.toolbarButtonSize(), themes_.toolbarButtonSize());
            btn->setIconSize(QSize(themes_.toolbarIconSize(), themes_.toolbarIconSize()));
            if (floatingTip_) floatingTip_->bind(btn, [btn] { return btn->accessibleName(); });
            return btn;
        };
        demoLaser_ = addDemoToggle("demoLaser", QStringLiteral("激光笔"), L'\ue619');
        connect(demoLaser_, &QToolButton::clicked, this, [this](bool checked) {
            canvas_->setTool(checked ? std::optional(AnnotationTool::Laser) : std::nullopt);
        });
        demoBoardButton_ = addDemoToggle("demoBoard", QStringLiteral("白板 / 黑板"), L'\ue696');
        demoBoard_ = preferences_.whiteboard;
        demoBoardButton_->setChecked(demoBoard_);
        connect(demoBoardButton_, &QToolButton::clicked, this, [this](bool checked) {
            demoBoard_ = checked;
            if (!demoBoard_) {
                if (demoBoardPopover_) demoBoardPopover_->closePopover();
            } else {
                if (!demoBoardPopover_) demoBoardPopover_ = new NestedPropPopover(this);
                demoBoardPopover_->openSlider(NestedPropPopover::Kind::BoardOpacity, demoBoardButton_,
                                              toolbarWorkArea(), 20, 100, demoBoardOpacity_,
                                              QStringLiteral("%"), [this](int opacity) {
                    demoBoardOpacity_ = opacity;
                    update();
                });
            }
            update();
        });
        demoThrough_ = addDemoToggle("demoMouseThrough", QStringLiteral("鼠标穿透"), L'\ue634');
        connect(demoThrough_, &QToolButton::toggled, this, [this](bool checked) {
            demoMouseThrough_ = checked;
            setWindowMouseThrough(*this, checked);
            update();
        });
        // Insert demo controls right before the divider / Save button
        int insertAt = qMax(0, toolbarLayout_->count() - 4);
        toolbarLayout_->insertWidget(insertAt++, demoLaser_, 0, Qt::AlignVCenter);
        toolbarLayout_->insertWidget(insertAt++, demoBoardButton_, 0, Qt::AlignVCenter);
        toolbarLayout_->insertWidget(insertAt++, demoThrough_, 0, Qt::AlignVCenter);
    }
    addToolbarChrome();
    toolbar_->hide();

    const auto& shortcuts = preferences_.overlayShortcuts;
    new QShortcut(shortcuts[int(OverlayShortcut::Cancel)], this, [this] {
        if (demoBoardPopover_ && demoBoardPopover_->isVisible()) {
            demoBoardPopover_->closePopover();
            return;
        }
        if (dismissShadowColorPopover() || canvas_->dismissPopovers()) return;
        if (toolPicker_ && toolPicker_->isVisible()) {
            toolPicker_->hide();
            return;
        }
        if (dismissQrCard()) return;
        if (dismissOcr() || dismissTranslation()) {
            placeToolbar();
            scanQrSelection();
            return;
        }
        if (canvas_->deselect() || (!confirmed_.isEmpty() && cancelAdjustment())) return;
        close();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(shortcuts[int(OverlayShortcut::Copy)], this, [this] {
        if (ocr_) {
            if (ocr_->copyText()) close();
            return;
        }
        if (qrCard_ && qrCard_->isVisible()) {
            if (qrCard_->copyContent(true)) close();
            return;
        }
        if (!canvas_->sizeControlHasFocus() && (!cornerSize_ || !cornerSize_->hasFocus())) copySelection();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(shortcuts[int(OverlayShortcut::Undo)], this, [this] { if (!pressed_) canvas_->undo(); },
                  Qt::WidgetWithChildrenShortcut);
    auto* redo = new QShortcut(shortcuts[int(OverlayShortcut::Redo)], this, [this] { if (!pressed_) canvas_->redo(); },
                               Qt::WidgetWithChildrenShortcut);
    if (shortcuts[int(OverlayShortcut::Redo)] == ActionRegistry::overlayShortcuts()[int(OverlayShortcut::Redo)].key) {
        redo->setKeys(QKeySequence::keyBindings(QKeySequence::Redo));
    }
    new QShortcut(shortcuts[int(OverlayShortcut::Save)], this, [this] { saveSelection(); },
                  Qt::WidgetWithChildrenShortcut);
    if (!demo_) {
        auto* ocr = new QShortcut(shortcuts[int(OverlayShortcut::Ocr)], this, [this] { startOcr(); },
                                  Qt::WidgetWithChildrenShortcut);
        auto* qr = new QShortcut(shortcuts[int(OverlayShortcut::ScanQr)], this, [this] { scanQrManually(); },
                                 Qt::WidgetWithChildrenShortcut);
        ocr->setAutoRepeat(false);
        qr->setAutoRepeat(false);
        auto* toggle = new QShortcut(shortcuts[int(OverlayShortcut::ToggleToolbar)], this, [this] { toggleToolbar(); },
                                     Qt::WidgetWithChildrenShortcut);
        toggle->setAutoRepeat(false);
        for (const bool grouped : {true, false}) {
            const auto action = grouped ? OverlayShortcut::GroupAnnotations : OverlayShortcut::UngroupAnnotations;
            auto* group = new QShortcut(shortcuts[int(action)], this, [this, grouped] {
                if (!pressed_ && !ocr_ && !translation_ && !saveDialog_) canvas_->changeGroup(grouped);
            }, Qt::WidgetWithChildrenShortcut);
            group->setAutoRepeat(false);
        }
    }
    if (demo_) {
        selectRegion(rect());
        if (preferences_.demoDefaultTool == 0) {
            canvas_->setTool(AnnotationTool::Laser);
        } else if (preferences_.demoDefaultTool == 1) {
            canvas_->setTool(AnnotationTool::Pen);
        }
        if (preferences_.demoEdgeBehavior == 1) {
            toolbar_->installEventFilter(this);
            demoEdgeAnim_ = new QPropertyAnimation(toolbar_, "pos", this);
            demoEdgeAnim_->setDuration(180);
            demoEdgeAnim_->setEasingCurve(QEasingCurve::OutCubic);
        }
    }
}

RegionOverlay::~RegionOverlay() { delete canvas_; }


QToolButton* RegionOverlay::addToolbarButton(CaptureToolbar::Item item, QAction* action)
{
    auto* button = CaptureToolbarWidgets::button(themes_, item, *toolbar_, action);
    toolbarItems_.insert(item, button);
    toolbarLayout_->addWidget(button, 0, Qt::AlignVCenter);
    if (!demo_) {
        for (const auto subTool : CaptureToolbar::subTools(item)) {
            if (subTool == item) continue;
            const auto tool = *CaptureToolbar::entry(subTool).annotation;
            CaptureToolbarWidgets::bindActionIcon(themes_, subTool, *canvas_->drawingAction(tool));
        }
        button->installEventFilter(this);
    }
    if (floatingTip_) {
        floatingTip_->bind(button, [button] { return button->accessibleName(); });
    }
    return button;
}

void RegionOverlay::orderToolbar()
{
    if (collapseToolbar_) toolbarLayout_->removeWidget(collapseToolbar_);
    for (const auto item : preferences_.captureToolbar) {
        if (auto* widget = toolbarItems_.value(item)) {
            toolbarLayout_->removeWidget(widget);
            toolbarLayout_->addWidget(widget, 0, Qt::AlignVCenter);
        }
    }
    if (collapseToolbar_) toolbarLayout_->addWidget(collapseToolbar_);
}

QRectF RegionOverlay::dragSelection() const
{
    return QRectF(start_, end_).normalized().intersected(QRectF(rect()));
}

QRectF RegionOverlay::windowAt(QPointF position) const
{
    const qsizetype window = windowIndexAt(position);
    if (window < 0) return {};
    if (window == hoverWindow_ && hovered_.contains(position)) return hovered_;
    return windows_[window].intersected(QRectF(rect()));
}

qsizetype RegionOverlay::windowIndexAt(QPointF position) const
{
    if (!QRectF(rect()).contains(position)) return -1;
    const auto frontWindow = std::find_if(windows_.begin(), windows_.end(), [position](QRectF window) {
        return window.contains(position);
    });
    return frontWindow == windows_.end() ? -1 : std::distance(windows_.begin(), frontWindow);
}

QString RegionOverlay::selectionHint() const
{
    if (windows_.isEmpty()) return QStringLiteral("拖动框选区域 · Esc 取消");
    if (findElement_) return QStringLiteral("单击截取窗口或控件 · 拖动自选区域 · Esc 取消");
    return QStringLiteral("单击截取窗口 · 拖动自选区域 · Esc 取消");
}

void RegionOverlay::updateHover(QPointF position)
{
    const auto window = windowIndexAt(position);
    QRectF next;
    if (window >= 0) {
        next = window == hoverWindow_ && hovered_.contains(position)
            ? hovered_ : windows_[window].intersected(QRectF(rect()));
    }
    hoverWindow_ = window;
    hoverPosition_ = position;
    if (next != hovered_) {
        hovered_ = next;
        update();
    }
    if (findElement_ && hoverWindow_ >= 0) hoverTimer_.start();
    else hoverTimer_.stop();
}

void RegionOverlay::probeHoverElement()
{
    if (probeWindow_ >= 0 || hoverWindow_ < 0 || pressed_ || !confirmed_.isEmpty()) return;
    probeWindow_ = hoverWindow_;
    probePosition_ = hoverPosition_;
    hoverProbe_.setFuture(QtConcurrent::run(findElement_, probeWindow_, probePosition_));
}

void RegionOverlay::applyHoverElement()
{
    const qsizetype window = std::exchange(probeWindow_, -1);
    if (!isVisible() || pressed_ || !confirmed_.isEmpty() || hoverWindow_ < 0) return;
    if (window != hoverWindow_ || probePosition_ != hoverPosition_) {
        if (!hoverTimer_.isActive()) hoverTimer_.start();
        return;
    }
    const QRectF bounds = windows_[window].intersected(QRectF(rect()));
    const QRectF element = hoverProbe_.result().intersected(bounds);
    hovered_ = element.width() >= minimumDrag && element.height() >= minimumDrag && element.contains(hoverPosition_)
        ? element : bounds;
    update();
}

QRect RegionOverlay::pixelBounds(QRectF selection) const
{
    return CoordinateMapper::toImagePixels(selection, rect(), screenImage_.size());
}

void RegionOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    if (demo_) {
        painter.drawImage(rect(), screenImage_);
        if (demoBoard_) {
            const int alpha = qRound(255.0 * qBound(20, demoBoardOpacity_, 100) / 100.0);
            painter.fillRect(rect(), demoBoardDark_ ? QColor(28, 28, 30, alpha) : QColor(255, 255, 255, alpha));
        }
        canvas_->paint(painter);
        return;
    }
    painter.drawImage(rect(), screenImage_);

    const bool showConfirmed = !confirmed_.isEmpty() && !selectingNewRegion();
    const QRectF selected = showConfirmed ? confirmed_ : dragging_ ? dragSelection() : hovered_;
    const bool hoverOnly = !showConfirmed && !dragging_ && !hovered_.isEmpty();
    if (!hoverOnly) {
        QPainterPath shade;
        shade.addRect(QRectF(rect()));
        if (!selected.isEmpty()) {
            if (showConfirmed && cornerRadius_ > 0) {
                const auto r = qMin(qreal(cornerRadius_), qMin(selected.width(), selected.height()) / 2);
                shade.addRoundedRect(selected, r, r);
            } else {
                shade.addRect(selected);
            }
        }
        painter.fillPath(shade, QColor(0, 0, 0, 117));
    }

    if (showConfirmed && !pressed_ && shadow_.enabled) {
        ExportService::paintSelectionShadow(painter, confirmed_, cornerRadius_, shadow_.color);
    }
    if (showConfirmed && !ocr_ && !translation_) canvas_->paint(painter);

    if (!selected.isEmpty()) {
        painter.setPen(QPen(QColor("#34c759"), 2));
        const auto outline = selected.adjusted(1, 1, -1, -1);
        const auto radius = qMin(qreal(cornerRadius_), qMin(outline.width(), outline.height()) / 2);
        painter.drawRoundedRect(outline, radius, radius);
        if (showConfirmed && !pressed_) {
            painter.setPen(QPen(QColor("#34c759"), 1));
            painter.setBrush(Qt::white);
            const QPointF center = confirmed_.center();
            for (const QPointF handle : {confirmed_.topLeft(), confirmed_.topRight(),
                    confirmed_.bottomLeft(), confirmed_.bottomRight(),
                    QPointF(center.x(), confirmed_.top()), QPointF(center.x(), confirmed_.bottom()),
                    QPointF(confirmed_.left(), center.y()), QPointF(confirmed_.right(), center.y())}) {
                painter.drawRect(QRectF(handle - QPointF(4, 4), QSizeF(8, 8)));
            }
        }

        if (!showConfirmed) {
            const auto pixels = pixelBounds(selected);
            const auto dimensions = QStringLiteral("X:%1  Y:%2   %3×%4 px")
                .arg(pixels.x()).arg(pixels.y()).arg(pixels.width()).arg(pixels.height());
            auto f = painter.font();
            f.setPixelSize(13);
            painter.setFont(f);
            const qreal labelWidth = painter.fontMetrics().horizontalAdvance(dimensions) + 24;
            const qreal x = qBound(0.0, selected.left(), qMax(0.0, width() - labelWidth));
            const qreal y = selected.top() >= 38 ? selected.top() - 36 : selected.bottom() + 4;
            const QRectF label(x, qBound(0.0, y, qMax(0.0, height() - 32.0)), labelWidth, 32);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0x1e, 0x1e, 0x1e, 0xbf));
            painter.drawRoundedRect(label, 10, 10);
            painter.setPen(QColor(255, 255, 255, 0xe6));
            painter.drawText(label, Qt::AlignCenter, dimensions);
        }
    }

    if (!activeQrCorners_.isEmpty()) {
        painter.setRenderHint(QPainter::Antialiasing);
        const auto accent = themes_.iconColor(ThemeManager::IconRole::Confirm);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Qt::white, 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolygon(activeQrCorners_);
        painter.setPen(QPen(accent, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolygon(activeQrCorners_);
    }

    if (!pressed_ && selected.isEmpty()) {
        const QString instruction = selectionHint();
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal hintWidth = painter.fontMetrics().horizontalAdvance(instruction) + 40;
        const QRectF hint((width() - hintWidth) / 2.0, 32, hintWidth, 36);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(12, 19, 34, 230));
        painter.drawRoundedRect(hint, 8, 8);
        painter.setPen(Qt::white);
        painter.drawText(hint, Qt::AlignCenter, instruction);
    }
}

void RegionOverlay::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) return;
    dismissShadowColorPopover();
    if (dismissQrCard()) {
        event->accept();
        return;
    }
    if (demo_) {
        canvas_->press(event->position());
        return;
    }
    if (dismissOcr() || dismissTranslation()) confirmSelection();
    setFocus(Qt::MouseFocusReason);
    const auto position = event->position();
    const auto modifiers = event->modifiers();
    const auto edges = edgesAt(position);
    const bool inside = confirmed_.contains(position);
    const bool additive = modifiers.testAnyFlags(Qt::ShiftModifier | Qt::ControlModifier);
    if (!modifiers.testFlag(Qt::AltModifier) && canvas_->pressExisting(position, additive, inside && !edges)) {
        invalidateQr();
        return;
    }
    if (canvas_->tool() && !edges) {
        if (canvas_->press(position)) invalidateQr();
        return;
    }
    if (inside && !edges && annotations_.hasVisibleAnnotations()) return;
    invalidateQr();
    start_ = end_ = position;
    pressed_ = true;
    dragging_ = false;
    activeEdges_ = edges;
    if (edges || inside) adjustmentStart_ = confirmed_;
    else hovered_ = windowAt(start_);
    hideToolbar();
    placeSelectionInfo();
    updateMagnifier();
    update();
}

void RegionOverlay::mouseMoveEvent(QMouseEvent* event)
{
    if (canvas_->move(event->position(), event->modifiers())) {
        canvas_->updateTextHover(std::nullopt);
        return;
    }
    if (pressed_) {
        end_ = event->position();
        if (!adjustmentStart_.isEmpty()) {
            adjustSelection(end_);
            syncCanvasViewport();
            placeSelectionInfo();
        } else {
            dragging_ = dragging_ || qAbs(end_.x() - start_.x()) >= minimumDrag
                                  || qAbs(end_.y() - start_.y()) >= minimumDrag;
        }
        updateMagnifier();
        update();
    } else if (!confirmed_.isEmpty()) {
        if (!demo_ && !ocr_ && !translation_) canvas_->updateTextHover(event->position());
        if (const auto link = canvas_->hoverLink(event->position())) {
            setCursor(*link);
        } else if (const auto existing = demo_ ? std::nullopt : canvas_->existingCursor(event->position())) {
            setCursor(*existing);
        } else if (const auto edges = demo_ ? Qt::Edges{} : edgesAt(event->position())) {
            setCursor(CaptureSelection::resizeCursor(edges));
        } else if (canvas_->tool()) {
            setCursor(canvas_->cursor());
        } else {
            const bool inside = confirmed_.contains(event->position());
            const bool canMove = inside && !demo_ && !annotations_.hasVisibleAnnotations();
            setCursor(canMove ? Qt::SizeAllCursor : inside ? Qt::ArrowCursor : Qt::CrossCursor);
        }
    } else updateHover(event->position());
}

void RegionOverlay::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::RightButton && !demo_) {
        if (dismissShadowColorPopover() || canvas_->dismissPopovers()) return;
        if (toolPicker_ && toolPicker_->isVisible()) {
            toolPicker_->hide();
            return;
        }
        if (dismissQrCard()) return;
        if (dismissOcr() || dismissTranslation()) confirmSelection();
        else if (canvas_->editingText()) canvas_->finishText();
        else if (canvas_->deselect() || cancelAdjustment()) return;
        else if (canvas_->dragging()) return;
        else if (canvas_->tool()) canvas_->setTool(std::nullopt);
        else if (!confirmed_.isEmpty()) {
            invalidateQr();
            canvas_->clear();
            confirmed_ = {};
            toolbarPosition_.reset();
            wheelSteps_ = 0;
            aspectLock_->setChecked(false);
            setCursor(Qt::CrossCursor);
            hideToolbar();
            placeSelectionInfo();
            updateHover(event->position());
            update();
        } else close();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (canvas_->release(event->position(), event->modifiers())) {
        if (!demo_ && !ocr_ && !translation_) canvas_->updateTextHover(event->position());
        scanQrSelection();
        return;
    }
    if (!pressed_) return;

    end_ = event->position();
    pressed_ = false;
    updateMagnifier();
    if (!adjustmentStart_.isEmpty()) {
        adjustSelection(end_);
        adjustmentStart_ = {};
        activeEdges_ = {};
        confirmSelection();
        return;
    }
    const bool wasDrag = std::exchange(dragging_, false) || qAbs(end_.x() - start_.x()) >= minimumDrag
                                                        || qAbs(end_.y() - start_.y()) >= minimumDrag;
    hovered_ = windowAt(end_);
    const QRectF selected = wasDrag ? dragSelection() : hovered_;
    if (selected.width() < minimumDrag || selected.height() < minimumDrag) {
        if (confirmed_.isEmpty()) update();
        else confirmSelection();
        return;
    }

    selectRegion(selected);
}

void RegionOverlay::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || demo_ || pressed_ || canvas_->dragging()
        || canvas_->editingText() || ocr_ || translation_ || dismissQrCard()) return;
    const auto position = event->position();
    if (canvas_->editTextAt(position)) return;
    if (!canvas_->tool() && confirmed_.contains(position) && !edgesAt(position)
        && !canvas_->existingCursor(position)) copySelection();
}

void RegionOverlay::wheelEvent(QWheelEvent* event)
{
    if (demo_ || confirmed_.isEmpty() || pressed_ || ocr_ || translation_ || saveDialog_
        || canvas_->dragging() || canvas_->editingText() || event->modifiers() != Qt::NoModifier) {
        event->ignore();
        return;
    }
    const auto direction = CaptureSelection::outsideWheelDirection(confirmed_, event->position());
    if (direction.isNull() || event->phase() == Qt::ScrollBegin || event->phase() == Qt::ScrollEnd) {
        wheelSteps_ = 0;
        event->ignore();
        return;
    }
    const int angle = event->angleDelta().y();
    wheelSteps_ += angle ? angle / 120.0 : event->pixelDelta().y() / 15.0;
    const qreal steps = std::trunc(wheelSteps_);
    wheelSteps_ -= steps;
    if (steps != 0) translateSelection(pixelsToView().map(direction * (2 * steps)));
    event->accept();
}

void RegionOverlay::keyPressEvent(QKeyEvent* event)
{
    if (event->matches(QKeySequence::Copy)) {
        if (ocr_ && ocr_->copyText()) return;
        if (qrCard_ && qrCard_->isVisible() && qrCard_->copyContent(true)) return;
    }
    if (!demo_ && !pressed_ && !ocr_ && !translation_ && !canvas_->dragging() && !canvas_->editingText()) {
        const auto mods = event->modifiers();
        if (mods == Qt::NoModifier && (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace)
            && canvas_->deleteSelected()) return;
        if (mods == Qt::NoModifier || mods == Qt::ShiftModifier) {
            const int step = mods == Qt::ShiftModifier ? 10 : 1;
            QPointF delta;
            switch (event->key()) {
            case Qt::Key_Left: delta.setX(-step); break;
            case Qt::Key_Right: delta.setX(step); break;
            case Qt::Key_Up: delta.setY(-step); break;
            case Qt::Key_Down: delta.setY(step); break;
            }
            if (!delta.isNull() && !confirmed_.isEmpty()) {
                delta = pixelsToView().map(delta);
                if (!canvas_->nudgeSelected(delta) && !annotations_.hasVisibleAnnotations()) translateSelection(delta);
                return;
            }
        }
    }
    QWidget::keyPressEvent(event);
}

void RegionOverlay::leaveEvent(QEvent* event)
{
    canvas_->clearLinkHint();
    canvas_->updateTextHover(std::nullopt);
    if (!pressed_ && !hovered_.isEmpty()) {
        hovered_ = {};
        hoverWindow_ = -1;
        hoverTimer_.stop();
        update();
    }
    QWidget::leaveEvent(event);
}

Qt::Edges RegionOverlay::edgesAt(QPointF position) const
{
    return CaptureSelection::edgesAt(confirmed_, position, edgeGrip);
}

void RegionOverlay::adjustSelection(QPointF position)
{
    confirmed_ = CaptureSelection::adjust(adjustmentStart_, rect(), position - start_, activeEdges_, aspectLock_->isChecked());
}

void RegionOverlay::translateSelection(QPointF delta)
{
    const auto adjusted = CaptureSelection::adjust(confirmed_, rect(), delta);
    if (adjusted == confirmed_) return;
    confirmed_ = adjusted;
    confirmSelection();
}

QTransform RegionOverlay::pixelsToView() const
{
    return CoordinateMapper::between(QRectF(screenImage_.rect()), QRectF(rect()));
}

bool RegionOverlay::cancelAdjustment()
{
    if (!pressed_) return false;
    if (!adjustmentStart_.isEmpty()) confirmed_ = std::exchange(adjustmentStart_, {});
    pressed_ = dragging_ = false;
    activeEdges_ = {};
    updateMagnifier();
    if (!confirmed_.isEmpty()) confirmSelection();
    else update();
    return true;
}

void RegionOverlay::updateMagnifier()
{
    if (!magnifier_) return;
    if (!pressed_ || (!activeEdges_ && !(selectingNewRegion() && dragging_))) {
        magnifier_->hide();
        return;
    }
    auto focus = end_;
    if (activeEdges_.testFlag(Qt::LeftEdge)) focus.setX(confirmed_.left());
    else if (activeEdges_.testFlag(Qt::RightEdge)) focus.setX(confirmed_.right());
    if (activeEdges_.testFlag(Qt::TopEdge)) focus.setY(confirmed_.top());
    else if (activeEdges_.testFlag(Qt::BottomEdge)) focus.setY(confirmed_.bottom());
    magnifier_->sampleAt(end_, focus);
}

void RegionOverlay::confirmSelection()
{
    syncCanvasViewport();
    placeToolbar();
    scanQrSelection();
}

void RegionOverlay::selectRegion(QRectF region)
{
    region = region.intersected(QRectF(rect()));
    if (region.width() < minimumDrag || region.height() < minimumDrag) return;
    dismissOcr();
    dismissTranslation();
    canvas_->clear();
    hoverTimer_.stop();
    hoverWindow_ = -1;
    confirmed_ = region;
    wheelSteps_ = 0;
    toolbarPosition_.reset();
    if (!demo_) aspectLock_->setChecked(false);
    confirmSelection();
    if (const auto tool = std::exchange(nextTool_, std::nullopt)) {
        QTimer::singleShot(0, this, [this, tool = *tool] { useTool(tool); });
    }
}

void RegionOverlay::syncCanvasViewport()
{
    canvas_->setViewport(rect(), rect(), confirmed_);
}
