#pragma once

#include <QByteArrayView>
#include <QImage>
#include <QList>
#include <QRectF>
#include <QStringList>
#include <QStringView>

#include <functional>
#include <optional>

class QObject;

enum class RecordingFormat { Mp4, Avi, Gif };

struct RecordingFormatInfo
{
    RecordingFormat id;
    QString label;
    QString suffix;
};

const QList<RecordingFormatInfo>& supportedRecordingFormats();
std::optional<RecordingFormat> recordingFormatForSuffix(QStringView suffix);
QImage readMjpegAviThumbnail(const QString& path, QSize pixelLimit);

class VideoRecording
{
public:
    struct NativeStreamConfig
    {
        QRectF region;  // Display-local logical region
        QRectF display; // Global logical display geometry
        std::function<void()> interrupted;
    };

    virtual ~VideoRecording() = default;
    virtual bool add(const QImage& frame, qint64 timestampMs) = 0;
    virtual bool save(const QString& path) = 0;
    virtual void saveAsync(const QString& path, QObject& context, std::function<void(bool)> completed);
    virtual int frames() const = 0;
    virtual QString formatName() const = 0;
    virtual QString suffix() const = 0;
    virtual QStringList missingAudioTracks() const { return {}; }
    virtual void startAudio(QObject&, std::function<void(bool)> completed) { completed(false); }
    virtual void beginAudioSegment(qint64) {}
    virtual void stopAudio() {}
    virtual bool supportsNativeStream() const { return false; }
    virtual void startNativeStream(const NativeStreamConfig&, QObject&, std::function<void(bool)> completed) { completed(false); }
    virtual void beginNativeSegment(qint64) {}
    virtual void stopNativeStream() {}

protected:
    static bool copyStagedFile(const QString& sourcePath, const QString& destinationPath, QByteArrayView tail = {});
};

#ifdef Q_OS_MACOS
bool microphoneCaptureAvailable();
void requestMicrophoneCaptureAccess(QObject& context, std::function<void(bool)> completed);
#endif

class LongImage
{
public:
    enum class Append { Added, Unchanged, NoOverlap, Limit };
    Append append(const QImage& frame);
    bool isEmpty() const { return strips_.isEmpty(); }
    bool canUndo() const { return undo_.has_value(); }
    void undo();
    void clear();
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
