#include "recording_annotation_overlay.h"

#include "annotation/annotation_canvas.h"
#include "config/capture_preferences.h"
#include "editor/editor_chrome.h"
#include "platform/screen_capture.h"
#include "theme/snowair_icons.h"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QToolButton>

RecordingAnnotationOverlay::RecordingAnnotationOverlay(const QRect& screenRegion, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      blankBase_(screenRegion.size().expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied)
{
    setObjectName(QStringLiteral("recordingAnnotationOverlay"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setMouseTracking(true);
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    blankBase_.fill(Qt::transparent);
    setGeometry(screenRegion);
    document_.setGeometry(QRectF(QPointF(), screenRegion.size()), QRectF(QPointF(), screenRegion.size()));

    toolBar_ = new QFrame(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    toolBar_->setObjectName(QStringLiteral("captureToolbar"));
    toolBar_->setAttribute(Qt::WA_TranslucentBackground);
    toolBar_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
    toolBar_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    auto* row = new QHBoxLayout(toolBar_);
    row->setContentsMargins(8, 4, 8, 4);
    row->setSpacing(4);

    optionsBar_ = new QFrame(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    optionsBar_->setAttribute(Qt::WA_TranslucentBackground);
    optionsBar_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
    optionsBar_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    canvas_ = new AnnotationCanvas(*this, blankBase_, document_, *optionsBar_, false);
    canvas_->setViewport(QRectF(QPointF(), screenRegion.size()), QRectF(rect()), QRectF(rect()));
    const auto preferences = CapturePreferences::load();
    const auto layout = preferences.toolbarLayout(CaptureToolbar::Kind::Recording);
    canvas_->addToolButtons(*row, Qt::ToolButtonIconOnly, &layout);

    auto* undoBtn = new QToolButton(toolBar_);
    undoBtn->setDefaultAction(canvas_->undoAction());
    undoBtn->setFixedSize(32, 32);
    EditorChrome::icon(*undoBtn, L'\ue63f', 20, canvas_->undoAction());
    row->addWidget(undoBtn);

    auto* clearBtn = new QToolButton(toolBar_);
    clearBtn->setAccessibleName(QStringLiteral("清空录屏标注"));
    clearBtn->setToolTip(clearBtn->accessibleName());
    clearBtn->setFixedSize(32, 32);
    EditorChrome::icon(*clearBtn, L'\ue60a', 20);
    connect(clearBtn, &QToolButton::clicked, this, &RecordingAnnotationOverlay::clearAnnotations);
    row->addWidget(clearBtn);

    connect(canvas_, &AnnotationCanvas::toolChanged, this, &RecordingAnnotationOverlay::placeToolBars);
    canvas_->setTool(AnnotationTool::Pen);
    excludeCaptureControls(*toolBar_);
    excludeCaptureControls(*optionsBar_);
    placeToolBars();
}

RecordingAnnotationOverlay::~RecordingAnnotationOverlay()
{
    if (toolBar_) toolBar_->deleteLater();
    if (optionsBar_) optionsBar_->deleteLater();
}

void RecordingAnnotationOverlay::setMouseThrough(bool enabled)
{
    mouseThrough_ = enabled;
    setWindowMouseThrough(*this, enabled);
    if (toolBar_) toolBar_->setVisible(!enabled && isVisible());
    if (optionsBar_) optionsBar_->setVisible(!enabled && isVisible() && canvas_ && canvas_->hasOptions());
}

void RecordingAnnotationOverlay::clearAnnotations()
{
    if (canvas_) canvas_->clear();
    update();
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
    const auto* scr = QApplication::screenAt(geometry().center());
    const QRect work = (scr ? scr : QApplication::primaryScreen())->availableGeometry();
    toolBar_->adjustSize();
    const int x = qBound(work.left(), geometry().center().x() - toolBar_->width() / 2,
                         qMax(work.left(), work.right() - toolBar_->width() + 1));
    int y = geometry().top() - 8 - toolBar_->height();
    if (y < work.top()) y = geometry().bottom() + 8;
    toolBar_->move(x, qBound(work.top(), y, qMax(work.top(), work.bottom() - toolBar_->height() + 1)));
    if (mouseThrough_) {
        if (toolBar_) toolBar_->hide();
        if (optionsBar_) optionsBar_->hide();
    } else {
        toolBar_->show();
        toolBar_->raise();
    }
    if (optionsBar_ && canvas_ && canvas_->hasOptions() && !mouseThrough_) {
        canvas_->fitOptions(work.width());
        const int ox = qBound(work.left(), x, qMax(work.left(), work.right() - optionsBar_->width() + 1));
        int oy = toolBar_->geometry().top() - 4 - optionsBar_->height();
        if (oy < work.top()) oy = toolBar_->geometry().bottom() + 4;
        optionsBar_->move(ox, qBound(work.top(), oy, qMax(work.top(), work.bottom() - optionsBar_->height() + 1)));
        optionsBar_->show();
        optionsBar_->raise();
    } else if (optionsBar_) {
        optionsBar_->hide();
    }
}
