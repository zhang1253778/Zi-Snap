#include "region_overlay.h"
#include "config/capture_history.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "theme/theme_manager.h"
#include "widgets/annotation_canvas.h"
#include "widgets/qr_result_card.h"

#include <QCloseEvent>
#include <QCursor>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QToolButton>
#include <QtConcurrentRun>
#include <QtMath>

#include <algorithm>
#include <utility>

namespace {

constexpr qreal minimumDrag = 3;
constexpr qreal edgeGrip = 6;
constexpr int toolbarGap = 4;
constexpr int toolbarInset = 15;
constexpr int toolbarButtonSize = 34;
constexpr int toolbarIconSize = 24;
constexpr int toolbarSpacing = 8;

} // namespace

RegionOverlay::RegionOverlay(ThemeManager& themes, QScreen& screen, QImage image, QList<QRectF> windows,
                             const CapturePreferences& preferences, std::function<void()> finished,
                             ElementLookup findElement, bool demo)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      themes_(themes), screenImage_(std::move(image)), windows_(std::move(windows)), findElement_(std::move(findElement)),
      finished_(std::move(finished)),
      toolbar_(new QFrame(this)), annotationOptions_(new QFrame(this)),
      toolbarAlignment_(preferences.toolbarAlignment),
      preferences_(preferences), demo_(demo)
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
        if (toolbar_->isVisible()) placeToolbar();
    });
    setMouseTracking(true);
    hoverTimer_.setSingleShot(true);
    hoverTimer_.setInterval(65);
    connect(&hoverTimer_, &QTimer::timeout, this, &RegionOverlay::probeHoverElement);
    connect(&hoverProbe_, &QFutureWatcher<QRectF>::finished, this, &RegionOverlay::applyHoverElement);
    updateHover(QCursor::pos() - geometry().topLeft());

    toolbar_->setObjectName(QStringLiteral("captureToolbar"));
    toolbar_->setAccessibleName(QStringLiteral("截图工具条"));
    toolbarLayout_ = new QHBoxLayout(toolbar_);
    toolbarLayout_->setContentsMargins(8, 5, 8, 5);
    toolbarLayout_->setSpacing(toolbarSpacing);
    canvas_ = new AnnotationCanvas(*this, screenImage_, annotations_, *toolbarLayout_, *annotationOptions_, &themes_);
    connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] {
        placeToolbar();
        scanQrSelection();
    });
    if (!demo_) {
        qrBadge_ = new QPushButton(this);
        qrBadge_->setObjectName(QStringLiteral("qrBadge"));
        qrBadge_->setAccessibleName(QStringLiteral("二维码识别结果"));
        qrBadge_->setFocusPolicy(Qt::NoFocus);
        qrBadge_->hide();
        qrCard_ = new QrResultCard(this);
        connect(qrBadge_, &QPushButton::clicked, this, &RegionOverlay::toggleQrCard);
        connect(&qrScanner_, &QrCodeService::resultsReady, this, &RegionOverlay::showQrResults);
    }
    toolbarDivider_ = new QFrame(toolbar_);
    toolbarDivider_->setFixedSize(1, 20);
    toolbarDivider_->setObjectName(QStringLiteral("captureToolbarDivider"));
    toolbarLayout_->addWidget(toolbarDivider_, 0, Qt::AlignVCenter);
    using Role = ThemeManager::IconRole;
    const auto addTool = [&](QString name, wchar_t glyph, Role role, auto action) {
        auto* button = makeToolbarButton(name);
        themes_.bindIcon(button, glyph, toolbarIconSize, role);
        button->setToolTip(name);
        toolbarLayout_->addWidget(button);
        connect(button, &QToolButton::clicked, this, action);
    };
    if (demo_) {
        addTool(QStringLiteral("清空画布"), L'\ue635', Role::Toolbar, [this] { selectRegion(rect()); });
        addTool(QStringLiteral("退出演示画布"), L'\ue624', Role::Cancel, &RegionOverlay::close);
        addTool(QStringLiteral("复制画布"), L'\ue647', Role::Confirm, &RegionOverlay::copySelection);
    } else {
        addTool(QStringLiteral("保存 PNG"), L'\ue635', Role::Toolbar, &RegionOverlay::saveSelection);
        addTool(QStringLiteral("取消截图"), L'\ue624', Role::Cancel, &RegionOverlay::close);
        addTool(QStringLiteral("复制图片"), L'\ue647', Role::Confirm, &RegionOverlay::copySelection);
    }
    toolbar_->hide();

    const auto& shortcuts = ActionRegistry::overlayShortcuts();
    new QShortcut(shortcuts[int(OverlayShortcut::Cancel)].key, this, [this] {
        if (qrCard_ && qrCard_->isVisible()) {
            qrCard_->hide();
            return;
        }
        if (selectingNewRegion() && !confirmed_.isEmpty()) {
            pressed_ = false;
            dragging_ = false;
            confirmSelection();
            return;
        }
        close();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(shortcuts[int(OverlayShortcut::Copy)].key, this, [this] {
        if (!canvas_->sizeControlHasFocus()) copySelection();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(shortcuts[int(OverlayShortcut::Undo)].key, this, [this] { if (!pressed_) canvas_->undo(); },
                  Qt::WidgetWithChildrenShortcut);
    new QShortcut(shortcuts[int(OverlayShortcut::Save)].key, this, [this] { saveSelection(); },
                  Qt::WidgetWithChildrenShortcut);
    if (demo_) {
        selectRegion(rect());
        for (auto* button : toolbar_->findChildren<QToolButton*>()) {
            if (button->accessibleName() == QStringLiteral("画笔")) button->click();
        }
    }
}

RegionOverlay::~RegionOverlay() { delete canvas_; }

void RegionOverlay::enableTools(ToolHandler handler)
{
    toolHandler_ = std::move(handler);
    int column = toolbarLayout_->indexOf(toolbarDivider_);
    const auto add = [this, &column](const QString& name, wchar_t glyph, CaptureTool tool) {
        auto* button = makeToolbarButton(name);
        themes_.bindIcon(button, glyph, toolbarIconSize);
        button->setToolTip(name);
        toolbarLayout_->insertWidget(column++, button);
        connect(button, &QToolButton::clicked, this, [this, tool] { useTool(tool); });
    };
    add(ActionRegistry::info(ActionId::Recording).name, L'\ue630', CaptureTool::Record);
    add(QStringLiteral("贴图"), L'\ue612', CaptureTool::Pin);
    add(QStringLiteral("OCR 文字识别"), L'\ue61d', CaptureTool::Ocr);
    add(QStringLiteral("截图翻译"), L'\ue631', CaptureTool::Translate);
    add(ActionRegistry::info(ActionId::LongCapture).name, L'\ue608', CaptureTool::Long);
    add(QStringLiteral("在图片编辑器中打开"), L'\ue675', CaptureTool::Editor);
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

QToolButton* RegionOverlay::makeToolbarButton(const QString& name)
{
    auto* button = new QToolButton(toolbar_);
    button->setAccessibleName(name);
    button->setIconSize(QSize(toolbarIconSize, toolbarIconSize));
    button->setFixedSize(toolbarButtonSize, toolbarButtonSize);
    return button;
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
        canvas_->paint(painter);
        return;
    }
    painter.drawImage(rect(), screenImage_);

    const bool showConfirmed = !confirmed_.isEmpty() && !selectingNewRegion();
    const QRectF selected = showConfirmed ? confirmed_ : dragging_ ? dragSelection() : hovered_;
    QPainterPath shade;
    shade.addRect(QRectF(rect()));
    if (!selected.isEmpty()) {
        shade.addRect(selected);
    }
    painter.fillPath(shade, QColor(12, 19, 34, 135));

    if (showConfirmed) canvas_->paint(painter);

    if (!selected.isEmpty()) {
        painter.setPen(QPen(QColor("#34c759"), 2));
        const int radius = preferences_.screenshotCornerRadius;
        painter.drawRoundedRect(selected.adjusted(1, 1, -1, -1), radius, radius);
        if (showConfirmed) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#34c759"));
            const QPointF center = confirmed_.center();
            for (const QPointF handle : {confirmed_.topLeft(), confirmed_.topRight(),
                    confirmed_.bottomLeft(), confirmed_.bottomRight(),
                    QPointF(center.x(), confirmed_.top()), QPointF(center.x(), confirmed_.bottom()),
                    QPointF(confirmed_.left(), center.y()), QPointF(confirmed_.right(), center.y())}) {
                painter.drawRect(QRectF(handle - QPointF(3, 3), QSizeF(6, 6)));
            }
        }

        const QSize pixels = pixelBounds(selected).size();
        const QString dimensions = QStringLiteral("%1 × %2").arg(pixels.width()).arg(pixels.height());
        const qreal labelWidth = painter.fontMetrics().horizontalAdvance(dimensions) + 16;
        const qreal x = qBound(0.0, selected.left() + 6, qMax(0.0, width() - labelWidth));
        const qreal y = selected.top() >= 29 ? selected.top() - 27 : selected.top() + 6;
        const QRectF label(x, y, labelWidth, 23);
        painter.fillRect(label, QColor(12, 19, 34, 230));
        painter.setPen(Qt::white);
        painter.drawText(label, Qt::AlignCenter, dimensions);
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
    if (event->button() == Qt::LeftButton) {
        if (demo_ && !canvas_->tool()) return;
        invalidateQr();
        if (canvas_->tool() && !confirmed_.isEmpty() && (demo_ || !edgesAt(event->position()))) {
            canvas_->press(event->position());
            return;
        }
        canvas_->finishText();
        start_ = end_ = event->position();
        pressed_ = true;
        dragging_ = false;
        activeEdges_ = edgesAt(start_);
        if (activeEdges_ || confirmed_.contains(start_)) {
            adjustmentStart_ = confirmed_;
        } else {
            hovered_ = windowAt(start_);
        }
        toolbar_->hide();
        annotationOptions_->hide();
        update();
    }
}

void RegionOverlay::mouseMoveEvent(QMouseEvent* event)
{
    if (canvas_->move(event->position())) return;
    if (pressed_) {
        end_ = event->position();
        if (!adjustmentStart_.isEmpty()) {
            adjustSelection(end_);
            syncCanvasViewport();
        } else {
            dragging_ = dragging_ || qAbs(end_.x() - start_.x()) >= minimumDrag
                                  || qAbs(end_.y() - start_.y()) >= minimumDrag;
        }
        update();
    } else if (!confirmed_.isEmpty()) {
        const auto edges = edgesAt(event->position());
        if ((edges & (Qt::TopEdge | Qt::BottomEdge)) && (edges & (Qt::LeftEdge | Qt::RightEdge))) {
            setCursor((edges.testFlag(Qt::LeftEdge) == edges.testFlag(Qt::TopEdge))
                        ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
        } else if (edges & (Qt::LeftEdge | Qt::RightEdge)) {
            setCursor(Qt::SizeHorCursor);
        } else if (edges) {
            setCursor(Qt::SizeVerCursor);
        } else if (canvas_->tool()) {
            setCursor(canvas_->cursor());
        } else {
            setCursor(confirmed_.contains(event->position()) ? Qt::SizeAllCursor : Qt::CrossCursor);
        }
    } else updateHover(event->position());
}

void RegionOverlay::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (canvas_->release(event->position())) return;
    if (!pressed_) return;

    end_ = event->position();
    pressed_ = false;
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

void RegionOverlay::leaveEvent(QEvent* event)
{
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
    if (confirmed_.isEmpty() || !confirmed_.adjusted(-edgeGrip, -edgeGrip, edgeGrip, edgeGrip).contains(position)) {
        return {};
    }
    const qreal left = qAbs(position.x() - confirmed_.left());
    const qreal right = qAbs(position.x() - confirmed_.right());
    const qreal top = qAbs(position.y() - confirmed_.top());
    const qreal bottom = qAbs(position.y() - confirmed_.bottom());
    Qt::Edges edges;
    if (qMin(left, right) <= edgeGrip) edges |= left <= right ? Qt::LeftEdge : Qt::RightEdge;
    if (qMin(top, bottom) <= edgeGrip) edges |= top <= bottom ? Qt::TopEdge : Qt::BottomEdge;
    return edges;
}

void RegionOverlay::adjustSelection(QPointF position)
{
    const QPointF delta = position - start_;
    confirmed_ = adjustmentStart_;
    if (!activeEdges_) {
        confirmed_.moveTopLeft(QPointF(
            qBound(0.0, confirmed_.left() + delta.x(), qMax(0.0, width() - confirmed_.width())),
            qBound(0.0, confirmed_.top() + delta.y(), qMax(0.0, height() - confirmed_.height()))));
        return;
    }
    if (activeEdges_.testFlag(Qt::LeftEdge)) {
        confirmed_.setLeft(qBound(0.0, confirmed_.left() + delta.x(), confirmed_.right() - minimumDrag));
    } else if (activeEdges_.testFlag(Qt::RightEdge)) {
        confirmed_.setRight(qBound(confirmed_.left() + minimumDrag, confirmed_.right() + delta.x(), qreal(width())));
    }
    if (activeEdges_.testFlag(Qt::TopEdge)) {
        confirmed_.setTop(qBound(0.0, confirmed_.top() + delta.y(), confirmed_.bottom() - minimumDrag));
    } else if (activeEdges_.testFlag(Qt::BottomEdge)) {
        confirmed_.setBottom(qBound(confirmed_.top() + minimumDrag, confirmed_.bottom() + delta.y(), qreal(height())));
    }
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
    canvas_->clear();
    hoverTimer_.stop();
    hoverWindow_ = -1;
    confirmed_ = region;
    confirmSelection();
    if (const auto tool = std::exchange(nextTool_, std::nullopt)) {
        QTimer::singleShot(0, this, [this, tool = *tool] { useTool(tool); });
    }
}

void RegionOverlay::arrangeToolbar(int availableWidth)
{
    const auto buttons = toolbar_->findChildren<QToolButton*>();
    const auto margins = toolbarLayout_->contentsMargins();
    const int usableWidth = availableWidth - margins.left() - margins.right()
        - 2 * toolbar_->frameWidth() - toolbarDivider_->width();
    const int widthPerButton = usableWidth / int(buttons.size());
    const int spacing = qBound(0, widthPerButton - toolbarIconSize - 4, toolbarSpacing);
    const int buttonWidth = qBound(1, widthPerButton - spacing, toolbarButtonSize);
    const int iconSize = qBound(1, buttonWidth - 4, toolbarIconSize);
    toolbarLayout_->setSpacing(spacing);
    for (auto* button : buttons) {
        button->setFixedSize(buttonWidth, toolbarButtonSize);
        button->setIconSize(QSize(iconSize, iconSize));
    }
}

void RegionOverlay::placeToolbar()
{
    QRect workArea = rect();
    if (const auto* display = screen()) {
        const QRect available = display->availableGeometry().translated(-geometry().topLeft()).intersected(rect());
        if (!available.isEmpty()) workArea = available;
    }

    arrangeToolbar(workArea.width());
    toolbar_->adjustSize();
    const QSize size = toolbar_->size();
    const int centeredX = qRound(confirmed_.center().x() - size.width() / 2.0);
    const int maxX = qMax(workArea.x(), workArea.x() + workArea.width() - size.width());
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
    toolbar_->move(qBound(workArea.x(), x, maxX), qBound(workArea.y(), y, maxY));
    toolbar_->show();
    toolbar_->raise();
    placeAnnotationOptions(workArea);
    update();
}

void RegionOverlay::placeAnnotationOptions(const QRect& workArea)
{
    if (!canvas_->tool()) {
        annotationOptions_->hide();
        return;
    }

    canvas_->fitOptions(workArea.width());
    const QSize size = annotationOptions_->size();
    const QRect bar = toolbar_->geometry();
    int x = bar.x();
    if (size.width() < bar.width()) {
        const auto buttons = toolbar_->findChildren<QToolButton*>();
        const auto active = std::find_if(buttons.begin(), buttons.end(), [](const auto* button) {
            return button->isChecked();
        });
        const int anchor = active == buttons.end() ? bar.center().x() : bar.x() + (*active)->geometry().center().x();
        x = qBound(bar.x(), anchor - size.width() / 2, bar.x() + bar.width() - size.width());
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
    qrBadge_->hide();
    qrCard_->setResults({});
}

void RegionOverlay::scanQrSelection()
{
    if (demo_) return;
    invalidateQr();
    if (pressed_ || canvas_->tool() || nextTool_) return;
    const auto pixels = pixelBounds(confirmed_);
    if (!pixels.isEmpty()) qrScanner_.scan(screenImage_, pixels, 250);
}

void RegionOverlay::showQrResults(const QList<QrCodeResult>& results)
{
    if (results.isEmpty()) return;
    qrCard_->setResults(results);
    qrBadge_->setText(results.size() == 1 ? QStringLiteral("二维码") : QStringLiteral("二维码 · %1").arg(results.size()));
    qrBadge_->adjustSize();
    const auto toView = CoordinateMapper::between(QRectF(screenImage_.rect()), QRectF(rect()));
    const auto bounds = toView.mapRect(results.first().bounds);
    const int x = qRound(bounds.right()) + 6;
    const int y = qRound(bounds.top());
    qrBadge_->move(qBound(0, x, qMax(0, width() - qrBadge_->width())),
                   qBound(0, y, qMax(0, height() - qrBadge_->height())));
    qrBadge_->show();
    qrBadge_->raise();
}

void RegionOverlay::toggleQrCard()
{
    if (qrCard_->isVisible()) {
        qrCard_->hide();
        return;
    }
    qrCard_->setFixedWidth(qMin(320, width()));
    qrCard_->adjustSize();
    const auto anchor = qrBadge_->geometry();
    const int below = anchor.bottom() + 5;
    const int y = below + qrCard_->height() <= height() ? below : anchor.top() - qrCard_->height() - 4;
    qrCard_->move(qBound(0, anchor.right() - qrCard_->width() + 1, qMax(0, width() - qrCard_->width())), qMax(0, y));
    qrCard_->show();
    qrCard_->raise();
}

QImage RegionOverlay::selectionImage() const
{
    return confirmed_.isEmpty() ? QImage{} : canvas_->render(confirmed_);
}

ExportContext RegionOverlay::exportContext() const
{
    if (demo_) return {};
    return {preferences_.screenshotCornerRadius, screen(), confirmed_};
}

void RegionOverlay::copySelection()
{
    if (!saveDialog_ && !confirmed_.isEmpty() && !pressed_ && !canvas_->dragging()) {
        canvas_->finishText();
        if (ExportService::copyImage(selectionImage(), exportContext())) close();
    }
}

void RegionOverlay::saveSelection()
{
    if (saveDialog_ || confirmed_.isEmpty() || pressed_ || canvas_->dragging()) return;
    canvas_->finishText();

    auto* dialog = new QFileDialog(this, QStringLiteral("保存截图"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setNameFilter(ImageIO::pngFilter());
    dialog->setDefaultSuffix(QStringLiteral("png"));
    dialog->setDirectory(screenshotDirectory());
    dialog->selectFile(QStringLiteral("Zi-Snap.png"));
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
    if (!ExportService::savePng(path, selectionImage(), preferences_, exportContext())) {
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
    invalidateQr();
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
