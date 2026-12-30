#pragma once

#include <QApplication>
#include <QFont>
#include <QFontMetrics>
#include <QLayout>
#include <QPainter>
#include <QPoint>
#include <QRect>
#include <QScreen>
#include <QWheelEvent>
#include <QWidget>

namespace UiHelpers {

inline QRect screenWorkAreaFor(QPoint globalPos)
{
    const auto* screen = QApplication::screenAt(globalPos);
    if (!screen) screen = QApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
}

inline QRect screenWorkAreaFor(const QWidget* widget)
{
    const QScreen* screen = widget ? widget->screen() : nullptr;
    if (!screen && widget) screen = QApplication::screenAt(widget->mapToGlobal(widget->rect().center()));
    if (!screen) screen = QApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
}

inline QRect anchorRectInSpace(const QWidget& anchor, const QWidget& popup)
{
    if (popup.isWindow() || !popup.parentWidget()) {
        return QRect(anchor.mapToGlobal(QPoint(0, 0)), anchor.size());
    }
    const QWidget* parent = popup.parentWidget();
    const QPoint pos = parent->isAncestorOf(&anchor)
        ? anchor.mapTo(parent, QPoint(0, 0))
        : parent->mapFromGlobal(anchor.mapToGlobal(QPoint(0, 0)));
    return QRect(pos, anchor.size());
}

inline void configureFloatingToolWindow(QWidget& widget, bool showWithoutActivating = false)
{
    widget.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    widget.setAttribute(Qt::WA_TranslucentBackground);
    if (showWithoutActivating) widget.setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
    widget.setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
}

inline QPoint placeFloatingBarOutside(const QRect& region, const QRect& work, const QSize& barSize,
                                      const QScreen* screen, bool screenExcluded, int gap = 12,
                                      bool sideCandidates = false)
{
    const int x = qBound(work.left(), region.right() + 1 - barSize.width(),
                         qMax(work.left(), work.right() + 1 - barSize.width()));
    const int y = qBound(work.top(), region.top(),
                         qMax(work.top(), work.bottom() + 1 - barSize.height()));
    const QList<QPoint> candidates = sideCandidates
        ? QList<QPoint>{
              QPoint(x, region.bottom() + gap + 1),
              QPoint(x, region.top() - gap - barSize.height()),
              QPoint(region.right() + gap + 1, y),
              QPoint(region.left() - gap - barSize.width(), y),
          }
        : QList<QPoint>{
              QPoint(x, region.bottom() + 1 + gap),
              QPoint(x, region.top() - gap - barSize.height()),
              work.topLeft() + QPoint(gap, gap),
              QPoint(work.right() + 1 - barSize.width() - gap, work.bottom() + 1 - barSize.height() - gap),
          };
    for (const QPoint& point : candidates) {
        const QRect bounds(point, barSize);
        if (work.contains(bounds) && !region.intersects(bounds)) return point;
    }
    if (!screenExcluded) {
        for (auto* display : QApplication::screens()) {
            const auto area = display->availableGeometry();
            if (display != screen && area.contains(QRect(area.topLeft(), barSize))) return area.topLeft();
        }
    }
    return work.topLeft() + QPoint(gap, gap);
}

inline qreal wheelSteps(const QWheelEvent& event)
{
    const int angle = event.angleDelta().y();
    return angle ? angle / 120.0 : event.pixelDelta().y() / 40.0;
}

inline void paintStatusPill(QPainter& painter, const QFont& baseFont, const QString& text,
                            const QRect& hostRect, Qt::Alignment corner, int margin = 8)
{
    if (text.isEmpty()) return;
    QFont font = baseFont;
    font.setPixelSize(12);
    const QFontMetrics metrics(font);
    const int w = metrics.horizontalAdvance(text) + 14;
    const int h = metrics.height() + 6;
    const int x = (corner & Qt::AlignRight) ? (hostRect.right() + 1 - w - margin) : (hostRect.left() + margin);
    const int y = (corner & Qt::AlignBottom) ? (hostRect.bottom() + 1 - h - margin) : (hostRect.top() + margin);
    const QRectF pill(x, y, w, h);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(font);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 117));
    painter.drawRoundedRect(pill, h * 0.5, h * 0.5);
    painter.setPen(Qt::white);
    painter.drawText(pill, Qt::AlignCenter, text);
    painter.restore();
}

inline void clearLayout(QWidget* container, bool clearObjectNames = false, bool deleteLayout = false)
{
    if (!container || !container->layout()) return;
    auto* layout = container->layout();
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            if (clearObjectNames) w->setObjectName({});
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    if (deleteLayout) delete layout;
}

} // namespace UiHelpers
