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
bool setWindowMouseThrough(QWidget& window, bool enabled);
void setWindowShadowEnabled(QWidget& window, bool enabled);
bool isForegroundAppFullscreen();
bool scrollCaptureTarget();

// Window bounds are local to the captured display and ordered front to back.
// The callback runs on the GUI thread while the requesting window is alive.
// On macOS, includedOwnWindows are kept in the image when excluding the app's other windows.
void captureScreen(QScreen& screen, QObject& context, bool findWindows,
                   std::function<void(ScreenCapture)> finished, bool findElements = false,
                   const QList<QWidget*>& includedOwnWindows = {});

#ifdef Q_OS_MACOS
void prewarmScreenCaptureMetadata();
void setScreenshotOverlayLevel(QWidget& overlay);
void activateScreenshotOverlay(QWidget& overlay);
bool hasWindowElementAccess();
bool requestWindowElementAccess();
void installExternalAppFocusTracker();
void rememberForegroundAppBeforeCapture();
void orderWindowsBelowRememberedApp(const QList<QWidget*>& ownWindows);
void parkRegularWindowsForFocusHandoffOnMac(const QList<QWidget*>& ownWindows);
void restoreForegroundAppAfterCapture(const QList<QWidget*>& ownWindows = {});
void orderWindowsBackOnMac(const QList<QWidget*>& ownWindows);
void restoreLastExternalAppOnMac(const QList<QWidget*>& ownWindows = {});
void clearRememberedForegroundApp();
#endif
