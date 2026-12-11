#include "popup_menu.h"

#include "prop_slider.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>

#include <algorithm>

namespace {

ThemeManager::Tokens currentTokens(const QWidget& widget)
{
    if (const auto* manager = ThemeManager::active()) return manager->tokens();
    const bool dark = widget.palette().color(QPalette::Window).lightness() < 128;
    return ThemeManager::tokensFor(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

QRect workAreaFor(QPoint point)
{
    const auto* screen = QApplication::screenAt(point);
    if (!screen) screen = QApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
}

} // namespace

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
                                         const QRect& rowRect, QSize submenuSize)
{
    int x = parentRect.right() + 1;
    if (x + submenuSize.width() > workArea.right() + 1) {
        x = parentRect.left() - submenuSize.width();
    }
    const int maxX = qMax(workArea.left(), workArea.right() - submenuSize.width() + 1);
    const int desiredY = rowRect.top() - kMenuPadY;
    const int maxY = qMax(workArea.top(), workArea.bottom() - submenuSize.height() + 1);
    return QPoint(qBound(workArea.left(), x, maxX), qBound(workArea.top(), desiredY, maxY));
}

PopupMenu* PopupMenu::popup(QList<Item> items, QPoint globalPos, QWidget* parent)
{
    auto* menu = new PopupMenu(std::move(items), parent, nullptr);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->move(computePosition(workAreaFor(globalPos), globalPos, menu->size()));
    menu->show();
    menu->raise();
    return menu;
}

PopupMenu::PopupMenu(QList<Item> items, QWidget* parent, PopupMenu* parentMenu)
    : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint),
      items_(std::move(items)),
      parentMenu_(parentMenu)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);
    auto f = font();
    f.setPixelSize(12);
    setFont(f);

    bool hasSlider = false;
    bool hasCheck = false;
    bool hasSubmenu = false;
    int maxLabelWidth = 0;
    int maxShortcutWidth = 0;
    const QFontMetrics metrics(f);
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

    int menuWidth = hasSlider ? (kMenuWidth + kSliderExtraWidth) : kMenuWidth;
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
            sliders_.append(slider);
        }
        y += h;
    }
    setFixedSize(menuWidth, y + kMenuPadY);

    if (auto* manager = ThemeManager::active()) {
        connect(manager, &ThemeManager::themeChanged, this, [this] { update(); });
    }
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

QRect PopupMenu::rowRect(int index) const
{
    return (index >= 0 && index < rowRects_.size()) ? rowRects_[index] : QRect{};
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

int PopupMenu::rowAt(QPoint pos) const
{
    for (int i = 0; i < rowRects_.size(); ++i) {
        if (rowRects_[i].contains(pos)) return i;
    }
    return -1;
}

void PopupMenu::setHoveredRow(int row)
{
    if (row >= 0 && row < items_.size() && (items_[row].separator || !items_[row].enabled)) {
        row = -1;
    }
    if (hoveredRow_ == row) return;
    hoveredRow_ = row;
    update();

    if (row >= 0 && !items_[row].submenu.isEmpty()) {
        openSubmenu(row);
    } else if (submenu_) {
        closeSubmenu();
    }
}

void PopupMenu::openSubmenu(int row)
{
    if (row < 0 || row >= items_.size() || items_[row].submenu.isEmpty()) return;
    if (submenu_ && submenuRow_ == row) return;
    closeSubmenu();

    submenuRow_ = row;
    submenu_ = new PopupMenu(items_[row].submenu, this, this);
    submenu_->setAttribute(Qt::WA_DeleteOnClose);
    const QRect parentGlobal(mapToGlobal(QPoint(0, 0)), size());
    const QRect rowGlobal(mapToGlobal(rowRects_[row].topLeft()), rowRects_[row].size());
    submenu_->move(computeSubmenuPosition(workAreaFor(parentGlobal.center()),
                                          parentGlobal, rowGlobal, submenu_->size()));
    submenu_->show();
    submenu_->raise();
}

void PopupMenu::closeSubmenu()
{
    submenuRow_ = -1;
    if (!submenu_) return;
    auto* sub = submenu_.data();
    submenu_.clear();
    sub->closeTree();
}

PopupMenu* PopupMenu::rootMenu()
{
    auto* current = this;
    while (current->parentMenu_) current = current->parentMenu_;
    return current;
}

void PopupMenu::paintEvent(QPaintEvent*)
{
    const auto tokens = currentTokens(*this);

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
            painter.rotate(-90.0);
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
        setHoveredRow(rowAt(pos));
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
        if (pressedRow_ >= 0 && !items_[pressedRow_].submenu.isEmpty()) {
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

void PopupMenu::leaveEvent(QEvent* event)
{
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
    closeSubmenu();
    QWidget::hideEvent(event);
}
