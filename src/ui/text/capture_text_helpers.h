#pragma once

#include "common/floating_tip.h"
#include "text/ocr_service.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QAbstractButton>
#include <QEasingCurve>
#include <QFontDatabase>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <algorithm>
#include <array>

namespace CaptureTextHelpers {

inline QPalette applyTextStyle(QPalette palette, const OcrTextStyle& style)
{
    if (!style.background.isValid() || !style.foreground.isValid()) return palette;
    palette.setColor(QPalette::Window, style.background);
    palette.setColor(QPalette::Base, style.background);
    palette.setColor(QPalette::WindowText, style.foreground);
    palette.setColor(QPalette::Text, style.foreground);
    return palette;
}

inline void applyParagraphColors(QWidget& widget, const OcrTextStyle& style)
{
    widget.setPalette(applyTextStyle(widget.palette(), style));
    if (!style.background.isValid() || !style.foreground.isValid()) return;
    // Override app-level QLabel/theme QSS color so dark/light screenshot text matches OCR contrast.
    // arch-guard: allow-dynamic-style
    widget.setStyleSheet(
        QStringLiteral("border: 0; background: %1; color: %2; selection-background-color: #1890ff; selection-color: white;")
            .arg(style.background.name(), style.foreground.name()));
}

inline QFont styledFont(const QFont& base, const OcrTextStyle& style, int pixelSize)
{
    QFont font = style.monospace ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : base;
    font.setBold(style.bold);
    font.setPixelSize(pixelSize);
    return font;
}

inline Qt::Alignment horizontalAlignment(OcrTextAlignment alignment)
{
    switch (alignment) {
    case OcrTextAlignment::Center: return Qt::AlignHCenter;
    case OcrTextAlignment::Right: return Qt::AlignRight;
    case OcrTextAlignment::Left: return Qt::AlignLeft;
    }
    return Qt::AlignLeft;
}

inline QRect placeSelectionControlsRect(const QWidget& host, const QRect& selection,
                                        const QSize& barSize, int gap = 8)
{
    const QRect area = host.rect();
    const int above = selection.top() - gap - barSize.height();
    const int below = selection.bottom() + 1 + gap;
    const bool fitsAbove = above >= area.top();
    const bool fitsBelow = below + barSize.height() <= area.bottom() + 1;
    const int x = qBound(area.left(), selection.right() + 1 - barSize.width(),
                         qMax(area.left(), area.width() - barSize.width()));
    const int top = fitsAbove ? above : fitsBelow ? below : area.top();
    const int y = qBound(area.top(), top, qMax(area.top(), area.height() - barSize.height()));
    QRect panel(QPoint(x, y), barSize);
    if (const auto* bar = host.findChild<QWidget*>(QStringLiteral("captureToolbar"));
        bar && bar->isVisible() && panel.intersects(bar->geometry())) {
        const int aboveBar = bar->geometry().top() - gap - barSize.height();
        const int belowBar = bar->geometry().bottom() + 1 + gap;
        if (aboveBar >= area.top()) panel.moveTop(aboveBar);
        else if (belowBar + barSize.height() <= area.bottom() + 1) panel.moveTop(belowBar);
    }
    return panel;
}

inline void paintScanBeam(QPainter& painter, const QRect& region, qreal progress, const QColor& accent, bool subtleWash = false)
{
    if (region.isEmpty()) return;
    painter.save();
    painter.setClipRect(region);
    if (subtleWash) {
        painter.fillRect(region, QColor(accent.red(), accent.green(), accent.blue(), 16));
    }
    const qreal trail = qMin(100.0, region.height() * 0.45);
    const qreal headY = region.top() + (region.height() + trail) * progress;
    QLinearGradient gradient(0, headY - trail, 0, headY);
    gradient.setColorAt(0.0, QColor(accent.red(), accent.green(), accent.blue(), 0));
    gradient.setColorAt(0.85, QColor(accent.red(), accent.green(), accent.blue(), 34));
    gradient.setColorAt(1.0, QColor(accent.red(), accent.green(), accent.blue(), 96));
    painter.fillRect(QRectF(region.left(), headY - trail, region.width(), trail), gradient);
    if (subtleWash) {
        painter.fillRect(QRectF(region.left(), headY - 1.5, region.width(), 1.5),
                         QColor(accent.red(), accent.green(), accent.blue(), 150));
    }
    painter.restore();
}

class BusySpinner final : public QWidget
{
public:
    explicit BusySpinner(ThemeManager& themes, QWidget* parent = nullptr)
        : QWidget(parent), themes_(themes)
    {
        setObjectName(QStringLiteral("captureBusySpinner"));
        setFixedSize(14, 14);
        animation_.setStartValue(0.0);
        animation_.setEndValue(360.0);
        animation_.setDuration(850);
        animation_.setLoopCount(-1);
        connect(&animation_, &QVariantAnimation::valueChanged, this, [this] { update(); });
        connect(&themes_, &ThemeManager::themeChanged, this, [this] { update(); });
        hide();
    }

    void start()
    {
        show();
        if (animation_.state() != QAbstractAnimation::Running) animation_.start();
    }

    void stop()
    {
        animation_.stop();
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor color = themes_.iconColor(ThemeManager::IconRole::Confirm);
        const QRectF arcRect = QRectF(rect()).adjusted(2.0, 2.0, -2.0, -2.0);
        QPen trackPen(QColor(color.red(), color.green(), color.blue(), 45), 1.8, Qt::SolidLine, Qt::RoundCap);
        painter.setPen(trackPen);
        painter.drawEllipse(arcRect);
        QPen activePen(color, 1.8, Qt::SolidLine, Qt::RoundCap);
        painter.setPen(activePen);
        const int startAngle = -qRound(animation_.currentValue().toReal() * 16.0);
        painter.drawArc(arcRect, startAngle, -240 * 16);
    }

private:
    ThemeManager& themes_;
    QVariantAnimation animation_;
};

class ScanOverlay final : public QWidget
{
public:
    ScanOverlay(ThemeManager& themes, QRect geometry, QWidget* parent)
        : QWidget(parent), themes_(themes)
    {
        setObjectName(QStringLiteral("captureScanOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
        setGeometry(geometry);
        animation_.setStartValue(0.0);
        animation_.setEndValue(1.0);
        animation_.setDuration(1100);
        animation_.setEasingCurve(QEasingCurve::InOutSine);
        animation_.setLoopCount(-1);
        connect(&animation_, &QVariantAnimation::valueChanged, this, [this] { update(); });
        connect(&themes_, &ThemeManager::themeChanged, this, [this] { update(); });
        hide();
    }

    void start()
    {
        show();
        raise();
        if (animation_.state() != QAbstractAnimation::Running) animation_.start();
    }

    void stop()
    {
        animation_.stop();
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (animation_.state() != QAbstractAnimation::Running) return;
        QPainter painter(this);
        paintScanBeam(painter, rect(), animation_.currentValue().toReal(),
                      themes_.iconColor(ThemeManager::IconRole::Confirm), true);
    }

private:
    ThemeManager& themes_;
    QVariantAnimation animation_;
};

class CopyFeedback final : public QObject
{
public:
    CopyFeedback(QWidget& owner, ThemeManager& themes, QAbstractButton& button, int iconSize = 16)
        : QObject(&owner), owner_(owner), themes_(themes), button_(button), iconSize_(iconSize)
    {
        timer_.setSingleShot(true);
        timer_.setInterval(1200);
        connect(&timer_, &QTimer::timeout, this, [this] {
            confirmed_ = false;
            refreshIcon();
            if (tip_) tip_->hideFor(&button_);
        });
        connect(&themes_, &ThemeManager::themeChanged, this, [this] { refreshIcon(); });
        refreshIcon();
    }

    ~CopyFeedback() override
    {
        if (tip_) tip_->deleteLater();
    }

    void trigger(const QString& tipText)
    {
        confirmed_ = true;
        refreshIcon();
        if (!tip_) {
            tip_ = new FloatingTip(owner_.window());
            tip_->setDelayMs(0);
        }
        tip_->showAbove(&button_, tipText);
        timer_.start();
    }

    void reset()
    {
        if (tip_) tip_->hideFor();
        timer_.stop();
        confirmed_ = false;
        refreshIcon();
    }

private:
    void refreshIcon()
    {
        const wchar_t glyph = confirmed_ ? SnowAirIcon::CopyOk : SnowAirIcon::Copy;
        const auto role = confirmed_ ? ThemeManager::IconRole::Confirm : ThemeManager::IconRole::Toolbar;
        button_.setIcon(snowAirIcon(glyph, iconSize_, themes_.iconColor(role)));
    }

    QWidget& owner_;
    ThemeManager& themes_;
    QAbstractButton& button_;
    int iconSize_;
    QTimer timer_;
    QPointer<FloatingTip> tip_;
    bool confirmed_ = false;
};

} // namespace CaptureTextHelpers
