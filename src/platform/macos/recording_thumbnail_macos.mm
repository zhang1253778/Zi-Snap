#include "recording_thumbnail.h"
#include "cg_image.h"
#include "config/app_logger.h"

#import <AVFoundation/AVFoundation.h>

namespace RecordingThumbnail {

QImage readMp4(const QString& path, QSize pixelLimit)
{
    if (@available(macOS 13.0, *)) {
        @autoreleasepool {
            NSURL* url = [NSURL fileURLWithPath:path.toNSString()];
            AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
            auto* generator = [[AVAssetImageGenerator alloc] initWithAsset:asset];
            generator.appliesPreferredTrackTransform = YES;
            generator.maximumSize = CGSizeMake(pixelLimit.width(), pixelLimit.height());
            auto ready = dispatch_semaphore_create(0);
            __block QImage thumbnail;
            [generator generateCGImageAsynchronouslyForTime:kCMTimeZero
                                         completionHandler:^(CGImageRef image, CMTime, NSError* genError) {
                if (image) {
                    thumbnail = MacImage::fromCGImage(image);
                } else if (genError) {
                    qCWarning(logMedia) << "MP4 thumbnail generation failed for" << path << ":"
                                        << QString::fromNSString(genError.localizedDescription);
                }
                dispatch_semaphore_signal(ready);
            }];
            if (dispatch_semaphore_wait(ready, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0) {
                [generator cancelAllCGImageGeneration];
                return {};
            }
            return thumbnail;
        }
    }
    return {};
}

}
