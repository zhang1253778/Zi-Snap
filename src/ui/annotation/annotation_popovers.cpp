#include "annotation_popovers.h"

#include "common/prop_slider.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QColorDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

ThemeManager::Tokens activeTokens(const QWidget& widget)
{
    if (const auto* manager = ThemeManager::active()) return manager->tokens();
    const bool dark = widget.palette().color(QPalette::Window).lightness() < 128;
    return ThemeManager::tokensFor(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

QIcon rainbowIcon()
{
    const qreal dpr = snowAirIconDpr();
    QPixmap pm(qRound(24 * dpr), qRound(24 * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing);
    QConicalGradient gradient(QPointF(12, 12), 0);
    gradient.setColorAt(0.0, QColor("#ff272c"));
    gradient.setColorAt(0.2, QColor("#ff9500"));
    gradient.setColorAt(0.4, QColor("#ffcc00"));
    gradient.setColorAt(0.6, QColor("#00ff40"));
    gradient.setColorAt(0.8, QColor("#1677ff"));
    gradient.setColorAt(1.0, QColor("#ff272c"));
    painter.setPen(QPen(QColor(0, 0, 0, 45), 1.0));
    painter.setBrush(gradient);
    painter.drawRoundedRect(QRectF(3.0, 3.0, 18.0, 18.0), 2.5, 2.5);
    return QIcon(pm);
}

void clearLayout(QWidget* container)
{
    if (!container) return;
    if (auto* existing = container->layout()) {
        while (auto* item = existing->takeAt(0)) {
            if (auto* widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        delete existing;
    }
}

QToolButton* makeIconButton(QWidget* parent, wchar_t glyph, const QString& tip, bool active,
                            std::function<void()> onClick)
{
    const auto tokens = activeTokens(*parent);
    auto* button = new QToolButton(parent);
    button->setAutoRaise(true);
    button->setCheckable(true);
    button->setChecked(active);
    button->setFixedSize(34, 34);
    button->setIconSize(QSize(20, 20));
    button->setIcon(snowAirIcon(glyph, 20, active ? tokens.toolbarAccent : tokens.toolbarForeground));
    button->setToolTip(tip);
    button->setAccessibleName(tip);
    button->setCursor(Qt::PointingHandCursor);
    QObject::connect(button, &QToolButton::clicked, parent, [onClick = std::move(onClick)] {
        if (onClick) onClick();
    });
    return button;
}

} // namespace

// ─── ToolPickerPopover ────────────────────────────────────────────────────────

ToolPickerPopover::ToolPickerPopover(QWidget* parent)
    : PopoverBubble(parent, false, Surface::Toolbar)
{
    setObjectName(QStringLiteral("toolPickerPopover"));
    setCursor(Qt::ArrowCursor);
    hideTimer_.setSingleShot(true);
    hideTimer_.setInterval(120);
    connect(&hideTimer_, &QTimer::timeout, this, [this] {
        anchor_.clear();
        hide();
    });
    hide();
}

QList<ToolPickerPopover::Entry> ToolPickerPopover::annotationEntries(CaptureToolbar::Item slot,
                                                                   std::optional<AnnotationTool> selected,
                                                                   bool screenshotTools)
{
    QList<Entry> entries;
    for (const auto item : CaptureToolbar::subTools(slot)) {
        const auto& tool = CaptureToolbar::entry(item);
        if (!tool.screenshotOnly || screenshotTools) {
            entries.append({tool.key, tool.name, tool.glyph, selected == tool.annotation});
        }
    }
    if (entries.size() == 1) entries.clear();
    return entries;
}

void ToolPickerPopover::openFor(QWidget* anchor, const QList<Entry>& entries, const QRect& workArea)
{
    if (!anchor || entries.isEmpty()) {
        hide();
        return;
    }
    hideTimer_.stop();
    anchor_ = anchor;
    clearLayout(contentWidget());

    auto* row = new QHBoxLayout(contentWidget());
    row->setContentsMargins(8, 4, 8, 4);
    row->setSpacing(4);
    for (const auto& entry : entries) {
        auto* btn = makeIconButton(contentWidget(), entry.glyph, entry.label, entry.active,
                                   [this, id = entry.id] {
            hide();
            emit entrySelected(id);
        });
        btn->setProperty("pickerEntryId", entry.id);
        row->addWidget(btn);
        btn->show();
    }

    const QRect anchorRect = parentWidget()
        ? QRect(anchor->mapTo(parentWidget(), QPoint(0, 0)), anchor->size())
        : QRect(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    placeForAnchor(anchorRect, workArea, false, kDefaultGap);
    show();
    raise();
}

void ToolPickerPopover::scheduleHide()
{
    if (isVisible()) hideTimer_.start();
}

void ToolPickerPopover::cancelHide()
{
    hideTimer_.stop();
}

void ToolPickerPopover::enterEvent(QEnterEvent* event)
{
    hideTimer_.stop();
    PopoverBubble::enterEvent(event);
}

void ToolPickerPopover::leaveEvent(QEvent* event)
{
    scheduleHide();
    PopoverBubble::leaveEvent(event);
}

// ─── ColorPopover ─────────────────────────────────────────────────────────────

QIcon ColorPopover::swatchIcon(const QColor& color, const QColor& ringColor)
{
    const qreal dpr = snowAirIconDpr();
    QPixmap pm(qRound(24 * dpr), qRound(24 * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing);
    if (ringColor.isValid()) {
        painter.setPen(QPen(ringColor, 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(1.0, 1.0, 22.0, 22.0), 3.5, 3.5);
    }
    painter.setPen(QPen(QColor(0, 0, 0, 55), 1.0));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(3.0, 3.0, 18.0, 18.0), 2.5, 2.5);
    return QIcon(pm);
}

const QList<QPair<QColor, QString>>& ColorPopover::presetColors(Palette palette)
{
    static const QList<QPair<QColor, QString>> extended{
        {QColor("#ff3d41"), QStringLiteral("红色")},
        {QColor("#ff9500"), QStringLiteral("橙色")},
        {QColor("#ffd60a"), QStringLiteral("黄色")},
        {QColor("#34c759"), QStringLiteral("绿色")},
        {QColor("#00c7be"), QStringLiteral("青色")},
        {QColor("#1684fc"), QStringLiteral("蓝色")},
        {QColor("#af52de"), QStringLiteral("紫色")},
        {QColor("#ffffff"), QStringLiteral("白色")},
        {QColor("#18181b"), QStringLiteral("黑色")},
    };
    static const QList<QPair<QColor, QString>> compact{
        {defaultAnnotationColor, QStringLiteral("红色")},
        {QColor("#00ff40"), QStringLiteral("绿色")},
        {QColor("#1677ff"), QStringLiteral("蓝色")},
        {QColor("#ffcc00"), QStringLiteral("黄色")},
        {QColor("#000000"), QStringLiteral("黑色")},
        {QColor("#ffffff"), QStringLiteral("白色")},
    };
    return palette == Palette::Compact ? compact : extended;
}

ColorPopover::ColorPopover(QWidget* parent, QString dialogTitle)
    : PopoverBubble(parent, false, Surface::Toolbar), dialogTitle_(std::move(dialogTitle))
{
    setObjectName(QStringLiteral("colorPopover"));
    hide();
}

void ColorPopover::openFor(QWidget* anchor, const QColor& current, const QRect& workArea, Palette palette)
{
    if (!anchor) return;
    current_ = current;
    rebuild(palette);
    const QRect anchorRect = parentWidget()
        ? QRect(anchor->mapTo(parentWidget(), QPoint(0, 0)), anchor->size())
        : QRect(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    placeForAnchor(anchorRect, workArea, true, kDefaultGap);
    show();
    raise();
}

void ColorPopover::rebuild(Palette palette)
{
    clearLayout(contentWidget());
    const auto tokens = activeTokens(*this);
    auto* row = new QHBoxLayout(contentWidget());
    row->setContentsMargins(10, 6, 10, 6);
    row->setSpacing(4);

    for (const auto& [color, name] : presetColors(palette)) {
        auto* btn = new QToolButton(contentWidget());
        btn->setAutoRaise(true);
        btn->setFixedSize(28, 28);
        btn->setIconSize(QSize(22, 22));
        btn->setIcon(swatchIcon(color, color == current_ ? tokens.toolbarAccent : QColor{}));
        btn->setToolTip(name);
        btn->setAccessibleName(name);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setProperty("popoverColor", color);
        connect(btn, &QToolButton::clicked, this, [this, color] {
            current_ = color;
            hide();
            emit colorPicked(color);
        });
        row->addWidget(btn);
        btn->show();
    }

    auto* custom = new QToolButton(contentWidget());
    custom->setObjectName(QStringLiteral("customColorButton"));
    custom->setAutoRaise(true);
    custom->setFixedSize(28, 28);
    custom->setIconSize(QSize(22, 22));
    custom->setIcon(rainbowIcon());
    custom->setToolTip(QStringLiteral("自定义颜色"));
    custom->setAccessibleName(QStringLiteral("自定义颜色"));
    custom->setCursor(Qt::PointingHandCursor);
    connect(custom, &QToolButton::clicked, this, [this] {
        hide();
        auto* dialog = new QColorDialog(current_, parentWidget());
        dialog->setWindowTitle(dialogTitle_);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &QColorDialog::colorSelected, this, [this](const QColor& picked) {
            current_ = picked;
            emit colorPicked(picked);
        });
        dialog->open();
    });
    row->addWidget(custom);
    custom->show();
}

// ─── NestedPropPopover ────────────────────────────────────────────────────────

NestedPropPopover::NestedPropPopover(QWidget* parent)
    : PopoverBubble(parent, false, Surface::Toolbar)
{
    setObjectName(QStringLiteral("nestedPropPopover"));
    hide();
}

void NestedPropPopover::clearContent()
{
    if (strokeColorPopover_) {
        strokeColorPopover_->disconnect(this);
        strokeColorPopover_->hide();
    }
    clearLayout(contentWidget());
}

void NestedPropPopover::finishOpen(QWidget* anchor, const QRect& workArea)
{
    anchor_ = anchor;
    auto* layout = contentWidget()->layout();
    for (int i = 0; i < layout->count(); ++i) layout->itemAt(i)->widget()->show();
    const QRect anchorRect = parentWidget()
        ? QRect(anchor->mapTo(parentWidget(), QPoint(0, 0)), anchor->size())
        : QRect(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    placeForAnchor(anchorRect, workArea, true, kDefaultGap);
    show();
    raise();
}

void NestedPropPopover::closePopover()
{
    kind_ = Kind::None;
    anchor_.clear();
    if (strokeColorPopover_) {
        strokeColorPopover_->disconnect(this);
        strokeColorPopover_->hide();
    }
    hide();
}

void NestedPropPopover::openSlider(Kind kind, QWidget* anchor, const QRect& workArea,
                                   int minValue, int maxValue, int value, const QString& suffix,
                                   std::function<void(int)> onChange)
{
    if (!anchor) return;
    if (isVisible() && kind_ == kind && anchor_ == anchor) {
        closePopover();
        return;
    }
    kind_ = kind;
    clearContent();
    auto* row = new QHBoxLayout(contentWidget());
    row->setContentsMargins(12, 6, 12, 6);
    row->setSpacing(8);
    auto* slider = new PropSlider(minValue, maxValue, value, contentWidget(), true, suffix);
    slider->setObjectName(QStringLiteral("nestedPropSlider"));
    connect(slider, &PropSlider::valueChanged, this, [onChange = std::move(onChange)](int next) {
        if (onChange) onChange(next);
    });
    row->addWidget(slider);
    finishOpen(anchor, workArea);
}

void NestedPropPopover::openTextStroke(QWidget* anchor, const QRect& workArea,
                                      const TextStrokeStyle& stroke, std::function<void(const TextStrokeStyle&)> onChange)
{
    if (!anchor) return;
    if (isVisible() && kind_ == Kind::TextStroke && anchor_ == anchor) {
        closePopover();
        return;
    }
    kind_ = Kind::TextStroke;
    clearContent();

    auto state = std::make_shared<TextStrokeStyle>(stroke);

    auto* row = new QHBoxLayout(contentWidget());
    row->setContentsMargins(10, 6, 12, 6);
    row->setSpacing(8);

    auto* toggle = makeIconButton(contentWidget(), SnowAirIcon::Stroke, QStringLiteral("文字描边"), stroke.enabled, nullptr);
    toggle->setObjectName(QStringLiteral("textStrokeEnabled"));
    const auto apply = [this, toggle, state, onChange = std::move(onChange)] {
        const QSignalBlocker block(toggle);
        toggle->setChecked(state->enabled);
        const auto tokens = activeTokens(*this);
        toggle->setIcon(snowAirIcon(SnowAirIcon::Stroke, 20, state->enabled ? tokens.toolbarAccent : tokens.toolbarForeground));
        onChange(*state);
    };
    connect(toggle, &QToolButton::toggled, this, [state, apply](bool checked) {
        state->enabled = checked;
        apply();
    });
    row->addWidget(toggle);

    auto* swatch = new QToolButton(contentWidget());
    swatch->setObjectName(QStringLiteral("textStrokeColor"));
    swatch->setAutoRaise(true);
    swatch->setFixedSize(28, 28);
    swatch->setIconSize(QSize(22, 22));
    swatch->setIcon(ColorPopover::swatchIcon(stroke.color, activeTokens(*this).toolbarAccent));
    swatch->setToolTip(QStringLiteral("描边颜色"));
    swatch->setAccessibleName(QStringLiteral("描边颜色"));
    swatch->setCursor(Qt::PointingHandCursor);
    connect(swatch, &QToolButton::clicked, this, [this, swatch, state, workArea, apply] {
        if (!strokeColorPopover_) strokeColorPopover_ = new ColorPopover(parentWidget());
        if (strokeColorPopover_->isVisible()) {
            strokeColorPopover_->hide();
            return;
        }
        strokeColorPopover_->setBorderless(isBorderless());
        strokeColorPopover_->disconnect(this);
        connect(strokeColorPopover_, &ColorPopover::colorPicked, this, [this, swatch, state, apply](const QColor& c) {
            state->color = c;
            state->enabled = true;
            swatch->setIcon(ColorPopover::swatchIcon(c, activeTokens(*this).toolbarAccent));
            apply();
        });
        strokeColorPopover_->openFor(swatch, state->color, workArea);
    });
    row->addWidget(swatch);

    auto* slider = new PropSlider(1, 10, stroke.width, contentWidget(), true, QStringLiteral("px"));
    slider->setObjectName(QStringLiteral("textStrokeSlider"));
    connect(slider, &PropSlider::valueChanged, this, [state, apply](int w) {
        state->width = w;
        state->enabled = true;
        apply();
    });
    row->addWidget(slider);

    finishOpen(anchor, workArea);
}

void NestedPropPopover::openEmoji(QWidget* anchor, const QRect& workArea,
                                  const QString& currentEmoji,
                                  std::function<void(const QString&)> onPick)
{
    if (!anchor) return;
    if (isVisible() && kind_ == Kind::Emoji && anchor_ == anchor) {
        closePopover();
        return;
    }
    kind_ = Kind::Emoji;
    clearContent();

    auto* grid = new QGridLayout(contentWidget());
    grid->setContentsMargins(12, 10, 12, 10);
    grid->setSpacing(6);
    const auto& emojis = CaptureAnnotation::serialEmojis();
    constexpr int cols = 7;
    for (int i = 0; i < emojis.size(); ++i) {
        const QString emoji = emojis[i];
        auto* btn = new QToolButton(contentWidget());
        btn->setAutoRaise(true);
        btn->setCheckable(true);
        btn->setChecked(emoji == currentEmoji);
        btn->setText(emoji);
        btn->setFixedSize(38, 38);
        auto f = btn->font();
        f.setPixelSize(26);
        btn->setFont(f);
        btn->setAccessibleName(emoji);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QToolButton::clicked, this, [this, emoji, onPick] {
            closePopover();
            if (onPick) onPick(emoji);
        });
        grid->addWidget(btn, i / cols, i % cols);
    }
    finishOpen(anchor, workArea);
}
