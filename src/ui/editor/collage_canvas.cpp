#include "collage_canvas.h"

#include "annotation/annotation_canvas.h"
#include "common/ui_helpers.h"
#include "imaging/coordinate_mapper.h"
#include "theme/theme_manager.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCursor>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QTextEdit>
#include <QWheelEvent>

#include <cmath>

namespace {

constexpr int boardInset = 22;

} // namespace

CollageWorkspace::Canvas::Canvas(CollageWorkspace& workspace)
    : QFrame(&workspace), workspace_(workspace)
{
    setObjectName(QStringLiteral("collageCanvas"));
    setAccessibleName(QStringLiteral("拼图画布"));
    setMinimumSize(220, 250);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    qApp->installEventFilter(this);
    refreshSummary();
}

bool CollageWorkspace::Canvas::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == this) return QFrame::eventFilter(watched, event);
    const auto type = event->type();
    if (type == QEvent::WindowDeactivate && spaceHeld_) {
        spaceHeld_ = false;
        if (!panAnchor_) unsetCursor();
        return false;
    }
    if (type != QEvent::KeyPress && type != QEvent::KeyRelease) return QFrame::eventFilter(watched, event);
    const auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() != Qt::Key_Space) return QFrame::eventFilter(watched, event);
    if (type == QEvent::KeyRelease) {
        if (!key->isAutoRepeat() && spaceHeld_) {
            spaceHeld_ = false;
            if (!panAnchor_) updateHoverCursor(mapFromGlobal(QCursor::pos()), key->modifiers());
            return true;
        }
        return QFrame::eventFilter(watched, event);
    }
    if (!isVisible() || !window() || !window()->isActiveWindow()) return QFrame::eventFilter(watched, event);
    if (workspace_.annotationCanvas_ && workspace_.annotationCanvas_->editingText()) return QFrame::eventFilter(watched, event);
    if (const auto* focus = QApplication::focusWidget()) {
        if (qobject_cast<const QLineEdit*>(focus) || qobject_cast<const QAbstractSpinBox*>(focus)
            || qobject_cast<const QPlainTextEdit*>(focus) || qobject_cast<const QTextEdit*>(focus)) {
            return QFrame::eventFilter(watched, event);
        }
    }
    const QPoint local = mapFromGlobal(QCursor::pos());
    if (!rect().contains(local) && !spaceHeld_) return QFrame::eventFilter(watched, event);
    spaceHeld_ = true;
    if (!panAnchor_ && !motion_) setCursor(Qt::OpenHandCursor);
    return true;
}

void CollageWorkspace::Canvas::placePanels(QFrame& tools, QFrame& layers, QFrame& bottom, QFrame& annotOptions)
{
    canvasTools_ = &tools;
    layerPanel_ = &layers;
    bottomTools_ = &bottom;
    annotOptions_ = &annotOptions;
    positionPanels();
}

void CollageWorkspace::Canvas::updatePanels()
{
    positionPanels();
}

void CollageWorkspace::Canvas::syncAnnotationViewport()
{
    if (!workspace_.annotationCanvas_) return;
    const QRectF board = artboard();
    workspace_.annotationCanvas_->setViewport(QRectF(workspace_.document_.canvasRect()), board, board);
}

void CollageWorkspace::Canvas::fitToView()
{
    zoom_ = 1;
    pan_ = {};
    update();
}

QRectF CollageWorkspace::Canvas::artboard() const
{
    const auto view = QRectF(rect()).adjusted(boardInset, boardInset, -boardInset, -boardInset);
    auto size = QSizeF(workspace_.document_.canvasRect().size());
    size.scale(view.size(), Qt::KeepAspectRatio);
    QRectF board(QPointF{}, size * zoom_);
    board.moveCenter(view.center() + pan_);
    return board;
}

void CollageWorkspace::Canvas::refreshSummary()
{
    const auto size = workspace_.document_.canvasRect().size();
    setAccessibleDescription(QStringLiteral("%1 × %2 像素").arg(size.width()).arg(size.height()));
}

void CollageWorkspace::Canvas::resizeEvent(QResizeEvent* event)
{
    QFrame::resizeEvent(event);
    if (canvasTools_) positionPanels();
}

void CollageWorkspace::Canvas::wheelEvent(QWheelEvent* event)
{
    if (motion_ || marquee_ || panAnchor_) return;
    const auto local = event->position();
    const auto anchor = toCanvas(local);
    const qreal steps = UiHelpers::wheelSteps(*event);
    zoom_ = qBound(0.25, zoom_ * std::pow(1.15, steps), 8.0);
    pan_ += local - mapping().map(anchor);
    update();
    event->accept();
}

void CollageWorkspace::Canvas::paintGrid(QPainter& painter, const QColor& lineColor) const
{
    painter.setPen(QPen(lineColor, 1.0));
    constexpr int gridStep = 40;
    const int offX = ((qRound(pan_.x()) % gridStep) + gridStep) % gridStep;
    const int offY = ((qRound(pan_.y()) % gridStep) + gridStep) % gridStep;
    for (int gx = offX; gx < width(); gx += gridStep) {
        for (int gy = offY; gy < height(); gy += gridStep) {
            painter.drawLine(gx - 2, gy, gx + 2, gy);
            painter.drawLine(gx, gy - 2, gx, gy + 2);
        }
    }
}

void CollageWorkspace::Canvas::paintArtboard(QPainter& painter, const QTransform& transform, const QRectF& board,
                                             const QColor& boardHint, const QColor& boardEdge)
{
    const auto& document = workspace_.document_;
    const bool transparentBg = document.properties().background.alpha() == 0;
    painter.save();
    painter.setClipRect(board);
    if (!transparentBg) painter.fillRect(board, palette().color(QPalette::Base));
    painter.setTransform(transform, true);
    document.paint(painter);
    painter.restore();
    if (transparentBg) {
        QPen dashPen(boardHint, 1.0, Qt::CustomDashLine);
        dashPen.setDashPattern({4.0, 3.0});
        painter.setPen(dashPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(board.adjusted(0.5, 0.5, -0.5, -0.5));
    } else {
        painter.setPen(QPen(boardEdge, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(board.adjusted(-0.5, -0.5, 0.5, 0.5));
    }
    if (workspace_.annotationCanvas_) {
        syncAnnotationViewport();
        workspace_.annotationCanvas_->paint(painter);
    }
    if (!workspace_.hasImages()) {
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(board, Qt::AlignCenter, QStringLiteral("将图片拖到画布"));
    }
}

void CollageWorkspace::Canvas::paintSelectionAndGuides(QPainter& painter, const QTransform& transform, const QRectF& board,
                                                       const QColor& accent, const QColor& snapGuide) const
{
    const auto& document = workspace_.document_;
    for (const auto id : workspace_.selected_) {
        const QRectF r = transform.mapRect(document.layer(id).bounds).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(accent, 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(r);
        for (const QPointF pt : {r.topLeft(), r.topRight(), r.bottomLeft(), r.bottomRight()}) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 64));
            painter.drawEllipse(pt, 5.0, 5.0);
            painter.setPen(QPen(accent, 1.5));
            painter.setBrush(Qt::white);
            painter.drawEllipse(pt, 4.0, 4.0);
        }
    }
    if (motion_ && moved_ && workspace_.selected_.size() == 1) {
        const QRectF active = transform.mapRect(document.layer(*workspace_.selected_.cbegin()).bounds);
        painter.setPen(QPen(snapGuide, 1.0));
        constexpr qreal tol = 6.0;
        if (qAbs(active.center().x() - board.center().x()) <= tol) {
            painter.drawLine(QPointF(board.center().x(), 0), QPointF(board.center().x(), height()));
        }
        if (qAbs(active.center().y() - board.center().y()) <= tol) {
            painter.drawLine(QPointF(0, board.center().y()), QPointF(width(), board.center().y()));
        }
    }
    if (marquee_) {
        QColor fill = accent;
        fill.setAlpha(28);
        painter.fillRect(*marquee_, fill);
        painter.setPen(QPen(accent, 1));
        painter.drawRect(*marquee_);
    }
}

void CollageWorkspace::Canvas::paintEvent(QPaintEvent* event)
{
    QFrame::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto tokens = ThemeManager::resolvedTokens(*this);
    paintGrid(painter, tokens.editorGridLine);
    const auto transform = mapping();
    const auto board = transform.mapRect(QRectF(workspace_.document_.canvasRect()));
    paintArtboard(painter, transform, board, tokens.editorBoardHint, tokens.editorBoardEdge);
    paintSelectionAndGuides(painter, transform, board, tokens.accent, tokens.editorSnapGuide);
    UiHelpers::paintStatusPill(painter, font(), QStringLiteral("%1%").arg(qRound(zoom_ * 100)),
                               rect(), Qt::AlignRight | Qt::AlignTop, 12);
}

void CollageWorkspace::Canvas::updateHoverCursor(QPointF point, Qt::KeyboardModifiers modifiers)
{
    if (workspace_.annotationCanvas_ && workspace_.annotationCanvas_->tool()) {
        setCursor(workspace_.annotationCanvas_->cursor());
        return;
    }
    if (spaceHeld_ || workspace_.document_.layerAt(toCanvas(point))) {
        setCursor(Qt::OpenHandCursor);
        return;
    }
    setCursor(modifiers.testAnyFlags(Qt::ShiftModifier | Qt::ControlModifier)
        ? Qt::CrossCursor
        : Qt::OpenHandCursor);
}

void CollageWorkspace::Canvas::mousePressEvent(QMouseEvent* event)
{
    setFocus(Qt::MouseFocusReason);
    const auto position = event->position();
    if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton
        || (event->button() == Qt::LeftButton && spaceHeld_)) {
        panAnchor_ = position - pan_;
        press_ = position;
        panFromBlank_ = false;
        panned_ = false;
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() == Qt::LeftButton && workspace_.annotationCanvas_ && workspace_.annotationCanvas_->tool()) {
        workspace_.annotationBase_ = workspace_.document_.render();
        syncAnnotationViewport();
        if (workspace_.annotationCanvas_->press(position)) return;
    }
    if (event->button() != Qt::LeftButton) return;
    press_ = position;
    additive_ = event->modifiers().testAnyFlags(Qt::ShiftModifier | Qt::ControlModifier);
    const auto hit = workspace_.document_.layerAt(toCanvas(position));
    auto selection = workspace_.selected_;
    if (!hit) {
        if (additive_) {
            marquee_ = QRectF(position, position);
        } else {
            panAnchor_ = position - pan_;
            panFromBlank_ = true;
            panned_ = false;
            setCursor(Qt::ClosedHandCursor);
        }
        return;
    }
    if (additive_ && selection.remove(*hit)) {
        workspace_.select(selection);
        return;
    }
    if (!additive_ && !selection.contains(*hit)) selection.clear();
    selection.insert(*hit);
    workspace_.select(selection);
    if (workspace_.document_.properties().layoutLocked) return;
    motion_ = mapping();
    workspace_.document_.beginMove();
    setCursor(Qt::ClosedHandCursor);
}

void CollageWorkspace::Canvas::mouseMoveEvent(QMouseEvent* event)
{
    const auto point = event->position();
    if (workspace_.annotationCanvas_ && workspace_.annotationCanvas_->dragging()) {
        workspace_.annotationCanvas_->move(point, event->modifiers());
        return;
    }
    if (panAnchor_) {
        if (panned_ || !panFromBlank_ || (point - press_).manhattanLength() >= QApplication::startDragDistance()) {
            panned_ = true;
            pan_ = point - *panAnchor_;
            update();
        }
    } else if (motion_) {
        if (moved_ || (point - press_).manhattanLength() >= QApplication::startDragDistance()) {
            moved_ = true;
            workspace_.document_.previewMove(workspace_.selected_, toCanvas(point) - toCanvas(press_));
            update();
        }
    } else if (marquee_) {
        marquee_ = QRectF(press_, point).normalized();
        update();
    } else {
        updateHoverCursor(point, event->modifiers());
    }
}

void CollageWorkspace::Canvas::mouseReleaseEvent(QMouseEvent* event)
{
    if (workspace_.annotationCanvas_ && workspace_.annotationCanvas_->dragging()) {
        workspace_.annotationCanvas_->release(event->position(), event->modifiers());
        return;
    }
    const auto point = event->position();
    if (panAnchor_ && (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton
                       || event->button() == Qt::LeftButton)) {
        if (panned_ || !panFromBlank_) {
            pan_ = point - *panAnchor_;
        } else {
            workspace_.select({});
        }
        panAnchor_.reset();
        panFromBlank_ = false;
        panned_ = false;
        updateHoverCursor(point, event->modifiers());
        update();
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    if (motion_) {
        if (moved_) workspace_.document_.previewMove(workspace_.selected_, toCanvas(point) - toCanvas(press_));
        workspace_.document_.finishMove();
        motion_.reset();
        moved_ = false;
        workspace_.refreshControls();
        workspace_.finishImport();
    } else if (marquee_) {
        marquee_.reset();
        auto ids = workspace_.document_.layersIn(QRectF(toCanvas(press_), toCanvas(point)).normalized());
        if (additive_) ids |= workspace_.selected_;
        workspace_.select(ids);
    }
    updateHoverCursor(point, event->modifiers());
}

void CollageWorkspace::Canvas::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space) {
        spaceHeld_ = true;
        if (!panAnchor_ && !motion_) setCursor(Qt::OpenHandCursor);
        return;
    }
    if (event->key() == Qt::Key_Shift || event->key() == Qt::Key_Control) {
        if (!panAnchor_ && !motion_ && !marquee_) updateHoverCursor(mapFromGlobal(QCursor::pos()), event->modifiers());
    }
    QFrame::keyPressEvent(event);
}

void CollageWorkspace::Canvas::keyReleaseEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space) {
        if (event->isAutoRepeat()) return;
        spaceHeld_ = false;
        if (!panAnchor_) updateHoverCursor(mapFromGlobal(QCursor::pos()), event->modifiers());
        return;
    }
    if (event->key() == Qt::Key_Shift || event->key() == Qt::Key_Control) {
        if (!panAnchor_ && !motion_ && !marquee_) updateHoverCursor(mapFromGlobal(QCursor::pos()), event->modifiers());
    }
    QFrame::keyReleaseEvent(event);
}

void CollageWorkspace::Canvas::focusOutEvent(QFocusEvent* event)
{
    spaceHeld_ = false;
    unsetCursor();
    QFrame::focusOutEvent(event);
}

void CollageWorkspace::Canvas::positionPanels()
{
    canvasTools_->adjustSize();
    canvasTools_->move(10, 10);
    bottomTools_->adjustSize();
    bottomTools_->move((width() - bottomTools_->width()) / 2, height() - bottomTools_->height() - 10);
    if (annotOptions_ && workspace_.annotationCanvas_ && workspace_.annotationCanvas_->hasOptions()) {
        workspace_.annotationCanvas_->fitOptions(qMax(120, width() - 20));
        annotOptions_->move(qBound(10, (width() - annotOptions_->width()) / 2, qMax(10, width() - annotOptions_->width() - 10)),
                            qMax(10, bottomTools_->y() - annotOptions_->height() - 6));
        annotOptions_->show();
        annotOptions_->raise();
    } else if (annotOptions_) {
        annotOptions_->hide();
    }
    const int top = canvasTools_->geometry().bottom() + 9;
    layerPanel_->setGeometry(10, top, 116, qMax(90, bottomTools_->y() - top - 8));
    layerPanel_->raise();
    bottomTools_->raise();
    canvasTools_->raise();
}

QTransform CollageWorkspace::Canvas::mapping() const
{
    if (motion_) return *motion_;
    return CoordinateMapper::between(QRectF(workspace_.document_.canvasRect()), artboard());
}
