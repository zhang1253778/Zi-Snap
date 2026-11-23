#include "region_overlay.h"
#include "capture_history.h"
#include "snowair_icons.h"

#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QCloseEvent>
#include <QColorDialog>
#include <QCursor>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QMessageBox>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyleHints>
#include <QToolButton>
#include <QtConcurrentRun>
#include <QtMath>

#include <algorithm>
#include <array>
#include <utility>

namespace {

constexpr qreal minimumDrag = 3;
constexpr qreal edgeGrip = 6;
constexpr qreal eraserWidth = 10;
constexpr int toolbarGap = 4;
constexpr int toolbarInset = 15;
constexpr int toolbarButtonSize = 34;
constexpr int toolbarSpacing = 8;
constexpr int completionButtonCount = 3;

} // namespace

RegionOverlay::RegionOverlay(QScreen& screen, QImage image, QList<QRectF> windows,
                             const CapturePreferences& preferences, std::function<void()> finished,
                             ElementLookup findElement, bool demo)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      screenImage_(std::move(image)), windows_(std::move(windows)), findElement_(std::move(findElement)),
      finished_(std::move(finished)),
      toolbar_(new QFrame(this)), annotationOptions_(new QFrame(this)),
      toolbarAlignment_(preferences.toolbarAlignment),
      copyAutomatically_(preferences.copyAutomatically), demo_(demo), screenshotCornerRadius_(preferences.screenshotCornerRadius)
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
    const auto theme = preferences.theme == Qt::ColorScheme::Unknown
        ? QApplication::styleHints()->colorScheme() : preferences.theme;
    const bool dark = theme == Qt::ColorScheme::Dark;
    annotationOptions_->setObjectName(QStringLiteral("annotationOptions"));
    const auto toolStyle = QStringLiteral(R"QSS(
        QFrame#captureToolbar, QFrame#annotationOptions { background: %1; border: 1px solid %2; border-radius: 10px; }
        QToolButton { border: 0; border-radius: 8px; background: transparent; }
        QToolButton:hover, QToolButton:focus, QToolButton:checked { background: %3; }
        QLabel, QSpinBox { color: %4; }
        QSpinBox { border: 1px solid %2; border-radius: 6px; padding: 2px 3px; background: %1; }
    )QSS").arg(dark ? "#262626" : "#ffffff", dark ? "#4b4b4b" : "#e0e0e0",
               dark ? "#424242" : "#f2f2f2", dark ? "#e5e5e5" : "#515151");
    toolbar_->setStyleSheet(toolStyle);
    annotationOptions_->setStyleSheet(toolStyle);
    toolbarLayout_ = new QGridLayout(toolbar_);
    toolbarLayout_->setContentsMargins(8, 5, 8, 5);
    toolbarLayout_->setHorizontalSpacing(toolbarSpacing);
    toolbarLayout_->setVerticalSpacing(4);
    const QColor iconColor = dark ? QColor("#e5e5e5") : QColor("#515151");
    buildAnnotationControls(iconColor);
    toolbarDivider_ = new QFrame(toolbar_);
    toolbarDivider_->setFixedSize(1, 20);
    toolbarDivider_->setStyleSheet(dark ? QStringLiteral("background: #4b4b4b;")
                                        : QStringLiteral("background: #e0e0e0;"));
    const auto addTool = [&](QString name, wchar_t glyph, QColor color, auto action) {
        auto* button = new QToolButton(toolbar_);
        button->setIcon(snowAirIcon(glyph, 24, color));
        button->setIconSize(QSize(24, 24));
        button->setFixedSize(toolbarButtonSize, toolbarButtonSize);
        button->setAccessibleName(name);
        button->setToolTip(name);
        toolbarButtons_.append(button);
        connect(button, &QToolButton::clicked, this, action);
    };
    if (demo_) {
        addTool(QStringLiteral("清空画布"), L'\ue635', iconColor, [this] { selectRegion(rect()); });
        addTool(QStringLiteral("退出演示画布"), L'\ue624', QColor("#e84a4d"), &RegionOverlay::close);
        addTool(QStringLiteral("复制画布"), L'\ue647', QColor("#24a749"), &RegionOverlay::copySelection);
    } else {
        addTool(QStringLiteral("保存 PNG"), L'\ue635', iconColor, &RegionOverlay::saveSelection);
        addTool(QStringLiteral("取消截图"), L'\ue624', QColor("#e84a4d"), &RegionOverlay::close);
        addTool(QStringLiteral("复制图片"), L'\ue647', QColor("#24a749"), &RegionOverlay::copySelection);
    }
    toolbar_->hide();

    textEditor_ = new QLineEdit(this);
    textEditor_->setObjectName(QStringLiteral("annotationTextEditor"));
    textEditor_->setAccessibleName(QStringLiteral("标注文字"));
    textEditor_->setPlaceholderText(QStringLiteral("输入文字"));
    textEditor_->installEventFilter(this);
    textEditor_->hide();
    connect(textEditor_, &QLineEdit::editingFinished, this, [this] { finishText(); });

    new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] { close(); }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence(Qt::Key_Return), this, [this] {
        if (!annotationSize_->hasFocus()) copySelection();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence(QKeySequence::Undo), this, [this] { undoAnnotation(); },
                  Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence(QKeySequence::Save), this, [this] { saveSelection(); },
                  Qt::WidgetWithChildrenShortcut);
    if (demo_) {
        selectRegion(rect());
        for (auto* button : toolbarButtons_) {
            if (button->accessibleName() == QStringLiteral("画笔")) button->click();
        }
    }
}

void RegionOverlay::enableTools(ToolHandler handler)
{
    toolHandler_ = std::move(handler);
    auto* button = new QToolButton(toolbar_);
    button->setText(QStringLiteral("⋯"));
    button->setFixedSize(toolbarButtonSize, toolbarButtonSize);
    button->setAccessibleName(QStringLiteral("截图工具"));
    button->setToolTip(QStringLiteral("贴图、长截图、录屏、识别与编辑"));
    button->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(button);
    const auto add = [this, menu](const QString& name, CaptureTool tool) {
        menu->addAction(name, this, [this, tool] { useTool(tool); });
    };
    add(QStringLiteral("贴图"), CaptureTool::Pin);
    add(QStringLiteral("滚动长截图"), CaptureTool::Long);
    add(QStringLiteral("屏幕录制"), CaptureTool::Record);
    menu->addSeparator();
    add(QStringLiteral("OCR 文字识别"), CaptureTool::Ocr);
    add(QStringLiteral("截图翻译"), CaptureTool::Translate);
    add(QStringLiteral("在图片编辑器中打开"), CaptureTool::Editor);
    button->setMenu(menu);
    toolbarButtons_.insert(toolbarButtons_.size() - completionButtonCount, button);
    toolbarColumns_ = 0;
}

void RegionOverlay::useTool(CaptureTool tool)
{
    if (!isVisible() || !toolHandler_ || confirmed_.isEmpty() || pressed_ || eraseGesture_ || saveDialog_) return;
    finishText();
    auto image = selectionImage();
    if (image.isNull()) return;
    auto handler = toolHandler_;
    const auto position = confirmed_.translated(geometry().topLeft());
    close();
    handler(tool, std::move(image), position);
}

void RegionOverlay::buildAnnotationControls(const QColor& color)
{
    auto* drawingTools = new QActionGroup(this);
    drawingTools->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    const auto addButton = [&](QAction* action) {
        auto* button = new QToolButton(toolbar_);
        button->setDefaultAction(action);
        button->setAccessibleName(action->text());
        button->setIconSize(QSize(24, 24));
        button->setFixedSize(toolbarButtonSize, toolbarButtonSize);
        toolbarButtons_.append(button);
    };
    const auto addMode = [&](AnnotationTool mode, QString name, wchar_t glyph) {
        auto* action = drawingTools->addAction(snowAirIcon(glyph, 24, color), name);
        action->setData(int(mode));
        action->setCheckable(true);
        action->setToolTip(name + QStringLiteral(" · 再点一次返回选区调整"));
        addButton(action);
    };
    addMode(AnnotationTool::Rectangle, QStringLiteral("矩形"), L'\ue632');
    addMode(AnnotationTool::Arrow, QStringLiteral("箭头"), L'\ue637');
    addMode(AnnotationTool::Pen, QStringLiteral("画笔"), L'\ue61a');
    addMode(AnnotationTool::Text, QStringLiteral("文字"), L'\ue622');
    addMode(AnnotationTool::Number, QStringLiteral("编号"), L'\ue618');
    addMode(AnnotationTool::Mosaic, QStringLiteral("马赛克"), L'\ue628');
    addMode(AnnotationTool::Eraser, QStringLiteral("橡皮擦"), L'\ue606');
    undoAction_ = new QAction(snowAirIcon(L'\ue63f', 24, color), QStringLiteral("撤销"), this);
    undoAction_->setEnabled(false);
    connect(undoAction_, &QAction::triggered, this, &RegionOverlay::undoAnnotation);
    addButton(undoAction_);

    annotationOptions_->setAccessibleName(QStringLiteral("标注属性"));
    annotationOptionsLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, annotationOptions_);
    annotationOptionsLayout_->setContentsMargins(10, 5, 10, 5);
    annotationOptionsLayout_->setSpacing(6);
    annotationColors_ = new QWidget(annotationOptions_);
    auto* palette = new QHBoxLayout(annotationColors_);
    palette->setContentsMargins(0, 0, 4, 0);
    palette->setSpacing(6);
    annotationOptionsLayout_->addWidget(annotationColors_);
    auto* colors = new QButtonGroup(annotationColors_);
    struct Swatch { const char* hex; const char* name; };
    constexpr std::array swatches{Swatch{"#ff3d41", "红色"}, Swatch{"#ff9500", "橙色"},
                                  Swatch{"#34c759", "绿色"}, Swatch{"#1684fc", "蓝色"},
                                  Swatch{"#ffffff", "白色"}, Swatch{"#18181b", "黑色"}};
    for (const auto& swatch : swatches) {
        auto* button = new QToolButton(annotationColors_);
        const QColor swatchColor(QString::fromLatin1(swatch.hex));
        const QString name = QString::fromUtf8(swatch.name);
        button->setAccessibleName(name);
        button->setToolTip(name);
        button->setFixedSize(20, 20);
        button->setCheckable(true);
        button->setStyleSheet(QStringLiteral(R"QSS(
            QToolButton, QToolButton:hover { background: %1; border: 1px solid #888888; border-radius: 5px; }
            QToolButton:checked { border: 2px solid #52525b; }
        )QSS").arg(swatchColor.name()));
        colors->addButton(button);
        button->setChecked(swatchColor == annotationColor_);
        palette->addWidget(button);
        connect(button, &QToolButton::toggled, this, [this, swatchColor](bool checked) {
            if (checked) annotationColor_ = swatchColor;
        });
    }
    annotationSizeControls_ = new QWidget(annotationOptions_);
    auto* sizeControls = new QHBoxLayout(annotationSizeControls_);
    sizeControls->setContentsMargins(0, 0, 0, 0);
    sizeControls->setSpacing(6);
    sizeLabel_ = new QLabel(QStringLiteral("线宽"), annotationSizeControls_);
    annotationSize_ = new QSpinBox(annotationSizeControls_);
    annotationSize_->setObjectName(QStringLiteral("annotationSize"));
    annotationSize_->setFixedWidth(58);
    sizeControls->addWidget(sizeLabel_);
    sizeControls->addWidget(annotationSize_);
    annotationStyleButton_ = new QToolButton(annotationSizeControls_);
    annotationStyleButton_->setText(QStringLiteral("样式"));
    annotationStyleButton_->setAccessibleName(QStringLiteral("高级标注样式"));
    sizeControls->addWidget(annotationStyleButton_);
    connect(annotationStyleButton_, &QToolButton::clicked, this, &RegionOverlay::showAnnotationStyles);
    annotationOptionsLayout_->addWidget(annotationSizeControls_);
    connect(annotationSize_, &QSpinBox::valueChanged, this, [this](int value) {
        currentAnnotationSize() = value;
    });
    annotationOptions_->hide();

    connect(drawingTools, &QActionGroup::triggered, this, [this](QAction* action) {
        finishText();
        annotationTool_.reset();
        if (action->isChecked()) annotationTool_ = static_cast<AnnotationTool>(action->data().toInt());

        const QSignalBlocker blocker(annotationSize_);
        QString label = QStringLiteral("线宽");
        int minSize = 1;
        int maxSize = 32;
        switch (annotationTool_.value_or(AnnotationTool::Rectangle)) {
        case AnnotationTool::Text:
            label = QStringLiteral("字号");
            minSize = 10;
            maxSize = 96;
            break;
        case AnnotationTool::Number:
            label = QStringLiteral("编号大小");
            minSize = 14;
            maxSize = 96;
            break;
        case AnnotationTool::Mosaic:
            label = QStringLiteral("块大小");
            minSize = 4;
            maxSize = 48;
            break;
        default:
            break;
        }
        annotationColors_->setVisible(annotationTool_ != AnnotationTool::Mosaic);
        sizeLabel_->setText(label);
        annotationSize_->setAccessibleName(label);
        annotationSize_->setRange(minSize, maxSize);
        annotationSize_->setValue(currentAnnotationSize());
        placeToolbar();
    });
}

void RegionOverlay::showAnnotationStyles()
{
    if (!annotationTool_) return;
    auto* menu = new QMenu(annotationStyleButton_);
    const auto toggle = [this, menu](const QString& label, bool& value) {
        auto* action = menu->addAction(label);
        action->setCheckable(true);
        action->setChecked(value);
        connect(action, &QAction::toggled, this, [&value](bool checked) { value = checked; });
    };
    switch (*annotationTool_) {
    case AnnotationTool::Rectangle: {
        auto* shapes = menu->addMenu(QStringLiteral("形状"));
        const std::array names{QStringLiteral("矩形"), QStringLiteral("椭圆"),
                               QStringLiteral("多边形"), QStringLiteral("星形")};
        for (int index = 0; index < int(names.size()); ++index) {
            const auto form = static_cast<AnnotationShape>(index);
            auto* action = shapes->addAction(names[index], this, [this, form] { annotationStyle_.shape = form; });
            action->setCheckable(true);
            action->setChecked(annotationStyle_.shape == form);
        }
        auto* corners = menu->addMenu(QStringLiteral("多边形边数 / 星形角数"));
        for (int sides : {3, 4, 5, 6, 8, 12}) {
            auto* action = corners->addAction(QString::number(sides), this, [this, sides] { annotationStyle_.sides = sides; });
            action->setCheckable(true);
            action->setChecked(annotationStyle_.sides == sides);
        }
        auto* round = menu->addMenu(QStringLiteral("矩形圆角"));
        for (int radius : {0, 4, 8, 16, 24}) {
            auto* action = round->addAction(QString::number(radius), this, [this, radius] { annotationStyle_.radius = radius; });
            action->setCheckable(true);
            action->setChecked(annotationStyle_.radius == radius);
        }
        toggle(QStringLiteral("填充"), annotationStyle_.filled);
        toggle(QStringLiteral("虚线"), annotationStyle_.dashed);
        break;
    }
    case AnnotationTool::Arrow:
        toggle(QStringLiteral("双向箭头"), annotationStyle_.doubleArrow);
        break;
    case AnnotationTool::Text:
        toggle(QStringLiteral("粗体"), annotationStyle_.bold);
        toggle(QStringLiteral("斜体"), annotationStyle_.italic);
        break;
    case AnnotationTool::Number:
        toggle(QStringLiteral("字母编号"), annotationStyle_.letters);
        break;
    case AnnotationTool::Mosaic:
        toggle(QStringLiteral("平滑模糊"), annotationStyle_.blurred);
        break;
    case AnnotationTool::Pen:
    case AnnotationTool::Eraser:
        break;
    }
    if (*annotationTool_ != AnnotationTool::Mosaic) {
        menu->addAction(QStringLiteral("自定义颜色"), this, [this] {
            auto* dialog = new QColorDialog(annotationColor_, this);
            dialog->setWindowTitle(QStringLiteral("选择标注颜色"));
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            connect(dialog, &QColorDialog::colorSelected, this, [this](const QColor& color) { annotationColor_ = color; });
            dialog->open();
        });
    }
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(annotationStyleButton_->mapToGlobal(QPoint(0, annotationStyleButton_->height())));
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
    if (selection.isEmpty()) {
        return {};
    }
    const qreal scaleX = qreal(screenImage_.width()) / width();
    const qreal scaleY = qreal(screenImage_.height()) / height();
    const int left = qFloor(selection.left() * scaleX);
    const int top = qFloor(selection.top() * scaleY);
    const int right = qCeil(selection.right() * scaleX);
    const int bottom = qCeil(selection.bottom() * scaleY);
    return QRect(left, top, right - left, bottom - top).intersected(screenImage_.rect());
}

void RegionOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    if (demo_) {
        painter.drawImage(rect(), screenImage_);
        paintAnnotations(painter, true);
        return;
    }
    painter.drawImage(rect(), screenImage_);

    const QRectF selected = !confirmed_.isEmpty() ? confirmed_ : dragging_ ? dragSelection() : hovered_;
    QPainterPath shade;
    shade.addRect(QRectF(rect()));
    if (!selected.isEmpty()) {
        shade.addRect(selected);
    }
    painter.fillPath(shade, QColor(12, 19, 34, 135));

    paintAnnotations(painter, true);

    if (!selected.isEmpty()) {
        painter.setPen(QPen(QColor("#34c759"), 2));
        painter.drawRoundedRect(selected.adjusted(1, 1, -1, -1), screenshotCornerRadius_, screenshotCornerRadius_);
        if (!confirmed_.isEmpty()) {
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
        finishText();
        if (demo_ && !annotationTool_) return;
        if (annotationTool_ && !confirmed_.isEmpty() && (demo_ || !edgesAt(event->position()))) {
            if (confirmed_.contains(event->position())) {
                if (annotationTool_ == AnnotationTool::Eraser) {
                    eraseGesture_.emplace(EraseGesture{event->position(), {}});
                    eraseAnnotationsTo(event->position());
                } else {
                    startAnnotation(event->position());
                }
            }
            return;
        }
        start_ = end_ = event->position();
        pressed_ = true;
        dragging_ = false;
        activeEdges_ = edgesAt(start_);
        if (activeEdges_ || confirmed_.contains(start_)) {
            adjustmentStart_ = confirmed_;
        } else {
            confirmed_ = {};
            hovered_ = windowAt(start_);
        }
        toolbar_->hide();
        annotationOptions_->hide();
        update();
    }
}

void RegionOverlay::mouseMoveEvent(QMouseEvent* event)
{
    if (eraseGesture_) {
        eraseAnnotationsTo(event->position());
    } else if (draft_ && draft_->tool != AnnotationTool::Text) {
        updateAnnotation(event->position());
        update();
    } else if (pressed_) {
        end_ = event->position();
        if (!adjustmentStart_.isEmpty()) {
            adjustSelection(end_);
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
        } else if (annotationTool_) {
            if (annotationTool_ == AnnotationTool::Text) setCursor(Qt::IBeamCursor);
            else if (annotationTool_ == AnnotationTool::Eraser) setCursor(Qt::OpenHandCursor);
            else setCursor(Qt::CrossCursor);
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
    if (eraseGesture_) {
        eraseAnnotationsTo(event->position());
        auto gesture = std::exchange(eraseGesture_, std::nullopt);
        if (!gesture->indices.isEmpty()) {
            annotationUndo_.append(std::move(gesture->indices));
            annotationsChanged();
        }
        return;
    }
    if (draft_ && draft_->tool != AnnotationTool::Text) {
        updateAnnotation(event->position());
        finishAnnotation();
        return;
    }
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
        update();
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
    placeToolbar();
    annotationsChanged();
}

void RegionOverlay::selectRegion(QRectF region)
{
    region = region.intersected(QRectF(rect()));
    if (region.width() < minimumDrag || region.height() < minimumDrag) return;
    annotations_.clear();
    annotationUndo_.clear();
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
    const auto margins = toolbarLayout_->contentsMargins();
    const int usableWidth = availableWidth - margins.left() - margins.right() - 2 * toolbar_->frameWidth();
    const int buttonCount = int(toolbarButtons_.size());
    const int cellWidth = toolbarButtonSize + toolbarSpacing;
    const bool showDivider = usableWidth >= buttonCount * cellWidth + toolbarDivider_->width();
    const int columns = showDivider ? buttonCount + 1 : qBound(1, (usableWidth + toolbarSpacing) / cellWidth, buttonCount);
    if (columns == toolbarColumns_) return;
    toolbarColumns_ = columns;

    toolbarLayout_->removeWidget(toolbarDivider_);
    toolbarDivider_->setVisible(showDivider);
    const int completionStart = buttonCount - completionButtonCount;
    int completionSlot = completionStart;
    if (showDivider) {
        toolbarLayout_->addWidget(toolbarDivider_, 0, completionStart, Qt::AlignCenter);
        ++completionSlot;
    } else if (columns >= completionButtonCount && columns - completionStart % columns < completionButtonCount) {
        completionSlot += columns - completionStart % columns;
    }
    for (int index = 0; index < buttonCount; ++index) {
        const int slot = index < completionStart ? index : completionSlot + index - completionStart;
        auto* button = toolbarButtons_[index];
        toolbarLayout_->removeWidget(button);
        toolbarLayout_->addWidget(button, slot / columns, slot % columns, Qt::AlignCenter);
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
    if (!annotationTool_ || annotationTool_ == AnnotationTool::Eraser) {
        annotationOptions_->hide();
        return;
    }

    const auto margins = annotationOptionsLayout_->contentsMargins();
    const int horizontalWidth = margins.left() + margins.right() + 2 * annotationOptions_->frameWidth()
        + annotationOptionsLayout_->spacing() + annotationColors_->sizeHint().width()
        + annotationSizeControls_->sizeHint().width();
    const bool stackOptions = !annotationColors_->isHidden() && horizontalWidth > workArea.width();
    annotationOptionsLayout_->setDirection(stackOptions ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    annotationOptions_->adjustSize();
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

void RegionOverlay::paintAnnotations(QPainter& painter, bool includeDraft) const
{
    if (confirmed_.isEmpty()) return;

    painter.save();
    painter.setClipRect(confirmed_, Qt::IntersectClip);
    painter.setFont(font());
    for (const auto& annotation : annotations_) {
        if (!annotation.erased) annotation.paint(painter);
    }
    if (includeDraft && draft_ && draft_->tool != AnnotationTool::Text) draft_->paint(painter);
    painter.restore();
}

QImage RegionOverlay::selectionImage() const
{
    const QRect crop = pixelBounds(confirmed_);
    if (crop.isEmpty()) return {};

    QImage image = screenImage_.copy(crop);
    if (!annotations_.isEmpty()) {
        QPainter painter(&image);
        // Project overlay coordinates into the same native-pixel crop used for export.
        painter.translate(-crop.x(), -crop.y());
        painter.scale(qreal(screenImage_.width()) / width(), qreal(screenImage_.height()) / height());
        paintAnnotations(painter, false);
    }
    if (!demo_ && screenshotCornerRadius_ > 0 && !image.isNull()) {
        const qreal radiusX = qMin(image.width() / 2.0, screenshotCornerRadius_ * qreal(image.width()) / confirmed_.width());
        const qreal radiusY = qMin(image.height() / 2.0, screenshotCornerRadius_ * qreal(image.height()) / confirmed_.height());
        QImage mask(image.size(), QImage::Format_ARGB32_Premultiplied);
        if (mask.isNull()) return {};
        mask.fill(Qt::transparent);
        {
            QPainter painter(&mask);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::white);
            painter.drawRoundedRect(QRectF(mask.rect()), radiusX, radiusY);
        }
        image.convertTo(QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.drawImage(0, 0, mask);
    }
    return image;
}

int& RegionOverlay::currentAnnotationSize()
{
    switch (annotationTool_.value_or(AnnotationTool::Rectangle)) {
    case AnnotationTool::Text: return textSize_;
    case AnnotationTool::Number: return numberSize_;
    case AnnotationTool::Mosaic: return mosaicSize_;
    default: return lineWidth_;
    }
}

void RegionOverlay::startAnnotation(QPointF position)
{
    draft_ = annotationStyle_;
    draft_->tool = *annotationTool_;
    draft_->start = draft_->end = position;
    draft_->color = annotationColor_;
    draft_->size = currentAnnotationSize();
    draft_->dashed = draft_->tool == AnnotationTool::Rectangle && draft_->dashed;
    if (annotationTool_ == AnnotationTool::Pen) draft_->points.append(position);
    if (annotationTool_ == AnnotationTool::Number) {
        int lastNumber = 0;
        for (const auto& annotation : std::as_const(annotations_)) {
            if (!annotation.erased && annotation.tool == AnnotationTool::Number && annotation.letters == draft_->letters) {
                lastNumber = qMax(lastNumber, annotation.number);
            }
        }
        draft_->number = lastNumber + 1;
    }
    if (annotationTool_ != AnnotationTool::Text) {
        update();
        return;
    }

    QFont inputFont = font();
    inputFont.setPixelSize(textSize_);
    inputFont.setBold(draft_->bold);
    inputFont.setItalic(draft_->italic);
    textEditor_->setFont(inputFont);
    const int fieldHeight = QFontMetrics(inputFont).height() + 8;
    const int right = qFloor(confirmed_.right());
    const int left = qCeil(confirmed_.left());
    const int top = qCeil(confirmed_.top());
    const int x = qBound(left, qFloor(position.x()), qMax(left, right - 96));
    const int y = qBound(top, qFloor(position.y()), qMax(top, qFloor(confirmed_.bottom()) - fieldHeight));
    draft_->start = QPointF(x + 4, y + 4);
    const QColor background = annotationColor_.lightness() > 158 ? QColor("#262626") : QColor("#ffffff");
    textEditor_->setStyleSheet(QStringLiteral("QLineEdit { color: %1; background: %2; border: 1px solid #34c759; padding: 0 3px; }")
                               .arg(annotationColor_.name(), background.name()));
    textEditor_->setGeometry(x, y, qMax(28, right - x), fieldHeight);
    textEditor_->clear();
    textEditor_->show();
    textEditor_->raise();
    textEditor_->setFocus(Qt::OtherFocusReason);
}

void RegionOverlay::updateAnnotation(QPointF position)
{
    draft_->end = QPointF(qBound(confirmed_.left(), position.x(), confirmed_.right()),
                          qBound(confirmed_.top(), position.y(), confirmed_.bottom()));
    if (draft_->tool == AnnotationTool::Pen && draft_->points.back() != draft_->end) {
        draft_->points.append(draft_->end);
    }
    if (draft_->tool == AnnotationTool::Number) draft_->start = draft_->end;
}

void RegionOverlay::finishAnnotation()
{
    auto annotation = std::exchange(draft_, std::nullopt);
    const QRectF bounds = QRectF(annotation->start, annotation->end).normalized();
    if ((annotation->tool == AnnotationTool::Rectangle || annotation->tool == AnnotationTool::Mosaic)
        && (bounds.width() < minimumDrag || bounds.height() < minimumDrag)) {
        update();
        return;
    }
    if (annotation->tool == AnnotationTool::Arrow && QLineF(annotation->start, annotation->end).length() < minimumDrag) {
        update();
        return;
    }
    if (annotation->tool == AnnotationTool::Mosaic) {
        const QRect source = pixelBounds(bounds);
        const QSize blocks(qBound(1, qCeil(bounds.width() / annotation->size), source.width()),
                           qBound(1, qCeil(bounds.height() / annotation->size), source.height()));
        annotation->mosaic = screenImage_.copy(source).scaled(blocks, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (annotation->mosaic.isNull()) {
            update();
            return;
        }
    }
    appendAnnotation(std::move(*annotation));
    annotationsChanged();
}

void RegionOverlay::finishText(bool commit)
{
    if (!draft_ || draft_->tool != AnnotationTool::Text) return;

    auto text = std::exchange(draft_, std::nullopt);
    text->text = textEditor_->text();
    const bool restoreFocus = textEditor_->hasFocus();
    textEditor_->hide();
    if (restoreFocus) setFocus(Qt::OtherFocusReason);
    if (commit && !text->text.trimmed().isEmpty()) appendAnnotation(std::move(*text));
    annotationsChanged();
}

bool RegionOverlay::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == textEditor_ && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        const bool escape = key->key() == Qt::Key_Escape;
        if (event->type() == QEvent::ShortcutOverride &&
            (escape || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress && escape) {
            finishText(false);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void RegionOverlay::appendAnnotation(CaptureAnnotation annotation)
{
    annotations_.append(std::move(annotation));
    annotationUndo_.emplaceBack();
}

void RegionOverlay::eraseAnnotationsTo(QPointF position)
{
    const QPointF previous = std::exchange(eraseGesture_->position, position);
    QPainterPath sweep;
    if (previous == position) {
        sweep.addEllipse(position, eraserWidth / 2, eraserWidth / 2);
    } else {
        QPainterPath line(previous);
        line.lineTo(position);
        QPainterPathStroker eraser;
        eraser.setWidth(eraserWidth);
        eraser.setCapStyle(Qt::RoundCap);
        sweep = eraser.createStroke(line);
    }
    QPainterPath clip;
    clip.addRect(confirmed_);
    sweep = sweep.intersected(clip);
    const qsizetype before = eraseGesture_->indices.size();
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        auto& annotation = annotations_[index];
        if (!annotation.erased && annotation.hitArea(font()).intersects(sweep)) {
            annotation.erased = true;
            eraseGesture_->indices.append(index);
        }
    }
    if (eraseGesture_->indices.size() != before) update();
}

void RegionOverlay::undoAnnotation()
{
    if (confirmed_.isEmpty() || pressed_ || draft_ || eraseGesture_
        || textEditor_->hasFocus() || annotationUndo_.isEmpty()) return;
    const auto erased = annotationUndo_.takeLast();
    if (erased.isEmpty()) annotations_.removeLast();
    else {
        for (qsizetype index : erased) annotations_[index].erased = false;
    }
    annotationsChanged();
}

void RegionOverlay::annotationsChanged()
{
    undoAction_->setEnabled(!annotationUndo_.isEmpty());
    update();
}

void RegionOverlay::copySelection()
{
    if (!saveDialog_ && !confirmed_.isEmpty() && !pressed_ && !eraseGesture_
        && (!draft_ || draft_->tool == AnnotationTool::Text)) {
        finishText();
        const QImage image = selectionImage();
        if (image.isNull()) return;
        QApplication::clipboard()->setImage(image);
        if (exported_) exported_(confirmed_.translated(geometry().topLeft()), {}, image.size());
        close();
    }
}

void RegionOverlay::saveSelection()
{
    if (saveDialog_ || confirmed_.isEmpty() || pressed_ || eraseGesture_
        || (draft_ && draft_->tool != AnnotationTool::Text)) return;
    finishText();

    auto* dialog = new QFileDialog(this, QStringLiteral("保存截图"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setNameFilter(QStringLiteral("PNG 图片 (*.png)"));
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
    const QImage image = selectionImage();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) {
        auto* warning = new QMessageBox(QMessageBox::Warning, QStringLiteral("保存截图"),
                                       QStringLiteral("保存失败，请检查目录写入权限。"), QMessageBox::Ok, this);
        warning->setAttribute(Qt::WA_DeleteOnClose);
        connect(warning, &QMessageBox::finished, this, &RegionOverlay::activateWindow);
        warning->open();
        return;
    }
    if (copyAutomatically_) QApplication::clipboard()->setImage(image);
    if (exported_) exported_(confirmed_.translated(geometry().topLeft()), path, image.size());
    close();
}

void RegionOverlay::closeEvent(QCloseEvent* event)
{
    if (auto* dialog = saveDialog_.data()) {
        saveDialog_.clear();
        dialog->reject();
    }
    draft_.reset();
    auto finished = std::exchange(finished_, {});
    if (finished) {
        finished();
    }
    QWidget::closeEvent(event);
}
