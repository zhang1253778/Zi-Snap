#include "platform/screen_capture.h"

CaptureTarget focusedCaptureTarget() { return {}; }
bool excludeCaptureControls(QWidget&) { return false; }
bool setWindowMouseThrough(QWidget&, bool) { return false; }
void setWindowShadowEnabled(QWidget&, bool) {}
bool isForegroundAppFullscreen() { return false; }
bool scrollCaptureTarget() { return false; }

void captureScreen(QScreen&, QObject&, bool, std::function<void(ScreenCapture)> finished, bool, const QList<QWidget*>&)
{
    finished({.error = QStringLiteral("区域截图目前支持 macOS 和 Windows。")});
}
