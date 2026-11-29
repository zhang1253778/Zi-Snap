#pragma once

#include <QByteArrayView>
#include <QImage>
#include <QList>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

class QObject;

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
#endif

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
