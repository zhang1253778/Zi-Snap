#include "workspace_picture.h"

#include "annotation/annotation_canvas.h"
#include "config/capture_preferences.h"
#include "editor/image_workspace.h"
#include "theme/snowair_icons.h"

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

WorkspacePicture::WorkspacePicture(QWidget* parent) : QLabel(parent)
{
    setObjectName(QStringLiteral("workspaceImage"));
    setAlignment(Qt::AlignCenter);
    setAccessibleName(QStringLiteral("图像预览"));
}

WorkspacePicture::PinHover WorkspacePicture::hitPinButton(QPointF pos) const
{
    if (!pinChromeVisible || width() < 90 || height() < 48) return PinHover::None;
    if (pinLockRect().contains(pos)) return PinHover::Lock;
    if (pinLocked) return PinHover::None;
    if (width() >= 166 && pinShadowRect().contains(pos)) return PinHover::Shadow;
    if (pinEditRect().contains(pos)) return PinHover::Edit;
    if (pinCloseRect().contains(pos)) return PinHover::Close;
    return PinHover::None;
}

void WorkspacePicture::paintEvent(QPaintEvent* event)
{
    if (pinBorder) {
        QPainter painter(this);
        auto preferences = CapturePreferences::load();
        preferences.pinBorder = true;
        paintPinnedImage(painter, rect(), pixmap(), preferences);
        if (canvas) {
            painter.save();
            QPainterPath clip;
            const qreal r = preferences.pinBorderRadius;
            clip.addRoundedRect(QRectF(rect()), r, r);
            painter.setClipPath(clip);
            canvas->paint(painter);
            painter.restore();
        }
        paintPinChrome(painter);
        return;
    }
    QLabel::paintEvent(event);
    QPainter painter(this);
    if (canvas) canvas->paint(painter);
    paintPinChrome(painter);
}

void WorkspacePicture::paintPinChrome(QPainter& painter) const
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    if (pinChromeVisible && width() >= 90 && height() >= 48) {
        const auto drawBtn = [&](const QRectF& r, wchar_t glyph, const QColor& fg, bool hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, hovered ? 153 : 115));
            painter.drawEllipse(r);
            const auto icon = snowAirIcon(glyph, 18, fg);
            icon.paint(&painter, r.toRect(), Qt::AlignCenter);
        };
        drawBtn(pinLockRect(), pinLocked ? SnowAirIcon::Lock : SnowAirIcon::Unlock,
                pinLocked ? QColor("#34c759") : Qt::white, pinHover == PinHover::Lock);
        if (!pinLocked) {
            if (width() >= 166) {
                drawBtn(pinShadowRect(), SnowAirIcon::Shadow,
                        pinShadowEnabled ? QColor("#34c759") : Qt::white, pinHover == PinHover::Shadow);
            }
            drawBtn(pinEditRect(), SnowAirIcon::Pen, Qt::white, pinHover == PinHover::Edit);
            drawBtn(pinCloseRect(), SnowAirIcon::Cancel, QColor("#ff383c"), pinHover == PinHover::Close);
        }
    }
    if (!pinPillText.isEmpty()) {
        auto f = font();
        f.setPixelSize(12);
        painter.setFont(f);
        const QFontMetrics fm(f);
        const int w = fm.horizontalAdvance(pinPillText) + 14;
        const int h = fm.height() + 6;
        const QRectF pill(5, height() - h - 5, w, h);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 117));
        painter.drawRoundedRect(pill, h * 0.5, h * 0.5);
        painter.setPen(Qt::white);
        painter.drawText(pill, Qt::AlignCenter, pinPillText);
    }
    painter.restore();
}

void paintPinnedImage(QPainter& painter, QRectF bounds, const QPixmap& image, const CapturePreferences& preferences)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    const qreal radius = preferences.pinBorder ? preferences.pinBorderRadius : 0;
    clip.addRoundedRect(bounds, radius, radius);
    painter.setClipPath(clip);
    painter.drawPixmap(bounds.toRect(), image);
    painter.setClipping(false);
    if (preferences.pinBorder && preferences.pinBorderWidth > 0) {
        const qreal inset = preferences.pinBorderWidth / 2.0;
        painter.setPen(QPen(preferences.pinBorderColor, preferences.pinBorderWidth));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds.adjusted(inset, inset, -inset, -inset), qMax(0.0, radius - inset), qMax(0.0, radius - inset));
    }
    painter.restore();
}
