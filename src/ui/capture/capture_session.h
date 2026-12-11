#pragma once

#include <QRectF>

class QWidget;
class ThemeManager;

QWidget* showRecordingSession(ThemeManager& themes, QRectF region, int framesPerSecond);
