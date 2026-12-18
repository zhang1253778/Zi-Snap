#include "floating_tip.h"

#ifdef Q_OS_MACOS
#include "clipboard_panel.h"
#endif
#include "common/ui_helpers.h"
#include "config/capture_preferences.h"
#include "platform/screen_capture.h"
#include "theme/theme_manager.h"

#include <QEvent>
#include <QFontMetrics>
#include <QPainter>

namespace {

constexpr int kPadX = 9;
constexpr int kPadY = 5;

QString filterShortcutTip(const QString& text)
{
    if (CapturePreferences::current().shortcutTips) return text;
    const int dot = text.indexOf(QStringLiteral(" · "));
    if (dot > 0) return text.left(dot);
    const int paren = text.indexOf(QStringLiteral("（"));
    if (paren > 0 && text.endsWith(QStringLiteral("）"))) return text.left(paren);
    return text;
}

} // namespace

QPoint FloatingTip::computePosition(const QRect& workArea, const QRect& anchor,
                                    const QSize& tipSize, int gap)
{
    const int desiredX = anchor.center().x() - tipSize.width() / 2;
    const int maxX = qMax(workArea.left(), workArea.right() - tipSize.width() + 1);
    const int finalX = qBound(workArea.left(), desiredX, maxX);

    const int aboveY = anchor.top() - gap - tipSize.height();
    const int belowY = anchor.bottom() + 1 + gap;
    int finalY = aboveY >= workArea.top() ? aboveY : belowY;
    const int maxY = qMax(workArea.top(), workArea.bottom() - tipSize.height() + 1);
    finalY = qBound(workArea.top(), finalY, maxY);
    return QPoint(finalX, finalY);
}

FloatingTip::FloatingTip(QWidget* ownerWindow, Placement placement)
    : QWidget(ownerWindow,
              placement == Placement::InsideParent ? Qt::WindowFlags(Qt::Widget)
                  : Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput),
      placement_(placement)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    if (isWindow()) {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
        setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    }
    auto f = font();
    f.setPixelSize(12);
    setFont(f);

    delayTimer_.setSingleShot(true);
    connect(&delayTimer_, &QTimer::timeout, this, &FloatingTip::showNow);
    if (auto* manager = ThemeManager::active()) {
        connect(manager, &ThemeManager::themeChanged, this, [this] { update(); });
    }
}

void FloatingTip::setDelayMs(int delayMs)
{
    delayMs_ = qMax(0, delayMs);
}

void FloatingTip::setSuppressed(std::function<bool()> suppressed)
{
    suppressed_ = std::move(suppressed);
}

void FloatingTip::bind(QWidget* target, const QString& text)
{
    bind(target, [text] { return text; });
}

void FloatingTip::bind(QWidget* target, std::function<QString()> textProvider)
{
    if (!target) return;
    if (!bindings_.contains(target)) {
        target->installEventFilter(this);
        connect(target, &QObject::destroyed, this, [this, target] {
            bindings_.remove(target);
            if (activeOwner_ == target) hideFor();
        });
    }
    bindings_.insert(target, std::move(textProvider));
}

void FloatingTip::scheduleShow(QWidget* owner, const QRect& anchor, const QString& text)
{
    if (!owner || text.isEmpty()) {
        hideFor(owner);
        return;
    }
    if (activeOwner_ == owner) {
        text_ = text;
        anchorRect_ = anchor;
        if (isVisible()) showNow();
        return;
    }
    hideFor();
    activeOwner_ = owner;
    anchorRect_ = anchor;
    text_ = text;
    if (delayMs_ == 0) showNow();
    else delayTimer_.start(delayMs_);
}

void FloatingTip::showAbove(QWidget* anchor, const QString& text)
{
    if (!anchor) {
        hideFor();
        return;
    }
    const QPoint position = isWindow() ? anchor->mapToGlobal(QPoint()) : anchor->mapTo(parentWidget(), QPoint());
    scheduleShow(anchor, QRect(position, anchor->size()), text);
}

void FloatingTip::showAt(QWidget* owner, QPoint globalAnchor, const QString& text)
{
    const QPoint position = isWindow() ? globalAnchor : parentWidget()->mapFromGlobal(globalAnchor);
    scheduleShow(owner, QRect(position, QSize(1, 1)), text);
}

void FloatingTip::hideFor(QWidget* owner)
{
    if (owner && activeOwner_ != owner) return;
    delayTimer_.stop();
    activeOwner_.clear();
    text_.clear();
    hide();
}

bool FloatingTip::eventFilter(QObject* watched, QEvent* event)
{
    auto* widget = qobject_cast<QWidget*>(watched);
    if (!widget || !bindings_.contains(widget)) return QWidget::eventFilter(watched, event);

    switch (event->type()) {
    case QEvent::Enter: {
        if (suppressed_ && suppressed_()) return false;
        const auto text = bindings_.value(widget)();
        if (!text.isEmpty()) showAbove(widget, text);
        break;
    }
    case QEvent::Leave:
    case QEvent::MouseButtonPress:
    case QEvent::Hide:
        hideFor(widget);
        break;
    default:
        break;
    }
    return false;
}

QSize FloatingTip::measureSize(const QString& text) const
{
    const QFontMetrics metrics(font());
    const QRect bounds = metrics.boundingRect(QRect(0, 0, 320, 400), Qt::TextWordWrap, text);
    return QSize(bounds.width() + kPadX * 2 + 2, bounds.height() + kPadY * 2 + 2);
}

void FloatingTip::showNow()
{
    if (!activeOwner_ || text_.isEmpty() || (suppressed_ && suppressed_())) {
        hideFor();
        return;
    }
    const QString display = filterShortcutTip(text_);
    const QSize tipSize = measureSize(display);
    resize(tipSize);
    const QRect workArea = isWindow() ? UiHelpers::screenWorkAreaFor(anchorRect_.center()) : parentWidget()->rect();
    const auto position = computePosition(workArea, anchorRect_, tipSize);
    text_ = display;
    if (isWindow()) excludeCaptureControls(*this);
#ifdef Q_OS_MACOS
    if (placement_ == Placement::PassiveWindow && showClipboardFeedbackPanel(*this, QRect(position, tipSize))) {
        update();
        return;
    }
#endif
    move(position);
    show();
    raise();
    update();
}

void FloatingTip::hideEvent(QHideEvent* event)
{
#ifdef Q_OS_MACOS
    if (placement_ == Placement::PassiveWindow) hideClipboardPanel(*this);
#endif
    QWidget::hideEvent(event);
}

void FloatingTip::paintEvent(QPaintEvent*)
{
    if (text_.isEmpty()) return;
    const auto tokens = ThemeManager::resolvedTokens(*this);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setBrush(tokens.tipBg);
    painter.setPen(QPen(tokens.tipBorder, 1.0));
    painter.drawRoundedRect(frame, kRadius, kRadius);

    painter.setPen(tokens.tipForeground);
    painter.setFont(font());
    painter.drawText(rect().adjusted(kPadX, kPadY, -kPadX, -kPadY),
                     Qt::AlignCenter | Qt::TextWordWrap, text_);
}
