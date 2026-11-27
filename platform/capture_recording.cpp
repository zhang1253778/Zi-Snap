#include "capture/capture_media.h"

std::unique_ptr<VideoRecording> createVideoRecording(RecordingFormat format, QSize size, int fps,
                                                     bool systemAudio, bool microphone)
{
    if (format == RecordingFormat::Gif) return std::make_unique<GifRecording>(size, fps);
#ifdef Q_OS_MACOS
    if (format == RecordingFormat::Mp4) return std::make_unique<Mp4Recording>(size, fps, systemAudio, microphone);
#else
    if (format == RecordingFormat::Avi) return std::make_unique<AviRecording>(size, fps);
#endif
    return {};
}
