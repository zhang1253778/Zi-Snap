#include "pixel_magnifier.h"

#include "actions/action_registry.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"

#include <QFontDatabase>
#include <QPainter>
#include <QPainterPath>
#include <QShortcut>

namespace {

constexpr int sampleRadius = 6;
constexpr int sampleSide = 2 * sampleRadius + 1;
constexpr int pixelSize = 10;
constexpr int previewSide = sampleSide * pixelSize;
constexpr int padding = 8;
constexpr int cursorGap = 12;
constexpr int rowHeight = 18;
constexpr int infoTop = padding + previewSide + 5;
const QColor accent("#34c759");

// The loupe prefers the lower right and returns there as soon as there is room.
QPoint placeLens(QPoint cursor, QSize size, QRect area)
{
    const int left = cursor.x() - cursorGap - size.width();
    const int right = cursor.x() + cursorGap;
    const int above = cursor.y() - cursorGap - size.height();
    const int below = cursor.y() + cursorGap;
    for (const auto point : {QPoint(right, below), QPoint(left, below), QPoint(right, above), QPoint(left, above)}) {
        if (area.contains(QRect(point, size))) return point;
    }
    return {qBound(area.left(), right, qMax(area.left(), area.right() + 1 - size.width())),
            qBound(area.top(), below, qMax(area.top(), area.bottom() + 1 - size.height()))};
}

}

PixelMagnifier::PixelMagnifier(QWidget& parent, const QImage& image)
    : QWidget(&parent), image_(image)
{
    setObjectName(QStringLiteral("pixelMagnifier"));
    setAccessibleName(QStringLiteral("像素放大镜"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedSize(previewSide + 2 * padding, infoTop + 3 * rowHeight + 3);
    hide();

    const auto& shortcuts = ActionRegistry::overlayShortcuts();
    const auto toggleKey = shortcuts[int(OverlayShortcut::ToggleColorFormat)].key;
    const auto copyKey = shortcuts[int(OverlayShortcut::CopyColor)].key;
    shortcutHint_ = QStringLiteral("%1 切换 · %2 复制").arg(toggleKey.toString(), copyKey.toString(QKeySequence::NativeText));
    auto* toggle = new QShortcut(toggleKey, this, [this] {
        rgb_ = !rgb_;
        copied_.stop();
        describeSample();
        update();
    });
    toggle->setAutoRepeat(false);
    auto* copy = new QShortcut(copyKey, this, [this] {
        ExportService::copyText(colorText());
        copied_.start();
        update();
    });
    copy->setAutoRepeat(false);
    copied_.setSingleShot(true);
    copied_.setInterval(1500);
    connect(&copied_, &QTimer::timeout, this, [this] { update(); });
}

void PixelMagnifier::sampleAt(QPointF cursor, QPointF focus)
{
    const auto area = parentWidget()->rect();
    const auto next = CoordinateMapper::toImagePixel(focus, area, image_.size());
    if (next != pixel_) copied_.stop();
    pixel_ = next;
    move(placeLens(cursor.toPoint(), size(), area));
    describeSample();
    if (isHidden()) {
        raise();
        show();
    }
    update();
}

QString PixelMagnifier::colorText() const
{
    const auto color = image_.pixelColor(pixel_);
    return rgb_ ? QStringLiteral("rgb(%1,%2,%3)").arg(color.red()).arg(color.green()).arg(color.blue())
                : color.name(QColor::HexRgb).toUpper();
}

void PixelMagnifier::describeSample()
{
    setAccessibleDescription(QStringLiteral("%1, %2 · %3").arg(pixel_.x()).arg(pixel_.y()).arg(colorText()));
}

void PixelMagnifier::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // SnowAir PixLens: always dark HUD surface (#1E1E1F) regardless of light/dark theme.
    painter.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
    painter.setBrush(QColor("#1e1e1f"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);

    const QRectF preview(padding, padding, previewSide, previewSide);
    const QRect sample(pixel_ - QPoint(sampleRadius, sampleRadius), QSize(sampleSide, sampleSide));
    const auto visible = sample.intersected(image_.rect());
    const auto detail = CoordinateMapper::cropImage(image_, sample, image_.rect());
    const auto toPreview = CoordinateMapper::between(sample, preview);
    QPainterPath rim;
    rim.addRoundedRect(preview, 2, 2);
    painter.save();
    painter.setClipPath(rim);
    painter.fillRect(preview, QColor("#111112"));
    painter.drawImage(toPreview.mapRect(QRectF(visible)), detail);
    const auto center = preview.center();
    const auto target = toPreview.mapRect(QRectF(pixel_, QSize(1, 1)));
    painter.setPen(QPen(accent, 1.5));
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(QPointF(center.x(), preview.top()), QPointF(center.x(), target.top()));
    painter.drawLine(QPointF(center.x(), target.bottom()), QPointF(center.x(), preview.bottom()));
    painter.drawLine(QPointF(preview.left(), center.y()), QPointF(target.left(), center.y()));
    painter.drawLine(QPointF(target.right(), center.y()), QPointF(preview.right(), center.y()));
    painter.drawRect(target);
    painter.restore();

    const QRectF coords(padding, infoTop, previewSide, rowHeight);
    const auto color = coords.translated(0, rowHeight);
    auto font = painter.font();
    font.setPixelSize(11);
    painter.setFont(font);
    painter.setPen(QColor(255, 255, 255, 160));
    painter.drawText(coords, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("坐标"));
    painter.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
    painter.setBrush(image_.pixelColor(pixel_));
    painter.drawRoundedRect(QRectF(color.left(), color.center().y() - 5, 10, 10), 2, 2);
    painter.setPen(copied_.isActive() ? accent : QColor(255, 255, 255, 115));
    painter.drawText(coords.translated(0, 2 * rowHeight), Qt::AlignCenter,
                     copied_.isActive() ? QStringLiteral("色值复制成功！") : shortcutHint_);
    auto fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    fixed.setPixelSize(11);
    painter.setFont(fixed);
    painter.setPen(QColor(255, 255, 255, 235));
    painter.drawText(coords, Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("%1, %2").arg(pixel_.x()).arg(pixel_.y()));
    painter.drawText(color, Qt::AlignRight | Qt::AlignVCenter, colorText());
}
