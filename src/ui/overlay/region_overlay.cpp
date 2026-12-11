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

void RegionOverlay::enableTools(ToolHandler handler, std::function<void()> openTranslationSettings)
{
    toolHandler_ = std::move(handler);
    using CaptureToolbar::Item;
    const auto add = [this](Item item, auto callback) {
        if (preferences_.captureToolbar.contains(item)) {
            connect(addToolbarButton(item), &QToolButton::clicked, this, std::move(callback));
        }
    };
    const auto dispatch = [this](CaptureTool tool) { return [this, tool] { useTool(tool); }; };
    add(Item::Record, dispatch(CaptureTool::Record));
    add(Item::Pin, dispatch(CaptureTool::Pin));
    add(Item::Ocr, [this] { startOcr(); });
    if (auto* ocrButton = static_cast<QToolButton*>(toolbarItems_.value(Item::Ocr))) ocrButton->setCheckable(true);
    add(Item::Translate, [this, openSettings = std::move(openTranslationSettings)] { startTranslation(openSettings); });
    add(Item::Long, dispatch(CaptureTool::Long));
    add(Item::Editor, dispatch(CaptureTool::Editor));
    orderToolbar();
    if (toolbar_->isVisible()) placeToolbar();
}

void RegionOverlay::useTool(CaptureTool tool)
{
    if (!isVisible() || !toolHandler_ || confirmed_.isEmpty() || pressed_ || canvas_->dragging() || saveDialog_) return;
    auto handler = toolHandler_;
    const auto position = confirmed_.translated(geometry().topLeft());
    if (tool == CaptureTool::Long || tool == CaptureTool::Record) {
        close();
        handler(tool, {}, position);
        return;
    }
    canvas_->finishText();
    auto image = selectionImage();
    if (image.isNull()) return;
    if (tool == CaptureTool::Pin || tool == CaptureTool::Editor) ExportService::rememberSelection(exportContext());
    close();
    handler(tool, std::move(image), position);
}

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

void RegionOverlay::syncCanvasViewport()
{
    canvas_->setViewport(rect(), rect(), confirmed_);
}

void RegionOverlay::invalidateQr()
{
    if (demo_) return;
    qrScanner_.invalidate();
    manualQrPending_ = false;
    dismissQrCard();
    for (auto* badge : qrBadges_) {
        badge->hide();
        badge->deleteLater();
    }
    qrBadges_.clear();
}

void RegionOverlay::scanQrSelection()
{
    if (demo_) return;
    invalidateQr();
    if (pressed_ || canvas_->tool() || nextTool_ || ocr_ || translation_) return;
    const auto pixels = pixelBounds(confirmed_);
    if (!pixels.isEmpty()) qrScanner_.scan(screenImage_, pixels, 250);
}

void RegionOverlay::scanQrManually()
{
    if (confirmed_.isEmpty() || pressed_ || canvas_->dragging() || canvas_->editingText() || saveDialog_ || translation_) return;
    if (dismissOcr()) placeToolbar();
    if (canvas_->tool()) canvas_->setTool(std::nullopt);
    invalidateQr();
    manualQrPending_ = true;
    qrCard_->showStatusAt(QRect(confirmed_.center().toPoint(), QSize(1, 1)), QStringLiteral("正在识别二维码…"));
    qrScanner_.scan(screenImage_, pixelBounds(confirmed_));
}

void RegionOverlay::showQrResults(const QList<QrCodeResult>& results)
{
    const bool manual = std::exchange(manualQrPending_, false);
    const auto toView = pixelsToView();
    for (const auto& result : results) {
        auto* badge = new QPushButton(this);
        badge->setObjectName(QStringLiteral("qrBadge"));
        badge->setAccessibleName(QStringLiteral("查看二维码内容"));
        badge->setFocusPolicy(Qt::NoFocus);
        badge->setCursor(Qt::PointingHandCursor);
        badge->setCheckable(true);
        badge->setFixedSize(qrBadgeSize, qrBadgeSize);
        badge->setIconSize(QSize(24, 24));
        themes_.bindIcon(badge, L'\ue604', 24, ThemeManager::IconRole::OnAccent);
        connect(badge, &QPushButton::clicked, this, [this, badge, result] { toggleQrCard(badge, result); });

        const auto center = toView.map(result.bounds.center());
        badge->move(qBound(0, qRound(center.x() - qrBadgeSize / 2.0), qMax(0, width() - qrBadgeSize)),
                    qBound(0, qRound(center.y() - qrBadgeSize / 2.0), qMax(0, height() - qrBadgeSize)));
        qrBadges_.append(badge);
        badge->show();
        badge->raise();
    }
    if (!manual) return;
    if (results.isEmpty()) {
        qrCard_->showStatusAt(QRect(confirmed_.center().toPoint(), QSize(1, 1)), QStringLiteral("未识别到二维码"));
        return;
    }
    const auto largest = std::ranges::max_element(results, {}, [](const QrCodeResult& result) {
        return result.bounds.width() * result.bounds.height();
    });
    toggleQrCard(qrBadges_.at(largest - results.begin()), *largest);
}

void RegionOverlay::toggleQrCard(QPushButton* badge, const QrCodeResult& result)
{
    const bool sameBadge = badge == activeQrBadge_;
    dismissQrCard();
    if (sameBadge) return;
    activeQrBadge_ = badge;
    badge->setChecked(true);
    activeQrCorners_ = pixelsToView().map(result.corners);
    qrCard_->showAt(badge->geometry(), result);
    update();
}

bool RegionOverlay::dismissQrCard()
{
    if (!qrCard_ || !qrCard_->isVisible()) return false;
    if (auto* badge = std::exchange(activeQrBadge_, nullptr)) badge->setChecked(false);
    if (std::exchange(manualQrPending_, false)) qrScanner_.invalidate();
    activeQrCorners_.clear();
    qrCard_->hide();
    update();
    return true;
}

bool RegionOverlay::prepareTextLayer()
{
    if (!isVisible() || confirmed_.isEmpty() || pressed_ || canvas_->dragging() || saveDialog_ || ocr_ || translation_) return false;
    if (canvas_->tool()) canvas_->setTool(std::nullopt);
    invalidateQr();
    hideToolbar();
    return true;
}

RegionOverlay::TextSelection RegionOverlay::textSelection() const
{
    const auto pixels = pixelBounds(confirmed_);
    auto selection = confirmed_.toAlignedRect().adjusted(3, 3, -3, -3);
    if (selection.isEmpty()) selection = confirmed_.toAlignedRect();
    const auto imageRect = pixelsToView().mapRect(QRectF(pixels)).translated(-QPointF(selection.topLeft()));
    return {selection, pixels, CoordinateMapper::between(QRectF(QPointF{}, pixels.size()), imageRect)};
}

void RegionOverlay::startOcr()
{
    if (dismissOcr()) {
        confirmSelection();
        return;
    }
    if (canvas_->editingText()) return;
    if (!prepareTextLayer()) return;
    const auto [selection, pixels, imageToView] = textSelection();
    const auto* cached = ocrCache_ && ocrCache_->pixels == pixels ? &*ocrCache_ : nullptr;
    auto original = CoordinateMapper::cropImage(screenImage_, pixels, screenImage_.rect());
    ocr_ = new CaptureOcrView(*this, themes_, selection, std::move(original), imageToView, preferences_.ocrEngine,
                             cached ? &cached->result : nullptr, cached ? cached->draft : std::nullopt);
    connect(ocr_, &CaptureOcrView::recognitionReady, this, [this, pixels](const TextRecognition& result) {
        if (result.error.isEmpty()) ocrCache_ = OcrCache{pixels, result};
    });
    connect(ocr_, &CaptureOcrView::finishRequested, this, [this, view = QPointer(ocr_)] {
        if (view && view == ocr_ && view->copyText()) close();
    }, Qt::QueuedConnection);
    connect(ocr_, &CaptureOcrView::dismissRequested, this, [this, view = QPointer(ocr_)] {
        if (view && view == ocr_ && dismissOcr()) confirmSelection();
    }, Qt::QueuedConnection);
    if (auto* ocrButton = static_cast<QToolButton*>(toolbarItems_.value(CaptureToolbar::Item::Ocr))) ocrButton->setChecked(true);
    placeToolbar();
    setFocus(Qt::OtherFocusReason);
    update();
}

bool RegionOverlay::dismissOcr()
{
    if (!ocr_) return false;
    auto* view = std::exchange(ocr_, nullptr);
    if (ocrCache_ && ocrCache_->pixels == pixelBounds(confirmed_)) ocrCache_->draft = view->draft();
    if (auto* ocrButton = static_cast<QToolButton*>(toolbarItems_.value(CaptureToolbar::Item::Ocr))) ocrButton->setChecked(false);
    view->hide();
    view->deleteLater();
    update();
    return true;
}

void RegionOverlay::startTranslation(const std::function<void()>& openSettings)
{
    dismissOcr();
    if (!prepareTextLayer()) return;
    const auto [selection, pixels, imageToView] = textSelection();
    translation_ = new CaptureTranslationView(*this, themes_, selection, screenImage_, pixels, imageToView,
                                               preferences_.ocrEngine, openSettings);
    placeSelectionInfo();
    setFocus(Qt::OtherFocusReason);
    translation_->start();
    update();
}

bool RegionOverlay::dismissTranslation()
{
    if (!translation_) return false;
    auto* view = std::exchange(translation_, nullptr);
    view->dismiss();
    view->deleteLater();
    update();
    return true;
}

QImage RegionOverlay::selectionImage() const
{
    return confirmed_.isEmpty() ? QImage{} : canvas_->render(confirmed_);
}

ExportContext RegionOverlay::exportContext() const
{
    if (demo_) return {};
    return {cornerRadius_, screen(), confirmed_, shadow_.enabled ? shadow_.color : QColor{}};
}

void RegionOverlay::copySelection()
{
    if (!saveDialog_ && !confirmed_.isEmpty() && !pressed_ && !canvas_->dragging()) {
        canvas_->finishText();
        if (ExportService::finishCapture(selectionImage(), preferences_, exportContext())) close();
        else {
            QMessageBox::warning(this, QStringLiteral("完成截图"), QStringLiteral("保存或复制失败，请检查输出目录，或使用保存按钮另选位置。"));
        }
    }
}

void RegionOverlay::saveSelection()
{
    if (saveDialog_ || confirmed_.isEmpty() || pressed_ || canvas_->dragging()) return;
    canvas_->finishText();

    auto* dialog = EditorImageFiles::imageSaveDialog(*this, QStringLiteral("保存截图"),
        preferences_.output(CaptureOutputKind::Screenshot));
    connect(dialog, &QFileDialog::finished, this, [this, dialog](int result) {
        if (saveDialog_ != dialog) return;
        saveDialog_.clear();
        if (result != QDialog::Accepted) {
            activateWindow();
            return;
        }
        const QString path = dialog->selectedFiles().value(0);
        if (!path.isEmpty()) writeSelection(path);
    });
    saveDialog_ = dialog;
    dialog->open();
}

void RegionOverlay::writeSelection(const QString& path)
{
    if (!ExportService::saveImage(path, selectionImage(), preferences_, exportContext())) {
        auto* warning = new QMessageBox(QMessageBox::Warning, QStringLiteral("保存截图"),
                                       QStringLiteral("保存失败，请检查目录写入权限。"), QMessageBox::Ok, this);
        warning->setAttribute(Qt::WA_DeleteOnClose);
        connect(warning, &QMessageBox::finished, this, &RegionOverlay::activateWindow);
        warning->open();
        return;
    }
    close();
}

void RegionOverlay::closeEvent(QCloseEvent* event)
{
    persistToolStyle();
    invalidateQr();
    dismissOcr();
    dismissTranslation();
    if (auto* dialog = saveDialog_.data()) {
        saveDialog_.clear();
        dialog->reject();
    }
    canvas_->clear();
    auto finished = std::exchange(finished_, {});
    if (finished) {
        finished();
    }
    QWidget::closeEvent(event);
}
