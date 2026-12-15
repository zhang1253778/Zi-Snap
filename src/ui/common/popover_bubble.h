#pragma once

#include <QFrame>
#include <QPainterPath>
#include <QPoint>
#include <QRect>
#include <QSize>

class PopoverBubble : public QFrame
{
    Q_OBJECT

public:
    enum class Surface { Toolbar, Card, InvertedTip };

    struct Placement
    {
        QPoint position;
        bool tipDown = false;
        qreal caretX = 0;
    };

    static constexpr int kBorderRadius = 10;
    static constexpr int kCaretSize = 6;
    static constexpr int kBorderWidth = 1;
    static constexpr int kDefaultGap = 2;
    static constexpr int kAaPad = 1;

    static Placement computePlacement(const QRect& workArea, const QRect& anchor,
                                      const QSize& bubbleSize, int gap = kDefaultGap,
                                      bool preferBelow = true);

    explicit PopoverBubble(QWidget* parent = nullptr, bool topLevelPopup = true,
                           Surface surface = Surface::Toolbar);

    QWidget* contentWidget() const { return content_; }
    void setSurface(Surface surface);
    void setBorderless(bool borderless);
    bool isBorderless() const { return borderless_; }
    void setCaretVisible(bool visible);
    bool isCaretVisible() const { return caretVisible_; }
    void setTipDown(bool tipDown);
    bool tipDown() const { return tipDown_; }
    void setCaretX(qreal caretX);
    qreal caretX() const { return caretX_; }

    void placeForAnchor(const QRect& anchor, const QRect& workArea,
                        bool preferBelow = true, int gap = kDefaultGap);
    void placeForWidget(QWidget* anchor, const QRect& workArea,
                        bool preferBelow = true, int gap = kDefaultGap);
    QPainterPath bubblePath() const;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void updateContentMargins();

    QWidget* content_;
    Surface surface_;
    bool borderless_ = false;
    bool caretVisible_ = true;
    bool tipDown_ = false;
    qreal caretX_ = 0;
};
