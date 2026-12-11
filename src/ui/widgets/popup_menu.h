#pragma once

#include <QList>
#include <QPointer>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>
#include <QWidget>

#include <functional>

class PropSlider;

class PopupMenu final : public QWidget
{
    Q_OBJECT

public:
    struct Item
    {
        QString text;
        QString shortcut;
        bool separator = false;
        bool checkable = false;
        bool checked = false;
        bool enabled = true;
        std::function<void()> action;

        bool slider = false;
        int sliderMin = 10;
        int sliderMax = 100;
        int sliderValue = 100;
        QString sliderSuffix;
        std::function<void(int)> onSlide;

        QList<Item> submenu;
    };

    static constexpr int kMenuWidth = 168;
    static constexpr int kSliderExtraWidth = 68;
    static constexpr int kRowHeight = 28;
    static constexpr int kSeparatorHeight = 11;
    static constexpr int kMenuPadY = 4;
    static constexpr int kItemMarginX = 4;
    static constexpr int kItemPadX = 12;
    static constexpr int kItemRadius = 4;
    static constexpr int kMenuRadius = 8;

    static QPoint computePosition(const QRect& workArea, QPoint anchor, QSize menuSize);
    static QPoint computeSubmenuPosition(const QRect& workArea, const QRect& parentRect,
                                         const QRect& rowRect, QSize submenuSize);

    static PopupMenu* popup(QList<Item> items, QPoint globalPos, QWidget* parent = nullptr);

    explicit PopupMenu(QList<Item> items, QWidget* parent = nullptr, PopupMenu* parentMenu = nullptr);
    ~PopupMenu() override;

    int rowCount() const { return items_.size(); }
    int findRow(const QString& text) const;
    QRect rowRect(int index) const;
    void triggerRow(int index);
    bool triggerSubmenuRow(const QString& parentText, const QString& childText);
    void closeTree();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    int rowAt(QPoint pos) const;
    void setHoveredRow(int row);
    void openSubmenu(int row);
    void closeSubmenu();
    PopupMenu* rootMenu();

    QList<Item> items_;
    QList<QRect> rowRects_;
    QList<PropSlider*> sliders_;
    QPointer<PopupMenu> parentMenu_;
    QPointer<PopupMenu> submenu_;
    int hoveredRow_ = -1;
    int pressedRow_ = -1;
    int submenuRow_ = -1;
};
