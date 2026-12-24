#include "recording_backends.h"
#include "config/app_logger.h"

#include <QApplication>
#include <QGuiApplication>
#include <QMetaObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QWidget>

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <atomic>
#include <cstring>
#include <unistd.h>
#include <vector>

namespace {

class Mp4Recording final : public VideoRecording
{
public:
    struct State;
    Mp4Recording(QSize size, int fps, bool systemAudio = false, bool microphone = false);
    ~Mp4Recording() override;
    bool add(const QImage& frame, qint64 timestampMs) override;
    bool save(const QString& path) override;
    void saveAsync(const QString& path, QObject& context, std::function<void(bool)> completed) override;
    int frames() const override;
    QString formatName() const override { return QStringLiteral("MP4"); }
    QString suffix() const override { return QStringLiteral("mp4"); }
    QStringList missingAudioTracks() const override;
    void startAudio(QObject& context, std::function<void(bool)> completed) override;
    void beginAudioSegment(qint64 timestampMs) override;
    void stopAudio() override;
    bool supportsNativeStream() const override;
    void startNativeStream(const NativeStreamConfig& config, QObject& context, std::function<void(bool)> completed) override;
    void beginNativeSegment(qint64 timestampMs) override;
    void stopNativeStream() override;

private:
    void startStream(std::optional<NativeStreamConfig> config, QObject& context, std::function<void(bool)> completed);
    QSize size_;
    QSize videoSize_;
    int fps_;
    bool ready_ = false;
    std::shared_ptr<State> state_;
};

} // namespace

struct Mp4Recording::State
{
    QTemporaryDir staging;
    QString stagingPath;
    AVAssetWriter* writer = nil;
    AVAssetWriterInput* videoInput = nil;
    AVAssetWriterInput* systemAudioInput = nil;
    AVAssetWriterInput* microphoneInput = nil;
    AVAssetWriterInputPixelBufferAdaptor* adaptor = nil;
    SCStream* stream = nil;
    SCStream* transitioningStream = nil;
    id<SCStreamOutput> streamOutput = nil;
    dispatch_group_t streamTransition = dispatch_group_create();
    dispatch_queue_t mediaQueue = dispatch_queue_create("io.github.zhang1253778.zisnap.media", DISPATCH_QUEUE_SERIAL);
    quint64 streamRequest = 0;
    SCStream* writingStream = nil;
    CMTime hostOrigin = kCMTimeInvalid;
    qint64 timelineOriginMs = 0;
    qint64 lastVideoTimestampMs = -1;
    qint64 lastAudioTimestampMs = -1;
    std::atomic<int> frames{0};
    bool capturesVideo = false;
    bool wantsSystemAudio = false;
    bool wantsMicrophone = false;
    bool wroteSystemAudio = false;
    bool wroteMicrophone = false;
    bool cancelling = false;
    std::atomic<bool> finished{false};
};

@interface ZiSnapStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
    std::weak_ptr<Mp4Recording::State> recording;
    std::function<void()> interrupted;
}
@end

@implementation ZiSnapStreamOutput
- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error
{
    dispatch_async(dispatch_get_main_queue(), ^{
        auto state = self->recording.lock();
        if (!state || state->stream != stream) return;
        qCWarning(logMedia) << "SCStream stopped:" << QString::fromNSString(error.localizedDescription);
        if (self->interrupted) self->interrupted();
    });
}

- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer ofType:(SCStreamOutputType)type
{
    const auto state = recording.lock();
    if (!state || state->cancelling || state->finished.load(std::memory_order_acquire)
        || !state->writer || state->writer.status != AVAssetWriterStatusWriting
        || stream != state->writingStream || !CMSampleBufferDataIsReady(sampleBuffer)) return;
    const CMTime pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
    if (!CMTIME_IS_NUMERIC(pts) || CMTimeCompare(pts, state->hostOrigin) < 0) return;

    if (type == SCStreamOutputTypeScreen) {
        if (!state->capturesVideo || !state->videoInput || !state->videoInput.readyForMoreMediaData) return;
        CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        if (attachments && CFArrayGetCount(attachments) > 0) {
            NSDictionary* info = (__bridge NSDictionary*)CFArrayGetValueAtIndex(attachments, 0);
            NSNumber* status = info[SCStreamFrameInfoStatus];
            if (status && status.integerValue != SCFrameStatusComplete) return;
        }
        CVPixelBufferRef pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (!pixelBuffer) return;

        const CMTime delta = CMTimeSubtract(pts, state->hostOrigin);
        qint64 timestampMs = state->timelineOriginMs + qint64(CMTimeGetSeconds(delta) * 1000.0 + 0.5);
        timestampMs = qMax(timestampMs, state->lastVideoTimestampMs + 1);
        if ([state->adaptor appendPixelBuffer:pixelBuffer withPresentationTime:CMTimeMake(timestampMs, 1000)]) {
            state->lastVideoTimestampMs = timestampMs;
            state->frames.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }

    AVAssetWriterInput* input = type == SCStreamOutputTypeAudio ? state->systemAudioInput : state->microphoneInput;
    if (!input || !input.readyForMoreMediaData) return;

    CMItemCount count = 0;
    if (CMSampleBufferGetSampleTimingInfoArray(sampleBuffer, 0, nullptr, &count) != noErr || count <= 0) return;
    std::vector<CMSampleTimingInfo> timing(static_cast<size_t>(count));
    if (CMSampleBufferGetSampleTimingInfoArray(sampleBuffer, count, timing.data(), &count) != noErr || count <= 0) return;
    const auto base = CMTimeMake(state->timelineOriginMs, 1000);
    for (auto& sample : timing) {
        if (CMTIME_IS_NUMERIC(sample.presentationTimeStamp))
            sample.presentationTimeStamp = CMTimeAdd(base, CMTimeSubtract(sample.presentationTimeStamp, state->hostOrigin));
        if (CMTIME_IS_NUMERIC(sample.decodeTimeStamp))
            sample.decodeTimeStamp = CMTimeAdd(base, CMTimeSubtract(sample.decodeTimeStamp, state->hostOrigin));
    }

    CMSampleBufferRef timed = nullptr;
    if (CMSampleBufferCreateCopyWithNewTiming(kCFAllocatorDefault, sampleBuffer, count, timing.data(), &timed) == noErr) {
        if ([input appendSampleBuffer:timed]) {
            const CMTime endPts = CMTimeAdd(CMSampleBufferGetPresentationTimeStamp(timed), CMSampleBufferGetDuration(timed));
            if (CMTIME_IS_NUMERIC(endPts)) {
                state->lastAudioTimestampMs = qMax(state->lastAudioTimestampMs, qint64(CMTimeGetSeconds(endPts) * 1000.0 + 0.5));
            }
            if (type == SCStreamOutputTypeAudio) state->wroteSystemAudio = true;
            else state->wroteMicrophone = true;
        }
        CFRelease(timed);
    }
}
@end

namespace {

void finishStreamStop(std::shared_ptr<Mp4Recording::State> state, SCStream* stream)
{
    state->transitioningStream = stream;
    [stream stopCaptureWithCompletionHandler:^(NSError* stopError) {
        if (stopError) {
            qCWarning(logMedia) << "SCStream stopCapture failed:"
                                << QString::fromNSString(stopError.localizedDescription);
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            state->transitioningStream = nil;
            state->streamOutput = nil;
            dispatch_group_leave(state->streamTransition);
        });
    }];
}

SCDisplay* resolveDisplay(SCShareableContent* content, const std::optional<VideoRecording::NativeStreamConfig>& video)
{
    if (video) {
        const QPointF center = video->display.center();
        CGDirectDisplayID displayId = 0;
        uint32_t displays = 0;
        if (CGGetDisplaysWithPoint(CGPointMake(center.x(), center.y()), 1, &displayId, &displays) == kCGErrorSuccess
            && displays > 0) {
            for (SCDisplay* display in content.displays) {
                if (display.displayID == displayId) return display;
            }
        }
    }
    return content.displays.firstObject;
}

void openCaptureStream(std::shared_ptr<Mp4Recording::State> state, SCShareableContent* content,
                       const std::optional<VideoRecording::NativeStreamConfig>& video, QSize videoSize, int fps,
                       quint64 request, std::function<void(bool)> completed)
{
    SCDisplay* display = resolveDisplay(content, video);
    if (!display) {
        completed(false);
        return;
    }

    auto* config = [[SCStreamConfiguration alloc] init];
    if (video) {
        config.sourceRect = CGRectMake(video->region.x(), video->region.y(), video->region.width(), video->region.height());
        config.width = size_t(videoSize.width());
        config.height = size_t(videoSize.height());
        config.pixelFormat = kCVPixelFormatType_32BGRA;
        config.minimumFrameInterval = CMTimeMake(1, qBound(2, fps, 60));
        config.queueDepth = 5;
        config.showsCursor = YES;
    } else {
        config.width = 64;
        config.height = 64;
        config.minimumFrameInterval = CMTimeMake(1, 1);
    }
    config.capturesAudio = state->wantsSystemAudio;
    config.sampleRate = 48000;
    config.channelCount = 2;
    config.excludesCurrentProcessAudio = YES;
    if (@available(macOS 15.0, *)) config.captureMicrophone = state->wantsMicrophone;

    SCContentFilter* filter = nil;
    if (video) {
        const pid_t processId = getpid();
        NSMutableSet<NSNumber*>* excludedIds = [NSMutableSet set];
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (!widget->property("zisnapExcludeFromRecording").toBool()) continue;
            if (!widget->testAttribute(Qt::WA_WState_Created)) continue;
            if (auto* view = (__bridge NSView*)reinterpret_cast<void*>(widget->winId())) {
                if (NSWindow* nsWin = view.window) [excludedIds addObject:@(nsWin.windowNumber)];
            }
        }
        NSMutableArray<SCWindow*>* excludedWindows = [NSMutableArray array];
        for (SCWindow* candidate in content.windows) {
            if (candidate.owningApplication.processID == processId
                && [excludedIds containsObject:@(candidate.windowID)]) {
                [excludedWindows addObject:candidate];
            }
        }
        filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:excludedWindows];
    } else {
        filter = [[SCContentFilter alloc] initWithDisplay:display excludingApplications:@[] exceptingWindows:@[]];
    }

    auto* output = [[ZiSnapStreamOutput alloc] init];
    output->recording = state;
    if (video) output->interrupted = video->interrupted;
    auto* stream = [[SCStream alloc] initWithFilter:filter configuration:config delegate:output];
    NSError* outputError = nil;
    if (![stream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:state->mediaQueue error:&outputError]) {
        qCWarning(logMedia) << "SCStream addStreamOutput(Screen) failed:"
                            << (outputError ? QString::fromNSString(outputError.localizedDescription) : QStringLiteral("unknown"));
        completed(false);
        return;
    }
    if (state->wantsSystemAudio && ![stream addStreamOutput:output type:SCStreamOutputTypeAudio
                                                       sampleHandlerQueue:state->mediaQueue error:&outputError]) {
        qCWarning(logMedia) << "SCStream addStreamOutput(Audio) failed:"
                            << (outputError ? QString::fromNSString(outputError.localizedDescription) : QStringLiteral("unknown"));
        completed(false);
        return;
    }
    if (@available(macOS 15.0, *)) {
        if (state->wantsMicrophone && ![stream addStreamOutput:output type:SCStreamOutputTypeMicrophone
                                                          sampleHandlerQueue:state->mediaQueue error:&outputError]) {
            qCWarning(logMedia) << "SCStream addStreamOutput(Microphone) failed:"
                                << (outputError ? QString::fromNSString(outputError.localizedDescription) : QStringLiteral("unknown"));
            completed(false);
            return;
        }
    }

    state->capturesVideo = video.has_value();
    state->transitioningStream = stream;
    state->streamOutput = output;
    dispatch_group_enter(state->streamTransition);
    [stream startCaptureWithCompletionHandler:^(NSError* error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!error && request != state->streamRequest) {
                finishStreamStop(state, stream);
                return;
            }
            state->transitioningStream = nil;
            if (error) state->streamOutput = nil;
            else state->stream = stream;
            dispatch_group_leave(state->streamTransition);
            if (request == state->streamRequest) completed(!error);
        });
    }];
}

AVAssetWriterInput* makeAudioInput(AVAssetWriter* writer)
{
    NSDictionary* settings = @{
        AVFormatIDKey: @(kAudioFormatMPEG4AAC),
        AVSampleRateKey: @48000,
        AVNumberOfChannelsKey: @2,
        AVEncoderBitRateKey: @128000
    };
    auto* input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:settings];
    input.expectsMediaDataInRealTime = true;
    if (![writer canAddInput:input]) return nil;
    [writer addInput:input];
    return input;
}

} // namespace

bool microphoneCaptureAvailable()
{
    return NSProcessInfo.processInfo.operatingSystemVersion.majorVersion >= 15;
}

void requestMicrophoneCaptureAccess(QObject& context, std::function<void(bool)> completed)
{
    const QPointer<QObject> recipient(&context);
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (recipient) completed(granted);
        });
    }];
}

Mp4Recording::Mp4Recording(QSize size, int fps, bool systemAudio, bool microphone)
    : size_(size),
      videoSize_(size.width() + size.width() % 2, size.height() + size.height() % 2), fps_(qBound(2, fps, 60)),
      state_(std::make_shared<State>())
{
    state_->stagingPath = state_->staging.filePath(QStringLiteral("recording.mp4"));
    state_->wantsSystemAudio = systemAudio;
    state_->wantsMicrophone = microphone;
    if (size_.isEmpty() || qint64(size_.width()) * size_.height() > 70'000'000 || fps_ <= 0
        || !state_->staging.isValid() || (microphone && !microphoneCaptureAvailable())) return;

    NSError* error = nil;
    const auto url = [NSURL fileURLWithPath:state_->stagingPath.toNSString()];
    state_->writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&error];
    if (!state_->writer || error) {
        qCWarning(logMedia) << "AVAssetWriter init failed:"
                            << (error ? QString::fromNSString(error.localizedDescription) : QStringLiteral("nil writer"));
        return;
    }
    const qint64 pixelsPerSec = qint64(videoSize_.width()) * videoSize_.height() * fps_;
    const qint64 bitRate = qBound(qint64(1'000'000), pixelsPerSec / 6, qint64(30'000'000));
    NSDictionary* videoSettings = @{
        AVVideoCodecKey: AVVideoCodecTypeH264,
        AVVideoWidthKey: @(videoSize_.width()),
        AVVideoHeightKey: @(videoSize_.height()),
        AVVideoCompressionPropertiesKey: @{ AVVideoAverageBitRateKey: @(bitRate) }
    };
    state_->videoInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:videoSettings];
    state_->videoInput.expectsMediaDataInRealTime = true;
    NSDictionary* attributes = @{
        (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
        (id)kCVPixelBufferWidthKey: @(videoSize_.width()),
        (id)kCVPixelBufferHeightKey: @(videoSize_.height())
    };
    state_->adaptor = [AVAssetWriterInputPixelBufferAdaptor
        assetWriterInputPixelBufferAdaptorWithAssetWriterInput:state_->videoInput
        sourcePixelBufferAttributes:attributes];
    if (systemAudio) state_->systemAudioInput = makeAudioInput(state_->writer);
    if (microphone) state_->microphoneInput = makeAudioInput(state_->writer);
    if (!state_->writer || !state_->videoInput || !state_->adaptor
        || (systemAudio && !state_->systemAudioInput) || (microphone && !state_->microphoneInput)
        || ![state_->writer canAddInput:state_->videoInput]) return;
    [state_->writer addInput:state_->videoInput];
    ready_ = [state_->writer startWriting];
    if (!ready_) {
        qCWarning(logMedia) << "AVAssetWriter startWriting failed:"
                            << (state_->writer.error ? QString::fromNSString(state_->writer.error.localizedDescription) : QStringLiteral("unknown"));
    }
    if (ready_) [state_->writer startSessionAtSourceTime:kCMTimeZero];
}

Mp4Recording::~Mp4Recording()
{
    stopAudio();
    const auto state = state_;
    dispatch_group_notify(state->streamTransition, state->mediaQueue, ^{
        state->cancelling = true;
        if (state->writer && state->writer.status == AVAssetWriterStatusWriting
            && !state->finished.load(std::memory_order_acquire)) {
            state->finished.store(true, std::memory_order_release);
            @try {
                [state->writer cancelWriting];
            } @catch (NSException*) {
            }
        }
    });
}

int Mp4Recording::frames() const
{
    return state_->frames.load(std::memory_order_relaxed);
}

bool Mp4Recording::supportsNativeStream() const
{
    if (!ready_) return false;
    if (@available(macOS 14.0, *)) {
        return QGuiApplication::platformName() == QLatin1String("cocoa");
    }
    return false;
}

void Mp4Recording::startStream(std::optional<NativeStreamConfig> config, QObject& context, std::function<void(bool)> completed)
{
    if (!ready_) {
        completed(false);
        return;
    }
    const auto state = state_;
    const auto videoSize = videoSize_;
    const int fps = fps_;
    const auto request = ++state->streamRequest;
    const QPointer<QObject> recipient(&context);
    const auto deliver = [recipient, completed = std::move(completed)](bool success) {
        if (recipient) completed(success);
    };
    dispatch_group_notify(state->streamTransition, dispatch_get_main_queue(), ^{
        if (request != state->streamRequest) return;
        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (request != state->streamRequest) return;
                if (error || !content || (!config && !content.displays.firstObject)) {
                    deliver(false);
                    return;
                }
                openCaptureStream(state, content, config, videoSize, fps, request, deliver);
            });
        }];
    });
}

void Mp4Recording::startNativeStream(const NativeStreamConfig& config, QObject& context, std::function<void(bool)> completed)
{
    startStream(config, context, std::move(completed));
}

void Mp4Recording::beginNativeSegment(qint64 timestampMs)
{
    beginAudioSegment(timestampMs);
}

void Mp4Recording::stopNativeStream()
{
    stopAudio();
}

void Mp4Recording::startAudio(QObject& context, std::function<void(bool)> completed)
{
    startStream(std::nullopt, context, std::move(completed));
}

void Mp4Recording::beginAudioSegment(qint64 timestampMs)
{
    const auto state = state_;
    const auto stream = state->stream;
    const auto hostOrigin = CMClockGetTime(CMClockGetHostTimeClock());
    dispatch_sync(state->mediaQueue, ^{
        state->hostOrigin = hostOrigin;
        state->timelineOriginMs = timestampMs;
        state->writingStream = stream;
    });
}

void Mp4Recording::stopAudio()
{
    const auto state = state_;
    ++state->streamRequest;
    if (!state->stream) return;
    auto* stream = state->stream;
    dispatch_sync(state->mediaQueue, ^{ state->writingStream = nil; });
    state->stream = nil;
    dispatch_group_enter(state->streamTransition);
    finishStreamStop(state, stream);
}

QStringList Mp4Recording::missingAudioTracks() const
{
    const auto state = state_;
    if (!state->wantsSystemAudio && !state->wantsMicrophone) return {};
    __block bool wroteSystemAudio;
    __block bool wroteMicrophone;
    dispatch_sync(state->mediaQueue, ^{
        wroteSystemAudio = state->wroteSystemAudio;
        wroteMicrophone = state->wroteMicrophone;
    });
    QStringList result;
    if (state->wantsSystemAudio && !wroteSystemAudio) result.append(QStringLiteral("系统声音"));
    if (state->wantsMicrophone && !wroteMicrophone) result.append(QStringLiteral("麦克风"));
    return result;
}

bool Mp4Recording::add(const QImage& frame, qint64 timestampMs)
{
    if (!ready_ || state_->finished.load(std::memory_order_acquire) || frame.size() != size_) return false;

    const auto source = frame.format() == QImage::Format_ARGB32 ? frame : frame.convertToFormat(QImage::Format_ARGB32);
    CVPixelBufferRef buffer = nullptr;
    if (!state_->adaptor || !state_->adaptor.pixelBufferPool
        || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, state_->adaptor.pixelBufferPool, &buffer)
            != kCVReturnSuccess
        || !buffer) {
        return false;
    }
    if (CVPixelBufferLockBaseAddress(buffer, 0) != kCVReturnSuccess) {
        CVPixelBufferRelease(buffer);
        return false;
    }
    auto* destination = static_cast<uchar*>(CVPixelBufferGetBaseAddress(buffer));
    const auto stride = CVPixelBufferGetBytesPerRow(buffer);
    const auto bufferHeight = CVPixelBufferGetHeight(buffer);
    const size_t rowBytes = size_t(source.width()) * 4;
    const bool padRight = videoSize_.width() > source.width();
    const size_t minRowBytes = rowBytes + (padRight ? 4 : 0);
    if (!destination || stride < minRowBytes || bufferHeight < size_t(videoSize_.height())) {
        CVPixelBufferUnlockBaseAddress(buffer, 0);
        CVPixelBufferRelease(buffer);
        return false;
    }
    for (int y = 0; y < source.height(); ++y) {
        uchar* row = destination + size_t(y) * stride;
        std::memcpy(row, source.constScanLine(y), rowBytes);
        if (padRight) {
            row[rowBytes] = 0;
            row[rowBytes + 1] = 0;
            row[rowBytes + 2] = 0;
            row[rowBytes + 3] = 255;
        }
    }
    if (videoSize_.height() > source.height()) {
        uchar* row = destination + size_t(source.height()) * stride;
        std::memset(row, 0, size_t(videoSize_.width()) * 4);
    }
    CVPixelBufferUnlockBaseAddress(buffer, 0);

    __block bool appended = false;
    dispatch_sync(state_->mediaQueue, ^{
        if (state_->cancelling || state_->finished.load(std::memory_order_acquire)
            || !state_->writer || state_->writer.status != AVAssetWriterStatusWriting
            || !state_->videoInput || !state_->videoInput.readyForMoreMediaData) {
            return;
        }
        const qint64 nextTs = qMax(timestampMs, state_->lastVideoTimestampMs + 1);
        appended = [state_->adaptor appendPixelBuffer:buffer withPresentationTime:CMTimeMake(nextTs, 1000)];
        if (appended) {
            state_->lastVideoTimestampMs = nextTs;
            state_->frames.fetch_add(1, std::memory_order_relaxed);
        }
    });
    CVPixelBufferRelease(buffer);
    return appended;
}

bool Mp4Recording::save(const QString& path)
{
    if (!ready_ || frames() == 0) return false;
    if (!state_->finished.load(std::memory_order_acquire)) {
        stopAudio();
        __block qint64 lastTs = 0;
        __block qint64 lastAudioTs = -1;
        __block bool canFinalize = false;
        dispatch_sync(state_->mediaQueue, ^{
            if (state_->finished.load(std::memory_order_acquire) || state_->cancelling
                || !state_->writer || state_->writer.status != AVAssetWriterStatusWriting) {
                return;
            }
            lastTs = state_->lastVideoTimestampMs;
            lastAudioTs = state_->lastAudioTimestampMs;
            state_->finished.store(true, std::memory_order_release);
            canFinalize = true;
        });
        if (!canFinalize) {
            if (!state_->writer || state_->writer.status != AVAssetWriterStatusCompleted) return false;
            return copyStagedFile(state_->stagingPath, path);
        }
        const auto completed = dispatch_semaphore_create(0);
        bool startedFinish = false;
        @try {
            if (state_->videoInput) [state_->videoInput markAsFinished];
            if (state_->systemAudioInput) [state_->systemAudioInput markAsFinished];
            if (state_->microphoneInput) [state_->microphoneInput markAsFinished];
            const qint64 endTs = qMax(lastTs + 1000 / fps_, lastAudioTs);
            [state_->writer endSessionAtSourceTime:CMTimeMake(endTs, 1000)];
            [state_->writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(completed); }];
            startedFinish = true;
        } @catch (NSException*) {
            return false;
        }
        if (!startedFinish) return false;
        const dispatch_time_t timeout = dispatch_time(DISPATCH_TIME_NOW, 30LL * NSEC_PER_SEC);
        if (dispatch_semaphore_wait(completed, timeout) != 0) return false;
        if (state_->writer.status != AVAssetWriterStatusCompleted) return false;
    } else if (!state_->writer || state_->writer.status != AVAssetWriterStatusCompleted) {
        return false;
    }
    return copyStagedFile(state_->stagingPath, path);
}

void Mp4Recording::saveAsync(const QString& path, QObject& context, std::function<void(bool)> completed)
{
    const QPointer<QObject> recipient(&context);
    auto callback = std::make_shared<std::function<void(bool)>>(std::move(completed));
    auto delivered = std::make_shared<std::atomic<bool>>(false);
    const auto deliver = [recipient, callback, delivered](bool ok) {
        if (delivered->exchange(true, std::memory_order_acq_rel)) return;
        auto* app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(app, [recipient, callback, ok] {
            if (recipient && *callback) (*callback)(ok);
        }, Qt::QueuedConnection);
    };
    if (!ready_ || frames() == 0) {
        deliver(false);
        return;
    }
    const auto state = state_;
    if (state->finished.load(std::memory_order_acquire)) {
        if (!state->writer || state->writer.status != AVAssetWriterStatusCompleted) {
            deliver(false);
            return;
        }
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            deliver(copyStagedFile(state->stagingPath, path));
        });
        return;
    }

    stopAudio();
    const int fps = fps_;
    dispatch_group_notify(state->streamTransition, state->mediaQueue, ^{
        if (state->cancelling) {
            deliver(false);
            return;
        }
        if (state->finished.load(std::memory_order_acquire)) {
            if (!state->writer || state->writer.status != AVAssetWriterStatusCompleted) {
                deliver(false);
                return;
            }
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                deliver(copyStagedFile(state->stagingPath, path));
            });
            return;
        }
        if (!state->writer || state->writer.status != AVAssetWriterStatusWriting) {
            state->finished.store(true, std::memory_order_release);
            deliver(false);
            return;
        }
        const qint64 lastTs = state->lastVideoTimestampMs;
        const qint64 lastAudioTs = state->lastAudioTimestampMs;
        state->finished.store(true, std::memory_order_release);
        @try {
            if (state->videoInput) [state->videoInput markAsFinished];
            if (state->systemAudioInput) [state->systemAudioInput markAsFinished];
            if (state->microphoneInput) [state->microphoneInput markAsFinished];
            const qint64 endTs = qMax(lastTs + 1000 / fps, lastAudioTs);
            [state->writer endSessionAtSourceTime:CMTimeMake(endTs, 1000)];
            [state->writer finishWritingWithCompletionHandler:^{
                if (!state->writer || state->writer.status != AVAssetWriterStatusCompleted) {
                    qCWarning(logMedia) << "AVAssetWriter finishWriting failed:"
                                        << (state->writer && state->writer.error
                                                ? QString::fromNSString(state->writer.error.localizedDescription)
                                                : QStringLiteral("status=%1").arg(state->writer ? int(state->writer.status) : -1));
                    deliver(false);
                    return;
                }
                dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                    deliver(copyStagedFile(state->stagingPath, path));
                });
            }];
        } @catch (NSException*) {
            deliver(false);
        }
    });
}

std::unique_ptr<VideoRecording> RecordingBackends::mp4(QSize size, int fps, bool systemAudio, bool microphone)
{
    return std::make_unique<Mp4Recording>(size, fps, systemAudio, microphone);
}
