#include "annotation/annotation_canvas.h"

#include "actions/capture_toolbar.h"
#include "annotation/annotation_popovers.h"
#include "common/popover_bubble.h"
#include "common/prop_slider.h"
#include "common/ui_helpers.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QAbstractButton>
#include <QActionGroup>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>

#include <array>

namespace {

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

} // namespace

void AnnotationCanvas::buildToolActions()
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
    connect(drawingTools_, &QActionGroup::triggered, this, [this](QAction* action) {
        setTool(action->isChecked() ? std::optional(static_cast<AnnotationTool>(action->data().toInt())) : std::nullopt);
    });
}

void AnnotationCanvas::buildColorControls(QWidget* optionsHost)
{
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
        button->setFocusPolicy(Qt::NoFocus);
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
    customColorButton->setIcon(ColorPopover::rainbowIcon(20, true));
    customColorButton->setCursor(Qt::PointingHandCursor);
    customColorButton->setFocusPolicy(Qt::NoFocus);
    connect(customColorButton, &QToolButton::clicked, this, [toggleColors, customColorButton] { toggleColors(customColorButton); });
    palette->addWidget(customColorButton);
    connect(laserColorButtons_, &QButtonGroup::buttonClicked, this, [this](QAbstractButton* button) {
        applyColor(button->property("annotationColor").value<QColor>());
    });

    colorButton_ = new QToolButton(optionsHost);
    colorButton_->setObjectName(QStringLiteral("annotationColorPicker"));
    colorButton_->setCursor(Qt::PointingHandCursor);
    colorButton_->setFocusPolicy(Qt::NoFocus);
    colorButton_->setFixedSize(28, 28);
    colorButton_->setIconSize(QSize(24, 24));
    annotationOptionsLayout_->addWidget(colorButton_);
    connect(colorButton_, &QToolButton::clicked, this, [this, toggleColors] { toggleColors(colorButton_); });
}

void AnnotationCanvas::buildSizeControls(QWidget* optionsHost)
{
    annotationSizeControls_ = new QWidget(optionsHost);
    auto* sizeControls = new QHBoxLayout(annotationSizeControls_);
    sizeControls->setContentsMargins(0, 0, 0, 0);
    sizeControls->setSpacing(6);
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
    connect(annotationSize_, &QSpinBox::valueChanged, this, &AnnotationCanvas::handleSizeChanged);
    sizeControls->addWidget(sizeSlider_);
    annotationOptionsLayout_->addWidget(annotationSizeControls_);
}

void AnnotationCanvas::buildWatermarkControls(QWidget* optionsHost)
{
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
}

void AnnotationCanvas::handleSizeChanged(int value)
{
    if (sizeSlider_ && sizeSlider_->value() != value) {
        const QSignalBlocker block(sizeSlider_);
        sizeSlider_->setValue(value);
    }
    if (editingIndex_) {
        if (document_.setAnnotationSize(*editingIndex_, value)) refresh();
        if (editingFreshMark()) document_.size(AnnotationTool::Text) = value;
        syncTextEditorAppearance();
        return;
    }
    if (document_.editingText()) {
        document_.setTextDraftSize(value);
        document_.size(AnnotationTool::Text) = value;
        syncTextEditorAppearance();
        return;
    }
    if (const auto target = styleTarget()) {
        const bool syncDefaults = editingFreshMark();
        const auto markTool = document_.annotations().at(*target).tool;
        if (document_.setAnnotationSize(*target, value)) refresh();
        if (syncDefaults) {
            document_.size(markTool) = value;
            if (tool_) surface_.setCursor(cursor());
        }
        return;
    }
    document_.size(tool_.value_or(AnnotationTool::Rectangle)) = value;
    if (tool_ == AnnotationTool::Watermark) applyWatermark();
    if (tool_) surface_.setCursor(cursor());
}

void AnnotationCanvas::buildControls()
{
    buildToolActions();
    annotationOptions_->setObjectName(QStringLiteral("annotationOptions"));
    annotationOptions_->setAccessibleName(QStringLiteral("标注属性"));
    annotationOptions_->setCursor(Qt::ArrowCursor);
    annotationOptions_->hide();
}

void AnnotationCanvas::ensureOptionsBuilt()
{
    if (optionsBuilt_) return;
    optionsBuilt_ = true;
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
    textStrokeButton_->setFocusPolicy(Qt::NoFocus);
    textStrokeButton_->setCheckable(true);
    textStrokeButton_->setFixedSize(28, 28);
    textStrokeButton_->setIconSize(QSize(18, 18));
    annotationOptionsLayout_->addWidget(textStrokeButton_);
    connect(textStrokeButton_, &QToolButton::clicked, this, [this] {
        ensureNestedPopover()->openTextStroke(textStrokeButton_, popoverWorkArea(), document_.textStroke(textStrokeTarget()),
            [this](const TextStrokeStyle& stroke) {
                const auto target = textStrokeTarget();
                const bool syncDefaults = target && editingFreshMark();
                if (document_.setTextStroke(target, stroke)) refresh();
                if (syncDefaults) document_.setTextStroke(std::nullopt, stroke);
                updateTextStrokeButton();
            });
        updateTextStrokeButton();
    });

    buildColorControls(optionsHost);
    buildSizeControls(optionsHost);
    buildWatermarkControls(optionsHost);

    groupButton_ = new QToolButton(optionsHost);
    groupButton_->setObjectName(QStringLiteral("annotationGroup"));
    groupButton_->setCursor(Qt::PointingHandCursor);
    groupButton_->setMinimumSize(84, 28);
    groupButton_->hide();
    annotationOptionsLayout_->addWidget(groupButton_);
    connect(groupButton_, &QToolButton::clicked, this, [this] { changeGroup(!document_.isGroup(selected_)); });
}

QRect AnnotationCanvas::popoverWorkArea() const
{
    if (auto* host = annotationOptions_->parentWidget()) return host->rect();
    return UiHelpers::screenWorkAreaFor(annotationOptions_);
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

QToolButton* AnnotationCanvas::addFormButton(QHBoxLayout& row, const char* objectName, wchar_t glyph,
                                             const QString& tip, bool active, std::function<void(QToolButton*)> onClick)
{
    const auto tokens = ThemeManager::resolvedTokens(*annotationOptions_);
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
    btn->setFocusPolicy(Qt::NoFocus);
    connect(btn, &QToolButton::clicked, this, [btn, onClick = std::move(onClick)] {
        if (onClick) onClick(btn);
    });
    row.addWidget(btn);
    btn->show();
    return btn;
}

void AnnotationCanvas::buildShapeForms(QHBoxLayout& row)
{
    const auto cur = document_.style().shape;
    addFormButton(row, "formRect", SnowAirIcon::Rect, QStringLiteral("矩形"), cur == AnnotationShape::Rectangle, [this](QToolButton*) {
        document_.style().shape = AnnotationShape::Rectangle;
        dismissPopovers();
        rebuildToolForms();
    });
    addFormButton(row, "formEllipse", SnowAirIcon::Ellipse, QStringLiteral("椭圆"), cur == AnnotationShape::Ellipse, [this](QToolButton*) {
        document_.style().shape = AnnotationShape::Ellipse;
        dismissPopovers();
        rebuildToolForms();
    });
    addFormButton(row, "formPolygon", SnowAirIcon::Polygon, QStringLiteral("多边形"), cur == AnnotationShape::Polygon, [this](QToolButton* btn) {
        const bool already = document_.style().shape == AnnotationShape::Polygon;
        document_.style().shape = AnnotationShape::Polygon;
        if (!already) {
            rebuildToolForms();
            if (auto* layout = formControls_->layout()) layout->activate();
            if (auto* live = formControls_->findChild<QToolButton*>(QStringLiteral("formPolygon"))) btn = live;
        }
        ensureNestedPopover()->openSlider(NestedPropPopover::Kind::ShapeSides, btn, popoverWorkArea(),
                                   3, 20, document_.style().sides, QStringLiteral("边"),
                                   [this](int v) { document_.style().sides = v; });
    });
    addFormButton(row, "formStar", SnowAirIcon::Star, QStringLiteral("星形"), cur == AnnotationShape::Star, [this](QToolButton* btn) {
        const bool already = document_.style().shape == AnnotationShape::Star;
        document_.style().shape = AnnotationShape::Star;
        if (!already) {
            rebuildToolForms();
            if (auto* layout = formControls_->layout()) layout->activate();
            if (auto* live = formControls_->findChild<QToolButton*>(QStringLiteral("formStar"))) btn = live;
        }
        ensureNestedPopover()->openSlider(NestedPropPopover::Kind::ShapeSides, btn, popoverWorkArea(),
                                   3, 20, document_.style().sides, QStringLiteral("角"),
                                   [this](int v) { document_.style().sides = v; });
    });
    addFormButton(row, "formCorner", SnowAirIcon::RoundCorner, QStringLiteral("圆角"), document_.style().radius > 0, [this](QToolButton* btn) {
        ensureNestedPopover()->openSlider(NestedPropPopover::Kind::Corner, btn, popoverWorkArea(),
                                   0, 48, document_.style().radius, QStringLiteral("px"),
                                   [this](int v) {
            document_.style().radius = v;
            rebuildToolForms();
        });
    });
    addFormButton(row, "formFill", SnowAirIcon::Fill, QStringLiteral("填充"), document_.style().filled, [this](QToolButton*) {
        document_.style().filled = !document_.style().filled;
        rebuildToolForms();
    });
    addFormButton(row, "formDash", SnowAirIcon::Dash, QStringLiteral("虚线"), document_.style().dashed, [this](QToolButton*) {
        document_.style().dashed = !document_.style().dashed;
        rebuildToolForms();
    });
}

void AnnotationCanvas::buildArrowForms(QHBoxLayout& row)
{
    const auto cur = document_.style().effectiveArrowForm();
    const std::array<std::tuple<const char*, wchar_t, const char*, ArrowForm>, 5> forms{{
        {"arrowDefault", SnowAirIcon::Arrow,     "常规箭头", ArrowForm::Default},
        {"arrowBig",     SnowAirIcon::ArrowBig,  "大箭头",   ArrowForm::Big},
        {"arrowFun",     SnowAirIcon::FunArrow,  "趣味箭头", ArrowForm::Fun},
        {"arrowDouble",  SnowAirIcon::ArrowBoth, "双向箭头", ArrowForm::Double},
        {"arrowAnnot",   SnowAirIcon::AnnotBoth, "标注箭头", ArrowForm::Annot},
    }};
    for (const auto& [name, glyph, tip, form] : forms) {
        addFormButton(row, name, glyph, QString::fromUtf8(tip), cur == form, [this, form](QToolButton*) {
            document_.style().arrowForm = form;
            document_.style().doubleArrow = (form == ArrowForm::Double);
            rebuildToolForms();
        });
    }
}

void AnnotationCanvas::buildLineForms(QHBoxLayout& row)
{
    const auto cur = document_.style().lineForm;
    const std::array<std::tuple<const char*, wchar_t, const char*, LineForm>, 6> forms{{
        {"linePlain",     SnowAirIcon::Line,           "线段",     LineForm::Plain},
        {"lineDimension", SnowAirIcon::Dimension,      "尺寸标注", LineForm::Dimension},
        {"lineBubble",    SnowAirIcon::Bubble,         "气泡",     LineForm::Bubble},
        {"lineBurst",     SnowAirIcon::ExplosionCloud, "爆裂",     LineForm::Burst},
        {"lineAngle",     SnowAirIcon::Angle,          "角度标注", LineForm::Angle},
        {"lineWave",      SnowAirIcon::WaveLine,       "波浪线",   LineForm::Wave},
    }};
    for (const auto& [name, glyph, tip, form] : forms) {
        addFormButton(row, name, glyph, QString::fromUtf8(tip), cur == form, [this, form](QToolButton*) {
            document_.style().lineForm = form;
            rebuildToolForms();
        });
    }
    addFormButton(row, "lineDash", SnowAirIcon::Dash, QStringLiteral("虚线"), document_.style().lineDashed, [this](QToolButton*) {
        document_.style().lineDashed = !document_.style().lineDashed;
        rebuildToolForms();
    });
}

void AnnotationCanvas::buildPenForms(QHBoxLayout& row)
{
    const auto cur = document_.style().penForm;
    addFormButton(row, "penRegular", SnowAirIcon::Pen, QStringLiteral("常规画笔"), cur == PenForm::Regular, [this](QToolButton*) {
        document_.style().penForm = PenForm::Regular;
        dismissPopovers();
        rebuildToolForms();
    });
    addFormButton(row, "penMarker", SnowAirIcon::Marker, QStringLiteral("荧光笔"), cur == PenForm::Marker, [this](QToolButton* btn) {
        const bool already = document_.style().penForm == PenForm::Marker;
        document_.style().penForm = PenForm::Marker;
        if (!already) {
            rebuildToolForms();
            if (auto* layout = formControls_->layout()) layout->activate();
            if (auto* live = formControls_->findChild<QToolButton*>(QStringLiteral("penMarker"))) btn = live;
        }
        ensureNestedPopover()->openSlider(NestedPropPopover::Kind::PenOpacity, btn, popoverWorkArea(),
                                   10, 100, document_.style().penOpacity, QStringLiteral("%"),
                                   [this](int v) { document_.style().penOpacity = v; });
    });
    addFormButton(row, "penSoft", SnowAirIcon::SoftPen, QStringLiteral("软笔"), cur == PenForm::Soft, [this](QToolButton*) {
        document_.style().penForm = PenForm::Soft;
        dismissPopovers();
        rebuildToolForms();
    });
    addFormButton(row, "penDash", SnowAirIcon::Dash, QStringLiteral("虚线"), document_.style().penDashed, [this](QToolButton*) {
        document_.style().penDashed = !document_.style().penDashed;
        rebuildToolForms();
    });
}

void AnnotationCanvas::buildTextForms(QHBoxLayout& row)
{
    const auto activeTextTarget = [this]() -> std::optional<qsizetype> {
        if (editingIndex_) return editingIndex_;
        if (const auto target = styleTarget();
            target && document_.annotations().at(*target).tool == AnnotationTool::Text) {
            return target;
        }
        return {};
    };
    const auto addToggle = [&](const char* name, wchar_t glyph, const QString& tip, bool CaptureAnnotation::* member,
                               bool (AnnotationDocument::*setOnMark)(qsizetype, bool),
                               void (AnnotationDocument::*setOnDraft)(bool)) {
        const auto initial = activeTextTarget();
        const bool active = initial ? (document_.annotations().at(*initial).*member) : (document_.style().*member);
        addFormButton(row, name, glyph, tip, active, [this, activeTextTarget, member, setOnMark, setOnDraft](QToolButton*) {
            const auto target = activeTextTarget();
            const bool next = !(target ? (document_.annotations().at(*target).*member) : (document_.style().*member));
            if (target) {
                const bool syncDefaults = editingFreshMark();
                if ((document_.*setOnMark)(*target, next)) refresh();
                if (syncDefaults) document_.style().*member = next;
            } else if (document_.editingText()) {
                (document_.*setOnDraft)(next);
                document_.style().*member = next;
            } else {
                document_.style().*member = next;
            }
            syncTextEditorAppearance();
            rebuildToolForms();
        });
    };
    addToggle("textBold", SnowAirIcon::Bold, QStringLiteral("粗体"), &CaptureAnnotation::bold,
              &AnnotationDocument::setAnnotationBold, &AnnotationDocument::setTextDraftBold);
    addToggle("textItalic", SnowAirIcon::Italic, QStringLiteral("斜体"), &CaptureAnnotation::italic,
              &AnnotationDocument::setAnnotationItalic, &AnnotationDocument::setTextDraftItalic);
}

void AnnotationCanvas::buildNumberForms(QHBoxLayout& row)
{
    const auto cur = document_.style().effectiveNumberForm();
    addFormButton(row, "numDigits", SnowAirIcon::Number, QStringLiteral("数字序号"), cur == NumberForm::Digits, [this](QToolButton*) {
        document_.style().numberForm = NumberForm::Digits;
        document_.style().letters = false;
        dismissPopovers();
        rebuildToolForms();
    });
    addFormButton(row, "numLetters", SnowAirIcon::NumberLetter, QStringLiteral("字母序号"), cur == NumberForm::Letters, [this](QToolButton*) {
        document_.style().numberForm = NumberForm::Letters;
        document_.style().letters = true;
        dismissPopovers();
        rebuildToolForms();
    });
    addFormButton(row, "numEmoji", SnowAirIcon::NumberEmoji, QStringLiteral("表情序号"), cur == NumberForm::Emoji, [this](QToolButton* btn) {
        const bool already = document_.style().effectiveNumberForm() == NumberForm::Emoji;
        document_.style().numberForm = NumberForm::Emoji;
        document_.style().letters = false;
        if (!already) {
            rebuildToolForms();
            if (auto* layout = formControls_->layout()) layout->activate();
            if (auto* live = formControls_->findChild<QToolButton*>(QStringLiteral("numEmoji"))) btn = live;
        }
        ensureNestedPopover()->openEmoji(btn, popoverWorkArea(), document_.style().numberEmoji,
                                  [this](const QString& emoji) {
            document_.style().numberEmoji = emoji;
            document_.style().numberForm = NumberForm::Emoji;
            document_.style().letters = false;
        });
    });
}

void AnnotationCanvas::buildMosaicForms(QHBoxLayout& row)
{
    const auto tokens = ThemeManager::resolvedTokens(*annotationOptions_);
    const auto activeMosaicTarget = [this]() -> std::optional<qsizetype> {
        if (const auto target = styleTarget();
            target && document_.annotations().at(*target).tool == AnnotationTool::Mosaic) {
            return target;
        }
        return {};
    };
    const auto initialTarget = activeMosaicTarget();
    const bool curBlurred = initialTarget ? document_.annotations().at(*initialTarget).blurred : document_.style().blurred;
    constexpr std::array names{"mosaicBrushThin", "mosaicBrushMedium", "mosaicBrushThick"};
    const std::array labels{QStringLiteral("细"), QStringLiteral("中"), QStringLiteral("粗")};
    const QString brushKind = curBlurred ? QStringLiteral("高斯模糊画笔") : QStringLiteral("马赛克画笔");
    for (size_t i = 0; i < mosaicBrushWidths.size(); ++i) {
        const int width = mosaicBrushWidths[i];
        const bool active = document_.size(AnnotationTool::Mosaic) == width;
        auto* preset = addFormButton(row, names[i], 0, QStringLiteral("%1 · %2（%3 px）").arg(brushKind, labels[i]).arg(width),
                                     active, [this, width](QToolButton*) {
            annotationSize_->setValue(width);
            rebuildToolForms();
        });
        preset->setIcon(brushWidthIcon(2.5 + 1.5 * i, active ? tokens.toolbarAccent : tokens.toolbarForeground));
    }
    row.addSpacing(4);
    const auto applyBlurMode = [this, activeMosaicTarget](bool blurred) {
        if (const auto target = activeMosaicTarget()) {
            const bool syncDefaults = editingFreshMark();
            emit mosaicSamplingRequested();
            if (document_.setAnnotationBlurred(*target, blurred, baseImage_)) refresh();
            if (syncDefaults) document_.style().blurred = blurred;
        } else {
            document_.style().blurred = blurred;
        }
        rebuildToolForms();
    };
    addFormButton(row, "mosaicBlocks", SnowAirIcon::Mosaic, QStringLiteral("马赛克"), !curBlurred, [applyBlurMode](QToolButton*) {
        applyBlurMode(false);
    });
    auto* blurBtn = addFormButton(row, "mosaicBlur", SnowAirIcon::Blur2, QStringLiteral("高斯模糊"), curBlurred, [applyBlurMode](QToolButton*) {
        applyBlurMode(true);
    });
    blurBtn->setIcon(snowAirCompositeIcon(SnowAirIcon::Blur2, SnowAirIcon::Blur, 0.25, 18,
                                          curBlurred ? tokens.toolbarAccent : tokens.toolbarForeground));
}

void AnnotationCanvas::rebuildToolForms()
{
    if (!tool_ || *tool_ == AnnotationTool::Eraser || *tool_ == AnnotationTool::Laser) {
        if (!optionsBuilt_) return;
        UiHelpers::clearLayout(formControls_, true, true);
        formControls_->hide();
        return;
    }
    ensureOptionsBuilt();
    UiHelpers::clearLayout(formControls_, true, true);

    auto* row = new QHBoxLayout(formControls_);
    row->setContentsMargins(0, 0, 2, 0);
    row->setSpacing(4);

    switch (*tool_) {
    case AnnotationTool::Rectangle: buildShapeForms(*row); break;
    case AnnotationTool::Arrow:     buildArrowForms(*row); break;
    case AnnotationTool::Line:      buildLineForms(*row); break;
    case AnnotationTool::Pen:       buildPenForms(*row); break;
    case AnnotationTool::Text:      buildTextForms(*row); break;
    case AnnotationTool::Number:    buildNumberForms(*row); break;
    case AnnotationTool::Mosaic:    buildMosaicForms(*row); break;
    case AnnotationTool::Watermark:
        addFormButton(*row, "wmAnglePopover", SnowAirIcon::RoundCorner, QStringLiteral("水印角度滑条"), true, [this](QToolButton* btn) {
            ensureNestedPopover()->openSlider(NestedPropPopover::Kind::WmAngle, btn, popoverWorkArea(),
                                       -180, 180, watermarkAngle_->value(), QStringLiteral("°"),
                                       [this](int v) { watermarkAngle_->setValue(v); });
        });
        break;
    case AnnotationTool::Eraser:
    case AnnotationTool::Laser:
        break;
    }
    formControls_->setVisible(row->count() > 0);
}

void AnnotationCanvas::fitOptions(int availableWidth)
{
    ensureOptionsBuilt();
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
    if (!multi && !target && !tool_) {
        if (!optionsBuilt_) {
            annotationOptions_->hide();
            dismissPopovers();
            return;
        }
    } else {
        ensureOptionsBuilt();
    }
    const auto* mark = target ? &document_.annotations().at(*target) : nullptr;
    const bool showToolStyle = !multi && tool_ && (!mark || tool_ == mark->tool);
    const bool watermark = showToolStyle && tool_ == AnnotationTool::Watermark;
    const bool laser = showToolStyle && tool_ == AnnotationTool::Laser;
    const bool showColors = mark || (showToolStyle && tool_ != AnnotationTool::Eraser && tool_ != AnnotationTool::Mosaic);
    const bool showForms = showToolStyle && tool_ != AnnotationTool::Eraser && tool_ != AnnotationTool::Laser;
    if (showForms && (tool_ == AnnotationTool::Text || (tool_ == AnnotationTool::Mosaic && mark))) rebuildToolForms();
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
    if (!optionsBuilt_ || textStrokeButton_->isHidden()) return;
    const bool enabled = document_.textStroke(textStrokeTarget()).enabled;
    const auto tokens = ThemeManager::resolvedTokens(*annotationOptions_);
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
        const bool syncDefaults = editingFreshMark();
        if (document_.setAnnotationColor(*target, color)) {
            if (editingIndex_) syncTextEditorAppearance();
            refresh();
        }
        if (syncDefaults) {
            document_.style().color = color;
            if (tool_) surface_.setCursor(cursor());
        }
    } else if (document_.editingText()) {
        document_.setTextDraftColor(color);
        document_.style().color = color;
        syncTextEditorAppearance();
    } else if (tool_ == AnnotationTool::Watermark) {
        watermarkColor_ = color;
        applyWatermark();
    } else {
        document_.style().color = color;
        if (tool_) surface_.setCursor(cursor());
    }
    if (editingText() && textEditor_->isVisible() && !textEditor_->hasFocus()) {
        textEditor_->setFocus(Qt::OtherFocusReason);
    }
    updateColorButtons();
}

void AnnotationCanvas::updateColorButtons()
{
    if (!optionsBuilt_) return;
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
    ensureOptionsBuilt();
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
    ensureOptionsBuilt();
    watermarkText_->setModified(false);
    if (document_.setWatermark(watermarkText_->text(), watermarkColor_,
                              document_.size(AnnotationTool::Watermark), watermarkAngle_->value(),
                              watermarkOpacity_->value())) refresh();
}

bool AnnotationCanvas::sizeControlHasFocus() const
{
    return optionsBuilt_ && (annotationSize_->hasFocus() || watermarkText_->hasFocus() || watermarkAngle_->hasFocus());
}
