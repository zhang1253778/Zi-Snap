#pragma once

#include <QByteArrayView>
#include <QFile>
#include <QImage>
#include <QList>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>
#include <memory>
#include <optional>

class QObject;
struct st_cgif_rgb;

enum class RecordingFormat { Mp4, Avi, Gif };

struct RecordingFormatInfo
{
    RecordingFormat id;
    QString label;
};

const QList<RecordingFormatInfo>& supportedRecordingFormats();

class VideoRecording
{
public:
    virtual ~VideoRecording() = default;
    virtual bool add(const QImage& frame, qint64 timestampMs) = 0;
    virtual bool save(const QString& path) = 0;
    virtual int frames() const = 0;
    virtual QString formatName() const = 0;
    virtual QString suffix() const = 0;
    virtual QStringList missingAudioTracks() const { return {}; }
    virtual void startAudio(QObject&, std::function<void(bool)> completed) { completed(false); }
    virtual void beginAudioSegment(qint64) {}
    virtual void stopAudio() {}

protected:
    static bool copyStagedFile(const QString& sourcePath, const QString& destinationPath, QByteArrayView tail = {});
};

std::unique_ptr<VideoRecording> createVideoRecording(RecordingFormat format, QSize size, int fps,
                                                     bool systemAudio = false, bool microphone = false);

#ifdef Q_OS_MACOS
bool microphoneCaptureAvailable();
void requestMicrophoneCaptureAccess(QObject& context, std::function<void(bool)> completed);

class Mp4Recording final : public VideoRecording
{
public:
    struct State;
    Mp4Recording(QSize size, int fps, bool systemAudio = false, bool microphone = false);
    ~Mp4Recording();
    bool add(const QImage& frame, qint64 timestampMs) override;
    bool save(const QString& path) override;
    int frames() const override { return frames_; }
    QString formatName() const override { return QStringLiteral("MP4"); }
    QString suffix() const override { return QStringLiteral("mp4"); }
    QStringList missingAudioTracks() const override;
    void startAudio(QObject& context, std::function<void(bool)> completed) override;
    void beginAudioSegment(qint64 timestampMs) override;
    void stopAudio() override;

private:
    QTemporaryDir staging_;
    QString stagingPath_;
    QSize size_;
    QSize videoSize_;
    int fps_;
    int frames_ = 0;
    qint64 lastTimestampMs_ = -1;
    bool ready_ = false;
    bool finished_ = false;
    std::shared_ptr<State> state_;
};
#endif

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

class LongImage
{
public:
    enum class Append { Added, Unchanged, NoOverlap, Limit };
    Append append(const QImage& frame);
    bool canUndo() const { return undo_.has_value(); }
    void undo();
    QImage image(QSize bounds = {}) const;

private:
    struct Snapshot
    {
        QList<QImage> strips;
        QImage previous;
        int height;
    };

    QList<QImage> strips_;
    QImage previous_;
    int height_ = 0;
    std::optional<Snapshot> undo_;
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
