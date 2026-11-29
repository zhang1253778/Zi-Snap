#include "recording_backends.h"

#include <QTemporaryDir>

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <QPointer>

#include <cstring>
#include <vector>

namespace {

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

} // namespace

struct Mp4Recording::State
{
    AVAssetWriter* writer = nil;
    AVAssetWriterInput* videoInput = nil;
    AVAssetWriterInput* systemAudioInput = nil;
    AVAssetWriterInput* microphoneInput = nil;
    AVAssetWriterInputPixelBufferAdaptor* adaptor = nil;
    SCStream* stream = nil;
    SCStream* transitioningStream = nil;
    id<SCStreamOutput> audioOutput = nil;
    dispatch_group_t audioTransition = dispatch_group_create();
    dispatch_queue_t audioQueue = dispatch_queue_create("io.github.zhang1253778.zisnap.audio", DISPATCH_QUEUE_SERIAL);
    quint64 audioRequest = 0;
    SCStream* writingStream = nil;
    CMTime hostOrigin = kCMTimeInvalid;
    qint64 timelineOriginMs = 0;
    bool wantsSystemAudio = false;
    bool wantsMicrophone = false;
    bool wroteSystemAudio = false;
    bool wroteMicrophone = false;
};

@interface ZiSnapAudioOutput : NSObject <SCStreamOutput> {
@public
    std::weak_ptr<Mp4Recording::State> recording;
}
@end

@implementation ZiSnapAudioOutput
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer ofType:(SCStreamOutputType)type
{
    if (type == SCStreamOutputTypeScreen) return;
    const auto state = recording.lock();
    if (!state || stream != state->writingStream
        || CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(sampleBuffer), state->hostOrigin) < 0) return;
    AVAssetWriterInput* input = type == SCStreamOutputTypeAudio ? state->systemAudioInput : state->microphoneInput;
    if (!input || !input.readyForMoreMediaData || !CMSampleBufferDataIsReady(sampleBuffer)) return;

    CMItemCount count = 0;
    CMSampleBufferGetSampleTimingInfoArray(sampleBuffer, 0, nullptr, &count);
    std::vector<CMSampleTimingInfo> timing(static_cast<size_t>(count));
    CMSampleBufferGetSampleTimingInfoArray(sampleBuffer, count, timing.data(), &count);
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
            if (type == SCStreamOutputTypeAudio) state->wroteSystemAudio = true;
            else state->wroteMicrophone = true;
        }
        CFRelease(timed);
    }
}
@end

namespace {

void finishAudioStop(std::shared_ptr<Mp4Recording::State> state, SCStream* stream)
{
    state->transitioningStream = stream;
    [stream stopCaptureWithCompletionHandler:^(NSError*) {
        dispatch_async(dispatch_get_main_queue(), ^{
            state->transitioningStream = nil;
            state->audioOutput = nil;
            dispatch_group_leave(state->audioTransition);
        });
    }];
}

void openAudioStream(std::shared_ptr<Mp4Recording::State> state, SCDisplay* display, quint64 request,
                     std::function<void(bool)> completed)
{
    auto* config = [[SCStreamConfiguration alloc] init];
    config.width = 64;
    config.height = 64;
    config.minimumFrameInterval = CMTimeMake(1, 1);
    config.capturesAudio = state->wantsSystemAudio;
    config.sampleRate = 48000;
    config.channelCount = 2;
    config.excludesCurrentProcessAudio = YES;
    if (@available(macOS 15.0, *)) config.captureMicrophone = state->wantsMicrophone;

    auto* filter = [[SCContentFilter alloc] initWithDisplay:display excludingApplications:@[] exceptingWindows:@[]];
    auto* stream = [[SCStream alloc] initWithFilter:filter configuration:config delegate:nil];
    auto* output = [[ZiSnapAudioOutput alloc] init];
    output->recording = state;
    if (![stream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:state->audioQueue error:nil]) {
        completed(false);
        return;
    }
    if (state->wantsSystemAudio && ![stream addStreamOutput:output type:SCStreamOutputTypeAudio
                                                       sampleHandlerQueue:state->audioQueue error:nil]) {
        completed(false);
        return;
    }
    if (@available(macOS 15.0, *)) {
        if (state->wantsMicrophone && ![stream addStreamOutput:output type:SCStreamOutputTypeMicrophone
                                                          sampleHandlerQueue:state->audioQueue error:nil]) {
            completed(false);
            return;
        }
    }

    state->transitioningStream = stream;
    state->audioOutput = output;
    dispatch_group_enter(state->audioTransition);
    [stream startCaptureWithCompletionHandler:^(NSError* error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!error && request != state->audioRequest) {
                finishAudioStop(state, stream);
                return;
            }
            state->transitioningStream = nil;
            if (error) state->audioOutput = nil;
            else state->stream = stream;
            dispatch_group_leave(state->audioTransition);
            if (request == state->audioRequest) completed(!error);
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
    : stagingPath_(staging_.filePath(QStringLiteral("recording.mp4"))), size_(size),
      videoSize_(size.width() + size.width() % 2, size.height() + size.height() % 2), fps_(fps),
      state_(std::make_shared<State>())
{
    state_->wantsSystemAudio = systemAudio;
    state_->wantsMicrophone = microphone;
    if (size_.isEmpty() || qint64(size_.width()) * size_.height() > 70'000'000 || fps_ <= 0
        || !staging_.isValid() || (microphone && !microphoneCaptureAvailable())) return;

    NSError* error = nil;
    const auto url = [NSURL fileURLWithPath:stagingPath_.toNSString()];
    state_->writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&error];
    const auto bitRate = qBound(1'000'000, videoSize_.width() * videoSize_.height() * fps_ / 6, 20'000'000);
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
    if (ready_) [state_->writer startSessionAtSourceTime:kCMTimeZero];
}

Mp4Recording::~Mp4Recording()
{
    stopAudio();
    if (state_->writer.status == AVAssetWriterStatusWriting && !finished_) [state_->writer cancelWriting];
}

void Mp4Recording::startAudio(QObject& context, std::function<void(bool)> completed)
{
    if (!ready_) {
        completed(false);
        return;
    }
    const auto state = state_;
    const auto request = ++state->audioRequest;
    const QPointer<QObject> recipient(&context);
    const auto deliver = [recipient, completed = std::move(completed)](bool success) {
        if (recipient) completed(success);
    };
    dispatch_group_notify(state->audioTransition, dispatch_get_main_queue(), ^{
        if (request != state->audioRequest) return;
        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (request != state->audioRequest) return;
                if (error || !content.displays.firstObject) {
                    deliver(false);
                    return;
                }
                openAudioStream(state, content.displays.firstObject, request, deliver);
            });
        }];
    });
}

void Mp4Recording::beginAudioSegment(qint64 timestampMs)
{
    const auto state = state_;
    const auto stream = state->stream;
    const auto hostOrigin = CMClockGetTime(CMClockGetHostTimeClock());
    dispatch_sync(state->audioQueue, ^{
        state->hostOrigin = hostOrigin;
        state->timelineOriginMs = timestampMs;
        state->writingStream = stream;
    });
}

void Mp4Recording::stopAudio()
{
    const auto state = state_;
    ++state->audioRequest;
    if (!state->stream) return;
    auto* stream = state->stream;
    dispatch_sync(state->audioQueue, ^{ state->writingStream = nil; });
    state->stream = nil;
    dispatch_group_enter(state->audioTransition);
    finishAudioStop(state, stream);
}

QStringList Mp4Recording::missingAudioTracks() const
{
    const auto state = state_;
    if (!state->wantsSystemAudio && !state->wantsMicrophone) return {};
    __block bool wroteSystemAudio;
    __block bool wroteMicrophone;
    dispatch_sync(state->audioQueue, ^{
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
    if (!ready_ || finished_ || frame.size() != size_ || !state_->videoInput.readyForMoreMediaData) return false;

    QImage pixels(videoSize_, QImage::Format_ARGB32);
    pixels.fill(Qt::black);
    const auto source = frame.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < source.height(); ++y)
        std::memcpy(pixels.scanLine(y), source.constScanLine(y), size_t(source.width()) * 4);

    CVPixelBufferRef buffer = nullptr;
    if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, state_->adaptor.pixelBufferPool, &buffer)
        != kCVReturnSuccess) return false;
    CVPixelBufferLockBaseAddress(buffer, 0);
    auto* destination = static_cast<uchar*>(CVPixelBufferGetBaseAddress(buffer));
    const auto stride = CVPixelBufferGetBytesPerRow(buffer);
    for (int y = 0; y < videoSize_.height(); ++y)
        std::memcpy(destination + y * stride, pixels.constScanLine(y), size_t(videoSize_.width()) * 4);
    CVPixelBufferUnlockBaseAddress(buffer, 0);

    timestampMs = qMax(timestampMs, lastTimestampMs_ + 1);
    const bool appended = [state_->adaptor appendPixelBuffer:buffer
                                      withPresentationTime:CMTimeMake(timestampMs, 1000)];
    CVPixelBufferRelease(buffer);
    if (!appended) return false;
    lastTimestampMs_ = timestampMs;
    ++frames_;
    return true;
}

bool Mp4Recording::save(const QString& path)
{
    if (!ready_ || frames_ == 0) return false;
    if (!finished_) {
        stopAudio();
        [state_->videoInput markAsFinished];
        [state_->systemAudioInput markAsFinished];
        [state_->microphoneInput markAsFinished];
        [state_->writer endSessionAtSourceTime:CMTimeMake(lastTimestampMs_ + 1000 / fps_, 1000)];
        const auto completed = dispatch_semaphore_create(0);
        [state_->writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(completed); }];
        dispatch_semaphore_wait(completed, DISPATCH_TIME_FOREVER);
        finished_ = true;
        if (state_->writer.status != AVAssetWriterStatusCompleted) return false;
    }
    return copyStagedFile(stagingPath_, path);
}

std::unique_ptr<VideoRecording> RecordingBackends::mp4(QSize size, int fps, bool systemAudio, bool microphone)
{
    return std::make_unique<Mp4Recording>(size, fps, systemAudio, microphone);
}
