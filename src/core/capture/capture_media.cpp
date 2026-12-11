#include "recording_backends.h"

#include "cgif.h"
#include "imaging/image_io.h"

#include <QBuffer>
#include <QDataStream>
#include <QFile>
#include <QPainter>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <array>
#include <cmath>
#include <cstring>

namespace {

const std::array recordingFormats{
    RecordingFormatInfo{RecordingFormat::Mp4, QStringLiteral("MP4 视频"), QStringLiteral("mp4")},
    RecordingFormatInfo{RecordingFormat::Avi, QStringLiteral("AVI 视频"), QStringLiteral("avi")},
    RecordingFormatInfo{RecordingFormat::Gif, QStringLiteral("GIF 动图"), QStringLiteral("gif")},
};

const RecordingFormatInfo& formatInfo(RecordingFormat format)
{
    return recordingFormats[int(format)];
}

}

const QList<RecordingFormatInfo>& supportedRecordingFormats()
{
    static const QList<RecordingFormatInfo> formats{
#ifdef Q_OS_MACOS
        formatInfo(RecordingFormat::Mp4),
#else
        formatInfo(RecordingFormat::Avi),
#endif
        formatInfo(RecordingFormat::Gif),
    };
    return formats;
}

std::optional<RecordingFormat> recordingFormatForSuffix(QStringView suffix)
{
    for (const auto& format : recordingFormats) {
        if (suffix.compare(format.suffix, Qt::CaseInsensitive) == 0) return format.id;
    }
    return std::nullopt;
}

QImage readMjpegAviThumbnail(const QString& path, QSize pixelLimit)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto header = file.read(12);
    if (header.size() != 12 || !header.startsWith("RIFF") || header.sliced(8) != "AVI ") return {};
    const qint64 end = qint64(qFromLittleEndian<quint32>(header.constData() + 4)) + 8;
    if (end > file.size()) return {};

    // Zi-Snap writes the first JPEG as the first chunk of the movi list.
    for (qint64 offset = 12; offset + 8 <= end && file.seek(offset);) {
        const auto chunk = file.read(8);
        if (chunk.size() != 8) return {};
        const qint64 size = qFromLittleEndian<quint32>(chunk.constData() + 4);
        const qint64 next = offset + 8 + size + size % 2;
        if (next > end) return {};
        if (size >= 12 && chunk.startsWith("LIST") && file.read(4) == "movi") {
            const auto frame = file.read(8);
            if (frame.size() != 8 || !frame.startsWith("00dc")) return {};
            const qint64 jpegSize = qFromLittleEndian<quint32>(frame.constData() + 4);
            if (jpegSize < 2 || jpegSize > size - 12 || jpegSize > 70'000'000) return {};
            auto bytes = file.read(jpegSize);
            if (bytes.size() != jpegSize) return {};
            QBuffer jpeg(&bytes);
            jpeg.open(QIODevice::ReadOnly);
            return ImageIO::read(jpeg, QByteArrayLiteral("JPEG"), pixelLimit);
        }
        offset = next;
    }
    return {};
}

namespace {

class GifRecording final : public VideoRecording
{
public:
    GifRecording(QSize size, int fps);
    ~GifRecording() override;
    bool add(const QImage& frame, qint64 timestampMs) override;
    bool save(const QString& path) override;
    int frames() const override { return frames_; }
    QString formatName() const override { return QStringLiteral("GIF"); }
    QString suffix() const override { return QStringLiteral("gif"); }

private:
    bool appendFrame(const QImage& frame, int delayCentiseconds);
    QTemporaryDir staging_;
    QFile stagingFile_;
    QSize size_;
    int fps_;
    int frames_ = 0;
    qint64 pendingTimestampMs_ = -1;
    QImage pendingFrame_;
    st_cgif_rgb* writer_ = nullptr;
    std::optional<QByteArray> encodedTail_;
};

class AviRecording final : public VideoRecording
{
public:
    AviRecording(QSize size, int fps);
    bool add(const QImage& frame, qint64 timestampMs) override;
    bool save(const QString& path) override;
    int frames() const override { return int(index_.size()); }
    QString formatName() const override { return QStringLiteral("AVI"); }
    QString suffix() const override { return QStringLiteral("avi"); }

private:
    bool appendFrames(const QImage& frame, int count);
    QTemporaryDir staging_;
    QFile file_;
    QSize size_;
    int fps_;
    QList<QPair<quint32, quint32>> index_;
    quint32 movieBytes_ = 0;
    quint32 largest_ = 0;
};

constexpr quint32 aviHeaderBytes = 224;
constexpr quint32 aviIndexEntryBytes = 16;

struct FrameMatch
{
    int shift;
    int footerRows = 0;
};

FrameMatch matchFrames(const QImage& previous, const QImage& next)
{
    const int height = next.height();
    const int width = qMin(52, next.width());
    const auto gray = [width, height](const QImage& image) {
        return image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_Grayscale8);
    };
    const auto a = gray(previous);
    const auto b = gray(next);

    const auto stationary = [&](int y) {
        const auto* first = a.constScanLine(y);
        const auto* second = b.constScanLine(y);
        int difference = 0;
        for (int x = 0; x < width; ++x) difference += std::abs(int(first[x]) - int(second[x]));
        return difference <= width;
    };
    int top = 0;
    while (top < height && stationary(top)) ++top;
    if (top == height) return {0};
    int bottom = height;
    while (bottom > top && stationary(bottom - 1)) --bottom;
    // Thin coincidental matches at a viewport edge are unlikely to be fixed UI.
    if (top < 6) top = 0;
    if (height - bottom < 6) bottom = height;

    const int body = bottom - top;
    const int minOverlap = qMax(24, body / 4);
    const int xStep = qMax(1, width / 24);
    const auto score = [&](int shift, int maxRows) -> qreal {
        const int overlap = body - shift;
        const int rows = qMin(overlap, maxRows);
        int difference = 0;
        int sampled = 0;
        int minValue = 255;
        int maxValue = 0;
        for (int row = 0; row < rows; ++row) {
            const int y = top + ((2 * row + 1) * overlap) / (2 * rows);
            const auto* first = a.constScanLine(y + shift);
            const auto* second = b.constScanLine(y);
            for (int x = 0; x < width; x += xStep) {
                difference += std::abs(int(first[x]) - int(second[x]));
                minValue = qMin(minValue, int(first[x]));
                maxValue = qMax(maxValue, int(first[x]));
                ++sampled;
            }
        }
        return maxValue - minValue >= 12 ? qreal(difference) / sampled : 255.0;
    };
    int best = -1;
    qreal lowest = 255;
    qreal secondLowest = 255;
    for (int shift = 1; shift <= body - minOverlap; ++shift) {
        const auto error = score(shift, 48);
        if (error < lowest) {
            secondLowest = lowest;
            lowest = error;
            best = shift;
        } else {
            secondLowest = qMin(secondLowest, error);
        }
    }
    if (lowest >= 10 || secondLowest - lowest < 0.75 || score(best, 192) >= 10) return {-1};
    return {best, height - bottom};
}

} // namespace

bool VideoRecording::copyStagedFile(const QString& sourcePath, const QString& destinationPath, QByteArrayView tail)
{
    QFile source(sourcePath);
    QSaveFile output(destinationPath);
    if (!source.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return false;
    QByteArray buffer(64 * 1024, Qt::Uninitialized);
    while (!source.atEnd()) {
        const auto size = source.read(buffer.data(), buffer.size());
        if (size <= 0 || output.write(buffer.constData(), size) != size) return false;
    }
    return (tail.isEmpty() || output.write(tail.data(), tail.size()) == tail.size()) && output.commit();
}

GifRecording::GifRecording(QSize size, int fps)
    : stagingFile_(staging_.filePath(QStringLiteral("recording.gif"))), size_(size), fps_(fps)
{
    if (size_.isEmpty() || size_.width() > 65535 || size_.height() > 65535
        || qint64(size_.width()) * size_.height() > 70'000'000 || fps_ <= 0 || !staging_.isValid()
        || !stagingFile_.open(QIODevice::WriteOnly | QIODevice::Unbuffered)) return;

    CGIFrgb_Config config{};
    config.pWriteFn = [](void* context, const uint8_t* bytes, size_t size) {
        auto& recording = *static_cast<GifRecording*>(context);
        const auto data = reinterpret_cast<const char*>(bytes);
        const auto length = qsizetype(size);
        if (recording.encodedTail_) {
            recording.encodedTail_->append(data, length);
            return 0;
        }
        return recording.stagingFile_.write(data, length) == length ? 0 : -1;
    };
    config.pContext = this;
    config.width = quint16(size_.width());
    config.height = quint16(size_.height());
    config.attrFlags = CGIF_ATTR_IS_ANIMATED;
    config.numLoops = CGIF_INFINITE_LOOP;
    config.genFlags = CGIF_FRAME_GEN_USE_DIFF_WINDOW | CGIF_FRAME_GEN_USE_TRANSPARENCY;
    writer_ = cgif_rgb_newgif(&config);
}

GifRecording::~GifRecording()
{
    if (writer_) cgif_rgb_close(writer_);
}

bool GifRecording::appendFrame(const QImage& frame, int delayCentiseconds)
{
    const auto rgb = frame.convertToFormat(QImage::Format_RGB888);
    QByteArray pixels(size_.width() * size_.height() * 3, Qt::Uninitialized);
    for (int y = 0; y < size_.height(); ++y)
        std::memcpy(pixels.data() + y * size_.width() * 3, rgb.constScanLine(y), size_t(size_.width()) * 3);
    CGIFrgb_FrameConfig config{};
    config.pImageData = reinterpret_cast<uint8_t*>(pixels.data());
    config.fmtChan = CGIF_CHAN_FMT_RGB;
    config.delay = quint16(qBound(2, delayCentiseconds, 65535));
    config.attrFlags = CGIF_RGB_FRAME_ATTR_NO_DITHERING;
    return writer_ && cgif_rgb_addframe(writer_, &config) == CGIF_OK;
}

bool GifRecording::add(const QImage& frame, qint64 timestampMs)
{
    if (!writer_ || frame.size() != size_) return false;
    if (!pendingFrame_.isNull()) {
        const int delay = qRound((timestampMs - pendingTimestampMs_) / 10.0);
        if (!appendFrame(pendingFrame_, delay)) return false;
    }
    pendingFrame_ = frame;
    pendingTimestampMs_ = timestampMs;
    ++frames_;
    return true;
}

bool GifRecording::save(const QString& path)
{
    if (!encodedTail_) {
        if (!writer_ || !frames_) return false;
        // Closing cgif consumes the encoder. Keep its final bytes available for every export attempt.
        encodedTail_.emplace();
        const bool added = appendFrame(pendingFrame_, qRound(100.0 / fps_));
        const bool closed = cgif_rgb_close(writer_) == CGIF_OK;
        writer_ = nullptr;
        stagingFile_.close();
        if (!added || !closed) {
            encodedTail_.reset();
            return false;
        }
    }
    return copyStagedFile(stagingFile_.fileName(), path, *encodedTail_);
}

LongImage::Append LongImage::append(const QImage& frame)
{
    if (frame.isNull() || (!previous_.isNull() && frame.size() != previous_.size())) return Append::NoOverlap;
    const auto [shift, footerRows] = previous_.isNull() ? FrameMatch{frame.height()} : matchFrames(previous_, frame);
    if (shift == 0) return Append::Unchanged;
    if (shift < 0) return Append::NoOverlap;
    if (qint64(height_ + shift) * frame.width() > 70'000'000 || height_ + shift > 30'000) return Append::Limit;
    if (!previous_.isNull()) undo_ = Snapshot{strips_, previous_, height_};
    // Replace the previous fixed footer with the new content and a single copy of the footer.
    for (int remaining = footerRows; remaining > 0;) {
        const int rows = strips_.last().height();
        if (remaining < rows) {
            strips_.last() = strips_.last().copy(0, 0, frame.width(), rows - remaining);
            break;
        }
        remaining -= rows;
        strips_.removeLast();
    }
    const int appendedRows = shift + footerRows;
    strips_.append(shift == frame.height() ? frame
                                         : frame.copy(0, frame.height() - appendedRows, frame.width(), appendedRows));
    height_ += shift;
    previous_ = frame;
    return Append::Added;
}

void LongImage::undo()
{
    strips_ = std::move(undo_->strips);
    previous_ = std::move(undo_->previous);
    height_ = undo_->height;
    undo_.reset();
}

QImage LongImage::image(QSize bounds) const
{
    if (strips_.isEmpty()) return {};
    const QSize size(previous_.width(), height_);
    QSize target = bounds.isEmpty() ? size : size.scaled(bounds, Qt::KeepAspectRatio).boundedTo(size);
    target = target.expandedTo(QSize(1, 1));
    QImage result(target, QImage::Format_RGB32);
    if (result.isNull()) return {};
    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.scale(qreal(target.width()) / size.width(), qreal(target.height()) / size.height());
    int y = 0;
    for (const auto& strip : strips_) {
        painter.drawImage(QRect(0, y, strip.width(), strip.height()), strip, strip.rect());
        y += strip.height();
    }
    painter.end();
    if (bounds.isEmpty()) result.setDevicePixelRatio(strips_.first().devicePixelRatio());
    return result;
}

AviRecording::AviRecording(QSize size, int fps)
    : size_(size), fps_(fps)
{
    if (size_.isEmpty() || qint64(size_.width()) * size_.height() > 70'000'000
        || size_.width() > 32767 || size_.height() > 32767 || fps_ <= 0 || !staging_.isValid()) return;
    file_.setFileName(staging_.filePath(QStringLiteral("frames")));
    (void)file_.open(QIODevice::ReadWrite | QIODevice::Unbuffered);
}

bool AviRecording::appendFrames(const QImage& frame, int count)
{
    if (!file_.isOpen() || frame.size() != size_ || count < 1 || !file_.seek(movieBytes_)) return false;
    QByteArray chunk("00dc\0\0\0\0", 8);
    QBuffer buffer(&chunk);
    buffer.open(QIODevice::WriteOnly);
    buffer.seek(chunk.size());
    if (!frame.save(&buffer, "JPEG", 80)) return false;
    const auto jpegSize = quint32(chunk.size() - 8);
    qToLittleEndian(jpegSize, chunk.data() + 4);
    if (jpegSize % 2) chunk.append('\0');
    const auto indexBytes = (qint64(frames()) + count) * aviIndexEntryBytes;
    if (aviHeaderBytes + movieBytes_ + qint64(count) * chunk.size() + 8 + indexBytes > 1'900'000'000)
        return false;
    for (int i = 0; i < count; ++i) {
        if (file_.write(chunk) != chunk.size()) return false;
        index_.append({movieBytes_ + 4, jpegSize});
        movieBytes_ += quint32(chunk.size());
        largest_ = qMax(largest_, jpegSize);
    }
    return true;
}

bool AviRecording::add(const QImage& frame, qint64 timestampMs)
{
    const int expected = int(timestampMs * fps_ / 1000) + 1;
    const int count = qBound(0, expected - frames(), 5 * fps_);
    return count == 0 || appendFrames(frame, count);
}

bool AviRecording::save(const QString& path)
{
    if (index_.isEmpty() || !file_.seek(0)) return false;
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) return false;

    QDataStream stream(&output);
    stream.setByteOrder(QDataStream::LittleEndian);
    const auto tag = [&stream](const char* bytes) { stream.writeRawData(bytes, 4); };
    const auto list = [&](const char* type, quint32 size) {
        tag("LIST");
        stream << size;
        tag(type);
    };
    const auto indexBytes = quint32(frames()) * aviIndexEntryBytes;
    const auto width = size_.width();
    const auto height = size_.height();
    tag("RIFF");
    // The RIFF size excludes its own 8-byte header and includes the 8-byte idx1 header.
    stream << (aviHeaderBytes + movieBytes_ + indexBytes);
    tag("AVI ");
    list("hdrl", 192);
    tag("avih");
    stream << 56 << (1'000'000 / fps_) << 0 << 0 << 0x10 << frames() << 0 << 1 << largest_
           << width << height << 0 << 0 << 0 << 0;
    list("strl", 116);
    tag("strh");
    stream << 56;
    tag("vids");
    tag("MJPG");
    stream << 0 << quint16(0) << quint16(0) << 0 << 1 << fps_ << 0 << frames() << largest_
           << quint32(0xffffffff) << 0 << quint16(0) << quint16(0) << quint16(width) << quint16(height);
    tag("strf");
    stream << 40 << 40 << width << height << quint16(1) << quint16(24);
    tag("MJPG");
    stream << (width * height * 3) << 0 << 0 << 0 << 0;
    list("movi", 4 + movieBytes_);
    if (stream.status() != QDataStream::Ok) return false;

    QByteArray buffer(64 * 1024, Qt::Uninitialized);
    for (qint64 remaining = movieBytes_; remaining > 0;) {
        const auto size = qMin(remaining, qint64(buffer.size()));
        if (file_.read(buffer.data(), size) != size || output.write(buffer.constData(), size) != size) return false;
        remaining -= size;
    }
    tag("idx1");
    stream << indexBytes;
    for (const auto& [offset, size] : index_) {
        tag("00dc");
        stream << 0x10 << offset << size;
    }
    return stream.status() == QDataStream::Ok && output.commit();
}

std::unique_ptr<VideoRecording> RecordingBackends::gif(QSize size, int fps)
{
    return std::make_unique<GifRecording>(size, fps);
}

std::unique_ptr<VideoRecording> RecordingBackends::avi(QSize size, int fps)
{
    return std::make_unique<AviRecording>(size, fps);
}
