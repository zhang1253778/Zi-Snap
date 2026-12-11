#include "reorderable_image_list.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

#include <utility>

ReorderableImageList::ReorderableImageList(std::function<void(int, int)> move) : move_(std::move(move))
{
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    scroll_.setInterval(30);
    connect(&scroll_, &QTimer::timeout, this, [this] {
        if (!viewport()->rect().contains(pointer_)) return;
        const auto delta = pointer_.y() < 24 ? -12 : pointer_.y() >= viewport()->height() - 24 ? 12 : 0;
        if (!delta) return;
        auto* bar = verticalScrollBar();
        bar->setValue(bar->value() + delta);
        updateInsertion();
    });
}

void ReorderableImageList::mousePressEvent(QMouseEvent* event)
{
    QListWidget::mousePressEvent(event);
    if (event->button() != Qt::LeftButton) return;
    press_ = event->position().toPoint();
    source_ = indexAt(press_).row();
}

void ReorderableImageList::mouseMoveEvent(QMouseEvent* event)
{
    if (source_ < 0) return QListWidget::mouseMoveEvent(event);
    pointer_ = event->position().toPoint();
    if (!dragging_ && (pointer_ - press_).manhattanLength() < QApplication::startDragDistance()) return;
    if (!std::exchange(dragging_, true)) scroll_.start();
    viewport()->setCursor(Qt::ClosedHandCursor);
    updateInsertion();
}

void ReorderableImageList::mouseReleaseEvent(QMouseEvent* event)
{
    QListWidget::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton) return;
    const auto source = std::exchange(source_, -1);
    if (!std::exchange(dragging_, false)) return;
    scroll_.stop();
    before_ = -1;
    viewport()->unsetCursor();
    viewport()->update();
    const auto point = event->position().toPoint();
    if (!viewport()->rect().contains(point)) return;
    const int before = insertionAt(point);
    const int destination = before > source ? before - 1 : before;
    if (source != destination) move_(source, destination);
}

void ReorderableImageList::paintEvent(QPaintEvent* event)
{
    QListWidget::paintEvent(event);
    if (before_ < 0 || !count()) return;
    const bool pastLast = before_ == count();
    const auto target = visualItemRect(item(pastLast ? count() - 1 : before_));
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#34c759"), 3, Qt::SolidLine, Qt::RoundCap));
    if (viewMode() == IconMode) {
        const int x = pastLast ? target.right() + 4 : target.left() - 4;
        painter.drawLine(x, target.top() + 8, x, target.bottom() - 8);
    } else {
        const int y = pastLast ? target.bottom() : target.top();
        painter.drawLine(4, y, viewport()->width() - 4, y);
    }
}

void ReorderableImageList::updateInsertion()
{
    before_ = viewport()->rect().contains(pointer_) ? insertionAt(pointer_) : -1;
    viewport()->update();
}

int ReorderableImageList::insertionAt(QPoint point) const
{
    if (viewMode() == IconMode) {
        const int half = gridSize().height() / 2;
        for (int row = 0; row < count(); ++row) {
            const auto center = visualItemRect(item(row)).center();
            if (point.y() < center.y() - half || (qAbs(point.y() - center.y()) <= half && point.x() < center.x())) return row;
        }
        return count();
    }
    const auto target = indexAt(QPoint(1, point.y()));
    if (!target.isValid()) return point.y() < visualItemRect(item(0)).top() ? 0 : count();
    return target.row() + (point.y() >= visualRect(target).center().y());
}
