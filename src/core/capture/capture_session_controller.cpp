#include "capture_session_controller.h"

#include "imaging/coordinate_mapper.h"

#include <utility>

CaptureSessionController::CaptureSessionController(Mode mode, QRectF region, QRectF display, int framesPerSecond,
                                                   Dependencies dependencies)
    : mode_(mode), region_(region), display_(display), fps_(qBound(2, framesPerSecond, 60)),
      dependencies_(std::move(dependencies)),
      status_(isRecording() ? QStringLiteral("点击开始录制，录制结束后选择保存位置。")
                            : QStringLiteral("点击开始后，在原页面向下滚动。每次保留至少三分之一的重叠。"))
{
    timer_.setInterval(isRecording() ? 1000 / qMin(fps_, 15) : 330);
    connect(&timer_, &QTimer::timeout, this, &CaptureSessionController::sample);
}

bool CaptureSessionController::hasContent() const
{
    return isRecording() ? writer_ && writer_->frames() > 0 : longSegments_ > 0;
}

bool CaptureSessionController::audioSelected() const
{
    return options_.format == RecordingFormat::Mp4 && (options_.systemAudio || options_.microphone);
}

void CaptureSessionController::transition(State state, QString status)
{
    state_ = state;
    status_ = std::move(status);
    emit changed();
}

void CaptureSessionController::start(RecordingOptions options)
{
    options_ = options;
    if (isRecording() && options_.format == RecordingFormat::Mp4 && options_.microphone) {
        transition(State::Authorizing, QStringLiteral("等待麦克风授权…"));
        const auto generation = ++generation_;
        dependencies_.requestMicrophoneAccess(*this, [this, generation](bool granted) {
            if (generation != generation_) return;
            if (granted) beginSampling();
            else transition(State::Idle, QStringLiteral("请在系统设置的「隐私与安全性 → 麦克风」中允许 Zi-Snap，或取消勾选麦克风后重试。"));
        });
        return;
    }
    beginSampling();
}

void CaptureSessionController::togglePause()
{
    if (state_ == State::Capturing) {
        stopSampling();
        transition(State::Paused, isRecording() ? QStringLiteral("录制已暂停。") : QStringLiteral("采集已暂停。"));
    } else if (state_ == State::Paused) {
        if (writer_ && !nativeStreamDisabled_ && writer_->supportsNativeStream()) startNativeRecording();
        else if (writer_ && audioSelected()) startRecordingAudio();
        else beginSampling();
    }
}

void CaptureSessionController::beginSampling()
{
    if (isRecording() && options_.format != RecordingFormat::Mp4) segmentStartedAt_ = dependencies_.nowMs();
    ++generation_;
    timer_.setInterval(isRecording() ? 1000 / qMin(fps_, 15) : 330);
    transition(State::Capturing, isRecording() ? QStringLiteral("正在录制画面…")
                                               : QStringLiteral("正在采集。请缓慢向下滚动。"));
    timer_.start();
    sample();
}

void CaptureSessionController::stopSampling()
{
    if (segmentStartedAt_) recordingTimeMs_ += dependencies_.nowMs() - *segmentStartedAt_;
    segmentStartedAt_.reset();
    timer_.stop();
    ++generation_;
    pendingSince_.reset();
    scrollWait_ = 0;
    if (writer_) {
        if (std::exchange(nativeStreamActive_, false)) writer_->stopNativeStream();
        writer_->stopAudio();
    }
}

void CaptureSessionController::displayChanged(QRectF geometry)
{
    displayAvailable_ = geometry == display_;
    if (state_ == State::ReadyToExport || state_ == State::Exporting || state_ == State::ExportFailed
        || state_ == State::Finished) return;
    stopSampling();
    transition(State::Blocked, QStringLiteral("显示器已变化。可以完成并保存已采集的内容。"));
}

bool CaptureSessionController::expirePendingSample()
{
    if (dependencies_.nowMs() - *pendingSince_ <= 6000) return false;
    stopSampling();
    transition(State::Blocked, QStringLiteral("采集屏幕超时。"));
    return true;
}

void CaptureSessionController::sample()
{
    if (dependencies_.controlsOverlap()) {
        stopSampling();
        transition(State::Paused, QStringLiteral("控制栏进入了选区。请移开后继续。"));
        return;
    }
    if (nativeStreamActive_) {
        const auto elapsed = recordingElapsedMs();
        transition(State::Capturing, QStringLiteral("正在录制 · %1 秒 · %2")
            .arg(elapsed / 1000.0, 0, 'f', 1).arg(writer_->formatName()));
        return;
    }
    if (pendingSince_) {
        expirePendingSample();
        return;
    }
    const auto generation = generation_;
    pendingSince_ = dependencies_.nowMs();
    dependencies_.capture(*this, [this, generation](ScreenCapture capture) {
        if (generation != generation_ || expirePendingSample()) return;
        pendingSince_.reset();
        if (capture.image.isNull()) {
            stopSampling();
            transition(State::Paused, capture.error.isEmpty() ? QStringLiteral("无法获取画面。") : capture.error);
            return;
        }
        const auto pixels = CoordinateMapper::toImagePixels(region_, display_, capture.image.size());
        if (pixels.isEmpty()) {
            displayChanged(display_);
            return;
        }
        auto frame = capture.image.copy(pixels);
        if (isRecording()) recordFrame(std::move(frame));
        else stitchFrame(frame);
    });
}

void CaptureSessionController::recordFrame(QImage frame)
{
    if (!writer_) {
        const int targetFps = options_.format == RecordingFormat::Mp4 ? fps_ : qMin(fps_, 15);
        writer_ = dependencies_.createRecording(options_.format, frame.size(), targetFps, options_.systemAudio, options_.microphone);
        if (writer_ && !nativeStreamDisabled_ && writer_->supportsNativeStream()) {
            frame.setDevicePixelRatio(1);
            writer_->add(frame, 0);
            stopSampling();
            startNativeRecording();
            return;
        }
        if (audioSelected()) {
            stopSampling();
            startRecordingAudio();
            return;
        }
    }
    const auto now = dependencies_.nowMs();
    auto timestamp = recordingTimeMs_;
    if (segmentStartedAt_) {
        timestamp += now - *segmentStartedAt_;
    } else {
        segmentStartedAt_ = now;
        if (audioSelected()) writer_->beginAudioSegment(timestamp);
    }
    frame.setDevicePixelRatio(1);
    if (!writer_->add(frame, timestamp)) {
        if (hasContent()) {
            stopSampling();
            transition(State::ReadyToExport, QStringLiteral("暂存无法继续。可以保存已录制的内容。"));
        } else {
            stopSampling();
            writer_.reset();
            recordingTimeMs_ = 0;
            transition(State::Idle, QStringLiteral("无法暂存录制。请检查磁盘空间后重试。"));
        }
        return;
    }
    transition(State::Capturing, QStringLiteral("正在录制 · %1 秒 · %2")
        .arg(timestamp / 1000.0, 0, 'f', 1).arg(writer_->formatName()));
}

void CaptureSessionController::startRecordingAudio()
{
    transition(State::StartingAudio, QStringLiteral("正在准备音轨。如出现系统授权提示，请处理后等待录制开始。"));
    const auto generation = ++generation_;
    QTimer::singleShot(15000, this, [this, generation] {
        if (generation == generation_) {
            audioStartFailed(QStringLiteral("等待音轨启动超时。请处理系统授权提示后重试。"));
        }
    });
    writer_->startAudio(*this, [this, generation](bool started) {
        if (generation != generation_) return;
        if (started) beginSampling();
        else audioStartFailed(QStringLiteral("无法启动所选音轨。请检查系统录屏或麦克风权限后重试。"));
    });
}

void CaptureSessionController::startNativeRecording()
{
    transition(State::StartingAudio, QStringLiteral("正在准备原生录屏流…"));
    const auto generation = ++generation_;
    QTimer::singleShot(15000, this, [this, generation] {
        if (generation == generation_ && !nativeStreamActive_) fallbackToSampling();
    });
    const VideoRecording::NativeStreamConfig config{
        .region = region_.translated(-display_.topLeft()),
        .display = display_,
        .interrupted = [this, generation] {
            if (generation == generation_ && nativeStreamActive_) fallbackToSampling();
        },
    };
    writer_->startNativeStream(config, *this, [this, generation](bool started) {
        if (generation != generation_) return;
        if (!started) return fallbackToSampling();
        nativeStreamActive_ = true;
        segmentStartedAt_ = dependencies_.nowMs();
        writer_->beginNativeSegment(recordingTimeMs_);
        timer_.setInterval(250);
        transition(State::Capturing, QStringLiteral("正在录制画面…"));
        timer_.start();
    });
}

void CaptureSessionController::fallbackToSampling()
{
    stopSampling();
    nativeStreamDisabled_ = true;
    if (audioSelected()) startRecordingAudio();
    else beginSampling();
}

void CaptureSessionController::audioStartFailed(const QString& message)
{
    if (hasContent()) {
        stopSampling();
        transition(State::ReadyToExport, message + QStringLiteral("已保留此前录制内容，可以保存。"));
        return;
    }
    stopSampling();
    writer_.reset();
    transition(State::Idle, message);
}

void CaptureSessionController::setAutoScroll(bool enabled)
{
    autoScroll_ = enabled;
    scrollWait_ = 0;
    emit changed();
}

void CaptureSessionController::stitchFrame(const QImage& frame)
{
    using Result = LongImage::Append;
    switch (longImage_.append(frame)) {
    case Result::Added:
        ++longSegments_;
        emit previewChanged();
        transition(State::Capturing, QStringLiteral("已采集 %1 段。可以继续向下滚动。").arg(longSegments_));
        scrollNext();
        break;
    case Result::Unchanged:
        if (scrollWait_ == 0) {
            scrollNext();
        } else if (++scrollWait_ > 3) {
            autoScroll_ = false;
            scrollWait_ = 0;
            transition(State::Capturing, QStringLiteral("页面没有继续滚动，已保留长图。可以结束或手动滚动。"));
        }
        break;
    case Result::NoOverlap:
        autoScroll_ = false;
        scrollWait_ = 0;
        transition(State::Capturing, QStringLiteral("无法可靠拼接，已保留现有长图。请回退一些，再小幅向下滚动。"));
        break;
    case Result::Limit:
        stopSampling();
        autoScroll_ = false;
        transition(State::Blocked, QStringLiteral("长图达到尺寸上限。可以完成并保存。"));
        break;
    }
}

void CaptureSessionController::scrollNext()
{
    scrollWait_ = 0;
    if (!autoScroll_) return;
    switch (dependencies_.scroll()) {
    case ScrollResult::Scrolled:
        scrollWait_ = 1;
        break;
    case ScrollResult::PointerOutsideTarget:
        transition(State::Capturing, QStringLiteral("请将鼠标移到选区内的可滚动页面。"));
        break;
    case ScrollResult::Unavailable:
        autoScroll_ = false;
        transition(State::Capturing, QStringLiteral("无法自动滚动。请检查系统辅助功能权限，或手动滚动。"));
        break;
    }
}

void CaptureSessionController::undoLongCapture()
{
    stopSampling();
    autoScroll_ = false;
    longImage_.undo();
    --longSegments_;
    emit previewChanged();
    transition(displayAvailable_ ? State::Paused : State::Blocked,
               QStringLiteral("已撤销上一段。请回到上一段的位置，再继续采集。"));
}

QImage CaptureSessionController::finishLongCapture()
{
    stopSampling();
    auto image = longImage_.image();
    if (image.isNull()) {
        transition(State::Blocked, QStringLiteral("无法合成长图。"));
    } else {
        longImage_.clear();
        transition(State::Finished, {});
    }
    return image;
}

void CaptureSessionController::prepareRecordingExport()
{
    if (state_ == State::ReadyToExport || state_ == State::Exporting || state_ == State::ExportFailed) return;
    stopSampling();
    transition(State::ReadyToExport, QStringLiteral("录制已停止。请选择保存位置。"));
}

bool CaptureSessionController::saveRecording(const QString& path)
{
    if (!writer_->save(path)) {
        transition(State::ExportFailed, QStringLiteral("保存失败，录制已保留。请选择可写的位置后重试。"));
        return false;
    }
    writer_.reset();
    transition(State::Finished, {});
    return true;
}

void CaptureSessionController::saveRecordingAsync(const QString& path, std::function<void(bool)> completed)
{
    if (!writer_ || state_ == State::Exporting) {
        if (completed) completed(false);
        return;
    }
    transition(State::Exporting, QStringLiteral("正在保存 %1…").arg(writer_->formatName()));
    const auto generation = ++generation_;
    writer_->saveAsync(path, *this, [this, generation, completed = std::move(completed)](bool ok) {
        if (generation != generation_) {
            if (completed) completed(false);
            return;
        }
        if (!ok) {
            transition(State::ExportFailed, QStringLiteral("保存失败，录制已保留。请选择可写的位置后重试。"));
            if (completed) completed(false);
            return;
        }
        writer_.reset();
        transition(State::Finished, {});
        if (completed) completed(true);
    });
}

void CaptureSessionController::discard()
{
    stopSampling();
    writer_.reset();
    longImage_ = {};
    longSegments_ = 0;
    transition(State::Finished, {});
}
