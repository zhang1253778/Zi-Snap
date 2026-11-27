#include "capture/capture_media.h"

#include <algorithm>

std::unique_ptr<VideoRecording> createVideoRecording(RecordingFormat format, QSize size, int fps,
                                                     bool systemAudio, bool microphone)
{
    if (std::ranges::none_of(supportedRecordingFormats(), [format](const auto& info) { return info.id == format; })) {
        return {};
    }
    if (format == RecordingFormat::Gif) return std::make_unique<GifRecording>(size, fps);
    if (format == RecordingFormat::Avi) return std::make_unique<AviRecording>(size, fps);
#ifdef Q_OS_MACOS
    if (format == RecordingFormat::Mp4) return std::make_unique<Mp4Recording>(size, fps, systemAudio, microphone);
#endif
    Q_UNREACHABLE();
}
