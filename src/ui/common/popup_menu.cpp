#include "popup_menu.h"

#ifdef Q_OS_MACOS
#include "clipboard_panel.h"
#endif
#include "prop_slider.h"
#include "ui_helpers.h"
#include "theme/theme_manager.h"

#include <QEnterEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

QPoint PopupMenu::computePosition(const QRect& workArea, QPoint anchor, QSize menuSize)
{
    int x = anchor.x();
    int y = anchor.y();
    if (x + menuSize.width() > workArea.right() + 1) x = anchor.x() - menuSize.width();
    if (y + menuSize.height() > workArea.bottom() + 1) y = anchor.y() - menuSize.height();
    const int maxX = qMax(workArea.left(), workArea.right() - menuSize.width() + 1);
    const int maxY = qMax(workArea.top(), workArea.bottom() - menuSize.height() + 1);
    return QPoint(qBound(workArea.left(), x, maxX), qBound(workArea.top(), y, maxY));
}

QPoint PopupMenu::computeSubmenuPosition(const QRect& workArea, const QRect& parentRect,
                                         const QRect& rowRect, QSize submenuSize, Qt::LayoutDirection direction)
{
    const int left = parentRect.left() - workArea.left();
    const int right = workArea.right() - parentRect.right();
    const bool fitsOnLeft = left >= submenuSize.width();
    const bool fitsOnRight = right >= submenuSize.width();
    const bool openLeft = !fitsOnRight || (direction == Qt::RightToLeft && fitsOnLeft);
    const int x = openLeft ? parentRect.left() - submenuSize.width() : parentRect.right() + 1;
    const int maxX = qMax(workArea.left(), workArea.right() - submenuSize.width() + 1);
    const int desiredY = rowRect.top() - kMenuPadY;
    const int maxY = qMax(workArea.top(), workArea.bottom() - submenuSize.height() + 1);
    return QPoint(qBound(workArea.left(), x, maxX), qBound(workArea.top(), desiredY, maxY));
}

PopupMenu* PopupMenu::popup(QList<Item> items, QPoint globalPos, QWidget* parent)
{
    auto* menu = new PopupMenu(std::move(items), parent, nullptr);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->move(computePosition(UiHelpers::screenWorkAreaFor(globalPos), globalPos, menu->size()));
    menu->show();
    menu->raise();
    return menu;
}

PopupMenu::PopupMenu(QList<Item> items, QWidget* parent, PopupMenu* parentMenu)
    : PopupMenu(std::move(items), parent, parentMenu, Qt::Popup | Qt::FramelessWindowHint)
{}

PopupMenu* PopupMenu::embed(QList<Item> items, QWidget& parent, QWidget& anchor, QPoint parentScreenOrigin)
{
    auto* menu = new PopupMenu(std::move(items), &parent, nullptr, Qt::Widget);
    menu->anchor_ = &anchor;
    menu->parentScreenOrigin_ = parentScreenOrigin;
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto position = anchor.mapTo(&parent, QPoint(anchor.width(), anchor.height() + 4));
    const auto area = parent.rect();
    auto topLeft = computePosition(area, position, menu->size());
    if (position.x() + menu->width() > area.right() + 1) topLeft.setX(qMax(area.left(), area.right() + 1 - menu->width()));
    menu->move(topLeft);
    menu->show();
    menu->raise();
    qApp->installEventFilter(menu);
    return menu;
}

PopupMenu::PopupMenu(QList<Item> items, QWidget* parent, PopupMenu* parentMenu, Qt::WindowFlags flags)
    : QWidget(parent, flags),
      items_(std::move(items)),
      parentMenu_(parentMenu),
      attached_(flags == Qt::Widget)
{
    if (isWindow()) setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);
    auto f = font();
    f.setPixelSize(12);
    setFont(f);

    layoutItems();
    hoverDelay_.setSingleShot(true);
    connect(&hoverDelay_, &QTimer::timeout, this, [this] { setHoveredRow(pendingHover_); });
    if (auto* manager = ThemeManager::active()) {
        connect(manager, &ThemeManager::themeChanged, this, [this] { update(); });
    }
}

void PopupMenu::layoutItems()
{
    bool hasSlider = false;
    bool hasCheck = false;
    bool hasSubmenu = false;
    int maxLabelWidth = 0;
    int maxShortcutWidth = 0;
    const QFontMetrics metrics{font()};
    for (const auto& item : items_) {
        if (item.slider) hasSlider = true;
        if (item.checkable) hasCheck = true;
        if (!item.submenu.isEmpty()) hasSubmenu = true;
        if (!item.separator && !item.slider) {
            maxLabelWidth = qMax(maxLabelWidth, metrics.horizontalAdvance(item.text));
            if (!item.shortcut.isEmpty()) {
                maxShortcutWidth = qMax(maxShortcutWidth, metrics.horizontalAdvance(item.shortcut));
            }
        }
    }

    int menuWidth = hasSlider ? (kMenuWidth + kSliderExtraWidth) : (attached_ ? 96 : kMenuWidth);
    const int trailingW = (hasCheck || hasSubmenu) ? 18 : 0;
    const int shortcutW = maxShortcutWidth > 0 ? (maxShortcutWidth + 14) : 0;
    const int minTextWidth = maxLabelWidth + kItemMarginX * 2 + kItemPadX * 2 + trailingW + shortcutW;
    menuWidth = qMax(menuWidth, minTextWidth);

    int y = kMenuPadY;
    for (int i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        const int h = item.separator ? kSeparatorHeight : kRowHeight;
        const QRect r(kItemMarginX, y, menuWidth - kItemMarginX * 2, h);
        rowRects_.append(r);

        if (item.slider) {
            auto* slider = new PropSlider(item.sliderMin, item.sliderMax, item.sliderValue,
                                          this, true, item.sliderSuffix);
            slider->setUseToolbarTheme(false);
            const int titleW = item.text.isEmpty() ? 0 : metrics.horizontalAdvance(item.text) + 10;
            const int sliderAreaW = r.width() - kItemPadX * 2 - titleW;
            slider->setSliderWidth(qMax(64, sliderAreaW - PropSlider::kValueWidth - PropSlider::kValueGap));
            slider->adjustSize();
            slider->move(r.right() - kItemPadX - slider->width(),
                         r.top() + (r.height() - slider->height()) / 2);
            connect(slider, &PropSlider::valueChanged, this, [this, i](int value) {
                items_[i].sliderValue = value;
                if (items_[i].onSlide) items_[i].onSlide(value);
            });
        }
        y += h;
    }
    setFixedSize(menuWidth, y + kMenuPadY);
}

PopupMenu::~PopupMenu()
{
    closeSubmenu();
}

int PopupMenu::findRow(const QString& text) const
{
    for (int i = 0; i < items_.size(); ++i) {
        if (!items_[i].separator && items_[i].text == text) return i;
    }
    return -1;
}

void PopupMenu::triggerRow(int index)
{
    if (index < 0 || index >= items_.size()) return;
    const auto& item = items_[index];
    if (item.separator || item.slider || !item.enabled) return;
    if (!item.submenu.isEmpty()) {
        openSubmenu(index);
        return;
    }
    auto callback = item.action;
    rootMenu()->closeTree();
    if (callback) callback();
}

bool PopupMenu::triggerSubmenuRow(const QString& parentText, const QString& childText)
{
    const int parentIdx = findRow(parentText);
    if (parentIdx < 0) return false;
    const auto& children = items_[parentIdx].submenu;
    for (const auto& child : children) {
        if (!child.separator && !child.slider && child.enabled && child.text == childText) {
            auto callback = child.action;
            rootMenu()->closeTree();
            if (callback) callback();
            return true;
        }
    }
    return false;
}

void PopupMenu::closeTree()
{
    closeSubmenu();
    close();
}

bool PopupMenu::containsWidget(const QWidget* widget) const
{
    for (auto* menu = this; menu; menu = menu->submenu_.data()) {
        if (widget == menu || menu->isAncestorOf(widget)) return true;
    }
    return false;
}

int PopupMenu::rowAt(QPoint pos) const
{
    for (int i = 0; i < rowRects_.size(); ++i) {
        if (rowRects_[i].contains(pos)) return i;
    }
    return -1;
}

void PopupMenu::hoverRow(int row)
{
    if (attached_) {
        for (auto* menu = parentMenu_.data(); menu; menu = menu->parentMenu_.data()) menu->hoverDelay_.stop();
        if (submenu_ && row != submenuRow_) {
            // Give the pointer time to cross the parent row toward the open submenu.
            if (!hoverDelay_.isActive() || pendingHover_ != row) {
                pendingHover_ = row;
                hoverDelay_.start(160);
            }
            return;
        }
        hoverDelay_.stop();
    }
    setHoveredRow(row);
}

void PopupMenu::setHoveredRow(int row, bool openOnHover)
{
    if (row >= 0 && row < items_.size() && (items_[row].separator || !items_[row].enabled)) {
        row = -1;
    }
    const bool changed = hoveredRow_ != row;
    hoveredRow_ = row;
    if (changed) update();

    if (openOnHover && row >= 0 && items_[row].openOnHover && !items_[row].submenu.isEmpty()) {
        openSubmenu(row);
    } else if (submenu_ && submenuRow_ != row) {
        closeSubmenu();
    }
}

void PopupMenu::openSubmenu(int row)
{
    if (row < 0 || row >= items_.size() || items_[row].submenu.isEmpty()) return;
    if (submenu_ && submenuRow_ == row) return;
    hoverDelay_.stop();
    closeSubmenu();

    submenuRow_ = row;
    if (attached_) submenu_ = new PopupMenu(items_[row].submenu, parentWidget(), this, Qt::Widget);
    else submenu_ = new PopupMenu(items_[row].submenu, this, this);
    submenu_->setAttribute(Qt::WA_DeleteOnClose);
    const auto origin = attached_ ? rootMenu()->parentScreenOrigin_ : QPoint{};
    const QRect menuBounds = placementBounds();
    const QRect workArea = UiHelpers::screenWorkAreaFor(menuBounds.center() + origin).translated(-origin);
    const QRect rowBounds = rowRects_[row].translated(menuBounds.topLeft());
    const auto direction = attached_ && parentMenu_ && menuBounds.left() < parentMenu_->placementBounds().left()
        ? Qt::RightToLeft : Qt::LeftToRight;
    const QRect bounds(computeSubmenuPosition(workArea, menuBounds, rowBounds, submenu_->size(), direction), submenu_->size());
    if (attached_ && !parentWidget()->rect().contains(bounds)) {
        submenu_->showOutsideParent(bounds, origin);
    } else {
        submenu_->move(bounds.topLeft());
        submenu_->show();
        submenu_->raise();
    }
    update();
}

QRect PopupMenu::placementBounds() const
{
    if (!attached_) return QRect(mapToGlobal(QPoint()), size());
    return outsideBounds_.isValid() ? outsideBounds_ : geometry();
}

void PopupMenu::showOutsideParent(const QRect& bounds, QPoint parentScreenOrigin)
{
    outsideBounds_ = bounds;
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    const auto screenBounds = bounds.translated(parentScreenOrigin);
#ifdef Q_OS_MACOS
    if (showClipboardMenuPanel(*this, *parentWidget(), screenBounds, [this](std::optional<QPoint> position) {
            if (!isVisible()) return;
            if (position && rect().contains(*position)) hoverRow(rowAt(*position));
            else {
                hoverDelay_.stop();
                if (!submenu_) setHoveredRow(-1);
            }
        })) return;
#endif
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_QuitOnClose, false);
    setGeometry(screenBounds);
    show();
}

void PopupMenu::closeSubmenu()
{
    hoverDelay_.stop();
    submenuRow_ = -1;
    if (!submenu_) return;
    auto* sub = submenu_.data();
    submenu_.clear();
    sub->closeTree();
    update();
}

PopupMenu* PopupMenu::rootMenu()
{
    auto* current = this;
    while (current->parentMenu_) current = current->parentMenu_;
    return current;
}

void PopupMenu::paintEvent(QPaintEvent*)
{
    const auto tokens = ThemeManager::resolvedTokens(*this);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setBrush(tokens.menuBg);
    painter.setPen(QPen(tokens.menuBorder, 1.0));
    painter.drawRoundedRect(frame, kMenuRadius, kMenuRadius);

    painter.setFont(font());
    for (int i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        const QRect& r = rowRects_[i];
        if (item.separator) {
            const qreal cy = r.top() + r.height() * 0.5;
            painter.setPen(QPen(tokens.menuSeparator, 1.0));
            painter.drawLine(QPointF(10, cy), QPointF(width() - 10, cy));
            continue;
        }

        const bool highlighted = (i == hoveredRow_ || i == submenuRow_) && item.enabled && !item.slider;
        if (highlighted) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(tokens.menuHoverBg);
            painter.drawRoundedRect(QRectF(r), kItemRadius, kItemRadius);
        }

        QColor fg = highlighted ? tokens.menuHoverForeground : tokens.menuForeground;
        if (!item.enabled) fg = QColor(136, 136, 136, 136);
        painter.setPen(fg);

        const int textLeft = r.left() + kItemPadX;
        const bool hasRightGlyph = !item.submenu.isEmpty() || (item.checkable && item.checked);
        int textRight = r.right() - kItemPadX - (hasRightGlyph ? 18 : 0);
        if (!item.shortcut.isEmpty()) {
            const int scW = painter.fontMetrics().horizontalAdvance(item.shortcut);
            painter.save();
            painter.setPen(tokens.secondary);
            painter.drawText(QRect(textRight - scW, r.top(), scW, r.height()),
                             Qt::AlignVCenter | Qt::AlignRight, item.shortcut);
            painter.restore();
            textRight -= scW + 10;
        }
        painter.drawText(QRect(textLeft, r.top(), qMax(0, textRight - textLeft), r.height()),
                         Qt::AlignVCenter | Qt::AlignLeft, item.text);

        if (item.checkable && item.checked && item.submenu.isEmpty()) {
            painter.save();
            painter.setFont(snowAirIconFont(14));
            painter.setPen(fg);
            painter.drawText(QRect(r.right() - kItemPadX - 16, r.top(), 16, r.height()),
                             Qt::AlignCenter, QString(QChar(SnowAirIcon::Done)));
            painter.restore();
        } else if (!item.submenu.isEmpty()) {
            painter.save();
            const QPointF center(r.right() - kItemPadX - 6, r.top() + r.height() * 0.5);
            painter.translate(center);
            const bool opensLeft = i == submenuRow_ && submenu_ && submenu_->placementBounds().left() < placementBounds().left();
            painter.rotate(opensLeft ? 90.0 : -90.0);
            painter.setFont(snowAirIconFont(12));
            painter.setPen(tokens.secondary);
            painter.drawText(QRectF(-8, -8, 16, 16), Qt::AlignCenter, QString(QChar(SnowAirIcon::Dropdown)));
            painter.restore();
        }
    }
}

void PopupMenu::mouseMoveEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    if (rect().contains(pos)) {
        hoverRow(rowAt(pos));
        return;
    }
    if (parentMenu_) {
        const QPoint parentPos = parentMenu_->mapFromGlobal(event->globalPosition().toPoint());
        if (parentMenu_->rect().contains(parentPos)) {
            const int parentRow = parentMenu_->rowAt(parentPos);
            if (parentRow != parentMenu_->submenuRow_) {
                parentMenu_->setHoveredRow(parentRow);
            }
        }
    }
}

void PopupMenu::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QPoint pos = event->position().toPoint();
    if (rect().contains(pos)) {
        pressedRow_ = rowAt(pos);
        if (!attached_ && pressedRow_ >= 0 && items_[pressedRow_].enabled && !items_[pressedRow_].submenu.isEmpty()) {
            openSubmenu(pressedRow_);
        }
        event->accept();
        return;
    }
    if (parentMenu_) {
        const QPoint parentPos = parentMenu_->mapFromGlobal(event->globalPosition().toPoint());
        if (parentMenu_->rect().contains(parentPos)) {
            parentMenu_->pressedRow_ = parentMenu_->rowAt(parentPos);
            event->accept();
            return;
        }
    }
    rootMenu()->closeTree();
    event->accept();
}

void PopupMenu::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const QPoint pos = event->position().toPoint();
    const int pressed = pressedRow_;
    pressedRow_ = -1;
    if (rect().contains(pos)) {
        const int row = rowAt(pos);
        if (row >= 0 && (row == pressed || pressed < 0)) triggerRow(row);
        event->accept();
        return;
    }
    if (parentMenu_) {
        const QPoint parentPos = parentMenu_->mapFromGlobal(event->globalPosition().toPoint());
        if (parentMenu_->rect().contains(parentPos)) {
            const int row = parentMenu_->rowAt(parentPos);
            if (row >= 0 && row == parentMenu_->pressedRow_) {
                parentMenu_->pressedRow_ = -1;
                parentMenu_->triggerRow(row);
            }
            event->accept();
            return;
        }
    }
    event->accept();
}

void PopupMenu::enterEvent(QEnterEvent* event)
{
    if (attached_) hoverRow(rowAt(event->position().toPoint()));
    QWidget::enterEvent(event);
}

void PopupMenu::leaveEvent(QEvent* event)
{
    hoverDelay_.stop();
    if (!submenu_) setHoveredRow(-1);
    QWidget::leaveEvent(event);
}

void PopupMenu::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        if (parentMenu_) close();
        else closeTree();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void PopupMenu::hideEvent(QHideEvent* event)
{
    hoverDelay_.stop();
    if (anchor_) qApp->removeEventFilter(this);
    closeSubmenu();
#ifdef Q_OS_MACOS
    if (outsideBounds_.isValid()) hideClipboardPanel(*this);
#endif
    QWidget::hideEvent(event);
}

bool PopupMenu::eventFilter(QObject* watched, QEvent* event)
{
    if (!isVisible()) return false;
    const auto* widget = qobject_cast<QWidget*>(watched);
    if (!widget) return false;
    const bool inMenu = containsWidget(widget);
    if (!inMenu && widget != parentWidget() && !parentWidget()->isAncestorOf(widget)) return false;
    if (event->type() == QEvent::MouseButtonPress) {
        if (!inMenu && widget != anchor_) closeTree();
        return false;
    }
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress) return false;
    const auto key = static_cast<QKeyEvent*>(event)->key();
    if (key != Qt::Key_Up && key != Qt::Key_Down && key != Qt::Key_Escape && key != Qt::Key_Return
        && key != Qt::Key_Enter && key != Qt::Key_Left && key != Qt::Key_Right) {
        return false;
    }
    event->accept();
    if (event->type() == QEvent::ShortcutOverride) return true;
    auto* menu = this;
    while (menu->submenu_) menu = menu->submenu_.data();
    if (key == Qt::Key_Escape || key == Qt::Key_Left) {
        if (menu->parentMenu_) menu->parentMenu_->closeSubmenu();
        else if (key == Qt::Key_Escape) closeTree();
    } else if (key == Qt::Key_Return || key == Qt::Key_Enter) menu->triggerRow(menu->hoveredRow_);
    else if (key == Qt::Key_Right) {
        const int row = menu->hoveredRow_;
        if (row >= 0 && menu->items_[row].enabled) menu->openSubmenu(row);
    } else {
        const int step = key == Qt::Key_Up ? -1 : 1;
        const int count = menu->items_.size();
        int row = menu->hoveredRow_ < 0 ? (step < 0 ? 0 : count - 1) : menu->hoveredRow_;
        for (int i = 0; i < count; ++i) {
            row = (row + step + count) % count;
            if (menu->items_[row].enabled && !menu->items_[row].separator) {
                menu->setHoveredRow(row, false);
                break;
            }
        }
    }
    return true;
}
