#pragma once

#include "capture/capture_session_controller.h"

CaptureSessionController makeCaptureSessionController(CaptureSessionController::Mode mode, QRectF region, QRectF display,
                                                      int framesPerSecond, CaptureSessionController::Dependencies dependencies);
