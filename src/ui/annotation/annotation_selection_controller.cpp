#include "annotation/annotation_canvas.h"

#include "capture/capture_selection.h"

#include <QLineF>
#include <QPainter>
#include <QToolButton>
#include <QtMath>

#include <cmath>
#include <utility>

AnnotationCanvas::Grip AnnotationCanvas::gripAt(QPointF position) const
{
    if (selected_.isEmpty()) return {};
    if (selected_.size() > 1) {
        const auto outline = documentToView_.map(groupOutline());
        return {.rotate = QLineF(position, rotationHandle(outline)).length() <= 10};
    }
    if (!clip_.contains(position)) return {};
    const auto annotation = document_.resolvedAnnotation(selected_.first());
    const auto toView = annotation.placement * documentToView_;
    if (isConnectorTool(annotation.tool)) {
        for (const bool end : {true, false}) {
            if (QLineF(position, toView.map(end ? annotation.end : annotation.start)).length() <= 6) {
                return {.arrowEnd = end};
            }
        }
    } else if (annotation.hasBoxHandles()) {
        const auto bounds = QRectF(annotation.start, annotation.end).normalized();
        return {CaptureSelection::edgesAt(bounds, toView.inverted().map(position), 5)};
    }
    return {};
}

QPolygonF AnnotationCanvas::groupOutline() const
{
    if (selected_.size() < 2) return {};
    if (!groupOutline_.isEmpty()) return groupOutline_;
    return QPolygonF(document_.bounds(selected_).adjusted(-3, -3, 3, 3));
}

QPointF AnnotationCanvas::rotationHandle(const QPolygonF& outline) const
{
    const QPointF top = (outline.at(0) + outline.at(1)) / 2;
    const QPointF travel = top - outline.boundingRect().center();
    const auto point = top + travel * (22 / std::hypot(travel.x(), travel.y()));
    const auto area = QRectF(surface_.rect()).adjusted(10, 10, -10, -10);
    return {qBound(area.left(), point.x(), area.right()), qBound(area.top(), point.y(), area.bottom())};
}

void AnnotationCanvas::selectMembers(const QList<qsizetype>& indices)
{
    selectionIsFresh_ = false;
    auto selection = document_.expandGroups(indices);
    if (selection != selected_) {
        groupOutline_.clear();
        recentStyleTarget_.reset();
    }
    if (recentStyleTarget_ && (*recentStyleTarget_ >= document_.annotations().size()
        || document_.annotations().at(*recentStyleTarget_).erased)) recentStyleTarget_.reset();
    selected_ = std::move(selection);
    syncOptions();
    surface_.update();
    emit selectionChanged();
}

std::optional<qsizetype> AnnotationCanvas::styleTarget() const
{
    if (selected_.isEmpty()) return recentStyleTarget_;
    if (selected_.size() == 1 && supportsStyleEditing(document_.annotations().at(selected_.first()).tool)) {
        return selected_.first();
    }
    return {};
}

std::optional<qsizetype> AnnotationCanvas::textStrokeTarget() const
{
    const auto target = styleTarget();
    if (target && document_.annotations().at(*target).tool == AnnotationTool::Text) return target;
    return {};
}

bool AnnotationCanvas::editingFreshMark() const
{
    return (selected_.isEmpty() && recentStyleTarget_.has_value())
        || (selected_.size() == 1 && selectionIsFresh_);
}

std::optional<Qt::CursorShape> AnnotationCanvas::existingCursor(QPointF position) const
{
    if (tool_ == AnnotationTool::Eraser || tool_ == AnnotationTool::Mosaic) return {};
    const auto grip = gripAt(position);
    if (grip.rotate) return Qt::OpenHandCursor;
    if (grip.edges) return CaptureSelection::resizeCursor(grip.edges);
    if (grip.arrowEnd) return Qt::CrossCursor;
    const auto where = viewToDocument_.map(position);
    if (document_.hitTestForSelection(where, documentToView_) || groupOutline().containsPoint(where, Qt::OddEvenFill)) {
        return Qt::SizeAllCursor;
    }
    return {};
}

bool AnnotationCanvas::pressExisting(QPointF position, bool additive, bool allowMarquee)
{
    finishText();
    if (tool_ == AnnotationTool::Eraser || (tool_ == AnnotationTool::Mosaic && !additive)) return false;
    const auto where = viewToDocument_.map(position);
    const auto grip = gripAt(position);
    if (screenshotTools_ && !additive && !grip.isHandle() && (!tool_ || isConnectorTool(*tool_))) {
        if (linkHint_ && linkHint_->remove && document_.linkDeleteHandleAt(where) == linkHint_->remove) {
            document_.remove(*linkHint_->remove);
            selectMembers(selected_);
            clearLinkHint();
            refresh();
            return true;
        }
        if (tool_ && document_.linkAnchorAt(where)) return false;
    }
    clearLinkHint();
    const auto hit = document_.hitTestForSelection(where, documentToView_);
    if (hit && additive && !grip.rotate) {
        auto selection = selected_;
        const auto members = document_.expandGroups({*hit});
        if (selection.contains(*hit)) {
            for (const auto member : members) selection.removeAll(member);
        } else {
            selection.append(members);
        }
        selectMembers(selection);
        return true;
    }
    const auto outline = groupOutline();
    const bool inGroup = !additive && (outline.containsPoint(where, Qt::OddEvenFill)
        || (selected_.size() > 1 && hit && selected_.contains(*hit)));
    if (!grip.isHandle() && !inGroup && !hit) {
        if (tool_ == AnnotationTool::Text) {
            const auto content = document_.hitTest(where);
            if (content && document_.annotations().at(*content).tool == AnnotationTool::Text) {
                deselect();
                return true;
            }
        }
        if (allowMarquee && !tool_ && document_.hasVisibleAnnotations()) {
            if (!additive) deselect();
            marquee_ = Marquee{position, position, additive};
            surface_.update();
            return true;
        }
        deselect();
        return false;
    }
    if (!grip.isHandle() && !inGroup && hit && (selected_.size() != 1 || selected_.first() != *hit)) selectMembers({*hit});
    editDrag_ = EditDrag{where, grip, groupOutline()};
    document_.beginEdit(selected_);
    surface_.update();
    return true;
}

bool AnnotationCanvas::editTextAt(QPointF position)
{
    const auto index = document_.hitTest(viewToDocument_.map(position));
    if (!index) return false;
    const auto& annotation = document_.annotations().at(*index);
    if (annotation.tool != AnnotationTool::Text) return false;
    editingIndex_ = index;
    selectMembers({*index});
    openTextEditor(documentToView_.map(annotation.placement.map(annotation.start)) - QPointF(4, 4), annotation, annotation.size);
    return true;
}

bool AnnotationCanvas::deselect()
{
    if (selected_.isEmpty() && !marquee_) return false;
    if (std::exchange(editDrag_, std::nullopt)) document_.finishEdit(false);
    marquee_.reset();
    selectMembers({});
    return true;
}

bool AnnotationCanvas::nudgeSelected(QPointF delta)
{
    if (selected_.isEmpty() || dragging() || editingText()) return false;
    const auto offset = viewToDocument_.map(delta) - viewToDocument_.map(QPointF{});
    groupOutline_ = groupOutline().translated(offset);
    document_.beginEdit(selected_);
    document_.moveEdit(offset, baseImage_);
    document_.finishEdit();
    refresh();
    return true;
}

bool AnnotationCanvas::deleteSelected()
{
    if (selected_.isEmpty() || dragging() || editingText()) return false;
    document_.remove(selected_);
    updateTextHover(std::nullopt);
    deselect();
    refresh();
    return true;
}

bool AnnotationCanvas::changeGroup(bool grouped)
{
    if (dragging() || editingText() || !document_.setGrouped(selected_, grouped)) return false;
    selectMembers(selected_);
    refresh();
    return true;
}

void AnnotationCanvas::paintSelection(QPainter& painter) const
{
    if (editingText()) return;
    const QColor accent("#34c759");
    const auto paintFrame = [&](qsizetype index) {
        painter.save();
        painter.setClipRect(clip_, Qt::IntersectClip);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(accent, 1, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(document_.selectionFrame(index, documentToView_));
        painter.restore();
    };
    if (hoveredText_ && !selected_.contains(*hoveredText_) && !dragging()) paintFrame(*hoveredText_);
    if (selected_.isEmpty() && !marquee_) return;

    painter.save();
    if (marquee_) {
        const auto area = QRectF(marquee_->start, marquee_->end).normalized().intersected(clip_);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(accent, 1, Qt::DashLine));
        painter.drawRect(area);
    }
    if (selected_.size() > 1) {
        const auto viewOutline = documentToView_.map(groupOutline());
        painter.setPen(QPen(accent, 1.5, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(viewOutline);
        const auto knob = rotationHandle(viewOutline);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(accent, 1.4));
        painter.drawLine((viewOutline.at(0) + viewOutline.at(1)) / 2, knob);
        painter.setBrush(Qt::white);
        painter.drawEllipse(knob, 8, 8);
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(knob - QPointF(4, 4), QSizeF(8, 8)), 35 * 16, 280 * 16);
        painter.drawLine(knob + QPointF(3, -2), knob + QPointF(4, -5));
        painter.restore();
        return;
    }
    if (selected_.isEmpty()) {
        painter.restore();
        return;
    }
    const auto annotation = document_.resolvedAnnotation(selected_.first());
    const auto toView = annotation.placement * documentToView_;
    painter.setClipRect(clip_, Qt::IntersectClip);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto handle = [&painter, &accent](QPointF point) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 64));
        painter.drawEllipse(point, 5.0, 5.0);
        painter.setPen(QPen(Qt::white, 1.5));
        painter.setBrush(accent);
        painter.drawEllipse(point, 4.0, 4.0);
    };
    if (isConnectorTool(annotation.tool)) {
        handle(toView.map(annotation.start));
        handle(toView.map(annotation.end));
    } else if (annotation.hasBoxHandles()) {
        painter.setPen(QPen(accent, 1, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        const auto bounds = QRectF(annotation.start, annotation.end).normalized();
        painter.drawPolygon(toView.map(QPolygonF(bounds)));
        for (const QPointF point : {bounds.topLeft(), bounds.topRight(), bounds.bottomLeft(), bounds.bottomRight(),
                QPointF(bounds.center().x(), bounds.top()), QPointF(bounds.center().x(), bounds.bottom()),
                QPointF(bounds.left(), bounds.center().y()), QPointF(bounds.right(), bounds.center().y())}) handle(toView.map(point));
    } else {
        paintFrame(selected_.first());
    }
    painter.restore();
}
