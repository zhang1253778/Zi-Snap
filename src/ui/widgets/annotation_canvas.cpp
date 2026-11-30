#include "annotation_canvas.h"

#include "imaging/coordinate_mapper.h"
#include "theme/theme_manager.h"

#include <QActionGroup>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QColorDialog>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QtMath>

#include <array>

AnnotationCanvas::AnnotationCanvas(QWidget& surface, const QImage& baseImage, AnnotationDocument& document,
                                    QBoxLayout& toolbar, QFrame& options, ThemeManager* themes)
    : QObject(&surface), surface_(surface), baseImage_(baseImage), annotationOptions_(&options),
      textEditor_(new QLineEdit(&surface)), document_(document)
{
    buildControls(toolbar, themes);
    textEditor_->setObjectName(QStringLiteral("annotationTextEditor"));
    textEditor_->setAccessibleName(QStringLiteral("标注文字"));
    textEditor_->setPlaceholderText(QStringLiteral("输入文字"));
    textEditor_->installEventFilter(this);
    textEditor_->hide();
    connect(textEditor_, &QLineEdit::editingFinished, this, [this] { finishText(); });
}

void AnnotationCanvas::buildControls(QBoxLayout& toolbar, ThemeManager* themes)
{
    drawingTools_ = new QActionGroup(this);
    drawingTools_->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    const auto addButton = [&](QAction* action) {
        auto* button = new QToolButton(toolbar.parentWidget());
        button->setAccessibleName(action->text());
        if (themes) {
            button->setIconSize(QSize(24, 24));
            button->setFixedSize(34, 34);
        } else {
            button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        }
        button->setDefaultAction(action);
        toolbar.addWidget(button);
    };
    const auto addMode = [&](AnnotationTool mode, QString name, wchar_t glyph) {
        auto* action = drawingTools_->addAction(name);
        if (themes) themes->bindIcon(action, glyph, 24);
        action->setData(int(mode));
        action->setCheckable(true);
        action->setToolTip(name + QStringLiteral(" · 再点一次退出标注工具"));
        addButton(action);
    };
    addMode(AnnotationTool::Rectangle, QStringLiteral("矩形"), L'\ue632');
    addMode(AnnotationTool::Arrow, QStringLiteral("箭头"), L'\ue637');
    addMode(AnnotationTool::Pen, QStringLiteral("画笔"), L'\ue61a');
    addMode(AnnotationTool::Text, QStringLiteral("文字"), L'\ue622');
    addMode(AnnotationTool::Number, QStringLiteral("编号"), L'\ue618');
    addMode(AnnotationTool::Mosaic, QStringLiteral("马赛克"), L'\ue628');
    addMode(AnnotationTool::Eraser, QStringLiteral("橡皮擦"), L'\ue606');
    if (themes) {
        undoAction_ = new QAction(QStringLiteral("撤销"), this);
        themes->bindIcon(undoAction_, L'\ue63f', 24);
        undoAction_->setEnabled(false);
        connect(undoAction_, &QAction::triggered, this, [this] { undo(); });
        addButton(undoAction_);
    }

    annotationOptions_->setObjectName(QStringLiteral("annotationOptions"));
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
        // arch-guard: allow-dynamic-style
        button->setStyleSheet(QStringLiteral(R"QSS(
            QToolButton, QToolButton:hover { background: %1; border: 1px solid #888888; border-radius: 5px; }
            QToolButton:checked { border: 2px solid #52525b; }
        )QSS").arg(swatchColor.name()));
        colors->addButton(button);
        button->setChecked(swatchColor == document_.style().color);
        palette->addWidget(button);
        connect(button, &QToolButton::toggled, this, [this, swatchColor](bool checked) {
            if (checked) document_.style().color = swatchColor;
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
    connect(annotationStyleButton_, &QToolButton::clicked, this, &AnnotationCanvas::showAnnotationStyles);
    annotationOptionsLayout_->addWidget(annotationSizeControls_);
    connect(annotationSize_, &QSpinBox::valueChanged, this, [this](int value) {
        document_.size(tool_.value_or(AnnotationTool::Rectangle)) = value;
    });
    annotationOptions_->hide();

    connect(drawingTools_, &QActionGroup::triggered, this, [this](QAction* action) {
        setTool(action->isChecked() ? std::optional(static_cast<AnnotationTool>(action->data().toInt())) : std::nullopt);
    });
}

void AnnotationCanvas::setTool(std::optional<AnnotationTool> tool)
{
    finishText();
    tool_ = tool;
    for (auto* action : drawingTools_->actions()) {
        action->setChecked(tool_ == static_cast<AnnotationTool>(action->data().toInt()));
    }
    const QSignalBlocker blocker(annotationSize_);
    QString label = QStringLiteral("线宽");
    int minSize = 1;
    int maxSize = 32;
    switch (tool_.value_or(AnnotationTool::Rectangle)) {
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
    case AnnotationTool::Eraser:
        label = QStringLiteral("橡皮擦宽度");
        break;
    default:
        break;
    }
    const bool erasing = tool_ == AnnotationTool::Eraser;
    annotationColors_->setVisible(!erasing && tool_ != AnnotationTool::Mosaic);
    annotationStyleButton_->setVisible(!erasing);
    sizeLabel_->setText(label);
    annotationSize_->setAccessibleName(label);
    annotationSize_->setRange(minSize, maxSize);
    annotationSize_->setValue(document_.size(tool_.value_or(AnnotationTool::Rectangle)));
    annotationOptions_->setVisible(tool_.has_value());
    emit toolChanged();
}

void AnnotationCanvas::showAnnotationStyles()
{
    if (!tool_) return;
    auto* menu = new QMenu(annotationStyleButton_);
    const auto toggle = [this, menu](const QString& label, bool& value) {
        auto* action = menu->addAction(label);
        action->setCheckable(true);
        action->setChecked(value);
        connect(action, &QAction::toggled, this, [&value](bool checked) { value = checked; });
    };
    switch (*tool_) {
    case AnnotationTool::Rectangle: {
        auto* shapes = menu->addMenu(QStringLiteral("形状"));
        const std::array names{QStringLiteral("矩形"), QStringLiteral("椭圆"),
                               QStringLiteral("多边形"), QStringLiteral("星形")};
        for (int index = 0; index < int(names.size()); ++index) {
            const auto form = static_cast<AnnotationShape>(index);
            auto* action = shapes->addAction(names[index], this, [this, form] { document_.style().shape = form; });
            action->setCheckable(true);
            action->setChecked(document_.style().shape == form);
        }
        auto* corners = menu->addMenu(QStringLiteral("多边形边数 / 星形角数"));
        for (int sides : {3, 4, 5, 6, 8, 12}) {
            auto* action = corners->addAction(QString::number(sides), this, [this, sides] { document_.style().sides = sides; });
            action->setCheckable(true);
            action->setChecked(document_.style().sides == sides);
        }
        auto* round = menu->addMenu(QStringLiteral("矩形圆角"));
        for (int radius : {0, 4, 8, 16, 24}) {
            auto* action = round->addAction(QString::number(radius), this, [this, radius] { document_.style().radius = radius; });
            action->setCheckable(true);
            action->setChecked(document_.style().radius == radius);
        }
        toggle(QStringLiteral("填充"), document_.style().filled);
        toggle(QStringLiteral("虚线"), document_.style().dashed);
        break;
    }
    case AnnotationTool::Arrow:
        toggle(QStringLiteral("双向箭头"), document_.style().doubleArrow);
        break;
    case AnnotationTool::Text:
        toggle(QStringLiteral("粗体"), document_.style().bold);
        toggle(QStringLiteral("斜体"), document_.style().italic);
        break;
    case AnnotationTool::Number:
        toggle(QStringLiteral("字母编号"), document_.style().letters);
        break;
    case AnnotationTool::Mosaic:
        toggle(QStringLiteral("平滑模糊"), document_.style().blurred);
        break;
    case AnnotationTool::Pen:
    case AnnotationTool::Eraser:
        break;
    }
    if (*tool_ != AnnotationTool::Mosaic) {
        menu->addAction(QStringLiteral("自定义颜色"), this, [this] {
            auto* dialog = new QColorDialog(document_.style().color, &surface_);
            dialog->setWindowTitle(QStringLiteral("选择标注颜色"));
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            connect(dialog, &QColorDialog::colorSelected, this, [this](const QColor& color) { document_.style().color = color; });
            dialog->open();
        });
    }
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(annotationStyleButton_->mapToGlobal(QPoint(0, annotationStyleButton_->height())));
}

void AnnotationCanvas::setViewport(QRectF imageBounds, QRectF viewport, QRectF clip)
{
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
    const int horizontalWidth = margins.left() + margins.right() + 2 * annotationOptions_->frameWidth()
        + annotationOptionsLayout_->spacing() + annotationColors_->sizeHint().width()
        + annotationSizeControls_->sizeHint().width();
    const bool stack = !annotationColors_->isHidden() && horizontalWidth > availableWidth;
    annotationOptionsLayout_->setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    annotationOptions_->adjustSize();
}

bool AnnotationCanvas::sizeControlHasFocus() const
{
    return annotationSize_->hasFocus();
}

Qt::CursorShape AnnotationCanvas::cursor() const
{
    if (tool_ == AnnotationTool::Text) return Qt::IBeamCursor;
    if (tool_ == AnnotationTool::Eraser) return Qt::OpenHandCursor;
    return tool_ ? Qt::CrossCursor : Qt::ArrowCursor;
}

bool AnnotationCanvas::press(QPointF position)
{
    finishText();
    if (!tool_ || !clip_.contains(position)) return false;
    if (*tool_ == AnnotationTool::Text) {
        const auto& style = document_.style();
        QFont inputFont = surface_.font();
        inputFont.setPixelSize(qMax(1, qRound(document_.size(AnnotationTool::Text) * documentToView_.m22())));
        inputFont.setBold(style.bold);
        inputFont.setItalic(style.italic);
        textEditor_->setFont(inputFont);
        const int fieldHeight = QFontMetrics(inputFont).height() + 8;
        const int right = qFloor(clip_.right());
        const int left = qCeil(clip_.left());
        const int top = qCeil(clip_.top());
        const int x = qBound(left, qFloor(position.x()), qMax(left, right - 96));
        const int y = qBound(top, qFloor(position.y()), qMax(top, qFloor(clip_.bottom()) - fieldHeight));
        position = QPointF(x + 4, y + 4);
        document_.begin(*tool_, viewToDocument_.map(position));
        const QColor background = style.color.lightness() > 158 ? QColor("#262626") : QColor("#ffffff");
        // arch-guard: allow-dynamic-style
        textEditor_->setStyleSheet(QStringLiteral("QLineEdit { color: %1; background: %2; border: 1px solid #34c759; padding: 0 3px; }")
                                   .arg(style.color.name(), background.name()));
        textEditor_->setGeometry(x, y, qMax(28, right - x), fieldHeight);
        textEditor_->clear();
        textEditor_->show();
        textEditor_->raise();
        textEditor_->setFocus(Qt::OtherFocusReason);
    } else {
        document_.begin(*tool_, viewToDocument_.map(position));
    }
    surface_.update();
    return true;
}

bool AnnotationCanvas::move(QPointF position)
{
    if (!dragging()) return false;
    document_.move(viewToDocument_.map(position));
    surface_.update();
    return true;
}

bool AnnotationCanvas::release(QPointF position)
{
    if (!dragging()) return false;
    document_.end(viewToDocument_.map(position), baseImage_);
    refresh();
    return true;
}

void AnnotationCanvas::finishText(bool commit)
{
    if (!editingText()) return;
    document_.finishText(commit ? textEditor_->text() : QString{});
    const bool restoreFocus = textEditor_->hasFocus();
    textEditor_->hide();
    if (restoreFocus) surface_.setFocus(Qt::OtherFocusReason);
    refresh();
}

bool AnnotationCanvas::undo()
{
    if (!document_.undo()) return false;
    refresh();
    return true;
}

void AnnotationCanvas::clear()
{
    document_.clear();
    textEditor_->hide();
    refresh();
}

void AnnotationCanvas::paint(QPainter& painter) const
{
    if (clip_.isEmpty()) return;
    painter.save();
    painter.setWorldTransform(documentToView_, true);
    document_.paint(painter);
    painter.restore();
}

void AnnotationCanvas::refresh()
{
    if (undoAction_) undoAction_->setEnabled(canUndo());
    surface_.update();
    emit changed();
}

bool AnnotationCanvas::eventFilter(QObject* watched, QEvent* event)
{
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
