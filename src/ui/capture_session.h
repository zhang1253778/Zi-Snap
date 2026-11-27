#pragma once

#include <QRectF>

class QWidget;

QWidget* showCaptureSession(QRectF region, bool recording, int framesPerSecond);
