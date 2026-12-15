#include "capture_toolbar_widgets.h"

#include "platform/screen_capture.h"
#include "theme/theme_manager.h"

#include <QAction>
#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QWindow>

#include <optional>
#include <utility>

namespace {

constexpr int buttonSize = 34;
constexpr int iconSize = 24;
constexpr int itemSpacing = 8;

ThemeManager::IconRole iconRole(CaptureToolbar::Item item)
{
    using CaptureToolbar::Item;
    using Role = ThemeManager::IconRole;
    if (item == Item::Cancel) return Role::Cancel;
    if (item == Item::Copy || item == Item::PinDone) return Role::Confirm;
    return Role::Toolbar;
}

QIcon toolbarIcon(const ThemeManager& themes, CaptureToolbar::Item item, int size, bool active)
{
    const auto role = active ? ThemeManager::IconRole::Active : iconRole(item);
    return snowAirIcon(CaptureToolbar::entry(item).glyph, size, themes.iconColor(role));
}

class DragHandle final : public QToolButton
{
public:
    DragHandle(QWidget& parent, std::function<void(QPoint)> moveBar) : QToolButton(&parent), moveBar_(std::move(moveBar)) {}

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return QToolButton::mousePressEvent(event);
        offset_.reset();
        const auto position = event->globalPosition().toPoint();
        if (moveBar_) offset_ = position - parentWidget()->pos();
        else if (!window()->windowHandle() || !window()->windowHandle()->startSystemMove()) {
            offset_ = position - window()->pos();
        }
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!offset_ || !event->buttons().testFlag(Qt::LeftButton)) return;
        const auto position = event->globalPosition().toPoint() - *offset_;
        if (moveBar_) moveBar_(position);
        else window()->move(position);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) offset_.reset();
    }

private:
    std::function<void(QPoint)> moveBar_;
    std::optional<QPoint> offset_;
};

}

QHBoxLayout* CaptureToolbarWidgets::initialize(QFrame& frame)
{
    frame.setObjectName(QStringLiteral("captureToolbar"));
    frame.setCursor(Qt::ArrowCursor);
    auto* layout = new QHBoxLayout(&frame);
    layout->setContentsMargins(8, 5, 8, 5);
    layout->setSpacing(itemSpacing);
    return layout;
}

QIcon CaptureToolbarWidgets::icon(const ThemeManager& themes, CaptureToolbar::Item item)
{
    return toolbarIcon(themes, item, iconSize, false);
}

void CaptureToolbarWidgets::bindActionIcon(ThemeManager& themes, CaptureToolbar::Item item, QAction& action)
{
    const auto refresh = [&themes, item, &action] {
        action.setIcon(toolbarIcon(themes, item, themes.toolbarIconSize(), action.isChecked()));
    };
    QObject::connect(&themes, &ThemeManager::themeChanged, &action, refresh);
    QObject::connect(&action, &QAction::toggled, &action, refresh);
    refresh();
}

QToolButton* CaptureToolbarWidgets::button(ThemeManager& themes, CaptureToolbar::Item item, QWidget& parent, QAction* action)
{
    const auto& data = CaptureToolbar::entry(item);
    auto* button = new QToolButton(&parent);
    button->setCursor(Qt::PointingHandCursor);
    if (action) {
        bindActionIcon(themes, item, *action);
        button->setDefaultAction(action);
    } else {
        const auto refreshIcon = [&themes, button, item] {
            button->setIcon(toolbarIcon(themes, item, themes.toolbarIconSize(), button->isChecked()));
        };
        button->setToolTip(data.name);
        QObject::connect(&themes, &ThemeManager::themeChanged, button, refreshIcon);
        QObject::connect(button, &QToolButton::toggled, button, refreshIcon);
        refreshIcon();
    }
    button->setAccessibleName(data.name);
    button->setProperty("toolbarItem", int(item));
    const auto resize = [&themes, button] {
        const int size = themes.toolbarButtonSize();
        const int icon = themes.toolbarIconSize();
        button->setProperty("toolbarButtonSize", size);
        button->setProperty("toolbarIconSize", icon);
        button->setIconSize(QSize(icon, icon));
        button->setFixedSize(size, size);
    };
    QObject::connect(&themes, &ThemeManager::themeChanged, button, resize);
    resize();
    return button;
}

QFrame* CaptureToolbarWidgets::divider(QWidget& parent)
{
    auto* divider = new QFrame(&parent);
    divider->setFixedSize(1, 18);
    divider->setObjectName(QStringLiteral("captureToolbarDivider"));
    return divider;
}

QToolButton* CaptureToolbarWidgets::dragHandle(ThemeManager& themes, QWidget& parent, std::function<void(QPoint)> moveBar)
{
    auto* grip = new DragHandle(parent, std::move(moveBar));
    grip->setObjectName(QStringLiteral("toolbarDragHandle"));
    const auto refresh = [&themes, grip] {
        QColor c = themes.iconColor(ThemeManager::IconRole::Toolbar);
        c.setAlpha(0x80);
        grip->setIcon(snowAirIcon(SnowAirIcon::DragHandle, 18, c));
        grip->setFixedSize(22, themes.toolbarButtonSize());
    };
    QObject::connect(&themes, &ThemeManager::themeChanged, grip, refresh);
    refresh();
    grip->setIconSize(QSize(18, 18));
    grip->setCursor(Qt::SizeAllCursor);
    grip->setFocusPolicy(Qt::NoFocus);
    grip->setToolTip(QStringLiteral("拖动工具栏"));
    grip->setAccessibleName(grip->toolTip());
    return grip;
}

QWidget* CaptureToolbarWidgets::selectionFrameOverlay(const QRect& region)
{
    class SelectionFrame final : public QWidget
    {
    public:
        explicit SelectionFrame(const QRect& area)
            : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput)
        {
            setObjectName(QStringLiteral("captureSelectionFrame"));
            setAttribute(Qt::WA_TranslucentBackground);
            setAttribute(Qt::WA_ShowWithoutActivating);
            setAttribute(Qt::WA_TransparentForMouseEvents);
#ifdef Q_OS_MACOS
            setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
            setGeometry(area.adjusted(-3, -3, 3, 3));
            excludeCaptureControls(*this);
            setWindowMouseThrough(*this, true);
        }

    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(QColor("#34c759"), 2.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0));
        }
    };
    return new SelectionFrame(region);
}

void CaptureToolbarWidgets::fit(QHBoxLayout& layout, int width)
{
    const auto* bar = static_cast<QFrame*>(layout.parentWidget());
    const auto margins = layout.contentsMargins();
    int available = width - margins.left() - margins.right() - 2 * bar->frameWidth();
    QList<QToolButton*> buttons;
    for (int index = 0; index < layout.count(); ++index) {
        auto* widget = layout.itemAt(index)->widget();
        if (!widget) continue;
        if (widget->property("toolbarItem").isValid()) buttons.append(static_cast<QToolButton*>(widget));
        else available -= widget->width();
    }
    if (buttons.isEmpty()) return;
    const int count = int(buttons.size());
    const int buttonSize = buttons.front()->property("toolbarButtonSize").toInt();
    const int iconSize = buttons.front()->property("toolbarIconSize").toInt();
    const int gaps = qMax(1, layout.count() - 1);
    const int spacing = qBound(0, (available - count * (iconSize + 4)) / gaps, itemSpacing);
    const int size = qBound(1, (available - spacing * gaps) / count, buttonSize);
    const int icon = qBound(1, size - 4, iconSize);
    layout.setSpacing(spacing);
    for (auto* button : buttons) {
        button->setFixedSize(size, buttonSize);
        button->setIconSize(QSize(icon, icon));
    }
}
