#include "toolbar_appearance.h"

#include "common/ui_helpers.h"
#include "overlay/capture_toolbar_widgets.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QFrame>
#include <QDialog>
#include <QScreen>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace {

using CaptureToolbar::Item;
using CaptureToolbar::Layout;
constexpr QSize cellSize(44, 42);

Item itemId(const QListWidgetItem& item)
{
    return Item(item.data(Qt::UserRole).toInt());
}

}

class ToolbarAppearance::ToolGrid final : public QListWidget
{
public:
    ToolGrid(bool visible, ToolbarAppearance& page)
        : QListWidget(&page), visible_(visible), page_(page)
    {
        setObjectName(visible ? QStringLiteral("visibleToolbarTools") : QStringLiteral("hiddenToolbarTools"));
        setAccessibleName(visible ? QStringLiteral("显示的工具") : QStringLiteral("隐藏的工具"));
        setProperty("toolbarGrid", true);
        setViewMode(QListView::IconMode);
        setResizeMode(QListView::Adjust);
        setMovement(QListView::Static);
        setGridSize(cellSize);
        setIconSize(QSize(24, 24));
        setSelectionMode(QAbstractItemView::SingleSelection);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setUniformItemSizes(true);
    }

    void setTools(const Layout& tools, const ThemeManager& themes)
    {
        clear();
        for (const auto id : tools) {
            const auto& tool = CaptureToolbar::entry(id);
            auto* row = new QListWidgetItem(this);
            row->setData(Qt::UserRole, int(id));
            row->setData(Qt::AccessibleTextRole, tool.name);
            row->setToolTip(CaptureToolbar::required(id, page_.kind_) ? tool.name + QStringLiteral(" · 始终显示") : tool.name);
        }
        refreshIcons(themes);
        updateRows();
        viewport()->update();
    }

    void refreshIcons(const ThemeManager& themes)
    {
        for (int index = 0; index < count(); ++index) {
            auto* row = item(index);
            row->setIcon(CaptureToolbarWidgets::icon(themes, itemId(*row)));
        }
    }

    std::optional<qsizetype> dropPosition(Item item, QPoint global, bool finished)
    {
        const auto local = viewport()->mapFromGlobal(global);
        const bool inside = viewport()->rect().contains(local);
        const bool allowed = inside && (visible_ || !CaptureToolbar::required(item, page_.kind_));
        draggingOver_ = allowed && !finished;
        viewport()->update();
        if (!allowed) return std::nullopt;
        if (!visible_) return -1;
        const auto [index, marker] = destination(local, item);
        indicator_ = marker;
        return index;
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QListWidget::resizeEvent(event);
        updateRows();
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        QListWidget::mousePressEvent(event);
        if (event->button() != Qt::LeftButton) return;
        if (const auto* row = itemAt(event->position().toPoint())) {
            pressed_ = itemId(*row);
            pressPosition_ = event->globalPosition().toPoint();
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!pressed_) {
            QListWidget::mouseMoveEvent(event);
            return;
        }
        const auto global = event->globalPosition().toPoint();
        if (!dragging_ && (global - pressPosition_).manhattanLength() < QApplication::startDragDistance()) return;
        dragging_ = true;
        viewport()->setCursor(Qt::ClosedHandCursor);
        page_.dragTool(*pressed_, global, false);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        QListWidget::mouseReleaseEvent(event);
        if (event->button() != Qt::LeftButton) return;
        const auto item = std::exchange(pressed_, std::nullopt);
        if (!std::exchange(dragging_, false)) return;
        viewport()->unsetCursor();
        page_.dragTool(*item, event->globalPosition().toPoint(), true);
    }

    void paintEvent(QPaintEvent* event) override
    {
        QListWidget::paintEvent(event);
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        if (!count()) {
            const QRect area = viewport()->rect().adjusted(14, 4, -14, -4);
            const int barHeight = qMin(16, qMax(8, area.height() - 8));
            const int barTop = area.center().y() - barHeight / 2;
            painter.setPen(QPen(palette().color(QPalette::Mid), 2.0));
            painter.drawLine(area.left(), barTop, area.left(), barTop + barHeight);
            painter.setPen(palette().color(QPalette::PlaceholderText));
            painter.drawText(area.adjusted(14, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft,
                             QStringLiteral("拖拽可调整顺序，关闭的工具会显示在这里"));
        }
        if (draggingOver_) {
            painter.setPen(QPen(page_.accentColor(), 2));
            if (visible_) painter.drawLine(indicator_);
            else painter.drawRoundedRect(viewport()->rect().adjusted(1, 1, -2, -2), 10, 10);
        }
    }

private:
    std::pair<qsizetype, QLine> destination(QPoint point, Item moving) const
    {
        qsizetype position = 0;
        QLine marker(2, 4, 2, cellSize.height() - 4);
        for (int index = 0; index < count(); ++index) {
            const auto* row = item(index);
            if (itemId(*row) == moving) continue;
            const QRect rect = visualItemRect(row);
            if (point.y() < rect.top() || (point.y() <= rect.bottom() && point.x() < rect.center().x())) {
                return {position, QLine(rect.left() + 1, rect.top() + 3, rect.left() + 1, rect.bottom() - 3)};
            }
            ++position;
            marker = QLine(rect.right() - 1, rect.top() + 3, rect.right() - 1, rect.bottom() - 3);
        }
        return {position, marker};
    }

    void updateRows()
    {
        const int columns = qMax(1, viewport()->width() / cellSize.width());
        const int rows = qMax(1, (count() + columns - 1) / columns);
        // QSS padding (8px * 2) + 1px border (* 2) + 4px breathing room = 22px
        setFixedHeight(rows * cellSize.height() + 22);
    }

    bool visible_;
    ToolbarAppearance& page_;
    std::optional<Item> pressed_;
    QPoint pressPosition_;
    QLine indicator_;
    bool dragging_ = false;
    bool draggingOver_ = false;
};

ToolbarAppearance::ToolbarAppearance(ThemeManager& themes, std::function<void(Layout)> apply, QWidget* parent)
    : QWidget(parent), themes_(themes), apply_(std::move(apply))
{
    const auto move = [this](Item item, qsizetype position) { apply_(CaptureToolbar::moved(items_, item, position, kind_)); };
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    previewDialog_ = new QDialog(this);
    previewDialog_->setObjectName(QStringLiteral("toolbarPreviewDialog"));
    previewDialog_->setWindowTitle(QStringLiteral("截图工具栏预览"));
    auto* previewLayout = new QVBoxLayout(previewDialog_);
    auto* bar = new QFrame(previewDialog_);
    bar->setAccessibleName(previewDialog_->windowTitle());
    preview_ = CaptureToolbarWidgets::initialize(*bar);
    preview_->setAlignment(Qt::AlignLeft);
    previewLayout->addWidget(bar);

    visible_ = new ToolGrid(true, *this);
    hidden_ = new ToolGrid(false, *this);
    hideTool_ = new QPushButton(QStringLiteral("隐藏选中"));
    hideTool_->setObjectName(QStringLiteral("hideToolbarTool"));
    hideTool_->setProperty("buttonVariant", QStringLiteral("ghost"));
    showTool_ = new QPushButton(QStringLiteral("显示选中"));
    showTool_->setObjectName(QStringLiteral("showToolbarTool"));
    showTool_->setProperty("buttonVariant", QStringLiteral("ghost"));
    const auto addZone = [layout](ToolGrid* grid, QPushButton* action) {
        auto* header = new QHBoxLayout;
        auto* label = new QLabel(grid->accessibleName());
        label->setObjectName(QStringLiteral("featureFieldLabel"));
        header->addWidget(label);
        header->addStretch();
        action->setMinimumHeight(28);
        header->addWidget(action);
        layout->addLayout(header);
        layout->addWidget(grid);
    };
    addZone(visible_, hideTool_);
    addZone(hidden_, showTool_);
    auto* hint = new QLabel(QStringLiteral("拖动调整顺序，拖到另一组可隐藏或显示工具。"));
    hint->setObjectName(QStringLiteral("secondary"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    connect(visible_, &QListWidget::itemSelectionChanged, this, [this] {
        if (!visible_->selectedItems().isEmpty()) {
            const QSignalBlocker guard(hidden_);
            hidden_->clearSelection();
        }
        updateActions();
    });
    connect(hidden_, &QListWidget::itemSelectionChanged, this, [this] {
        if (!hidden_->selectedItems().isEmpty()) {
            const QSignalBlocker guard(visible_);
            visible_->clearSelection();
        }
        updateActions();
    });
    connect(visible_, &QListWidget::itemDoubleClicked, this, [this, move](QListWidgetItem* item) {
        if (item && !CaptureToolbar::required(itemId(*item), kind_)) move(itemId(*item), -1);
    });
    connect(hidden_, &QListWidget::itemDoubleClicked, this, [this, move](QListWidgetItem* item) {
        if (item) move(itemId(*item), items_.size());
    });
    connect(hideTool_, &QPushButton::clicked, this, [this, move] {
        if (auto* cur = visible_->currentItem()) move(itemId(*cur), -1);
    });
    connect(showTool_, &QPushButton::clicked, this, [this, move] {
        if (auto* cur = hidden_->currentItem()) move(itemId(*cur), items_.size());
    });
    connect(&themes_, &ThemeManager::themeChanged, this, [this] {
        visible_->refreshIcons(themes_);
        hidden_->refreshIcons(themes_);
        QTimer::singleShot(0, this, &ToolbarAppearance::fitPreview);
    });
}

QColor ToolbarAppearance::accentColor() const
{
    return themes_.tokens().accent;
}

void ToolbarAppearance::setItems(const Layout& items, CaptureToolbar::Kind kind)
{
    if (items_ == items && kind_ == kind) return;
    kind_ = kind;
    items_ = items;
    Layout hidden;
    for (const auto slot : CaptureToolbar::defaults(kind)) {
        if (!items_.contains(slot) && !hidden.contains(slot)) hidden.append(slot);
    }
    visible_->setTools(items_, themes_);
    hidden_->setTools(hidden, themes_);
    updateActions();

    const QString previewTitle = CaptureToolbar::kindName(kind) + QStringLiteral("预览");
    previewDialog_->setWindowTitle(previewTitle);
    while (auto* row = preview_->takeAt(0)) {
        delete row->widget();
        delete row;
    }
    auto& bar = *preview_->parentWidget();
    bar.setAccessibleName(previewTitle);
    for (const auto id : items_) {
        QWidget* widget = id == Item::Divider ? static_cast<QWidget*>(CaptureToolbarWidgets::divider(bar))
                                            : CaptureToolbarWidgets::button(themes_, id, bar);
        widget->setFocusPolicy(Qt::NoFocus);
        preview_->addWidget(widget, 0, Qt::AlignVCenter);
    }
    fitPreview();
}

void ToolbarAppearance::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    fitPreview();
}

void ToolbarAppearance::dragTool(Item item, QPoint global, bool finished)
{
    const auto visible = visible_->dropPosition(item, global, finished);
    const auto hidden = hidden_->dropPosition(item, global, finished);
    const auto position = visible ? visible : hidden;
    if (finished && position) apply_(CaptureToolbar::moved(items_, item, *position, kind_));
}

void ToolbarAppearance::fitPreview()
{
    if (!items_.isEmpty()) CaptureToolbarWidgets::fit(*preview_, UiHelpers::screenWorkAreaFor(this).width() - 48);
    previewDialog_->adjustSize();
}

void ToolbarAppearance::showPreview()
{
    fitPreview();
    if (const auto* owner = window()) {
        const QRect area = UiHelpers::screenWorkAreaFor(this);
        const QPoint centered = owner->frameGeometry().center() - QPoint(previewDialog_->width() / 2, previewDialog_->height() / 2);
        previewDialog_->move(qBound(area.left(), centered.x(), qMax(area.left(), area.right() - previewDialog_->width())),
                             qBound(area.top(), centered.y(), qMax(area.top(), area.bottom() - previewDialog_->height())));
    }
    previewDialog_->show();
    previewDialog_->raise();
    previewDialog_->activateWindow();
}

void ToolbarAppearance::updateActions()
{
    const auto visible = visible_->selectedItems();
    const bool selectedRequired = !visible.isEmpty() && CaptureToolbar::required(itemId(*visible.first()), kind_);
    hideTool_->setEnabled(!visible.isEmpty() && !selectedRequired);
    hideTool_->setToolTip(selectedRequired ? QStringLiteral("该工具为必留项，不可隐藏") : QStringLiteral("将选中工具移入隐藏列表（也可双击工具）"));
    showTool_->setEnabled(!hidden_->selectedItems().isEmpty());
    showTool_->setToolTip(QStringLiteral("将选中工具恢复显示（也可双击工具）"));
}
