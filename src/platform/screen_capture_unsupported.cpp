#include "platform/screen_capture.h"

CaptureTarget focusedCaptureTarget() { return {}; }
bool excludeCaptureControls(QWidget&) { return false; }
bool scrollCaptureTarget() { return false; }

void captureScreen(QScreen&, QObject&, bool, std::function<void(ScreenCapture)> finished, bool)
{
    finished({.error = QStringLiteral("区域截图目前支持 macOS 和 Windows。")});
}
