#include "collage_workspace.h"
#include "collage_canvas.h"
#include "annotation/annotation_canvas.h"
#include "editor_chrome.h"
#include "editor_image_files.h"
#include "common/prop_slider.h"
#include "common/reorderable_image_list.h"
#include "settings/settings_controls.h"

#include "imaging/image_io.h"

#include <QButtonGroup>
#include <QDropEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <utility>

namespace {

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

QPushButton* makeCollageAction(QBoxLayout& bar, const char* name, const QString& label, wchar_t glyph, bool compact = true)
{
    auto* button = new QPushButton(compact ? QString{} : label);
    button->setObjectName(QString::fromLatin1(name));
    button->setAccessibleName(label);
    button->setToolTip(label);
    if (compact) button->setFixedSize(30, 30);
    EditorChrome::icon(*button, glyph);
    bar.addWidget(button);
    return button;
}

} // namespace

QFrame* CollageWorkspace::buildTopToolbar(QPushButton*& toggleLayers)
{
    auto* floating = new QFrame(canvas_);
    auto* top = EditorChrome::toolbar(*floating);
    toggleLayers = makeCollageAction(*top, "collageToggleLayers", QStringLiteral("显示图层"), SnowAirIcon::Layer);
    toggleLayers->setCheckable(true);
    add_ = makeCollageAction(*top, "collageAddImages", QStringLiteral("添加图片…"), SnowAirIcon::Add);
    auto* fit = makeCollageAction(*top, "collageFitView", QStringLiteral("适应画布"), SnowAirIcon::Expand);
    connect(fit, &QPushButton::clicked, canvas_, &Canvas::fitToView);
    fit->setToolTip(QStringLiteral("适应画布 · 滚轮缩放，拖动画布空白处、右键或空格+左键平移，按住 Shift/Cmd 框选"));
    lockLayout_ = makeCollageAction(*top, "collageLayoutLock", QStringLiteral("锁定布局"), SnowAirIcon::Unlock);
    lockLayout_->setCheckable(true);
    lockLayout_->setToolTip(QStringLiteral("锁定画板与格位布局（仍可缩放与标注）"));
    connect(lockLayout_, &QPushButton::toggled, this, [this](bool locked) {
        auto next = document_.properties();
        if (next.layoutLocked == locked) return;
        next.layoutLocked = locked;
        document_.setProperties(next);
        refreshControls();
    });
    return floating;
}

QFrame* CollageWorkspace::buildLayersPanel()
{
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
    raise_ = makeCollageAction(*layerActions, "collageRaiseLayer", QStringLiteral("上移图层"), SnowAirIcon::Top);
    lower_ = makeCollageAction(*layerActions, "collageLowerLayer", QStringLiteral("下移图层"), SnowAirIcon::Collapse);
    remove_ = makeCollageAction(*layerActions, "collageRemoveLayer", QStringLiteral("移除图层"), SnowAirIcon::Cancel);
    layerLayout->addLayout(layerActions);
    layersPanel->hide();
    return layersPanel;
}

QFrame* CollageWorkspace::buildBottomToolbar()
{
    auto* bottom = new QFrame(canvas_);
    auto* history = EditorChrome::toolbar(*bottom);
    annotationOptions_ = new QFrame(canvas_);
    annotationCanvas_ = new AnnotationCanvas(*canvas_, document_.annotationBase(), annotations_, *annotationOptions_, false);
    annotationOptions_->setObjectName(QStringLiteral("collageAnnotationOptions"));
    if (auto* editor = canvas_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"))) {
        editor->setObjectName(QStringLiteral("collageAnnotationTextEditor"));
    }
    connect(annotationCanvas_, &AnnotationCanvas::mosaicSamplingRequested, this, [this] {
        document_.prepareAnnotationBase();
    });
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
    undo_ = makeCollageAction(*history, "collageUndo", QStringLiteral("撤销拼图"), SnowAirIcon::Undo);
    redo_ = makeCollageAction(*history, "collageRedo", QStringLiteral("重做拼图"), SnowAirIcon::Redo);
    undo_->setToolTip(QStringLiteral("撤销拼图 · %1").arg(QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText)));
    redo_->setToolTip(QStringLiteral("重做拼图 · %1").arg(QKeySequence(QKeySequence::Redo).toString(QKeySequence::NativeText)));
    connect(undo_, &QPushButton::clicked, this, &CollageWorkspace::undo);
    connect(redo_, &QPushButton::clicked, this, &CollageWorkspace::redo);
    split_ = makeCollageAction(*history, "collageSplit", QStringLiteral("格位分割"), SnowAirIcon::Split);
    split_->setEnabled(false);
    connect(split_, &QPushButton::clicked, this, &CollageWorkspace::splitSelection);
    return bottom;
}

void CollageWorkspace::buildInspector(QVBoxLayout& panelLayout)
{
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
    auto* swap = makeCollageAction(*size, "collageSwapDimensions", QStringLiteral("互换画布宽高"), SnowAirIcon::Swap);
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
    swatches_ = new QButtonGroup(this);
    swatches_->setExclusive(false);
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
        swatches_->addButton(button);
        connect(button, &QPushButton::clicked, this, [setBackground, color = colors[index]] { setBackground(color); });
    }
    palette->addStretch();
    properties->addLayout(palette);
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
    constexpr std::array glyphs{SnowAirIcon::LayoutFree, SnowAirIcon::Layout, SnowAirIcon::LayoutLR, SnowAirIcon::LayoutTB};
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
    for (auto* box : {x_, y_, layerWidth_}) {
        box->setAccelerated(true);
    }
    const auto positionTip = QStringLiteral("支持滚轮、方向键或回车实时调整；自动宽高且仅单张图时画板会随图自动居中");
    x_->setToolTip(positionTip);
    y_->setToolTip(positionTip);
    layerWidth_->setToolTip(QStringLiteral("按原图比例缩放选中图层宽度（支持滚轮、方向键或回车实时调整）"));
    geometry->addRow(QStringLiteral("位置 X"), x_);
    geometry->addRow(QStringLiteral("位置 Y"), y_);
    geometry->addRow(QStringLiteral("图片宽度"), layerWidth_);
    properties->addLayout(geometry);
    properties->addStretch();
    scroll->setWidget(settings);
    panelLayout.addWidget(scroll, 1);

    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("collageStatus"));
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    status_->hide();
    panelLayout.addWidget(status_);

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
    panelLayout.addLayout(exportActions);
}

void CollageWorkspace::connectWorkspaceSignals()
{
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
        connect(box, &QSpinBox::valueChanged, this, &CollageWorkspace::applyLayerGeometry);
    }
    connect(copy_, &QPushButton::clicked, this, &CollageWorkspace::copyRequested);
    connect(save_, &QPushButton::clicked, this, &CollageWorkspace::saveRequested);
    connect(&importer_, &QFutureWatcher<QList<CollageDocument::Asset>>::finished, this, &CollageWorkspace::finishImport);
}

CollageWorkspace::CollageWorkspace(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("collageWorkspace"));
    setAcceptDrops(true);
    auto* columns = EditorChrome::columns(*this);
    canvas_ = new Canvas(*this);
    columns->addWidget(canvas_, 1);

    QPushButton* toggleLayers = nullptr;
    auto* floating = buildTopToolbar(toggleLayers);
    auto* layersPanel = buildLayersPanel();
    connect(toggleLayers, &QPushButton::toggled, layersPanel, &QFrame::setVisible);
    auto* bottom = buildBottomToolbar();
    canvas_->placePanels(*floating, *layersPanel, *bottom, *annotationOptions_);

    buildInspector(*EditorChrome::inspector(*columns));
    connectWorkspaceSignals();
    refreshControls();
}

void CollageWorkspace::addImage(QImage image, const QString& name)
{
    if (image.isNull()) return;
    selected_ = {document_.add({{name, std::move(image)}})};
    refreshLayers();
}

QImage CollageWorkspace::renderedImage() const
{
    if (annotationCanvas_) annotationCanvas_->finishText();
    QImage base = document_.render();
    if (base.isNull() || !annotations_.hasRenderableAnnotations()) return base;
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
        EditorChrome::icon(*lockLayout_, props.layoutLocked ? SnowAirIcon::Lock : SnowAirIcon::Unlock);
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
        for (auto* box : {x_, y_, layerWidth_}) box->setSpecialValueText({});
        display(x_, qRound(bounds.x()));
        display(y_, qRound(bounds.y()));
        display(layerWidth_, qMax(1, qRound(bounds.width())));
    } else {
        for (auto* box : {x_, y_, layerWidth_}) {
            box->setSpecialValueText(QStringLiteral("—"));
            display(box, box->minimum());
        }
    }
    copy_->setEnabled(hasImages());
    save_->setEnabled(hasImages());
    canvas_->refreshSummary();
    canvas_->update();
}
