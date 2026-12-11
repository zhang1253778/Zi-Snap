#pragma once

#include "actions/capture_toolbar.h"

#include <QPoint>
#include <QRect>

#include <functional>

class QAction;
class QFrame;
class QHBoxLayout;
class QIcon;
class QToolButton;
class QWidget;
class ThemeManager;

namespace CaptureToolbarWidgets {

QHBoxLayout* initialize(QFrame& frame);
QIcon icon(const ThemeManager& themes, CaptureToolbar::Item item);
void bindActionIcon(ThemeManager& themes, CaptureToolbar::Item item, QAction& action);
QToolButton* button(ThemeManager& themes, CaptureToolbar::Item item, QWidget& parent, QAction* action = nullptr);
QToolButton* dragHandle(ThemeManager& themes, QWidget& parent, std::function<void(QPoint)> moveBar = {});
QFrame* divider(QWidget& parent);
QWidget* selectionFrameOverlay(const QRect& region);
void fit(QHBoxLayout& layout, int width);

}
