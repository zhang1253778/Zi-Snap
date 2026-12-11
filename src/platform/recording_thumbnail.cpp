#include "recording_thumbnail.h"

#include "capture/capture_media.h"
#include "imaging/image_io.h"

#include <QFileInfo>

namespace RecordingThumbnail {

#ifdef Q_OS_MACOS
QImage readMp4(const QString& path, QSize pixelLimit);
#endif

QImage read(const QString& path, QSize pixelLimit)
{
    const auto format = recordingFormatForSuffix(QFileInfo(path).suffix());
    if (!format) return {};
    switch (*format) {
    case RecordingFormat::Gif: return ImageIO::read(path, pixelLimit);
    case RecordingFormat::Avi: return readMjpegAviThumbnail(path, pixelLimit);
    case RecordingFormat::Mp4:
#ifdef Q_OS_MACOS
        return readMp4(path, pixelLimit);
#else
        return {};
#endif
    }
    Q_UNREACHABLE();
}

}
