#pragma once

#include "capture/capture_session_controller.h"

#include <memory>

std::unique_ptr<VideoRecording> createVideoRecording(RecordingFormat format, QSize size, int fps,
                                                     bool systemAudio = false, bool microphone = false);

CaptureSessionController makeCaptureSessionController(CaptureSessionController::Mode mode, QRectF region, QRectF display,
                                                      int framesPerSecond, CaptureSessionController::Dependencies dependencies);
