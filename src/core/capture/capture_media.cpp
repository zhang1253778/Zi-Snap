#include "recording_backends.h"

#include "cgif.h"
#include "imaging/image_io.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDataStream>
#include <QFile>
#include <QFuture>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtConcurrentRun>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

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

class FrameEncodeWorker
{
public:
    using Processor = std::function<bool(const QImage&, qint64)>;

    explicit FrameEncodeWorker(Processor processor, size_t maxQueue = 8)
        : processor_(std::move(processor)), maxQueue_(maxQueue), thread_([this] { run(); })
    {
    }

    ~FrameEncodeWorker() { stop(); }

    enum class Enqueue { Queued, ReplacedOldest, Rejected };

    Enqueue enqueue(QImage frame, qint64 timestampMs)
    {
        std::lock_guard lock(mutex_);
        if (stopping_ || failed_) return Enqueue::Rejected;
        const bool replaced = queue_.size() >= maxQueue_;
        if (replaced) queue_.pop_front();
        queue_.push_back({std::move(frame), timestampMs});
        cv_.notify_one();
        return replaced ? Enqueue::ReplacedOldest : Enqueue::Queued;
    }

    bool drain()
    {
        std::unique_lock lock(mutex_);
        drainedCv_.wait(lock, [this] { return (queue_.empty() && !processing_) || stopping_; });
        return !failed_;
    }

    void stop()
    {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            stopping_ = true;
        }
        cv_.notify_all();
        drainedCv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    bool failed() const
    {
        std::lock_guard lock(mutex_);
        return failed_;
    }

private:
    struct Item
    {
        QImage frame;
        qint64 timestampMs = 0;
    };

    void run()
    {
        for (;;) {
            Item item;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                item = std::move(queue_.front());
                queue_.pop_front();
                processing_ = true;
            }
            const bool ok = processor_(item.frame, item.timestampMs);
            {
                std::lock_guard lock(mutex_);
                if (!ok) {
                    failed_ = true;
                    queue_.clear();
                }
                processing_ = false;
                if (queue_.empty()) drainedCv_.notify_all();
            }
        }
    }

    Processor processor_;
    const size_t maxQueue_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable drainedCv_;
    std::deque<Item> queue_;
    bool processing_ = false;
    bool stopping_ = false;
    bool failed_ = false;
    std::thread thread_;
};

class QueuedVideoRecording : public VideoRecording
{
public:
    QueuedVideoRecording(QSize size, int fps) : size_(size), fps_(fps) {}
    ~QueuedVideoRecording() override { stopAsync(); }

    int frames() const override { return acceptedFrames_.load(std::memory_order_relaxed); }

    void saveAsync(const QString& path, QObject& context, std::function<void(bool)> completed) override
    {
        if (saveFuture_.isRunning()) saveFuture_.waitForFinished();
        const QPointer<QObject> recipient(&context);
        saveFuture_ = QtConcurrent::run([this, path, recipient, completed = std::move(completed)]() mutable {
            const bool ok = save(path);
            auto* app = QCoreApplication::instance();
            if (!app) return;
            QMetaObject::invokeMethod(app, [recipient, ok, completed = std::move(completed)] {
                if (recipient && completed) completed(ok);
            }, Qt::QueuedConnection);
        });
    }

protected:
    void stopAsync()
    {
        if (saveFuture_.isRunning()) saveFuture_.waitForFinished();
        worker_.reset();
    }

    QTemporaryDir staging_;
    QSize size_;
    int fps_;
    std::atomic<int> acceptedFrames_{0};
    std::optional<FrameEncodeWorker> worker_;
    QFuture<void> saveFuture_;
};

class GifRecording final : public QueuedVideoRecording
{
public:
    GifRecording(QSize size, int fps);
    ~GifRecording() override;
    bool add(const QImage& frame, qint64 timestampMs) override;
    bool save(const QString& path) override;
    QString formatName() const override { return QStringLiteral("GIF"); }
    QString suffix() const override { return QStringLiteral("gif"); }

private:
    bool encodeFrame(const QImage& frame, qint64 timestampMs);
    bool appendFrame(const QImage& frame, int delayCentiseconds);
    QFile stagingFile_;
    int encodedFrames_ = 0;
    qint64 pendingTimestampMs_ = -1;
    QImage pendingFrame_;
    st_cgif_rgb* writer_ = nullptr;
    std::optional<QByteArray> encodedTail_;
    bool finalized_ = false;
};

class AviRecording final : public QueuedVideoRecording
{
public:
    AviRecording(QSize size, int fps);
    ~AviRecording() override;
    bool add(const QImage& frame, qint64 timestampMs) override;
    bool save(const QString& path) override;
    QString formatName() const override { return QStringLiteral("AVI"); }
    QString suffix() const override { return QStringLiteral("avi"); }

private:
    bool encodeFrame(const QImage& frame, qint64 timestampMs);
    bool appendFrames(const QImage& frame, int count);
    QFile file_;
    QList<QPair<quint32, quint32>> index_;
    quint32 movieBytes_ = 0;
    quint32 largest_ = 0;
};

constexpr quint32 aviHeaderBytes = 224;
constexpr quint32 aviIndexEntryBytes = 16;

} // namespace

void VideoRecording::saveAsync(const QString& path, QObject& context, std::function<void(bool)> completed)
{
    const bool ok = save(path);
    const QPointer<QObject> recipient(&context);
    QMetaObject::invokeMethod(&context, [recipient, ok, completed = std::move(completed)] {
        if (recipient && completed) completed(ok);
    }, Qt::QueuedConnection);
}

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
    : QueuedVideoRecording(size, fps), stagingFile_(staging_.filePath(QStringLiteral("recording.gif")))
{
    if (size_.isEmpty() || size_.width() > 65535 || size_.height() > 65535
        || qint64(size_.width()) * size_.height() > 70'000'000 || fps_ <= 0 || !staging_.isValid()
        || !stagingFile_.open(QIODevice::WriteOnly | QIODevice::Unbuffered)) return;

    CGIFrgb_Config config{};
    config.pWriteFn = [](void* context, const uint8_t* bytes, size_t size) {
        constexpr qsizetype maxMemoryTail = 64 * 1024 * 1024;
        auto& recording = *static_cast<GifRecording*>(context);
        const auto data = reinterpret_cast<const char*>(bytes);
        const auto length = qsizetype(size);
        if (!recording.encodedTail_) {
            const qint64 written = recording.stagingFile_.write(data, length);
            if (written == length) return 0;
            const qsizetype offset = qsizetype(qMax<qint64>(0, written));
            const qsizetype remaining = length - offset;
            if (remaining > maxMemoryTail) return -1;
            recording.encodedTail_.emplace();
            recording.encodedTail_->append(data + offset, remaining);
            return 0;
        }
        if (recording.encodedTail_->size() + length > maxMemoryTail) return -1;
        recording.encodedTail_->append(data, length);
        return 0;
    };
    config.pContext = this;
    config.width = quint16(size_.width());
    config.height = quint16(size_.height());
    config.attrFlags = CGIF_ATTR_IS_ANIMATED;
    config.numLoops = CGIF_INFINITE_LOOP;
    config.genFlags = CGIF_FRAME_GEN_USE_DIFF_WINDOW | CGIF_FRAME_GEN_USE_TRANSPARENCY;
    writer_ = cgif_rgb_newgif(&config);
    if (writer_) {
        worker_.emplace([this](const QImage& frame, qint64 timestampMs) { return encodeFrame(frame, timestampMs); });
    }
}

GifRecording::~GifRecording()
{
    stopAsync();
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

bool GifRecording::encodeFrame(const QImage& frame, qint64 timestampMs)
{
    if (!writer_) return false;
    if (!pendingFrame_.isNull()) {
        const int delay = qRound((timestampMs - pendingTimestampMs_) / 10.0);
        if (!appendFrame(pendingFrame_, delay)) return false;
    }
    pendingFrame_ = frame;
    pendingTimestampMs_ = timestampMs;
    ++encodedFrames_;
    return true;
}

bool GifRecording::add(const QImage& frame, qint64 timestampMs)
{
    if (!writer_ || !worker_ || frame.size() != size_) return false;
    const auto status = worker_->enqueue(frame, timestampMs);
    if (status == FrameEncodeWorker::Enqueue::Rejected) return false;
    if (status == FrameEncodeWorker::Enqueue::Queued) acceptedFrames_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool GifRecording::save(const QString& path)
{
    if (!finalized_) {
        if (worker_ && !worker_->drain()) return false;
        worker_.reset();
        if (!writer_ || !encodedFrames_) return false;
        // Closing cgif consumes the encoder. Keep its final bytes available for every export attempt.
        if (!encodedTail_) encodedTail_.emplace();
        const bool added = appendFrame(pendingFrame_, qRound(100.0 / fps_));
        const bool closed = cgif_rgb_close(writer_) == CGIF_OK;
        writer_ = nullptr;
        stagingFile_.close();
        if (!added || !closed) {
            encodedTail_.reset();
            return false;
        }
        finalized_ = true;
    }
    return copyStagedFile(stagingFile_.fileName(), path, *encodedTail_);
}

AviRecording::AviRecording(QSize size, int fps)
    : QueuedVideoRecording(size, fps)
{
    if (size_.isEmpty() || qint64(size_.width()) * size_.height() > 70'000'000
        || size_.width() > 32767 || size_.height() > 32767 || fps_ <= 0 || !staging_.isValid()) return;
    file_.setFileName(staging_.filePath(QStringLiteral("frames")));
    if (file_.open(QIODevice::ReadWrite | QIODevice::Unbuffered)) {
        worker_.emplace([this](const QImage& frame, qint64 timestampMs) { return encodeFrame(frame, timestampMs); });
    }
}

AviRecording::~AviRecording()
{
    stopAsync();
}

bool AviRecording::appendFrames(const QImage& frame, int count)
{
    if (!file_.isOpen() || frame.size() != size_ || count < 1 || !file_.seek(movieBytes_)) return false;
    const QByteArray jpeg = ImageIO::encodeJpeg(frame, 80);
    if (jpeg.isEmpty()) return false;
    QByteArray chunk("00dc\0\0\0\0", 8);
    chunk.append(jpeg);
    const auto jpegSize = quint32(jpeg.size());
    qToLittleEndian(jpegSize, chunk.data() + 4);
    if (jpegSize % 2) chunk.append('\0');
    const auto indexBytes = (qint64(index_.size()) + count) * aviIndexEntryBytes;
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

bool AviRecording::encodeFrame(const QImage& frame, qint64 timestampMs)
{
    const int count = int(timestampMs);
    return count <= 0 || appendFrames(frame, count);
}

bool AviRecording::add(const QImage& frame, qint64 timestampMs)
{
    if (!file_.isOpen() || !worker_ || frame.size() != size_) return false;
    const int current = acceptedFrames_.load(std::memory_order_relaxed);
    const int expected = int(timestampMs * fps_ / 1000) + 1;
    const int count = qBound(0, expected - current, 5 * fps_);
    if (count == 0) return true;
    const auto status = worker_->enqueue(frame, count);
    if (status == FrameEncodeWorker::Enqueue::Rejected) return false;
    if (status == FrameEncodeWorker::Enqueue::Queued) acceptedFrames_.fetch_add(count, std::memory_order_relaxed);
    return true;
}

bool AviRecording::save(const QString& path)
{
    if (worker_ && !worker_->drain()) return false;
    worker_.reset();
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
    const auto totalFrames = int(index_.size());
    const auto indexBytes = quint32(totalFrames) * aviIndexEntryBytes;
    const auto width = size_.width();
    const auto height = size_.height();
    tag("RIFF");
    // The RIFF size excludes its own 8-byte header and includes the 8-byte idx1 header.
    stream << (aviHeaderBytes + movieBytes_ + indexBytes);
    tag("AVI ");
    list("hdrl", 192);
    tag("avih");
    stream << 56 << (1'000'000 / fps_) << 0 << 0 << 0x10 << totalFrames << 0 << 1 << largest_
           << width << height << 0 << 0 << 0 << 0;
    list("strl", 116);
    tag("strh");
    stream << 56;
    tag("vids");
    tag("MJPG");
    stream << 0 << quint16(0) << quint16(0) << 0 << 1 << fps_ << 0 << totalFrames << largest_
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
