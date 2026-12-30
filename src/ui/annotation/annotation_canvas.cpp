#include "annotation_canvas.h"

#include "actions/capture_toolbar.h"
#include "annotation_popovers.h"
#include "capture/capture_selection.h"
#include "editor/editor_chrome.h"
#include "common/floating_tip.h"
#include "imaging/coordinate_mapper.h"
#include "common/popover_bubble.h"
#include "common/prop_slider.h"
#include "overlay/capture_toolbar_widgets.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QActionGroup>
#include <QAbstractButton>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QDateTime>
#include <QFrame>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineF>
#include <QLineEdit>
#include <QPainter>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QtMath>

#include <array>
#include <cmath>
#include <utility>

namespace {


QCursor buildBrushCursor(int diameter, const QColor& accent, bool filledCenter)
{
    struct Key { int d; QRgb c; bool f; bool operator==(const Key&) const = default; };
    static Key lastKey{-1, 0, false};
    static QCursor lastCursor;
    const Key key{diameter, accent.rgba(), filledCenter};
    if (key == lastKey) return lastCursor;

    constexpr int dpr = 2;
    const int canvas = diameter + 6;
    QPixmap pm(canvas * dpr, canvas * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF center(canvas * 0.5, canvas * 0.5);
    const qreal r = diameter * 0.5;
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 185), 1.5));
    p.drawEllipse(center, r, r);
    p.setPen(QPen(accent.isValid() ? accent : QColor(Qt::white), 1.0));
    p.drawEllipse(center, qMax(1.0, r - 1.0), qMax(1.0, r - 1.0));
    if (filledCenter) {
        p.setPen(Qt::NoPen);
        p.setBrush(accent.isValid() ? accent : QColor(Qt::white));
        p.drawEllipse(center, 1.5, 1.5);
    }
    p.end();
    lastKey = key;
    lastCursor = QCursor(pm, canvas / 2, canvas / 2);
    return lastCursor;
}

} // namespace

bool AnnotationCanvas::supportsStyleEditing(AnnotationTool tool)
{
    return isConnectorTool(tool) || tool == AnnotationTool::Rectangle || tool == AnnotationTool::Pen
        || tool == AnnotationTool::Text || tool == AnnotationTool::Number;
}

AnnotationCanvas::AnnotationCanvas(QWidget& surface, const QImage& baseImage, AnnotationDocument& document,
                                    QFrame& options, bool screenshotTools,
                                    const CapturePreferences::InitialToolDefaults* initialDefaults)
    : QObject(&surface), surface_(surface), baseImage_(baseImage), annotationOptions_(&options),
      textEditor_(new QLineEdit(&surface)),
      document_(document), screenshotTools_(screenshotTools)
{
    (initialDefaults ? *initialDefaults : CapturePreferences::current().initialTools).applyTo(document_);
    buildControls();
    textEditor_->setObjectName(QStringLiteral("annotationTextEditor"));
    textEditor_->setAccessibleName(QStringLiteral("标注文字"));
    textEditor_->setPlaceholderText(QStringLiteral("输入文字"));
    textEditor_->installEventFilter(this);
    textEditor_->hide();
    connect(textEditor_, &QLineEdit::returnPressed, this, [this] { finishText(); });
    connect(textEditor_, &QLineEdit::textChanged, this, [this] { updateTextEditorWidth(); });

    laserTimer_.setInterval(16);
    connect(&laserTimer_, &QTimer::timeout, this, [this] {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        laserTrail_.prune(now);
        if (!laserTrail_.visible(now) && !laserDrawing_) {
            laserTimer_.stop();
        }
        surface_.update();
    });

    if (auto* themes = ThemeManager::active()) {
        connect(themes, &ThemeManager::themeChanged, this, [this] {
            if (!optionsBuilt_) return;
            rebuildToolForms();
            updateTextStrokeButton();
        });
    }
}

AnnotationCanvas::~AnnotationCanvas()
{
    if (colorPopover_ && !colorPopover_->parentWidget()) colorPopover_->deleteLater();
    if (nestedPopover_ && !nestedPopover_->parentWidget()) nestedPopover_->deleteLater();
    if (toolPicker_ && !toolPicker_->parentWidget()) toolPicker_->deleteLater();
}

QToolButton* AnnotationCanvas::addFloatingToolButton(QBoxLayout& toolbar, CaptureToolbar::Item id, bool enablePopovers)
{
    const auto& item = CaptureToolbar::entry(id);
    if (!item.annotation || !actions_.contains(*item.annotation)) return nullptr;
    if (enablePopovers && !buttonTip_) {
        buttonTip_ = new FloatingTip(surface_.window());
    }
    if (enablePopovers && !toolPicker_) {
        toolPicker_ = new ToolPickerPopover(annotationOptions_->parentWidget());
        toolPicker_->setBorderless(popoversBorderless_);
        if (buttonTip_) {
            buttonTip_->setSuppressed([this] { return toolPicker_ && toolPicker_->isVisible(); });
        }
        connect(toolPicker_, &ToolPickerPopover::entrySelected, this, [this](const QString& entryId) {
            if (const auto* entry = CaptureToolbar::find(entryId); entry && entry->annotation) {
                setTool(entry->annotation);
            }
        });
    }
    auto* action = drawingAction(*item.annotation);
    QToolButton* button = nullptr;
    if (auto* themes = ThemeManager::active()) {
        button = CaptureToolbarWidgets::button(*themes, id, *toolbar.parentWidget(), action);
        for (const auto subTool : CaptureToolbar::subTools(id)) {
            if (subTool == id) continue;
            if (const auto subAnn = CaptureToolbar::entry(subTool).annotation) {
                if (auto* subAct = drawingAction(*subAnn)) CaptureToolbarWidgets::bindActionIcon(*themes, subTool, *subAct);
            }
        }
    } else {
        button = new QToolButton(toolbar.parentWidget());
        button->setAccessibleName(action->text());
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setFixedSize(32, 32);
        EditorChrome::icon(*button, item.glyph, 24, action);
    }
    button->setProperty("canvasToolbarItem", int(id));
    if (enablePopovers) {
        button->installEventFilter(this);
        if (buttonTip_) {
            buttonTip_->bind(button, [button] { return button->accessibleName(); });
        }
    }
    toolbar.addWidget(button, 0, Qt::AlignVCenter);
    return button;
}

void AnnotationCanvas::addToolButtons(QBoxLayout& toolbar, Qt::ToolButtonStyle style,
                                      const CaptureToolbar::Layout* customLayout,
                                      bool enablePopovers)
{
    if (enablePopovers && !buttonTip_) {
        buttonTip_ = new FloatingTip(surface_.window());
    }
    if (enablePopovers && !toolPicker_) {
        toolPicker_ = new ToolPickerPopover(annotationOptions_->parentWidget());
        toolPicker_->setBorderless(popoversBorderless_);
        if (buttonTip_) {
            buttonTip_->setSuppressed([this] { return toolPicker_ && toolPicker_->isVisible(); });
        }
        connect(toolPicker_, &ToolPickerPopover::entrySelected, this, [this](const QString& id) {
            if (const auto* entry = CaptureToolbar::find(id)) setTool(entry->annotation);
        });
    }
    const auto addEntry = [&](const CaptureToolbar::Entry& item) {
        if (!item.annotation || !actions_.contains(*item.annotation)) return;
        auto* action = drawingAction(*item.annotation);
        auto* button = new QToolButton(toolbar.parentWidget());
        button->setAccessibleName(action->text());
        button->setDefaultAction(action);
        button->setToolButtonStyle(style);
        button->setProperty("canvasToolbarItem", int(item.id));
        if (style == Qt::ToolButtonIconOnly) {
            button->setFixedSize(32, 32);
            EditorChrome::icon(*button, item.glyph, 24, action);
        }
        if (enablePopovers) {
            button->installEventFilter(this);
            if (buttonTip_) {
                buttonTip_->bind(button, [button] { return button->accessibleName(); });
            }
        }
        toolbar.addWidget(button);
    };
    if (customLayout) {
        for (const auto id : *customLayout) addEntry(CaptureToolbar::entry(id));
    } else {
        for (const auto slot : CaptureToolbar::defaults()) addEntry(CaptureToolbar::entry(slot));
    }
}

void AnnotationCanvas::resetDefaults(const CapturePreferences::InitialToolDefaults* initialDefaults)
{
    (initialDefaults ? *initialDefaults : CapturePreferences::current().initialTools).applyTo(document_);
    watermarkColor_ = defaultAnnotationColor;
    if (watermarkOpacity_) {
        const QSignalBlocker block(watermarkOpacity_);
        watermarkOpacity_->setValue(CaptureAnnotation::kDefaultWatermarkOpacity);
    }
    if (watermarkAngle_) {
        const QSignalBlocker block(watermarkAngle_);
        watermarkAngle_->setValue(45);
    }
    setTool(std::nullopt);
}

void AnnotationCanvas::setTool(std::optional<AnnotationTool> tool)
{
    finishText();
    dismissPopovers();
    recentStyleTarget_.reset();
    deselect();
    clearLinkHint();
    updateTextHover(std::nullopt);
    tool_ = tool;
    for (auto* action : drawingTools_->actions()) {
        action->setChecked(tool_ == static_cast<AnnotationTool>(action->data().toInt()));
    }
    if (tool_ == AnnotationTool::Watermark) {
        if (document_.watermark()) syncWatermark();
        else applyWatermark();
    }
    rebuildToolForms();
    syncOptions();
    emit toolChanged();
}

void AnnotationCanvas::setViewport(QRectF imageBounds, QRectF viewport, QRectF clip)
{
    updateTextHover(std::nullopt);
    clip_ = clip.intersected(viewport);
    if (!imageBounds.isEmpty() && !viewport.isEmpty()) {
        documentToView_ = CoordinateMapper::between(imageBounds, viewport);
        viewToDocument_ = CoordinateMapper::between(viewport, imageBounds);
    }
    document_.setGeometry(imageBounds, clip_.isEmpty() ? QRectF{} : viewToDocument_.mapRect(clip_));
    document_.setFont(surface_.font());
}

QCursor AnnotationCanvas::cursor() const
{
    if (!tool_) return Qt::ArrowCursor;
    if (*tool_ == AnnotationTool::Text) return Qt::IBeamCursor;
    if (*tool_ == AnnotationTool::Watermark) return Qt::ArrowCursor;
    if (*tool_ == AnnotationTool::Pen || *tool_ == AnnotationTool::Eraser
        || *tool_ == AnnotationTool::Mosaic || *tool_ == AnnotationTool::Laser) {
        const qreal scale = qMax<qreal>(documentToView_.m11(), 0.25);
        const int baseSize = document_.size(*tool_);
        const int diameter = qBound(8, qRound(baseSize * scale * (*tool_ == AnnotationTool::Laser ? 1.6 : 1.0)), 96);
        const QColor ring = (*tool_ == AnnotationTool::Eraser || *tool_ == AnnotationTool::Mosaic)
            ? QColor(Qt::white) : document_.style().color;
        return buildBrushCursor(diameter, ring, *tool_ == AnnotationTool::Pen || *tool_ == AnnotationTool::Laser);
    }
    return Qt::CrossCursor;
}

std::optional<Qt::CursorShape> AnnotationCanvas::hoverLink(QPointF position)
{
    std::optional<LinkHint> hint;
    if (screenshotTools_ && (!tool_ || isConnectorTool(*tool_)) && !gripAt(position).isHandle()) {
        const auto where = viewToDocument_.map(position);
        if (const auto index = document_.linkDeleteHandleAt(where)) {
            const auto line = document_.resolvedAnnotation(*index);
            hint = LinkHint{documentToView_.map(line.placement.map((line.start + line.end) / 2)), index};
        } else if (tool_) {
            if (const auto anchor = document_.linkAnchorAt(where)) hint = LinkHint{documentToView_.map(*anchor), {}};
        }
    }
    if (std::exchange(linkHint_, hint) != hint) surface_.update();
    if (!hint) return {};
    return hint->remove ? Qt::PointingHandCursor : Qt::CrossCursor;
}

void AnnotationCanvas::clearLinkHint()
{
    if (std::exchange(linkHint_, std::nullopt)) surface_.update();
}

void AnnotationCanvas::updateTextHover(std::optional<QPointF> position)
{
    std::optional<qsizetype> text;
    if (position && !editingText() && tool_ != AnnotationTool::Eraser && tool_ != AnnotationTool::Mosaic) {
        const auto textOnly = [this](std::optional<qsizetype> index) {
            return index && document_.annotations().at(*index).tool == AnnotationTool::Text ? index : std::nullopt;
        };
        const auto where = viewToDocument_.map(*position);
        text = textOnly(document_.hitTest(where));
        if (!text) text = textOnly(document_.hitTestForSelection(where, documentToView_));
    }
    if (std::exchange(hoveredText_, text) != text) surface_.update();
}

bool AnnotationCanvas::press(QPointF position)
{
    finishText();
    dismissPopovers();
    if (!tool_ || !clip_.contains(position)) return false;
    if (tool_ == AnnotationTool::Mosaic) emit mosaicSamplingRequested();
    if (tool_ == AnnotationTool::Watermark) return true;
    if (tool_ == AnnotationTool::Laser) {
        laserDrawing_ = true;
        laserTrail_.breakStroke();
        laserTrail_.addPoint(viewToDocument_.map(position), QDateTime::currentMSecsSinceEpoch());
        if (!laserTimer_.isActive()) laserTimer_.start();
        surface_.update();
        return true;
    }
    if (std::exchange(recentStyleTarget_, std::nullopt)) syncOptions();
    deselect();
    clearLinkHint();
    if (*tool_ == AnnotationTool::Text) {
        openTextEditor(position, document_.style(), document_.size(AnnotationTool::Text));
    } else {
        document_.begin(*tool_, viewToDocument_.map(position), screenshotTools_);
    }
    surface_.update();
    return true;
}

void AnnotationCanvas::openTextEditor(QPointF position, const CaptureAnnotation& style, int size)
{
    textPreedit_.clear();
    const int pixelSize = qMax(1, qRound(size * documentToView_.m22()));
    QFont inputFont = surface_.font();
    inputFont.setPixelSize(pixelSize);
    inputFont.setBold(style.bold);
    inputFont.setItalic(style.italic);
    const QFontMetrics metrics(inputFont);
    const int fieldHeight = metrics.height() + 8;
    const int minWidth = metrics.horizontalAdvance(QStringLiteral("输入文字")) + 18;
    const int right = qFloor(clip_.right());
    const int left = qCeil(clip_.left());
    const int top = qCeil(clip_.top());
    const int x = qBound(left, qFloor(position.x()), qMax(left, right - minWidth));
    const int y = qBound(top, qFloor(position.y()), qMax(top, qFloor(clip_.bottom()) - fieldHeight));
    if (!editingIndex_) document_.begin(AnnotationTool::Text, viewToDocument_.map(QPointF(x + 4, y + 4)));
    textEditor_->move(x, y);
    textEditor_->setText(editingIndex_ ? style.text : QString{});
    syncTextEditorAppearance();
    textEditor_->show();
    textEditor_->raise();
    textEditor_->setFocus(Qt::OtherFocusReason);
    textEditor_->selectAll();
}

void AnnotationCanvas::syncTextEditorAppearance()
{
    if (!textEditor_ || !editingText()) return;
    QColor color = document_.style().color;
    int size = document_.size(AnnotationTool::Text);
    bool bold = document_.style().bold;
    bool italic = document_.style().italic;
    if (editingIndex_) {
        const auto& mark = document_.annotations().at(*editingIndex_);
        color = mark.color;
        size = mark.size;
        bold = mark.bold;
        italic = mark.italic;
    } else {
        if (const auto draftColor = document_.textDraftColor()) color = *draftColor;
        if (const auto draftSize = document_.textDraftSize()) size = *draftSize;
    }
    const int pixelSize = qMax(1, qRound(size * documentToView_.m22()));
    QFont inputFont = surface_.font();
    inputFont.setPixelSize(pixelSize);
    inputFont.setBold(bold);
    inputFont.setItalic(italic);
    updateTextEditorStyle(color, pixelSize, bold, italic);
    textEditor_->setFont(inputFont);
    updateTextEditorWidth();
}

void AnnotationCanvas::updateTextEditorWidth()
{
    if (!textEditor_) return;
    const QFontMetrics metrics(textEditor_->font());
    const int fieldHeight = metrics.height() + 8;
    const int minContentWidth = metrics.horizontalAdvance(QStringLiteral("输入文字"));
    const QString display = textEditor_->text() + textPreedit_;
    const int textWidth = qMax(metrics.horizontalAdvance(display), metrics.boundingRect(display).width());
    const int contentWidth = qMax(minContentWidth, textWidth);
    constexpr int horizontalPadding = 18;
    const int left = qCeil(clip_.left());
    const int top = qCeil(clip_.top());
    const int right = qFloor(clip_.right());
    const int bottom = qFloor(clip_.bottom());
    const int x = qBound(left, textEditor_->x(), qMax(left, right - 28));
    const int y = qBound(top, textEditor_->y(), qMax(top, bottom - fieldHeight));
    const int maxWidth = qMax(28, right - x);
    const int minWidth = qMin(minContentWidth + horizontalPadding, maxWidth);
    const int width = qBound(minWidth, contentWidth + horizontalPadding, maxWidth);
    textEditor_->setGeometry(x, y, width, fieldHeight);
}

void AnnotationCanvas::updateTextEditorStyle(const QColor& color, int pixelSize, bool bold, bool italic)
{
    const QColor background = color.lightness() > 158 ? QColor("#262626") : QColor("#ffffff");
    // arch-guard: allow-dynamic-style
    textEditor_->setStyleSheet(QStringLiteral(
        "QLineEdit { color: %1; background: %2; border: 1px solid #34c759; padding: 0 3px;"
        " font-size: %3px; font-weight: %4; font-style: %5; }")
        .arg(color.name(), background.name())
        .arg(pixelSize)
        .arg(bold ? QStringLiteral("bold") : QStringLiteral("normal"),
             italic ? QStringLiteral("italic") : QStringLiteral("normal")));
}

bool AnnotationCanvas::move(QPointF position, Qt::KeyboardModifiers modifiers)
{
    if (!dragging()) return false;
    const auto where = viewToDocument_.map(position);
    if (laserDrawing_) {
        laserTrail_.addPoint(where, QDateTime::currentMSecsSinceEpoch());
        if (!laserTimer_.isActive()) laserTimer_.start();
        surface_.update();
        return true;
    }
    if (marquee_) {
        marquee_->end = position;
    } else if (editDrag_ && editDrag_->grip.rotate) {
        const auto pivot = editDrag_->outline.boundingRect().center();
        const auto angle = [pivot](QPointF point) { return std::atan2(point.y() - pivot.y(), point.x() - pivot.x()); };
        qreal degrees = std::remainder(qRadiansToDegrees(angle(where) - angle(editDrag_->start)), 360.0);
        if (modifiers.testFlag(Qt::ShiftModifier)) degrees = qRound(degrees / 45) * 45;
        QTransform turn;
        turn.translate(pivot.x(), pivot.y()).rotate(degrees).translate(-pivot.x(), -pivot.y());
        document_.transformEdit(turn, baseImage_);
        groupOutline_ = turn.map(editDrag_->outline);
    } else if (editDrag_) {
        const auto delta = where - editDrag_->start;
        document_.moveEdit(delta, baseImage_, editDrag_->grip.edges, editDrag_->grip.arrowEnd);
        groupOutline_ = editDrag_->outline.translated(delta);
    } else {
        document_.move(where);
    }
    surface_.update();
    return true;
}

bool AnnotationCanvas::handleMouseEvent(QEvent* event)
{
    if (!event) return false;
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        return mouse->button() == Qt::LeftButton && press(mouse->position());
    }
    case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        return move(mouse->position(), mouse->modifiers());
    }
    case QEvent::MouseButtonRelease: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        return mouse->button() == Qt::LeftButton && release(mouse->position(), mouse->modifiers());
    }
    default:
        return false;
    }
}

bool AnnotationCanvas::release(QPointF position, Qt::KeyboardModifiers modifiers)
{
    if (!dragging()) return false;
    if (laserDrawing_) {
        laserTrail_.addPoint(viewToDocument_.map(position), QDateTime::currentMSecsSinceEpoch());
        laserTrail_.breakStroke();
        laserDrawing_ = false;
        surface_.update();
        return true;
    }
    if (const auto marquee = std::exchange(marquee_, std::nullopt)) {
        auto selection = document_.hitTest(viewToDocument_.mapRect(QRectF(marquee->start, position).normalized()));
        if (marquee->additive) selection.append(selected_);
        selectMembers(selection);
    } else if (editDrag_) {
        move(position, modifiers);
        document_.finishEdit();
        editDrag_.reset();
    } else {
        const auto index = document_.annotations().size();
        document_.end(viewToDocument_.map(position), baseImage_);
        if (document_.annotations().size() > index) {
            const auto created = document_.annotations().at(index).tool;
            if (created == AnnotationTool::Arrow) {
                selectMembers({index});
                selectionIsFresh_ = true;
            } else if (supportsStyleEditing(created)) {
                recentStyleTarget_ = index;
            }
        }
    }
    refresh();
    return true;
}

void AnnotationCanvas::finishText(bool commit)
{
    if (commit && tool_ == AnnotationTool::Watermark && watermarkText_ && watermarkText_->isModified()) applyWatermark();
    if (!editingText()) return;
    if (const auto index = std::exchange(editingIndex_, std::nullopt)) {
        if (commit) document_.replaceText(*index, textEditor_->text());
    } else {
        const auto newIndex = document_.annotations().size();
        document_.finishText(commit ? textEditor_->text() : QString{});
        if (document_.annotations().size() > newIndex) recentStyleTarget_ = newIndex;
    }
    const bool restoreFocus = textEditor_->hasFocus();
    textPreedit_.clear();
    textEditor_->hide();
    if (restoreFocus) surface_.setFocus(Qt::OtherFocusReason);
    updateColorButtons();
    updateTextStrokeButton();
    refresh();
}

bool AnnotationCanvas::undo()
{
    if (editingText() || dragging() || !document_.undo()) return false;
    updateTextHover(std::nullopt);
    groupOutline_.clear();
    selectMembers(selected_);
    syncWatermark();
    clearLinkHint();
    refresh();
    return true;
}

bool AnnotationCanvas::redo()
{
    if (editingText() || dragging() || !document_.redo()) return false;
    updateTextHover(std::nullopt);
    groupOutline_.clear();
    selectMembers(selected_);
    syncWatermark();
    clearLinkHint();
    refresh();
    return true;
}

void AnnotationCanvas::clear()
{
    dismissPopovers();
    updateTextHover(std::nullopt);
    if (std::exchange(recentStyleTarget_, std::nullopt)) syncOptions();
    deselect();
    clearLinkHint();
    editingIndex_.reset();
    laserTrail_.clear();
    laserDrawing_ = false;
    laserTimer_.stop();
    document_.clear();
    textPreedit_.clear();
    textEditor_->hide();
    refresh();
}

void AnnotationCanvas::paint(QPainter& painter) const
{
    if (clip_.isEmpty()) return;
    painter.save();
    painter.setWorldTransform(documentToView_, true);
    document_.paint(painter, baseImage_);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (laserTrail_.visible(now)) {
        laserTrail_.paint(painter, document_.style().color,
                          qMax<qreal>(4.0, document_.size(AnnotationTool::Laser) * 1.6), now);
    }
    painter.restore();
    paintSelection(painter);
    if (linkHint_) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor accent("#34c759");
        const auto center = linkHint_->position;
        const bool remove = linkHint_->remove.has_value();
        if (remove) {
            painter.setPen(QPen(accent, 1.5));
            painter.setBrush(Qt::white);
            painter.drawEllipse(center, 9.0, 9.0);
            painter.setPen(QPen(accent, 1.6, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(center - QPointF(4, 4), center + QPointF(4, 4));
            painter.drawLine(center - QPointF(4, -4), center + QPointF(4, -4));
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 64));
            painter.drawEllipse(center, 5.5, 5.5);
            painter.setPen(QPen(Qt::white, 1.5));
            painter.setBrush(accent);
            painter.drawEllipse(center, 4.0, 4.0);
            const QString tip = QStringLiteral("拖动可连线");
            auto f = painter.font();
            f.setPixelSize(12);
            painter.setFont(f);
            const int tw = painter.fontMetrics().horizontalAdvance(tip) + 16;
            const QRectF pill(center.x() + 10.0, center.y() + 10.0, tw, 24.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 184));
            painter.drawRoundedRect(pill, 6.0, 6.0);
            painter.setPen(Qt::white);
            painter.drawText(pill, Qt::AlignCenter, tip);
        }
        painter.restore();
    }
}

void AnnotationCanvas::refresh()
{
    undoAction_->setEnabled(canUndo());
    surface_.update();
    emit changed();
}

bool AnnotationCanvas::eventFilter(QObject* watched, QEvent* event)
{
    if (toolPicker_) {
        if (auto* btn = qobject_cast<QToolButton*>(watched); btn && btn->property("canvasToolbarItem").isValid()) {
            const auto item = static_cast<CaptureToolbar::Item>(btn->property("canvasToolbarItem").toInt());
            if (event->type() == QEvent::Enter) {
                const auto entries = ToolPickerPopover::annotationEntries(item, tool_, screenshotTools_);
                if (!entries.isEmpty()) {
                    if (buttonTip_) buttonTip_->hideFor();
                    toolPicker_->openFor(btn, entries, popoverWorkArea());
                } else {
                    toolPicker_->scheduleHide();
                }
            } else if (event->type() == QEvent::Leave) {
                if (toolPicker_->anchorWidget() == btn) toolPicker_->scheduleHide();
            } else if (event->type() == QEvent::MouseButtonPress) {
                toolPicker_->hide();
            }
        }
    }
    if (watched == watermarkText_ && event->type() == QEvent::ShortcutOverride) {
        const auto key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            event->accept();
            return true;
        }
    }
    if (watched == textEditor_ && event->type() == QEvent::InputMethod) {
        textPreedit_ = static_cast<QInputMethodEvent*>(event)->preeditString();
        updateTextEditorWidth();
    }
    if (watched == textEditor_ && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        const bool escape = key->key() == Qt::Key_Escape;
        if (event->type() == QEvent::ShortcutOverride
            && (escape || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress && escape) {
            finishText(false);
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}
