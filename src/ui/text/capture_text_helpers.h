#pragma once

#include "common/floating_tip.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QAbstractButton>
#include <QImage>
#include <QPalette>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <array>

namespace CaptureTextHelpers {

inline QPalette sampleParagraphPalette(QPalette palette, const QImage& image, QRectF bounds)
{
    const auto area = bounds.toAlignedRect().intersected(image.rect());
    if (area.isEmpty()) return palette;
    const auto center = area.center();
    std::array points{
        area.topLeft(), area.topRight(), area.bottomLeft(), area.bottomRight(),
        QPoint(center.x(), area.top()), QPoint(center.x(), area.bottom()),
        QPoint(area.left(), center.y()), QPoint(area.right(), center.y()),
    };
    const auto sample = [&](QPoint point) { return qGray(image.pixel(point)); };
    auto middle = points.begin() + points.size() / 2;
    std::ranges::nth_element(points, middle, {}, sample);
    const auto color = image.pixelColor(*middle);
    const QColor fg = qGray(color.rgb()) >= 145 ? Qt::black : Qt::white;
    palette.setColor(QPalette::Window, color);
    palette.setColor(QPalette::Base, color);
    palette.setColor(QPalette::WindowText, fg);
    palette.setColor(QPalette::Text, fg);
    return palette;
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
