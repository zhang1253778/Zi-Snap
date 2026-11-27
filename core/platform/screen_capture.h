#pragma once

#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>

#include <functional>

class QObject;
class QScreen;
class QWidget;

// The window index matches the front-to-back list. The lookup runs off the GUI thread.
using ElementLookup = std::function<QRectF(qsizetype, QPointF)>;

struct ScreenCapture
{
    QImage image;
    QList<QRectF> windows;
    QString error;
    ElementLookup findElement;
};

struct CaptureTarget
{
    QScreen* screen = nullptr;
    QRectF region; // Display-local logical coordinates.
};

CaptureTarget focusedCaptureTarget();
bool excludeCaptureControls(QWidget& controls);
bool scrollCaptureTarget();

// Window bounds are local to the captured display and ordered front to back.
// The callback runs on the GUI thread while the requesting window is alive.
void captureScreen(QScreen& screen, QObject& context, bool findWindows,
                   std::function<void(ScreenCapture)> finished, bool findElements = false);

#ifdef Q_OS_MACOS
bool requestWindowElementAccess();
#endif
