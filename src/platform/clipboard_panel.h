#pragma once

#include <QPoint>

#include <functional>
#include <optional>

class QRect;
class QWidget;

bool showClipboardPanel(QWidget& content, const QRect& bounds, std::function<void()> outsideClick);
bool showClipboardMenuPanel(QWidget& content, QWidget& owner, const QRect& bounds,
                            std::function<void(std::optional<QPoint>)> pointerMoved);
bool showClipboardFeedbackPanel(QWidget& content, const QRect& bounds);
bool setClipboardPanelOpacity(QWidget& content, double opacity);
bool moveClipboardPanel(QWidget& content, QPoint topLeft);
void hideClipboardPanel(QWidget& content);
