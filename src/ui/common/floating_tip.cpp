#include "floating_tip.h"

#include "config/capture_preferences.h"
#include "platform/screen_capture.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QScreen>

namespace {

constexpr int kPadX = 9;
constexpr int kPadY = 5;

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

QString filterShortcutTip(const QString& text)
{
    if (CapturePreferences::load().shortcutTips) return text;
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

FloatingTip::FloatingTip(QWidget* ownerWindow)
    : QWidget(ownerWindow,
              Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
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

void FloatingTip::unbind(QWidget* target)
{
    if (!target) return;
    bindings_.remove(target);
    target->removeEventFilter(this);
    if (activeOwner_ == target) hideFor();
}

void FloatingTip::showAbove(QWidget* anchor, const QString& text)
{
    if (!anchor || text.isEmpty()) {
        hideFor(anchor);
        return;
    }
    const QRect globalRect(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    if (activeOwner_ == anchor) {
        text_ = text;
        anchorRect_ = globalRect;
        if (isVisible()) showNow();
        return;
    }
    hideFor();
    activeOwner_ = anchor;
    anchorRect_ = globalRect;
    text_ = text;
    if (delayMs_ == 0) showNow();
    else delayTimer_.start(delayMs_);
}

void FloatingTip::showAt(QWidget* owner, QPoint globalAnchor, const QString& text)
{
    if (!owner || text.isEmpty()) {
        hideFor(owner);
        return;
    }
    const QRect globalRect(globalAnchor, QSize(1, 1));
    if (activeOwner_ == owner) {
        text_ = text;
        anchorRect_ = globalRect;
        if (isVisible()) showNow();
        return;
    }
    hideFor();
    activeOwner_ = owner;
    anchorRect_ = globalRect;
    text_ = text;
    if (delayMs_ == 0) showNow();
    else delayTimer_.start(delayMs_);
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
    move(computePosition(workAreaFor(anchorRect_.center()), anchorRect_, tipSize));
    text_ = display;
    show();
    excludeCaptureControls(*this);
    raise();
    update();
}

void FloatingTip::paintEvent(QPaintEvent*)
{
    if (text_.isEmpty()) return;
    const auto tokens = currentTokens(*this);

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
