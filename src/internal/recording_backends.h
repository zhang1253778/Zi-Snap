#pragma once

#include "capture/capture_media.h"

#include <memory>

namespace RecordingBackends {

std::unique_ptr<VideoRecording> gif(QSize size, int fps);
std::unique_ptr<VideoRecording> avi(QSize size, int fps);
#ifdef Q_OS_MACOS
std::unique_ptr<VideoRecording> mp4(QSize size, int fps, bool systemAudio, bool microphone);
#endif

} // namespace RecordingBackends
