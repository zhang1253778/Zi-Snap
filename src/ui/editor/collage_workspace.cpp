#include "collage_workspace.h"
#include "annotation/annotation_canvas.h"
#include "editor_chrome.h"
#include "editor_image_files.h"
#include "common/prop_slider.h"
#include "common/reorderable_image_list.h"
#include "settings/settings_controls.h"
#include "theme/theme_manager.h"

#include "imaging/coordinate_mapper.h"
#include "imaging/image_io.h"

#include <QButtonGroup>
#include <QApplication>
#include <QDropEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QResizeEvent>
#include <QShortcut>
#include <QSlider>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace {

constexpr int boardInset = 22;

QLabel* heading(const QString& text)
{
    auto* label = new QLabel(text);
    label->setObjectName(QStringLiteral("collageHeading"));
    return label;
}

quint64 layerId(const QListWidgetItem& item)
{
    return item.data(Qt::UserRole).toULongLong();
}

} // namespace

class CollageWorkspace::Canvas final : public QFrame
{
public:
    explicit Canvas(CollageWorkspace& workspace) : QFrame(&workspace), workspace_(workspace)
    {
        setObjectName(QStringLiteral("collageCanvas"));
        setAccessibleName(QStringLiteral("拼图画布"));
        setMinimumSize(220, 250);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        refreshSummary();
    }

    void placePanels(QFrame& tools, QFrame& layers, QFrame& bottom, QFrame& annotOptions)
    {
        canvasTools_ = &tools;
        layerPanel_ = &layers;
        bottomTools_ = &bottom;
        annotOptions_ = &annotOptions;
        positionPanels();
    }

    void updatePanels() { positionPanels(); }

    void syncAnnotationViewport()
    {
        if (!workspace_.annotationCanvas_) return;
        const QRectF board = artboard();
        workspace_.annotationCanvas_->setViewport(QRectF(workspace_.document_.canvasRect()), board, board);
    }

    void fitToView()
    {
        zoom_ = 1;
        pan_ = {};
        update();
    }

    QRectF artboard() const
    {
        const auto view = QRectF(rect()).adjusted(boardInset, boardInset, -boardInset, -boardInset);
        auto size = QSizeF(workspace_.document_.canvasRect().size());
        size.scale(view.size(), Qt::KeepAspectRatio);
        QRectF board(QPointF{}, size * zoom_);
        board.moveCenter(view.center() + pan_);
        return board;
    }

    bool dragging() const { return motion_.has_value(); }

    QPointF toCanvas(QPointF position) const { return mapping().inverted().map(position); }

    void refreshSummary()
    {
        const auto size = workspace_.document_.canvasRect().size();
        setAccessibleDescription(QStringLiteral("%1 × %2 像素").arg(size.width()).arg(size.height()));
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QFrame::resizeEvent(event);
        if (canvasTools_) positionPanels();
    }

    void wheelEvent(QWheelEvent* event) override
    {
        if (motion_ || marquee_ || panAnchor_) return;
        const auto local = event->position();
        const auto anchor = toCanvas(local);
        const qreal steps = event->angleDelta().y() ? event->angleDelta().y() / 120.0 : event->pixelDelta().y() / 40.0;
        zoom_ = qBound(0.25, zoom_ * std::pow(1.15, steps), 8.0);
        pan_ += local - mapping().map(anchor);
        update();
        event->accept();
    }

    void paintEvent(QPaintEvent* event) override
    {
        QFrame::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const auto tokens = ThemeManager::active()
            ? ThemeManager::active()->tokens()
            : ThemeManager::tokensFor(palette().color(QPalette::Window).lightness() < 128
                                          ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        // SnowAir 40px panning crosshair (+) dot grid
        painter.setPen(QPen(tokens.editorGridLine, 1.0));
        constexpr int gridStep = 40;
        const int offX = ((qRound(pan_.x()) % gridStep) + gridStep) % gridStep;
        const int offY = ((qRound(pan_.y()) % gridStep) + gridStep) % gridStep;
        for (int gx = offX; gx < width(); gx += gridStep) {
            for (int gy = offY; gy < height(); gy += gridStep) {
                painter.drawLine(gx - 2, gy, gx + 2, gy);
                painter.drawLine(gx, gy - 2, gx, gy + 2);
            }
        }

        const auto& document = workspace_.document_;
        const auto transform = mapping();
        const auto board = transform.mapRect(QRectF(document.canvasRect()));
        const bool transparentBg = document.properties().background.alpha() == 0;
        painter.save();
        painter.setClipRect(board);
        if (!transparentBg) {
            painter.fillRect(board, palette().color(QPalette::Base));
        }
        painter.setTransform(transform, true);
        document.paint(painter);
        painter.restore();
        if (transparentBg) {
            QPen dashPen(tokens.editorBoardHint, 1.0, Qt::CustomDashLine);
            dashPen.setDashPattern({4.0, 3.0});
            painter.setPen(dashPen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(board.adjusted(0.5, 0.5, -0.5, -0.5));
        } else {
            painter.setPen(QPen(tokens.editorBoardEdge, 1.0));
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
        const QColor accent("#34c759");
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
            painter.setPen(QPen(tokens.editorSnapGuide, 1.0));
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
        // SnowAir top-right zoom percentage pill
        const QString zoomText = QStringLiteral("%1%").arg(qRound(zoom_ * 100));
        auto zf = font();
        zf.setPixelSize(12);
        painter.setFont(zf);
        const QFontMetrics zfm(zf);
        const int zw = zfm.horizontalAdvance(zoomText) + 14;
        const int zh = zfm.height() + 6;
        const QRectF zpill(width() - 12 - zw, 12, zw, zh);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 117));
        painter.drawRoundedRect(zpill, zh * 0.5, zh * 0.5);
        painter.setPen(Qt::white);
        painter.drawText(zpill, Qt::AlignCenter, zoomText);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::MiddleButton || (event->button() == Qt::LeftButton && spaceHeld_)) {
            panAnchor_ = event->position() - pan_;
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (event->button() == Qt::LeftButton && workspace_.annotationCanvas_ && workspace_.annotationCanvas_->tool()) {
            workspace_.annotationBase_ = workspace_.document_.render();
            syncAnnotationViewport();
            if (workspace_.annotationCanvas_->press(event->position())) return;
        }
        if (event->button() != Qt::LeftButton) return;
        const auto position = event->position();
        press_ = position;
        additive_ = event->modifiers().testAnyFlags(Qt::ShiftModifier | Qt::ControlModifier);
        const auto hit = workspace_.document_.layerAt(toCanvas(position));
        auto selection = workspace_.selected_;
        if (!hit) {
            marquee_ = QRectF(position, position);
            if (!additive_) workspace_.select({});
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

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const auto point = event->position();
        if (workspace_.annotationCanvas_ && workspace_.annotationCanvas_->dragging()) {
            workspace_.annotationCanvas_->move(point, event->modifiers());
            return;
        }
        if (panAnchor_) {
            pan_ = point - *panAnchor_;
            update();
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
            setCursor(workspace_.document_.layerAt(toCanvas(point)) ? Qt::OpenHandCursor : Qt::ArrowCursor);
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (workspace_.annotationCanvas_ && workspace_.annotationCanvas_->dragging()) {
            workspace_.annotationCanvas_->release(event->position(), event->modifiers());
            return;
        }
        if (panAnchor_ && (event->button() == Qt::MiddleButton || event->button() == Qt::LeftButton)) {
            pan_ = event->position() - *panAnchor_;
            panAnchor_.reset();
            unsetCursor();
            update();
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        const auto point = event->position();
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
        setCursor(workspace_.document_.layerAt(toCanvas(point)) ? Qt::OpenHandCursor : Qt::ArrowCursor);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() != Qt::Key_Space) return QFrame::keyPressEvent(event);
        spaceHeld_ = true;
        if (!panAnchor_ && !motion_) setCursor(Qt::OpenHandCursor);
    }

    void keyReleaseEvent(QKeyEvent* event) override
    {
        if (event->key() != Qt::Key_Space) return QFrame::keyReleaseEvent(event);
        if (event->isAutoRepeat()) return;
        spaceHeld_ = false;
        if (!panAnchor_) unsetCursor();
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        spaceHeld_ = false;
        unsetCursor();
        QFrame::focusOutEvent(event);
    }

private:
    void positionPanels()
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

    QTransform mapping() const
    {
        if (motion_) return *motion_;
        return CoordinateMapper::between(QRectF(workspace_.document_.canvasRect()), artboard());
    }

    CollageWorkspace& workspace_;
    std::optional<QTransform> motion_;
    std::optional<QRectF> marquee_;
    QPointF press_;
    qreal zoom_ = 1;
    QPointF pan_;
    std::optional<QPointF> panAnchor_;
    bool spaceHeld_ = false;
    QFrame* canvasTools_ = nullptr;
    QFrame* layerPanel_ = nullptr;
    QFrame* bottomTools_ = nullptr;
    QFrame* annotOptions_ = nullptr;
    bool additive_ = false;
    bool moved_ = false;
};

CollageWorkspace::CollageWorkspace(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("collageWorkspace"));
    setAcceptDrops(true);
    auto* columns = EditorChrome::columns(*this);
    canvas_ = new Canvas(*this);
    columns->addWidget(canvas_, 1);
    const auto action = [this](QBoxLayout& bar, const char* name, const QString& label, wchar_t glyph, bool compact = true) {
        auto* button = new QPushButton(compact ? QString{} : label);
        button->setObjectName(QString::fromLatin1(name));
        button->setAccessibleName(label);
        button->setToolTip(label);
        if (compact) button->setFixedSize(30, 30);
        EditorChrome::icon(*button, glyph);
        bar.addWidget(button);
        return button;
    };
    auto* floating = new QFrame(canvas_);
    auto* top = EditorChrome::toolbar(*floating);
    auto* toggleLayers = action(*top, "collageToggleLayers", QStringLiteral("显示图层"), L'\ue697');
    toggleLayers->setCheckable(true);
    add_ = action(*top, "collageAddImages", QStringLiteral("添加图片…"), L'\ue652');
    auto* fit = action(*top, "collageFitView", QStringLiteral("适应画布"), L'\ue651');
    connect(fit, &QPushButton::clicked, canvas_, &Canvas::fitToView);
    fit->setToolTip(QStringLiteral("适应画布 · 滚轮缩放，按住空格或中键拖动画布"));
    lockLayout_ = action(*top, "collageLayoutLock", QStringLiteral("锁定布局"), L'\ue643');
    lockLayout_->setCheckable(true);
    lockLayout_->setToolTip(QStringLiteral("锁定画板与格位布局（仍可缩放与标注）"));
    connect(lockLayout_, &QPushButton::toggled, this, [this](bool locked) {
        auto next = document_.properties();
        if (next.layoutLocked == locked) return;
        next.layoutLocked = locked;
        document_.setProperties(next);
        refreshControls();
    });

    auto* layersPanel = new QFrame(canvas_);
    layersPanel->setObjectName(QStringLiteral("collageLayersPanel"));
    auto* layerLayout = new QVBoxLayout(layersPanel);
    layerLayout->setContentsMargins(6, 8, 6, 6);
    layerLayout->setSpacing(4);
    layerLayout->addWidget(heading(QStringLiteral("图层")));
    layers_ = new ReorderableImageList([this](int from, int to) { moveLayer(from, to); });
    layers_->setObjectName(QStringLiteral("collageLayers"));
    layers_->setAccessibleName(QStringLiteral("拼图图层"));
    layers_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layers_->setTextElideMode(Qt::ElideMiddle);
    layers_->setIconSize(QSize(36, 38));
    layers_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layerLayout->addWidget(layers_, 1);
    for (auto* target : QList<QWidget*>{canvas_, layers_}) {
        for (const auto key : {Qt::Key_Delete, Qt::Key_Backspace}) {
            new QShortcut(QKeySequence(key), target, [this] { deleteSelection(); }, Qt::WidgetWithChildrenShortcut);
        }
        new QShortcut(QKeySequence(Qt::Key_Escape), target, [this] {
            if (!canvas_->dragging()) select({});
        }, Qt::WidgetWithChildrenShortcut);
    }
    auto* layerActions = new QHBoxLayout;
    layerActions->setSpacing(3);
    raise_ = action(*layerActions, "collageRaiseLayer", QStringLiteral("上移图层"), L'\ue695');
    lower_ = action(*layerActions, "collageLowerLayer", QStringLiteral("下移图层"), L'\ue650');
    remove_ = action(*layerActions, "collageRemoveLayer", QStringLiteral("移除图层"), L'\ue624');
    layerLayout->addLayout(layerActions);
    layersPanel->hide();
    connect(toggleLayers, &QPushButton::toggled, layersPanel, &QFrame::setVisible);

    auto* bottom = new QFrame(canvas_);
    auto* history = EditorChrome::toolbar(*bottom);
    annotationOptions_ = new QFrame(canvas_);
    annotationCanvas_ = new AnnotationCanvas(*canvas_, annotationBase_, annotations_, *annotationOptions_, false);
    annotationOptions_->setObjectName(QStringLiteral("collageAnnotationOptions"));
    if (auto* editor = canvas_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"))) {
        editor->setObjectName(QStringLiteral("collageAnnotationTextEditor"));
    }
    annotationCanvas_->setPopoversBorderless(true);
    annotationCanvas_->addToolButtons(*history, Qt::ToolButtonIconOnly, nullptr, true);
    for (auto* button : bottom->findChildren<QToolButton*>()) {
        button->setAccessibleName(QStringLiteral("拼图") + button->accessibleName());
    }
    connect(annotationCanvas_, &AnnotationCanvas::toolChanged, this, [this] {
        canvas_->setCursor(annotationCanvas_->cursor());
        canvas_->updatePanels();
    });
    connect(annotationCanvas_, &AnnotationCanvas::changed, this, [this] { refreshControls(); });
    undo_ = action(*history, "collageUndo", QStringLiteral("撤销拼图"), L'\ue63f');
    redo_ = action(*history, "collageRedo", QStringLiteral("重做拼图"), L'\ue60a');
    undo_->setToolTip(QStringLiteral("撤销拼图 · %1").arg(QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText)));
    redo_->setToolTip(QStringLiteral("重做拼图 · %1").arg(QKeySequence(QKeySequence::Redo).toString(QKeySequence::NativeText)));
    connect(undo_, &QPushButton::clicked, this, &CollageWorkspace::undo);
    connect(redo_, &QPushButton::clicked, this, &CollageWorkspace::redo);
    split_ = action(*history, "collageSplit", QStringLiteral("格位分割"), L'\ue68b');
    split_->setEnabled(false);
    connect(split_, &QPushButton::clicked, this, &CollageWorkspace::splitSelection);
    canvas_->placePanels(*floating, *layersPanel, *bottom, *annotationOptions_);

    auto* panelLayout = EditorChrome::inspector(*columns);
    auto* scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* settings = new QWidget;
    auto* properties = new QVBoxLayout(settings);
    properties->setContentsMargins(0, 0, 5, 0);
    properties->setSpacing(6);

    properties->addWidget(heading(QStringLiteral("尺寸")));
    width_ = EditorChrome::number("collageWidth", 0, 8192);
    height_ = EditorChrome::number("collageHeight", 0, 8192);
    for (auto* box : {width_, height_}) box->setToolTip(QStringLiteral("设为 0 时随图片自动扩展"));
    width_->setPrefix(QStringLiteral("宽 "));
    height_->setPrefix(QStringLiteral("高 "));
    width_->setAccessibleName(QStringLiteral("画布宽度"));
    height_->setAccessibleName(QStringLiteral("画布高度"));
    width_->setSpecialValueText(QStringLiteral("宽 自动"));
    height_->setSpecialValueText(QStringLiteral("高 自动"));
    auto* size = new QHBoxLayout;
    size->setSpacing(4);
    size->addWidget(height_, 1);
    auto* swap = action(*size, "collageSwapDimensions", QStringLiteral("互换画布宽高"), L'\ue664');
    size->addWidget(width_, 1);
    properties->addLayout(size);
    connect(swap, &QPushButton::clicked, this, [this] {
        auto next = document_.properties();
        next.size.transpose();
        document_.setProperties(next);
        refreshControls();
    });

    margin_ = EditorChrome::number("collageMargin", 0, 256);
    gap_ = EditorChrome::number("collageGap", 0, 256);
    radius_ = EditorChrome::number("collageRadius", 0, 256);
    const auto slider = [this, properties](const QString& label, QSpinBox* box) {
        auto* row = new QHBoxLayout;
        auto* title = heading(label);
        title->setBuddy(box);
        row->addWidget(title, 1);
        box->setFixedWidth(76);
        box->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        row->addWidget(box);
        properties->addLayout(row);
        auto* track = new PropSlider(box->minimum(), box->maximum(), box->value(), this, false);
        track->setAccessibleName(label);
        track->setUseToolbarTheme(false);
        track->setShowFill(false);
        track->setSliderWidth(164);
        properties->addWidget(track);
        connect(track, &PropSlider::valueChanged, box, &QSpinBox::setValue);
        connect(box, &QSpinBox::valueChanged, track, &PropSlider::setValue);
        return track;
    };
    marginSlider_ = slider(QStringLiteral("外边距"), margin_);
    gapSlider_ = slider(QStringLiteral("图片间距"), gap_);
    radiusSlider_ = slider(QStringLiteral("图片圆角"), radius_);

    properties->addSpacing(5);
    properties->addWidget(heading(QStringLiteral("背景")));
    const auto setBackground = [this](const QColor& color) {
        auto next = document_.properties();
        next.background = color;
        document_.setProperties(next);
        refreshControls();
    };
    auto* palette = new QHBoxLayout;
    palette->setSpacing(3);
    const std::array colors{QColor(Qt::transparent), QColor(Qt::white), QColor("#171717"), QColor("#34c759"), QColor("#4394ee"), QColor("#f9ca55")};
    const QStringList names{QStringLiteral("透明"), QStringLiteral("白色"), QStringLiteral("黑色"),
                            QStringLiteral("绿色"), QStringLiteral("蓝色"), QStringLiteral("黄色")};
    auto* swatches = new QButtonGroup(this);
    swatches->setExclusive(false);
    for (int index = 0; index < int(colors.size()); ++index) {
        auto* button = new QPushButton;
        button->setProperty("collageSwatch", true);
        button->setCheckable(true);
        button->setFixedSize(27, 27);
        button->setAccessibleName(names[index]);
        button->setToolTip(names[index]);
        button->setIconSize(QSize(16, 16));
        button->setProperty("swatchColor", colors[index]);
        button->setIcon(colorSwatch(colors[index], QColor("#888888")));
        palette->addWidget(button);
        swatches->addButton(button);
        connect(button, &QPushButton::clicked, this, [setBackground, color = colors[index]] { setBackground(color); });
    }
    palette->addStretch();
    properties->addLayout(palette);
    swatches_ = swatches;
    background_ = new SettingsColorButton(QStringLiteral("自定义画布背景"), this, true);
    background_->setObjectName(QStringLiteral("collageBackground"));
    properties->addWidget(background_);
    connect(background_, &SettingsColorButton::colorChanged, this, setBackground);

    properties->addSpacing(5);
    layoutHeading_ = heading(QStringLiteral("布局"));
    properties->addWidget(layoutHeading_);
    auto* presets = new QGridLayout;
    presets->setSpacing(4);
    layouts_ = new QButtonGroup(this);
    constexpr std::array glyphs{L'\ue68c', L'\ue689', L'\ue68d', L'\ue68e'};
    for (const auto& layout : CollageDocument::layouts()) {
        const int index = int(layout.id);
        auto* button = new QPushButton(layout.name);
        button->setCheckable(true);
        button->setMinimumHeight(34);
        button->setProperty("collagePreset", true);
        EditorChrome::icon(*button, glyphs[index], 18);
        layouts_->addButton(button, index);
        presets->addWidget(button, index / 2, index % 2);
    }
    properties->addLayout(presets);
    gridDimsWrap_ = new QWidget;
    auto* gridDims = new QHBoxLayout(gridDimsWrap_);
    gridDims->setContentsMargins(0, 2, 0, 0);
    gridDims->setSpacing(4);
    gridRows_ = EditorChrome::number("collageGridRows", 0, 16, QString{});
    gridCols_ = EditorChrome::number("collageGridCols", 0, 16, QString{});
    gridRows_->setPrefix(QStringLiteral("行 "));
    gridCols_->setPrefix(QStringLiteral("列 "));
    gridRows_->setSpecialValueText(QStringLiteral("行 自动"));
    gridCols_->setSpecialValueText(QStringLiteral("列 自动"));
    gridRows_->setAccessibleName(QStringLiteral("网格行数"));
    gridCols_->setAccessibleName(QStringLiteral("网格列数"));
    gridDims->addWidget(gridRows_, 1);
    gridDims->addWidget(gridCols_, 1);
    properties->addWidget(gridDimsWrap_);
    properties->addSpacing(5);
    properties->addWidget(heading(QStringLiteral("选中图层")));
    auto* geometry = new QFormLayout;
    geometry->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    x_ = EditorChrome::number("collageLayerX", -99999, 99999);
    y_ = EditorChrome::number("collageLayerY", -99999, 99999);
    layerWidth_ = EditorChrome::number("collageLayerWidth", 1, 99999);
    geometry->addRow(QStringLiteral("位置 X"), x_);
    geometry->addRow(QStringLiteral("位置 Y"), y_);
    geometry->addRow(QStringLiteral("图片宽度"), layerWidth_);
    properties->addLayout(geometry);
    properties->addStretch();
    scroll->setWidget(settings);
    panelLayout->addWidget(scroll, 1);

    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("collageStatus"));
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    status_->hide();
    panelLayout->addWidget(status_);
    auto* exportActions = new QHBoxLayout;
    exportActions->setSpacing(5);
    auto* close = new QPushButton(QStringLiteral("关闭"));
    copy_ = new QPushButton(QStringLiteral("复制拼图"));
    copy_->setObjectName(QStringLiteral("collageCopy"));
    save_ = new QPushButton(QStringLiteral("保存图片"));
    save_->setObjectName(QStringLiteral("collageSave"));
    save_->setProperty("editorPrimary", true);
    for (auto* button : {close, copy_, save_}) {
        button->setMinimumHeight(32);
        exportActions->addWidget(button);
    }
    connect(close, &QPushButton::clicked, this, &CollageWorkspace::closeRequested);
    panelLayout->addLayout(exportActions);

    connect(add_, &QPushButton::clicked, this, &CollageWorkspace::chooseFiles);
    connect(raise_, &QPushButton::clicked, this, [this] { moveSelection(-1); });
    connect(lower_, &QPushButton::clicked, this, [this] { moveSelection(1); });
    connect(remove_, &QPushButton::clicked, this, &CollageWorkspace::deleteSelection);
    connect(layers_, &QListWidget::itemSelectionChanged, this, [this] {
        selected_.clear();
        for (auto* item : layers_->selectedItems()) selected_.insert(layerId(*item));
        refreshControls();
    });
    connect(layouts_, &QButtonGroup::idClicked, this, [this](int index) {
        document_.setLayout(CollageDocument::Layout(index), selected_.size() > 1 ? selected_ : QSet<quint64>{});
        refreshControls();
    });
    for (auto* box : {width_, height_, margin_, gap_, radius_, gridRows_, gridCols_}) {
        connect(box, &QSpinBox::valueChanged, this, [this, box] { applyProperty(box); });
    }
    for (auto* box : {x_, y_, layerWidth_}) {
        connect(box, &QSpinBox::editingFinished, this, &CollageWorkspace::applyLayerGeometry);
    }
    connect(copy_, &QPushButton::clicked, this, &CollageWorkspace::copyRequested);
    connect(save_, &QPushButton::clicked, this, &CollageWorkspace::saveRequested);
    connect(&importer_, &QFutureWatcher<QList<CollageDocument::Asset>>::finished, this, &CollageWorkspace::finishImport);
    refreshControls();
}

QImage CollageWorkspace::renderedImage() const
{
    if (annotationCanvas_) annotationCanvas_->finishText();
    QImage base = document_.render();
    if (base.isNull() || !annotations_.canUndo()) return base;
    return annotations_.render(base);
}

void CollageWorkspace::undo()
{
    if (annotationCanvas_ && annotationCanvas_->canUndo()) {
        annotationCanvas_->undo();
        refreshControls();
        return;
    }
    if (!canvas_->dragging() && document_.undo()) refreshLayers();
}

void CollageWorkspace::redo()
{
    if (annotationCanvas_ && annotations_.canRedo()) {
        annotationCanvas_->redo();
        refreshControls();
        return;
    }
    if (!canvas_->dragging() && document_.redo()) refreshLayers();
}

void CollageWorkspace::splitSelection()
{
    if (selected_.size() != 1 || canvas_->dragging()) return;
    const quint64 id = *selected_.cbegin();
    const QRectF bounds = document_.layer(id).bounds;
    const bool horizontal = bounds.width() >= bounds.height();
    if (const auto created = document_.splitLayer(id, horizontal)) {
        select({id, *created});
        refreshLayers();
        showStatus(QStringLiteral("已分割选中格位"));
    }
}

void CollageWorkspace::finishImport()
{
    if (!attemptedCount_ || !importer_.isFinished() || canvas_->dragging()) return;
    auto images = importer_.result();
    const auto count = images.size();
    const auto failed = std::exchange(attemptedCount_, 0) - count;
    add_->setEnabled(true);
    if (!count) {
        showStatus(QStringLiteral("无法打开所选图片。"));
        return;
    }
    if (importTarget_) {
        if (!document_.replace(*importTarget_, std::move(images.first()))) {
            showStatus(QStringLiteral("要替换的图层已移除。"));
            return;
        }
        selected_ = {*importTarget_};
    } else {
        selected_ = {document_.add(std::move(images), importPosition_)};
    }
    refreshLayers();
    showStatus(!importTarget_ && failed ? QStringLiteral("已添加 %1 张图片，%2 张无法读取。").arg(count).arg(failed)
                                       : QString{});
}

void CollageWorkspace::showStatus(const QString& text)
{
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
}

void CollageWorkspace::dragEnterEvent(QDragEnterEvent* event)
{
    if (!attemptedCount_ && !EditorImageFiles::localPaths(*event->mimeData()).isEmpty()) event->acceptProposedAction();
}

void CollageWorkspace::dropEvent(QDropEvent* event)
{
    const auto files = EditorImageFiles::localPaths(*event->mimeData());
    if (files.isEmpty() || attemptedCount_) return;
    const auto point = canvas_->mapFrom(this, event->position());
    const bool onCanvas = canvas_->rect().contains(point.toPoint());
    const auto position = onCanvas ? std::optional(canvas_->toCanvas(point)) : std::nullopt;
    const auto target = position ? document_.layerAt(*position) : std::nullopt;
    importFiles(files, position, target);
    event->acceptProposedAction();
}

void CollageWorkspace::chooseFiles()
{
    EditorImageFiles::choose(*this, [this](const QStringList& files) { importFiles(files); });
}

void CollageWorkspace::importFiles(const QStringList& files, std::optional<QPointF> position, std::optional<quint64> target)
{
    if (files.isEmpty() || attemptedCount_) return;
    attemptedCount_ = files.size();
    importPosition_ = position;
    importTarget_ = target;
    add_->setEnabled(false);
    showStatus(QStringLiteral("正在打开图片…"));
    importer_.setFuture(QtConcurrent::run([files, target] {
        QList<CollageDocument::Asset> images;
        auto sources = ImageIO::readFiles(files, {}, target ? 1 : -1);
        for (auto& source : sources) images.append({QFileInfo(source.path).fileName(), std::move(source.image)});
        return images;
    }));
}

void CollageWorkspace::refreshLayers()
{
    const QSignalBlocker guard(layers_);
    layers_->clear();
    QSet<quint64> present;
    for (const auto& layer : document_.layers()) {
        const auto thumbnail = layer.asset.image.scaled(QSize(56, 58), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        auto* item = new QListWidgetItem(QIcon(QPixmap::fromImage(thumbnail)), layer.asset.name, layers_);
        item->setData(Qt::UserRole, QVariant::fromValue(layer.id));
        item->setToolTip(layer.asset.name);
        present.insert(layer.id);
    }
    select(selected_ & present);
}

void CollageWorkspace::select(QSet<quint64> ids)
{
    selected_ = std::move(ids);
    const QSignalBlocker guard(layers_);
    layers_->setCurrentRow(-1, QItemSelectionModel::NoUpdate);
    for (int row = 0; row < layers_->count(); ++row) {
        auto* item = layers_->item(row);
        const bool selected = selected_.contains(layerId(*item));
        item->setSelected(selected);
        if (selected && layers_->currentRow() < 0) layers_->setCurrentItem(item, QItemSelectionModel::NoUpdate);
    }
    refreshControls();
}

void CollageWorkspace::moveSelection(int step)
{
    const int row = layers_->row(layers_->selectedItems().constFirst());
    moveLayer(row, row + step);
}

void CollageWorkspace::moveLayer(int from, int to)
{
    const QSignalBlocker guard(layers_);
    auto* item = layers_->takeItem(from);
    layers_->insertItem(to, item);
    QList<quint64> order;
    for (int row = 0; row < layers_->count(); ++row) order.append(layerId(*layers_->item(row)));
    document_.reorder(order);
    select(selected_);
}

void CollageWorkspace::deleteSelection()
{
    if (canvas_->dragging()) return;
    document_.remove(selected_);
    selected_.clear();
    refreshLayers();
}

void CollageWorkspace::applyProperty(QSpinBox* box)
{
    auto properties = document_.properties();
    const auto value = box->value();
    if (box == width_) properties.size.setWidth(value);
    else if (box == height_) properties.size.setHeight(value);
    else if (box == margin_) properties.margin = value;
    else if (box == gap_) properties.gap = value;
    else if (box == gridRows_) properties.gridRows = value;
    else if (box == gridCols_) properties.gridCols = value;
    else properties.radius = value;
    document_.setProperties(properties);
    refreshControls();
}

void CollageWorkspace::applyLayerGeometry()
{
    if (selected_.size() != 1) return;
    const auto& layer = document_.layer(*selected_.cbegin());
    const qreal width = layerWidth_->value() == qMax(1, qRound(layer.bounds.width())) ? layer.bounds.width() : layerWidth_->value();
    auto bounds = QRectF(QPointF(x_->value(), y_->value()), layer.bounds.size() * (width / layer.bounds.width()));
    if (x_->value() == qRound(layer.bounds.x())) bounds.moveLeft(layer.bounds.x());
    if (y_->value() == qRound(layer.bounds.y())) bounds.moveTop(layer.bounds.y());
    document_.setLayerBounds(layer.id, bounds);
    refreshControls();
}

void CollageWorkspace::refreshControls()
{
    const auto& props = document_.properties();
    const auto display = [](QSpinBox* box, int value) {
        const QSignalBlocker guard(box);
        box->setValue(value);
    };
    const bool scoped = selected_.size() > 1;
    layoutHeading_->setText(scoped ? QStringLiteral("排版（选中 %1 张）").arg(selected_.size())
                                   : QStringLiteral("布局（全部图片）"));
    layouts_->setExclusive(false);
    for (auto* button : layouts_->buttons()) {
        button->setChecked(!scoped && layouts_->id(button) == int(document_.layout()));
    }
    layouts_->setExclusive(true);
    layouts_->button(int(CollageDocument::Layout::Free))->setEnabled(!scoped);
    display(width_, props.size.width());
    display(height_, props.size.height());
    display(margin_, props.margin);
    display(gap_, props.gap);
    display(radius_, props.radius);
    if (gridRows_ && gridCols_ && gridDimsWrap_) {
        display(gridRows_, props.gridRows);
        display(gridCols_, props.gridCols);
        gridDimsWrap_->setVisible(document_.layout() == CollageDocument::Layout::Grid);
        gridRows_->setEnabled(!props.layoutLocked);
        gridCols_->setEnabled(!props.layoutLocked);
    }
    if (lockLayout_) {
        const QSignalBlocker guard(lockLayout_);
        lockLayout_->setChecked(props.layoutLocked);
        EditorChrome::icon(*lockLayout_, props.layoutLocked ? L'\ue641' : L'\ue643');
    }
    const bool arranged = document_.layout() != CollageDocument::Layout::Free;
    margin_->setEnabled(arranged || props.size.isEmpty());
    gap_->setEnabled(arranged || scoped);
    for (const auto& [slider, spin] : {std::pair{marginSlider_, margin_}, {gapSlider_, gap_}, {radiusSlider_, radius_}}) {
        const QSignalBlocker guard(slider);
        slider->setValue(spin->value());
        slider->setEnabled(spin->isEnabledTo(this));
    }
    for (auto* button : swatches_->buttons()) button->setChecked(button->property("swatchColor").value<QColor>() == props.background);
    background_->setColor(props.background);
    background_->setText(QStringLiteral("自定义颜色 · %1").arg(background_->text()));
    const bool single = selected_.size() == 1;
    const int row = single ? layers_->row(layers_->selectedItems().constFirst()) : -1;
    raise_->setEnabled(single && !props.layoutLocked && row > 0);
    lower_->setEnabled(single && !props.layoutLocked && row >= 0 && row < layers_->count() - 1);
    remove_->setEnabled(!selected_.isEmpty() && !props.layoutLocked);
    if (split_) split_->setEnabled(single && !props.layoutLocked);
    undo_->setEnabled(document_.canUndo() || (annotationCanvas_ && annotationCanvas_->canUndo()));
    redo_->setEnabled(document_.canRedo() || annotations_.canRedo());
    for (auto* box : {x_, y_, layerWidth_}) box->setEnabled(single && !props.layoutLocked);
    if (single) {
        const auto bounds = document_.layer(*selected_.cbegin()).bounds;
        display(x_, qRound(bounds.x()));
        display(y_, qRound(bounds.y()));
        display(layerWidth_, qMax(1, qRound(bounds.width())));
    } else {
        display(x_, 0);
        display(y_, 0);
        display(layerWidth_, 1);
    }
    copy_->setEnabled(hasImages());
    save_->setEnabled(hasImages());
    canvas_->refreshSummary();
    canvas_->update();
}
