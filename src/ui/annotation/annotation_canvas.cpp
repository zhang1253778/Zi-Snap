#include "annotation_canvas.h"

#include "actions/capture_toolbar.h"
#include "annotation_popovers.h"
#include "capture/capture_selection.h"
#include "editor/editor_chrome.h"
#include "common/floating_tip.h"
#include "imaging/coordinate_mapper.h"
#include "common/popover_bubble.h"
#include "common/prop_slider.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QActionGroup>
#include <QAbstractButton>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QDateTime>
#include <QFrame>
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

bool supportsStyleEditing(AnnotationTool tool)
{
    return isConnectorTool(tool) || tool == AnnotationTool::Rectangle || tool == AnnotationTool::Pen
        || tool == AnnotationTool::Text || tool == AnnotationTool::Number;
}

ThemeManager::Tokens activeTokens(const QWidget& widget)
{
    if (const auto* manager = ThemeManager::active()) return manager->tokens();
    const bool dark = widget.palette().color(QPalette::Window).lightness() < 128;
    return ThemeManager::tokensFor(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

QIcon rainbowSwatchIcon()
{
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing);
    QConicalGradient gradient(QPointF(10, 10), 0);
    gradient.setColorAt(0.0, QColor("#ff3d41"));
    gradient.setColorAt(0.2, QColor("#ff9500"));
    gradient.setColorAt(0.4, QColor("#ffd60a"));
    gradient.setColorAt(0.6, QColor("#34c759"));
    gradient.setColorAt(0.8, QColor("#1684fc"));
    gradient.setColorAt(1.0, QColor("#ff3d41"));
    painter.setPen(QPen(QColor(0, 0, 0, 45), 1.0));
    painter.setBrush(gradient);
    painter.drawEllipse(QRectF(2.5, 2.5, 15.0, 15.0));
    return QIcon(pm);
}

QIcon brushWidthIcon(qreal radius, const QColor& color)
{
    constexpr int iconSize = 18;
    const auto dpr = snowAirIconDpr();
    QPixmap pixmap(qRound(iconSize * dpr), qRound(iconSize * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(QPointF(iconSize / 2.0, iconSize / 2.0), radius, radius);
    painter.end();
    return QIcon(pixmap);
}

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

void clearContainer(QWidget* container)
{
    if (!container) return;
    if (auto* existing = container->layout()) {
        while (auto* item = existing->takeAt(0)) {
            if (auto* w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }
        delete existing;
    }
}

} // namespace

AnnotationCanvas::AnnotationCanvas(QWidget& surface, const QImage& baseImage, AnnotationDocument& document,
                                    QFrame& options, bool screenshotTools)
    : QObject(&surface), surface_(surface), baseImage_(baseImage), annotationOptions_(&options),
      textEditor_(new QLineEdit(&surface)),
      document_(document), screenshotTools_(screenshotTools)
{
    buildControls();
    textEditor_->setObjectName(QStringLiteral("annotationTextEditor"));
    textEditor_->setAccessibleName(QStringLiteral("标注文字"));
    textEditor_->setPlaceholderText(QStringLiteral("输入文字"));
    textEditor_->installEventFilter(this);
    textEditor_->hide();
    connect(textEditor_, &QLineEdit::editingFinished, this, [this] { finishText(); });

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
            rebuildToolForms();
            updateTextStrokeButton();
        });
    }
}

void AnnotationCanvas::addToolButtons(QBoxLayout& toolbar, Qt::ToolButtonStyle style,
                                      const CaptureToolbar::Layout* customLayout,
                                      bool enablePopovers)
{
    if (enablePopovers && !buttonTip_) {
        buttonTip_ = new FloatingTip(surface_.window());
    }
    if (enablePopovers && !toolPicker_) {
        auto* host = annotationOptions_->parentWidget() ? annotationOptions_->parentWidget() : surface_.window();
        toolPicker_ = new ToolPickerPopover(host);
        toolPicker_->setBorderless(popoversBorderless_);
        if (buttonTip_) {
            buttonTip_->setSuppressed([this] { return toolPicker_ && toolPicker_->isVisible(); });
        }
        connect(toolPicker_, &ToolPickerPopover::entrySelected, this, [this](const QString& id) {
            setTool(CaptureToolbar::find(id)->annotation);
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

void AnnotationCanvas::buildControls()
{
    drawingTools_ = new QActionGroup(this);
    drawingTools_->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    for (const auto& item : CaptureToolbar::entries()) {
        if (!item.annotation || (item.screenshotOnly && !screenshotTools_)) continue;
        auto* action = drawingTools_->addAction(item.name);
        actions_.insert(*item.annotation, action);
        action->setData(int(*item.annotation));
        action->setCheckable(true);
        action->setToolTip(item.name + QStringLiteral(" · 再点一次退出标注工具"));
    }
    undoAction_ = new QAction(CaptureToolbar::entry(CaptureToolbar::Item::Undo).name, this);
    undoAction_->setEnabled(false);
    connect(undoAction_, &QAction::triggered, this, [this] { undo(); });

    annotationOptions_->setObjectName(QStringLiteral("annotationOptions"));
    annotationOptions_->setAccessibleName(QStringLiteral("标注属性"));
    annotationOptions_->setCursor(Qt::ArrowCursor);
    QWidget* optionsHost = annotationOptions_;
    if (auto* bubble = qobject_cast<PopoverBubble*>(annotationOptions_)) {
        optionsHost = bubble->contentWidget();
    }
    annotationOptionsLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, optionsHost);
    annotationOptionsLayout_->setContentsMargins(10, 5, 10, 5);
    annotationOptionsLayout_->setSpacing(6);

    formControls_ = new QWidget(optionsHost);
    formControls_->setObjectName(QStringLiteral("annotationFormControls"));
    annotationOptionsLayout_->addWidget(formControls_);

    textStrokeButton_ = new QToolButton(optionsHost);
    textStrokeButton_->setObjectName(QStringLiteral("textStroke"));
    textStrokeButton_->setAccessibleName(QStringLiteral("文字描边"));
    textStrokeButton_->setToolTip(textStrokeButton_->accessibleName());
    textStrokeButton_->setCursor(Qt::PointingHandCursor);
    textStrokeButton_->setCheckable(true);
    textStrokeButton_->setFixedSize(28, 28);
    textStrokeButton_->setIconSize(QSize(18, 18));
    annotationOptionsLayout_->addWidget(textStrokeButton_);
    connect(textStrokeButton_, &QToolButton::clicked, this, [this] {
        ensureNestedPopover()->openTextStroke(textStrokeButton_, popoverWorkArea(), document_.textStroke(textStrokeTarget()),
            [this](const TextStrokeStyle& stroke) {
                if (document_.setTextStroke(textStrokeTarget(), stroke)) refresh();
                updateTextStrokeButton();
            });
        updateTextStrokeButton();
    });

    laserColors_ = new QWidget(optionsHost);
    auto* palette = new QHBoxLayout(laserColors_);
    palette->setContentsMargins(0, 0, 4, 0);
    palette->setSpacing(6);
    annotationOptionsLayout_->addWidget(laserColors_);
    laserColorButtons_ = new QButtonGroup(laserColors_);
    struct Swatch { QColor color; const char* name; };
    const std::array swatches{Swatch{defaultAnnotationColor, "红色"}, Swatch{QColor("#ff9500"), "橙色"},
                             Swatch{QColor("#34c759"), "绿色"}, Swatch{QColor("#1684fc"), "蓝色"},
                             Swatch{Qt::white, "白色"}, Swatch{QColor("#18181b"), "黑色"}};
    for (const auto& [color, label] : swatches) {
        auto* button = new QToolButton(laserColors_);
        const QString name = QString::fromUtf8(label);
        button->setAccessibleName(name);
        button->setToolTip(name);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(20, 20);
        button->setCheckable(true);
        // arch-guard: allow-dynamic-style
        button->setStyleSheet(QStringLiteral(R"QSS(
            QToolButton, QToolButton:hover { background: %1; border: 1px solid #888888; border-radius: 5px; }
            QToolButton:checked { border: 2px solid #52525b; }
        )QSS").arg(color.name()));
        laserColorButtons_->addButton(button);
        button->setProperty("annotationColor", color);
        palette->addWidget(button);
    }
    const auto toggleColors = [this](QToolButton* anchor) {
        if (nestedPopover_) nestedPopover_->closePopover();
        if (!colorPopover_) {
            colorPopover_ = new ColorPopover(annotationOptions_->parentWidget());
            colorPopover_->setBorderless(popoversBorderless_);
            connect(colorPopover_, &ColorPopover::colorPicked, this, &AnnotationCanvas::applyColor);
        }
        if (colorPopover_->isVisible()) {
            colorPopover_->hide();
            return;
        }
        colorPopover_->openFor(anchor, currentColor(), popoverWorkArea(),
                               anchor == colorButton_ ? ColorPopover::Palette::Compact : ColorPopover::Palette::Extended);
    };
    auto* customColorButton = new QToolButton(laserColors_);
    customColorButton->setAccessibleName(QStringLiteral("更多颜色"));
    customColorButton->setToolTip(QStringLiteral("更多颜色"));
    customColorButton->setFixedSize(22, 22);
    customColorButton->setIconSize(QSize(18, 18));
    customColorButton->setIcon(rainbowSwatchIcon());
    customColorButton->setCursor(Qt::PointingHandCursor);
    connect(customColorButton, &QToolButton::clicked, this, [toggleColors, customColorButton] { toggleColors(customColorButton); });
    palette->addWidget(customColorButton);
    connect(laserColorButtons_, &QButtonGroup::buttonClicked, this, [this](QAbstractButton* button) {
        applyColor(button->property("annotationColor").value<QColor>());
    });
    colorButton_ = new QToolButton(optionsHost);
    colorButton_->setObjectName(QStringLiteral("annotationColorPicker"));
    colorButton_->setCursor(Qt::PointingHandCursor);
    colorButton_->setFixedSize(28, 28);
    colorButton_->setIconSize(QSize(24, 24));
    annotationOptionsLayout_->addWidget(colorButton_);
    connect(colorButton_, &QToolButton::clicked, this, [this, toggleColors] { toggleColors(colorButton_); });

    annotationSizeControls_ = new QWidget(optionsHost);
    auto* sizeControls = new QHBoxLayout(annotationSizeControls_);
    sizeControls->setContentsMargins(0, 0, 0, 0);
    sizeControls->setSpacing(6);
    sizeLabel_ = new QLabel(QStringLiteral("线宽"), annotationSizeControls_);
    sizeLabel_->hide();
    annotationSize_ = new QSpinBox(annotationSizeControls_);
    annotationSize_->setObjectName(QStringLiteral("annotationSize"));
    annotationSize_->setFixedWidth(58);
    annotationSize_->hide();
    sizeSlider_ = new PropSlider(1, 32, 4, annotationSizeControls_, true);
    sizeSlider_->setObjectName(QStringLiteral("annotationSizeSlider"));
    sizeSlider_->setSliderWidth(72);
    connect(sizeSlider_, &PropSlider::valueChanged, this, [this](int value) {
        if (annotationSize_->value() != value) annotationSize_->setValue(value);
    });
    sizeControls->addWidget(sizeSlider_);
    annotationOptionsLayout_->addWidget(annotationSizeControls_);
    watermarkOptions_ = new QWidget(optionsHost);
    auto* watermarkOptions = new QHBoxLayout(watermarkOptions_);
    watermarkOptions->setContentsMargins(0, 0, 0, 0);
    watermarkOptions->setSpacing(6);
    watermarkOpacity_ = new PropSlider(0, 100, CaptureAnnotation::kDefaultWatermarkOpacity,
                                       watermarkOptions_, true, QStringLiteral("%"));
    watermarkOpacity_->setObjectName(QStringLiteral("annotationWatermarkOpacity"));
    watermarkOpacity_->setAccessibleName(QStringLiteral("水印不透明度"));
    watermarkOpacity_->setToolTip(watermarkOpacity_->accessibleName());
    watermarkOpacity_->setSliderWidth(64);
    watermarkOptions->addWidget(watermarkOpacity_);
    connect(watermarkOpacity_, &PropSlider::valueChanged, this, &AnnotationCanvas::applyWatermark);
    watermarkText_ = new QLineEdit(QStringLiteral("Zi-Snap"), watermarkOptions_);
    watermarkText_->setObjectName(QStringLiteral("annotationWatermarkText"));
    watermarkText_->setAccessibleName(QStringLiteral("水印文字"));
    watermarkText_->setPlaceholderText(watermarkText_->accessibleName());
    watermarkText_->setFixedWidth(118);
    watermarkText_->setMaxLength(20);
    watermarkText_->installEventFilter(this);
    watermarkOptions->addWidget(watermarkText_);
    watermarkAngle_ = new QSpinBox(watermarkOptions_);
    watermarkAngle_->setObjectName(QStringLiteral("annotationWatermarkAngle"));
    watermarkAngle_->setAccessibleName(QStringLiteral("水印角度"));
    watermarkAngle_->setToolTip(watermarkAngle_->accessibleName());
    watermarkAngle_->setRange(-180, 180);
    watermarkAngle_->setValue(45);
    watermarkAngle_->setSuffix(QStringLiteral("°"));
    watermarkAngle_->setFixedWidth(63);
    watermarkAngle_->setKeyboardTracking(false);
    watermarkAngle_->hide();
    annotationOptionsLayout_->addWidget(watermarkOptions_);
    watermarkOptions_->hide();
    connect(watermarkText_, &QLineEdit::editingFinished, this, &AnnotationCanvas::applyWatermark);
    connect(watermarkText_, &QLineEdit::returnPressed, this, [this] {
        applyWatermark();
        surface_.setFocus(Qt::OtherFocusReason);
    });
    connect(watermarkAngle_, &QSpinBox::valueChanged, this, [this] { applyWatermark(); });
    groupButton_ = new QToolButton(optionsHost);
    groupButton_->setObjectName(QStringLiteral("annotationGroup"));
    groupButton_->setCursor(Qt::PointingHandCursor);
    groupButton_->setMinimumSize(84, 28);
    groupButton_->hide();
    annotationOptionsLayout_->addWidget(groupButton_);
    connect(groupButton_, &QToolButton::clicked, this, [this] { changeGroup(!document_.isGroup(selected_)); });
    connect(annotationSize_, &QSpinBox::valueChanged, this, [this](int value) {
        if (sizeSlider_ && sizeSlider_->value() != value) {
            const QSignalBlocker block(sizeSlider_);
            sizeSlider_->setValue(value);
        }
        if (const auto target = styleTarget()) {
            if (document_.setAnnotationSize(*target, value)) refresh();
            return;
        }
        document_.size(tool_.value_or(AnnotationTool::Rectangle)) = value;
        if (tool_ == AnnotationTool::Watermark) applyWatermark();
        if (tool_) surface_.setCursor(cursor());
    });
    annotationOptions_->hide();

    connect(drawingTools_, &QActionGroup::triggered, this, [this](QAction* action) {
        setTool(action->isChecked() ? std::optional(static_cast<AnnotationTool>(action->data().toInt())) : std::nullopt);
    });
}

QRect AnnotationCanvas::popoverWorkArea() const
{
    if (auto* host = annotationOptions_->parentWidget()) return host->rect();
    return surface_.rect();
}

bool AnnotationCanvas::dismissPopovers()
{
    bool dismissed = false;
    if (colorPopover_ && colorPopover_->isVisible()) {
        colorPopover_->hide();
        dismissed = true;
    }
    if (nestedPopover_ && nestedPopover_->isVisible()) {
        nestedPopover_->closePopover();
        dismissed = true;
    }
    if (toolPicker_ && toolPicker_->isVisible()) {
        toolPicker_->hide();
        dismissed = true;
    }
    return dismissed;
}

void AnnotationCanvas::setPopoversBorderless(bool borderless)
{
    popoversBorderless_ = borderless;
    if (colorPopover_) colorPopover_->setBorderless(borderless);
    if (nestedPopover_) nestedPopover_->setBorderless(borderless);
    if (toolPicker_) toolPicker_->setBorderless(borderless);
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

void AnnotationCanvas::syncSizeControls(AnnotationTool tool, int size)
{
    const QSignalBlocker blocker(annotationSize_);
    QString label = QStringLiteral("线宽");
    int minSize = 1;
    int maxSize = 32;
    switch (tool) {
    case AnnotationTool::Text:
        label = QStringLiteral("字号");
        minSize = 10;
        maxSize = 96;
        break;
    case AnnotationTool::Watermark:
        label = QStringLiteral("字号");
        minSize = 12;
        maxSize = 200;
        break;
    case AnnotationTool::Number:
        label = QStringLiteral("编号大小");
        minSize = 14;
        maxSize = 96;
        break;
    case AnnotationTool::Mosaic:
        label = QStringLiteral("马赛克画笔粗细");
        minSize = mosaicBrushWidths.front();
        maxSize = mosaicBrushWidths.back();
        break;
    case AnnotationTool::Eraser:
        label = QStringLiteral("橡皮擦宽度");
        break;
    default:
        break;
    }
    sizeLabel_->setText(label);
    annotationSize_->setAccessibleName(label);
    annotationSize_->setRange(minSize, maxSize);
    annotationSize_->setKeyboardTracking(tool != AnnotationTool::Watermark);
    annotationSize_->setValue(size);
    if (sizeSlider_) {
        const QSignalBlocker sliderBlock(sizeSlider_);
        sizeSlider_->setAccessibleName(label);
        sizeSlider_->setToolTip(label);
        sizeSlider_->setRange(minSize, maxSize);
        sizeSlider_->setValue(size);
        sizeSlider_->setShowFill(tool != AnnotationTool::Watermark);
    }
}

NestedPropPopover* AnnotationCanvas::ensureNestedPopover()
{
    if (colorPopover_) colorPopover_->hide();
    if (!nestedPopover_) {
        nestedPopover_ = new NestedPropPopover(annotationOptions_->parentWidget());
        nestedPopover_->setBorderless(popoversBorderless_);
    }
    return nestedPopover_;
}

void AnnotationCanvas::rebuildToolForms()
{
    clearContainer(formControls_);
    if (!tool_ || *tool_ == AnnotationTool::Eraser || *tool_ == AnnotationTool::Laser) {
        formControls_->hide();
        return;
    }

    auto* row = new QHBoxLayout(formControls_);
    row->setContentsMargins(0, 0, 2, 0);
    row->setSpacing(4);
    const auto tokens = activeTokens(*annotationOptions_);

    auto addIcon = [&](const char* objectName, wchar_t glyph, const QString& tip, bool active,
                       std::function<void(QToolButton*)> onClick) {
        auto* btn = new QToolButton(formControls_);
        btn->setObjectName(QString::fromLatin1(objectName));
        btn->setCheckable(true);
        btn->setChecked(active);
        btn->setFixedSize(28, 28);
        btn->setIconSize(QSize(18, 18));
        if (glyph) btn->setIcon(snowAirIcon(glyph, 18, active ? tokens.toolbarAccent : tokens.toolbarForeground));
        btn->setToolTip(tip);
        btn->setAccessibleName(tip);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QToolButton::clicked, this, [btn, onClick = std::move(onClick)] {
            if (onClick) onClick(btn);
        });
        row->addWidget(btn);
        btn->show();
        return btn;
    };

    switch (*tool_) {
    case AnnotationTool::Rectangle: {
        const auto cur = document_.style().shape;
        addIcon("formRect", L'\ue632', QStringLiteral("矩形"), cur == AnnotationShape::Rectangle, [this](QToolButton*) {
            document_.style().shape = AnnotationShape::Rectangle;
            dismissPopovers();
            rebuildToolForms();
        });
        addIcon("formEllipse", L'\ue605', QStringLiteral("椭圆"), cur == AnnotationShape::Ellipse, [this](QToolButton*) {
            document_.style().shape = AnnotationShape::Ellipse;
            dismissPopovers();
            rebuildToolForms();
        });
        addIcon("formPolygon", L'\ue680', QStringLiteral("多边形"), cur == AnnotationShape::Polygon, [this](QToolButton* btn) {
            const bool already = document_.style().shape == AnnotationShape::Polygon;
            document_.style().shape = AnnotationShape::Polygon;
            if (!already) rebuildToolForms();
            ensureNestedPopover()->openSlider(NestedPropPopover::Kind::ShapeSides, btn, popoverWorkArea(),
                                       3, 20, document_.style().sides, QStringLiteral("边"),
                                       [this](int v) { document_.style().sides = v; });
        });
        addIcon("formStar", L'\ue681', QStringLiteral("星形"), cur == AnnotationShape::Star, [this](QToolButton* btn) {
            const bool already = document_.style().shape == AnnotationShape::Star;
            document_.style().shape = AnnotationShape::Star;
            if (!already) rebuildToolForms();
            ensureNestedPopover()->openSlider(NestedPropPopover::Kind::ShapeSides, btn, popoverWorkArea(),
                                       3, 20, document_.style().sides, QStringLiteral("角"),
                                       [this](int v) { document_.style().sides = v; });
        });
        addIcon("formCorner", L'\ue61e', QStringLiteral("圆角"), document_.style().radius > 0, [this](QToolButton* btn) {
            ensureNestedPopover()->openSlider(NestedPropPopover::Kind::Corner, btn, popoverWorkArea(),
                                       0, 48, document_.style().radius, QStringLiteral("px"),
                                       [this](int v) {
                document_.style().radius = v;
                rebuildToolForms();
            });
        });
        addIcon("formFill", L'\ue629', QStringLiteral("填充"), document_.style().filled, [this](QToolButton*) {
            document_.style().filled = !document_.style().filled;
            rebuildToolForms();
        });
        addIcon("formDash", L'\ue60c', QStringLiteral("虚线"), document_.style().dashed, [this](QToolButton*) {
            document_.style().dashed = !document_.style().dashed;
            rebuildToolForms();
        });
        break;
    }
    case AnnotationTool::Arrow: {
        const auto cur = document_.style().effectiveArrowForm();
        const std::array<std::tuple<const char*, wchar_t, const char*, ArrowForm>, 5> forms{{
            {"arrowDefault", L'\ue637', "常规箭头", ArrowForm::Default},
            {"arrowBig",     L'\ue63d', "大箭头",   ArrowForm::Big},
            {"arrowFun",     L'\ue619', "趣味箭头", ArrowForm::Fun},
            {"arrowDouble",  L'\ue61f', "双向箭头", ArrowForm::Double},
            {"arrowAnnot",   L'\ue621', "标注箭头", ArrowForm::Annot},
        }};
        for (const auto& [name, glyph, tip, form] : forms) {
            addIcon(name, glyph, QString::fromUtf8(tip), cur == form, [this, form](QToolButton*) {
                document_.style().arrowForm = form;
                document_.style().doubleArrow = (form == ArrowForm::Double);
                rebuildToolForms();
            });
        }
        break;
    }
    case AnnotationTool::Line: {
        const auto cur = document_.style().lineForm;
        const std::array<std::tuple<const char*, wchar_t, const char*, LineForm>, 6> forms{{
            {"linePlain",     L'\ue60d', "线段",     LineForm::Plain},
            {"lineDimension", L'\ue67c', "尺寸标注", LineForm::Dimension},
            {"lineBubble",    L'\ue682', "气泡",     LineForm::Bubble},
            {"lineBurst",     L'\ue67d', "爆裂",     LineForm::Burst},
            {"lineAngle",     L'\ue683', "角度标注", LineForm::Angle},
            {"lineWave",      L'\ue684', "波浪线",   LineForm::Wave},
        }};
        for (const auto& [name, glyph, tip, form] : forms) {
            addIcon(name, glyph, QString::fromUtf8(tip), cur == form, [this, form](QToolButton*) {
                document_.style().lineForm = form;
                rebuildToolForms();
            });
        }
        addIcon("lineDash", L'\ue60c', QStringLiteral("虚线"), document_.style().lineDashed, [this](QToolButton*) {
            document_.style().lineDashed = !document_.style().lineDashed;
            rebuildToolForms();
        });
        break;
    }
    case AnnotationTool::Pen: {
        const auto cur = document_.style().penForm;
        addIcon("penRegular", L'\ue61a', QStringLiteral("常规画笔"), cur == PenForm::Regular, [this](QToolButton*) {
            document_.style().penForm = PenForm::Regular;
            dismissPopovers();
            rebuildToolForms();
        });
        addIcon("penMarker", L'\ue685', QStringLiteral("荧光笔"), cur == PenForm::Marker, [this](QToolButton* btn) {
            const bool already = document_.style().penForm == PenForm::Marker;
            document_.style().penForm = PenForm::Marker;
            if (!already) rebuildToolForms();
            ensureNestedPopover()->openSlider(NestedPropPopover::Kind::PenOpacity, btn, popoverWorkArea(),
                                       10, 100, document_.style().penOpacity, QStringLiteral("%"),
                                       [this](int v) { document_.style().penOpacity = v; });
        });
        addIcon("penSoft", L'\ue64f', QStringLiteral("软笔"), cur == PenForm::Soft, [this](QToolButton*) {
            document_.style().penForm = PenForm::Soft;
            dismissPopovers();
            rebuildToolForms();
        });
        addIcon("penDash", L'\ue60c', QStringLiteral("虚线"), document_.style().penDashed, [this](QToolButton*) {
            document_.style().penDashed = !document_.style().penDashed;
            rebuildToolForms();
        });
        break;
    }
    case AnnotationTool::Text: {
        addIcon("textBold", L'\ue62e', QStringLiteral("粗体"), document_.style().bold, [this](QToolButton*) {
            document_.style().bold = !document_.style().bold;
            rebuildToolForms();
        });
        addIcon("textItalic", L'\ue625', QStringLiteral("斜体"), document_.style().italic, [this](QToolButton*) {
            document_.style().italic = !document_.style().italic;
            rebuildToolForms();
        });
        break;
    }
    case AnnotationTool::Number: {
        const auto cur = document_.style().effectiveNumberForm();
        addIcon("numDigits", L'\ue618', QStringLiteral("数字序号"), cur == NumberForm::Digits, [this](QToolButton*) {
            document_.style().numberForm = NumberForm::Digits;
            document_.style().letters = false;
            dismissPopovers();
            rebuildToolForms();
        });
        addIcon("numLetters", L'\ue607', QStringLiteral("字母序号"), cur == NumberForm::Letters, [this](QToolButton*) {
            document_.style().numberForm = NumberForm::Letters;
            document_.style().letters = true;
            dismissPopovers();
            rebuildToolForms();
        });
        addIcon("numEmoji", L'\ue638', QStringLiteral("表情序号"), cur == NumberForm::Emoji, [this](QToolButton* btn) {
            const bool already = document_.style().effectiveNumberForm() == NumberForm::Emoji;
            document_.style().numberForm = NumberForm::Emoji;
            document_.style().letters = false;
            if (!already) rebuildToolForms();
            ensureNestedPopover()->openEmoji(btn, popoverWorkArea(), document_.style().numberEmoji,
                                      [this](const QString& emoji) {
                document_.style().numberEmoji = emoji;
                document_.style().numberForm = NumberForm::Emoji;
                document_.style().letters = false;
            });
        });
        break;
    }
    case AnnotationTool::Mosaic: {
        constexpr std::array names{"mosaicBrushThin", "mosaicBrushMedium", "mosaicBrushThick"};
        const std::array labels{QStringLiteral("细"), QStringLiteral("中"), QStringLiteral("粗")};
        for (size_t i = 0; i < mosaicBrushWidths.size(); ++i) {
            const int width = mosaicBrushWidths[i];
            const bool active = document_.size(AnnotationTool::Mosaic) == width;
            auto* preset = addIcon(names[i], 0, QStringLiteral("马赛克画笔 · %1（%2 px）").arg(labels[i]).arg(width),
                                   active, [this, width](QToolButton*) {
                annotationSize_->setValue(width);
                rebuildToolForms();
            });
            preset->setIcon(brushWidthIcon(2.5 + 1.5 * i, active ? tokens.toolbarAccent : tokens.toolbarForeground));
        }
        row->addSpacing(4);
        addIcon("mosaicBlocks", SnowAirIcon::Mosaic, QStringLiteral("马赛克"), !document_.style().blurred, [this](QToolButton*) {
            document_.style().blurred = false;
            rebuildToolForms();
        });
        auto* blurBtn = addIcon("mosaicBlur", SnowAirIcon::Blur2, QStringLiteral("平滑模糊"), document_.style().blurred, [this](QToolButton*) {
            document_.style().blurred = true;
            rebuildToolForms();
        });
        const QColor blurCol = document_.style().blurred ? QColor("#34c759")
            : (ThemeManager::active() ? ThemeManager::active()->tokens().toolbarForeground : QColor("#515151"));
        blurBtn->setIcon(snowAirCompositeIcon(SnowAirIcon::Blur2, SnowAirIcon::Blur, 0.25, 18, blurCol));
        break;
    }
    case AnnotationTool::Watermark: {
        addIcon("wmAnglePopover", L'\ue61e', QStringLiteral("水印角度滑条"), true, [this](QToolButton* btn) {
            ensureNestedPopover()->openSlider(NestedPropPopover::Kind::WmAngle, btn, popoverWorkArea(),
                                       -180, 180, watermarkAngle_->value(), QStringLiteral("°"),
                                       [this](int v) { watermarkAngle_->setValue(v); });
        });
        break;
    }
    case AnnotationTool::Eraser:
    case AnnotationTool::Laser:
        break;
    }
    formControls_->setVisible(row->count() > 0);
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

void AnnotationCanvas::fitOptions(int availableWidth)
{
    const auto margins = annotationOptionsLayout_->contentsMargins();
    int horizontalWidth = margins.left() + margins.right() + 2 * annotationOptions_->frameWidth();
    for (int index = 0; index < annotationOptionsLayout_->count(); ++index) {
        auto* item = annotationOptionsLayout_->itemAt(index);
        if (!item->widget()->isHidden()) horizontalWidth += item->sizeHint().width() + annotationOptionsLayout_->spacing();
    }
    const bool stack = horizontalWidth > availableWidth;
    annotationOptionsLayout_->setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    if (auto* bubble = qobject_cast<PopoverBubble*>(annotationOptions_)) {
        bubble->contentWidget()->adjustSize();
    }
    annotationOptions_->adjustSize();
}

void AnnotationCanvas::syncOptions()
{
    if (nestedPopover_ && nestedPopover_->kind() == NestedPropPopover::Kind::TextStroke) nestedPopover_->closePopover();
    const bool multi = selected_.size() > 1;
    const auto target = styleTarget();
    const auto* mark = target ? &document_.annotations().at(*target) : nullptr;
    const bool showToolStyle = !multi && tool_ && (!mark || tool_ == mark->tool);
    const bool watermark = showToolStyle && tool_ == AnnotationTool::Watermark;
    const bool laser = showToolStyle && tool_ == AnnotationTool::Laser;
    const bool showColors = mark || (showToolStyle && tool_ != AnnotationTool::Eraser && tool_ != AnnotationTool::Mosaic);
    const bool showForms = showToolStyle && tool_ != AnnotationTool::Eraser && tool_ != AnnotationTool::Laser;
    formControls_->setVisible(showForms);
    textStrokeButton_->setVisible((mark && mark->tool == AnnotationTool::Text) || (showToolStyle && tool_ == AnnotationTool::Text));
    updateTextStrokeButton();
    laserColors_->setVisible(laser);
    colorButton_->setVisible(showColors && !laser);
    colorButton_->setAccessibleName(watermark ? QStringLiteral("水印颜色") : QStringLiteral("标注颜色"));
    colorButton_->setToolTip(colorButton_->accessibleName());
    updateColorButtons();
    const auto sizeTool = mark ? mark->tool : tool_.value_or(AnnotationTool::Rectangle);
    syncSizeControls(sizeTool, mark ? mark->size : document_.size(sizeTool));
    annotationSizeControls_->setVisible(mark || (showToolStyle && tool_ != AnnotationTool::Mosaic));
    watermarkOptions_->setVisible(watermark);
    groupButton_->setVisible(multi);
    if (multi) {
        const auto title = document_.isGroup(selected_) ? QStringLiteral("取消编组") : QStringLiteral("编组");
        groupButton_->setText(title);
        groupButton_->setToolTip(title);
    }
    annotationOptions_->setVisible(hasOptions());
    if (!annotationOptions_->isVisible()) dismissPopovers();
}

void AnnotationCanvas::updateTextStrokeButton()
{
    if (textStrokeButton_->isHidden()) return;
    const bool enabled = document_.textStroke(textStrokeTarget()).enabled;
    const auto tokens = activeTokens(*annotationOptions_);
    textStrokeButton_->setChecked(enabled);
    textStrokeButton_->setIcon(snowAirIcon(SnowAirIcon::Stroke, 18, enabled ? tokens.toolbarAccent : tokens.toolbarForeground));
}

QColor AnnotationCanvas::currentColor() const
{
    if (const auto target = styleTarget()) return document_.annotations().at(*target).color;
    if (const auto color = document_.textDraftColor()) return *color;
    return tool_ == AnnotationTool::Watermark ? watermarkColor_ : document_.style().color;
}

void AnnotationCanvas::applyColor(const QColor& color)
{
    if (colorPopover_) colorPopover_->hide();
    if (const auto target = styleTarget()) {
        if (document_.setAnnotationColor(*target, color)) {
            if (editingIndex_) updateTextEditorColor(color);
            refresh();
        }
    } else if (document_.editingText()) {
        document_.setTextDraftColor(color);
        updateTextEditorColor(color);
    } else if (tool_ == AnnotationTool::Watermark) {
        watermarkColor_ = color;
        applyWatermark();
    } else {
        document_.style().color = color;
    }
    updateColorButtons();
}

void AnnotationCanvas::updateColorButtons()
{
    const auto color = currentColor();
    if (!colorButton_->isHidden()) colorButton_->setIcon(ColorPopover::swatchIcon(color));
    if (laserColors_->isHidden()) return;
    laserColorButtons_->setExclusive(false);
    for (auto* button : laserColorButtons_->buttons()) button->setChecked(button->property("annotationColor").value<QColor>() == color);
    laserColorButtons_->setExclusive(true);
}

void AnnotationCanvas::syncWatermark()
{
    if (tool_ != AnnotationTool::Watermark) return;
    if (const auto* watermark = document_.watermark()) {
        const QSignalBlocker sizeBlock(annotationSize_);
        const QSignalBlocker angleBlock(watermarkAngle_);
        const QSignalBlocker opacityBlock(watermarkOpacity_);
        watermarkText_->setText(watermark->text);
        watermarkColor_ = watermark->color;
        watermarkAngle_->setValue(watermark->watermarkAngle);
        watermarkOpacity_->setValue(watermark->watermarkOpacity);
        document_.size(AnnotationTool::Watermark) = watermark->size;
        annotationSize_->setValue(watermark->size);
        if (sizeSlider_) {
            const QSignalBlocker sliderBlock(sizeSlider_);
            sizeSlider_->setValue(watermark->size);
        }
        updateColorButtons();
    }
}

void AnnotationCanvas::applyWatermark()
{
    if (tool_ != AnnotationTool::Watermark) return;
    watermarkText_->setModified(false);
    if (document_.setWatermark(watermarkText_->text(), watermarkColor_,
                              document_.size(AnnotationTool::Watermark), watermarkAngle_->value(),
                              watermarkOpacity_->value())) refresh();
}

bool AnnotationCanvas::sizeControlHasFocus() const
{
    return annotationSize_->hasFocus() || watermarkText_->hasFocus() || watermarkAngle_->hasFocus();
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
    QFont inputFont = surface_.font();
    inputFont.setPixelSize(qMax(1, qRound(size * documentToView_.m22())));
    inputFont.setBold(style.bold);
    inputFont.setItalic(style.italic);
    textEditor_->setFont(inputFont);
    const int fieldHeight = QFontMetrics(inputFont).height() + 8;
    const int right = qFloor(clip_.right());
    const int left = qCeil(clip_.left());
    const int top = qCeil(clip_.top());
    const int x = qBound(left, qFloor(position.x()), qMax(left, right - 96));
    const int y = qBound(top, qFloor(position.y()), qMax(top, qFloor(clip_.bottom()) - fieldHeight));
    if (!editingIndex_) document_.begin(AnnotationTool::Text, viewToDocument_.map(QPointF(x + 4, y + 4)));
    updateTextEditorColor(style.color);
    textEditor_->setGeometry(x, y, qMax(28, right - x), fieldHeight);
    textEditor_->setText(editingIndex_ ? style.text : QString{});
    textEditor_->show();
    textEditor_->raise();
    textEditor_->setFocus(Qt::OtherFocusReason);
    textEditor_->selectAll();
}

void AnnotationCanvas::updateTextEditorColor(const QColor& color)
{
    const QColor background = color.lightness() > 158 ? QColor("#262626") : QColor("#ffffff");
    // arch-guard: allow-dynamic-style
    textEditor_->setStyleSheet(QStringLiteral("QLineEdit { color: %1; background: %2; border: 1px solid #34c759; padding: 0 3px; }")
                               .arg(color.name(), background.name()));
}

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
            if (created == AnnotationTool::Arrow) selectMembers({index});
            else if (supportsStyleEditing(created)) recentStyleTarget_ = index;
        }
    }
    refresh();
    return true;
}

void AnnotationCanvas::finishText(bool commit)
{
    if (commit && tool_ == AnnotationTool::Watermark && watermarkText_->isModified()) applyWatermark();
    if (!editingText()) return;
    if (const auto index = std::exchange(editingIndex_, std::nullopt)) {
        if (commit) document_.replaceText(*index, textEditor_->text());
    } else {
        const auto newIndex = document_.annotations().size();
        document_.finishText(commit ? textEditor_->text() : QString{});
        if (document_.annotations().size() > newIndex) recentStyleTarget_ = newIndex;
    }
    const bool restoreFocus = textEditor_->hasFocus();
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
