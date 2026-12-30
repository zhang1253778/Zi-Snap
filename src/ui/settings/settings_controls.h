#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QPushButton>
#include <QRectF>
#include <QSet>
#include <QSpinBox>
#include <QTabBar>

#include <functional>

class ThemeManager;
class QMenu;
class QPushButton;
class QFrame;
class QVariantAnimation;

QFrame* settingsOption(const QString& name, QWidget* control, const QString& help = {});
QIcon colorSwatch(QColor color, QColor outline);
bool showConfirmDialog(QWidget& owner, const QString& title, const QString& message,
                       const QString& confirmText = QStringLiteral("确定"),
                       const QString& cancelText = QStringLiteral("取消"),
                       bool destructive = false);
void bindHoverTip(QWidget* target, const QString& text);

class SettingsColorButton final : public QPushButton
{
    Q_OBJECT
public:
    explicit SettingsColorButton(const QString& title, QWidget* parent = nullptr, bool alpha = false);
    void setColor(QColor color);
    QColor color() const { return color_; }
signals:
    void colorChanged(QColor color);
private:
    QColor color_;
};

class SettingsComboBox final : public QComboBox
{
    Q_OBJECT
public:
    explicit SettingsComboBox(QWidget* parent = nullptr);
    void setOptionWidthBounds(int minWidth, int maxWidth);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void showPopup() override;
    void hidePopup() override;

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    int contentWidthHint() const;
    void syncToolTip();

    QMenu* popup_;
    int optionMinWidth_ = 0;
    int optionMaxWidth_ = 0;
};

class SettingsDateEdit final : public QDateEdit
{
public:
    explicit SettingsDateEdit(QDate date, QWidget* parent = nullptr);
};

class SettingsSpinBox final : public QSpinBox
{
public:
    explicit SettingsSpinBox(QWidget* parent = nullptr);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    class StepButton;
    void layoutChildren();
    void syncButtons();

    StepButton* minus_;
    StepButton* plus_;
};

class SettingsToggle final : public QCheckBox
{
public:
    explicit SettingsToggle(ThemeManager& themes, QWidget* parent = nullptr);

protected:
    bool hitButton(const QPoint& position) const override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    ThemeManager& themes_;
    bool keyboardFocus_ = false;
};

class SegmentedTabBar final : public QTabBar
{
    Q_OBJECT

public:
    enum class TrackStyle { Canvas, Card };

    explicit SegmentedTabBar(TrackStyle trackStyle = TrackStyle::Canvas, QWidget* parent = nullptr);

    void setTabDropdown(int index, bool enabled);
    QRectF indicatorRect() const { return pillRect_; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void dropdownRequested(int index);

protected:
    QSize tabSizeHint(int index) const override;
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void tabLayoutChange() override;

private:
    QFont tabFont() const;
    int preferredHeight() const;
    QRectF tabPillRect(int index) const;
    void syncHeightConstraint();
    void animateToCurrent(bool immediate);

    TrackStyle trackStyle_;
    QVariantAnimation* slide_;
    QRectF pillRect_;
    int hoveredTab_ = -1;
    QSet<int> dropdownTabs_;
};
