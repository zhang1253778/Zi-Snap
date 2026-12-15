#pragma once

#include "actions/capture_toolbar.h"
#include "common/popover_bubble.h"

#include <QColor>
#include <QList>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <functional>

class QIcon;
class QToolButton;

class ToolPickerPopover final : public PopoverBubble
{
    Q_OBJECT

public:
    struct Entry
    {
        QString id;
        QString label;
        wchar_t glyph = 0;
        bool active = false;
    };

    explicit ToolPickerPopover(QWidget* parent = nullptr);

    static QList<Entry> annotationEntries(CaptureToolbar::Item slot, std::optional<AnnotationTool> selected,
                                          bool screenshotTools);
    void openFor(QWidget* anchor, const QList<Entry>& entries, const QRect& workArea);
    void scheduleHide();
    QWidget* anchorWidget() const { return anchor_; }

signals:
    void entrySelected(const QString& id);

protected:
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QPointer<QWidget> anchor_;
    QTimer hideTimer_;
};

class ColorPopover final : public PopoverBubble
{
    Q_OBJECT

public:
    enum class Palette { Compact, Extended };

    static QIcon swatchIcon(const QColor& color, const QColor& ringColor = {});
    static QIcon rainbowIcon(int size = 24, bool circular = false);

    explicit ColorPopover(QWidget* parent = nullptr, QString dialogTitle = QStringLiteral("选择标注颜色"));

    void openFor(QWidget* anchor, const QColor& current, const QRect& workArea, Palette palette = Palette::Compact);

signals:
    void colorPicked(const QColor& color);

private:
    static const QList<QPair<QColor, QString>>& presetColors(Palette palette);
    void rebuild(Palette palette);

    QColor current_ = defaultAnnotationColor;
    QString dialogTitle_;
};

class NestedPropPopover final : public PopoverBubble
{
    Q_OBJECT

public:
    enum class Kind
    {
        None,
        Corner,
        ShapeSides,
        PenOpacity,
        TextStroke,
        WmAngle,
        Emoji,
        BoardOpacity,
        PinOpacity,
    };

    explicit NestedPropPopover(QWidget* parent = nullptr);

    Kind kind() const { return kind_; }
    QWidget* anchorWidget() const { return anchor_; }

    void openSlider(Kind kind, QWidget* anchor, const QRect& workArea,
                    int minValue, int maxValue, int value, const QString& suffix,
                    std::function<void(int)> onChange);
    void openTextStroke(QWidget* anchor, const QRect& workArea,
                        const TextStrokeStyle& stroke, std::function<void(const TextStrokeStyle&)> onChange);
    void openEmoji(QWidget* anchor, const QRect& workArea,
                   const QString& currentEmoji,
                   std::function<void(const QString&)> onPick);
    void closePopover();

private:
    void clearContent();
    void finishOpen(QWidget* anchor, const QRect& workArea);

    Kind kind_ = Kind::None;
    QPointer<QWidget> anchor_;
    QPointer<ColorPopover> strokeColorPopover_;
};
