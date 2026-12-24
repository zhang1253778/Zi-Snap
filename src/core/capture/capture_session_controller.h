#pragma once

#include "capture_media.h"
#include "platform/screen_capture.h"

#include <QObject>
#include <QTimer>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>

class CaptureSessionController final : public QObject
{
    Q_OBJECT

public:
    enum class Mode { Recording, LongCapture };
    enum class State { Idle, Authorizing, StartingAudio, Capturing, Paused, Blocked, ReadyToExport, Exporting, ExportFailed, Finished };
    enum class ScrollResult { Scrolled, PointerOutsideTarget, Unavailable };

    struct RecordingOptions
    {
        RecordingFormat format = RecordingFormat::Gif;
        bool systemAudio = false;
        bool microphone = false;
    };

    struct Dependencies
    {
        std::function<void(QObject&, std::function<void(ScreenCapture)>)> capture;
        std::function<bool()> controlsOverlap;
        std::function<ScrollResult()> scroll;
        std::function<std::unique_ptr<VideoRecording>(RecordingFormat, QSize, int, bool, bool)> createRecording;
        std::function<void(QObject&, std::function<void(bool)>)> requestMicrophoneAccess;
        std::function<qint64()> nowMs = [] {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        };
    };

    CaptureSessionController(Mode mode, QRectF region, QRectF display, int framesPerSecond, Dependencies dependencies);

    State state() const { return state_; }
    const QString& status() const { return status_; }
    bool hasContent() const;
    bool autoScroll() const { return autoScroll_; }
    bool canUndo() const { return longImage_.canUndo(); }
    QImage preview(QSize bounds) const { return longImage_.image(bounds); }
    qint64 recordingElapsedMs() const
    {
        return recordingTimeMs_ + (segmentStartedAt_ ? dependencies_.nowMs() - *segmentStartedAt_ : 0);
    }
    QString recordingFormatName() const { return writer_->formatName(); }
    QString recordingSuffix() const { return writer_->suffix(); }
    QStringList missingAudioTracks() const { return writer_->missingAudioTracks(); }

    void start(RecordingOptions options);
    void togglePause();
    void displayChanged(QRectF geometry);
    void setAutoScroll(bool enabled);
    void undoLongCapture();
    QImage finishLongCapture();
    void prepareRecordingExport();
    bool saveRecording(const QString& path);
    void saveRecordingAsync(const QString& path, std::function<void(bool)> completed);
    void discard();

signals:
    void changed();
    void previewChanged();

private:
    bool isRecording() const { return mode_ == Mode::Recording; }
    bool audioSelected() const;
    void transition(State state, QString status);
    void beginSampling();
    void stopSampling();
    bool expirePendingSample();
    void sample();
    void recordFrame(QImage frame);
    void startRecordingAudio();
    void startNativeRecording();
    void fallbackToSampling();
    void audioStartFailed(const QString& message);
    void stitchFrame(const QImage& frame);
    void scrollNext();

    const Mode mode_;
    const QRectF region_;
    const QRectF display_;
    const int fps_;
    const Dependencies dependencies_;
    QTimer timer_;
    RecordingOptions options_;
    State state_ = State::Idle;
    QString status_;
    std::unique_ptr<VideoRecording> writer_;
    LongImage longImage_;
    std::optional<qint64> segmentStartedAt_;
    std::optional<qint64> pendingSince_;
    qint64 recordingTimeMs_ = 0;
    quint64 generation_ = 0;
    int longSegments_ = 0;
    int scrollWait_ = 0;
    bool autoScroll_ = false;
    bool displayAvailable_ = true;
    bool nativeStreamActive_ = false;
    bool nativeStreamDisabled_ = false;
};
