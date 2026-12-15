#include "popover_bubble.h"

#include "theme/theme_manager.h"

#include <QPainter>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>

PopoverBubble::Placement PopoverBubble::computePlacement(const QRect& workArea, const QRect& anchor,
                                                         const QSize& bubbleSize, int gap,
                                                         bool preferBelow)
{
    Placement out;
    const int need = bubbleSize.height() + gap;
    const int spaceAbove = anchor.top() - workArea.top();
    const int spaceBelow = workArea.bottom() - anchor.bottom();

    if (preferBelow) {
        if (spaceBelow >= need) out.tipDown = false;
        else if (spaceAbove >= need || spaceAbove > spaceBelow) out.tipDown = true;
        else out.tipDown = false;
    } else {
        if (spaceAbove >= need) out.tipDown = true;
        else if (spaceBelow >= need || spaceBelow > spaceAbove) out.tipDown = false;
        else out.tipDown = true;
    }

    const int desiredY = out.tipDown ? (anchor.top() - gap - bubbleSize.height())
                                     : (anchor.bottom() + 1 + gap);
    const int maxY = qMax(workArea.top(), workArea.bottom() - bubbleSize.height() + 1);
    const int finalY = qBound(workArea.top(), desiredY, maxY);

    const qreal anchorCenterX = anchor.left() + anchor.width() * 0.5;
    const int desiredX = qRound(anchorCenterX - bubbleSize.width() * 0.5);
    const int maxX = qMax(workArea.left(), workArea.right() - bubbleSize.width() + 1);
    const int finalX = qBound(workArea.left(), desiredX, maxX);

    out.position = QPoint(finalX, finalY);
    const qreal minCaret = kAaPad + kBorderRadius + kCaretSize;
    const qreal maxCaret = qMax(minCaret, bubbleSize.width() - minCaret);
    out.caretX = std::clamp(anchorCenterX - finalX, minCaret, maxCaret);
    return out;
}

PopoverBubble::PopoverBubble(QWidget* parent, bool topLevelPopup, Surface surface)
    : QFrame(parent, topLevelPopup
                 ? (Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
                 : Qt::Widget),
      content_(new QWidget(this)),
      surface_(surface)
{
    setFrameShape(QFrame::NoFrame);
    setAttribute(Qt::WA_TranslucentBackground);
    if (topLevelPopup) {
        setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
        setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    }
    auto* outer = new QVBoxLayout(this);
    outer->setSpacing(0);
    outer->addWidget(content_);
    updateContentMargins();

    if (auto* manager = ThemeManager::active()) {
        connect(manager, &ThemeManager::themeChanged, this, [this] { update(); });
    }
}

void PopoverBubble::setSurface(Surface surface)
{
    if (surface_ == surface) return;
    surface_ = surface;
    update();
}

void PopoverBubble::setBorderless(bool borderless)
{
    if (borderless_ == borderless) return;
    borderless_ = borderless;
    update();
}

void PopoverBubble::setCaretVisible(bool visible)
{
    if (caretVisible_ == visible) return;
    caretVisible_ = visible;
    updateContentMargins();
    update();
}

void PopoverBubble::setTipDown(bool tipDown)
{
    if (tipDown_ == tipDown) return;
    tipDown_ = tipDown;
    updateContentMargins();
    update();
}

void PopoverBubble::setCaretX(qreal caretX)
{
    if (qFuzzyCompare(caretX_, caretX)) return;
    caretX_ = caretX;
    update();
}

void PopoverBubble::placeForAnchor(const QRect& anchor, const QRect& workArea,
                                   bool preferBelow, int gap)
{
    adjustSize();
    const auto placed = computePlacement(workArea, anchor, sizeHint().expandedTo(size()), gap, preferBelow);
    setTipDown(placed.tipDown);
    setCaretX(placed.caretX);
    adjustSize();
    const auto refined = computePlacement(workArea, anchor, size(), gap, preferBelow);
    setTipDown(refined.tipDown);
    setCaretX(refined.caretX);
    move(refined.position);
}

void PopoverBubble::placeForWidget(QWidget* anchor, const QRect& workArea, bool preferBelow, int gap)
{
    if (!anchor) return;
    const QRect anchorRect = parentWidget()
        ? QRect(anchor->mapTo(parentWidget(), QPoint(0, 0)), anchor->size())
        : QRect(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    placeForAnchor(anchorRect, workArea, preferBelow, gap);
}

QPainterPath PopoverBubble::bubblePath() const
{
    const qreal left = kAaPad;
    const qreal right = width() - kAaPad;
    const qreal caretH = caretVisible_ ? kCaretSize : 0.0;
    const qreal top = kAaPad + (tipDown_ ? 0.0 : caretH);
    const qreal bottom = height() - kAaPad - (tipDown_ ? caretH : 0.0);
    const QRectF body(QPointF(left, top), QPointF(right, bottom));

    QPainterPath path;
    if (body.width() <= 1.0 || body.height() <= 1.0) return path;

    const qreal r = std::min({qreal(kBorderRadius), body.width() * 0.5, body.height() * 0.5});
    if (!caretVisible_ || body.width() < 2.0 * (r + kCaretSize)) {
        path.addRoundedRect(body, r, r);
        return path;
    }

    const qreal cx = std::clamp(caretX_, left + r + kCaretSize, right - r - kCaretSize);
    const qreal cLeft = cx - kCaretSize;
    const qreal cRight = cx + kCaretSize;
    const qreal d = 2.0 * r;

    path.moveTo(left + r, top);
    if (!tipDown_) {
        path.lineTo(cLeft, top);
        path.lineTo(cx, top - caretH);
        path.lineTo(cRight, top);
    }
    path.lineTo(right - r, top);
    path.arcTo(QRectF(right - d, top, d, d), 90, -90);
    path.lineTo(right, bottom - r);
    path.arcTo(QRectF(right - d, bottom - d, d, d), 0, -90);
    if (tipDown_) {
        path.lineTo(cRight, bottom);
        path.lineTo(cx, bottom + caretH);
        path.lineTo(cLeft, bottom);
    }
    path.lineTo(left + r, bottom);
    path.arcTo(QRectF(left, bottom - d, d, d), -90, -90);
    path.lineTo(left, top + r);
    path.arcTo(QRectF(left, top, d, d), 180, -90);
    path.closeSubpath();
    return path;
}

void PopoverBubble::paintEvent(QPaintEvent*)
{
    const auto path = bubblePath();
    if (path.isEmpty()) return;

    const auto tokens = ThemeManager::resolvedTokens(*this);
    QColor fill = tokens.card;
    QColor stroke = tokens.border;
    if (surface_ == Surface::Toolbar) {
        fill = tokens.toolbarBg;
        stroke = tokens.toolbarBorder;
    } else if (surface_ == Surface::InvertedTip) {
        fill = tokens.hoverTipBg;
        stroke = Qt::transparent;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawPath(path);

    if (!borderless_ && kBorderWidth > 0) {
        // Clip to fill path and draw 2x width so stroke is cleanly inset inside the bubble silhouette.
        painter.save();
        painter.setClipPath(path);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(stroke, kBorderWidth * 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
        painter.restore();
    }
}

void PopoverBubble::updateContentMargins()
{
    const int caret = caretVisible_ ? kCaretSize : 0;
    const int top = kAaPad + (tipDown_ ? 0 : caret);
    const int bottom = kAaPad + (tipDown_ ? caret : 0);
    layout()->setContentsMargins(kAaPad, top, kAaPad, bottom);
}
