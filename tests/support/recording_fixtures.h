#pragma once

#include "capture/capture_media.h"

#include <QImage>
#include <QList>
#include <QStringList>

#include <functional>
#include <utility>

namespace TestSupport {

struct RecordingProbe
{
    QList<QImage> frames;
    QList<qint64> timestamps;
    QList<qint64> audioSegments;
    QStringList saveAttempts;
    std::function<void(bool)> audioReady;
    bool audioStarting = false;
    int destroyed = 0;
};

class StubRecording final : public VideoRecording
{
public:
    explicit StubRecording(RecordingProbe& probe) : probe_(probe) {}
    ~StubRecording() override { ++probe_.destroyed; }

    bool add(const QImage& frame, qint64 timestamp) override
    {
        probe_.frames.append(frame);
        probe_.timestamps.append(timestamp);
        return true;
    }

    bool save(const QString& path) override
    {
        probe_.saveAttempts.append(path);
        return path == QStringLiteral("retry.mp4");
    }

    int frames() const override { return int(probe_.frames.size()); }
    QString formatName() const override { return QStringLiteral("MP4"); }
    QString suffix() const override { return QStringLiteral("mp4"); }
    QStringList missingAudioTracks() const override { return {QStringLiteral("麦克风")}; }

    void startAudio(QObject&, std::function<void(bool)> completed) override
    {
        probe_.audioStarting = true;
        probe_.audioReady = std::move(completed);
    }

    void beginAudioSegment(qint64 timestamp) override { probe_.audioSegments.append(timestamp); }
    void stopAudio() override { probe_.audioStarting = false; }

private:
    RecordingProbe& probe_;
};

} // namespace TestSupport
