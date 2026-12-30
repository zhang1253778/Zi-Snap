#pragma once

#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#import <dispatch/dispatch.h>

#include "config/perf_trace.h"

#include <QColorSpace>
#include <QCoreApplication>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <sys/mman.h>
#include <unistd.h>

namespace MacImage {

inline CGColorSpaceRef srgbColorSpace()
{
    static CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    return space;
}

inline bool isSrgbColorSpace(CGColorSpaceRef colorSpace)
{
    if (!colorSpace) return false;
    if (colorSpace == srgbColorSpace()) return true;
    if (CFStringRef name = CGColorSpaceGetName(colorSpace)) {
        return CFEqual(name, kCGColorSpaceSRGB);
    }
    return false;
}

inline QColorSpace qColorSpaceFromCG(CGColorSpaceRef colorSpace)
{
    if (!colorSpace || isSrgbColorSpace(colorSpace)) return QColorSpace::SRgb;
    if (CFStringRef name = CGColorSpaceGetName(colorSpace)) {
        if (CFEqual(name, kCGColorSpaceDisplayP3)) return QColorSpace::DisplayP3;
    }
    struct CachedIcc {
        QMutex mutex;
        QByteArray icc;
        QColorSpace space;
    };
    static CachedIcc cache;
    if (CFDataRef iccData = CGColorSpaceCopyICCData(colorSpace)) {
        const QByteArray bytes(reinterpret_cast<const char*>(CFDataGetBytePtr(iccData)),
                               static_cast<qsizetype>(CFDataGetLength(iccData)));
        CFRelease(iccData);
        const QMutexLocker lock(&cache.mutex);
        if (bytes == cache.icc && cache.space.isValid()) return cache.space;
        QColorSpace parsed = QColorSpace::fromIccProfile(bytes);
        if (parsed.isValid()) {
            cache.icc = bytes;
            cache.space = parsed;
            return parsed;
        }
    }
    return QColorSpace::SRgb;
}

inline void copyRowsParallel(uint8_t* dst, size_t dstStride, const uint8_t* src, size_t srcStride,
                             size_t rowBytes, size_t height)
{
    constexpr size_t kStripes = 4;
    if (height >= 512) {
        const size_t rowsPerStripe = (height + kStripes - 1) / kStripes;
        dispatch_apply(kStripes, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^(size_t stripe) {
            const size_t y0 = stripe * rowsPerStripe;
            if (y0 >= height) return;
            const size_t y1 = (y0 + rowsPerStripe < height) ? (y0 + rowsPerStripe) : height;
            if (srcStride == dstStride) {
                std::memcpy(dst + y0 * dstStride, src + y0 * srcStride, (y1 - y0) * dstStride);
            } else {
                for (size_t y = y0; y < y1; ++y) {
                    std::memcpy(dst + y * dstStride, src + y * srcStride, rowBytes);
                }
            }
        });
    } else if (srcStride == dstStride) {
        std::memcpy(dst, src, dstStride * height);
    } else {
        for (size_t y = 0; y < height; ++y) {
            std::memcpy(dst + y * dstStride, src + y * srcStride, rowBytes);
        }
    }
}

namespace detail {

struct MappedPixelAllocation
{
    void* ptr = nullptr;
    size_t size = 0;
};

// Option C: hold at most one reusable mmap pixel buffer for short bursts of consecutive
// captures (eliminating repeated page-fault and TLB-shootdown latency), and munmap it
// automatically after 2 seconds of idle so post-capture standby drops immediately.
struct SingleMappedSlot
{
    QMutex mutex;
    void* ptr = nullptr;
    size_t size = 0;
    uint64_t generation = 0;
    std::atomic<bool> shuttingDown{false};
    bool postRoutineRegistered = false;

    static SingleMappedSlot& instance()
    {
        static SingleMappedSlot slot;
        return slot;
    }

    static void onAppQuit()
    {
        auto& self = instance();
        self.shuttingDown.store(true, std::memory_order_release);
        void* stalePtr = nullptr;
        size_t staleSize = 0;
        {
            const QMutexLocker lock(&self.mutex);
            ++self.generation;
            stalePtr = std::exchange(self.ptr, nullptr);
            staleSize = std::exchange(self.size, 0);
        }
        if (stalePtr && staleSize > 0) munmap(stalePtr, staleSize);
    }

    void* acquire(size_t allocBytes)
    {
        void* reused = nullptr;
        void* stalePtr = nullptr;
        size_t staleSize = 0;
        {
            const QMutexLocker lock(&mutex);
            if (!postRoutineRegistered && QCoreApplication::instance()) {
                postRoutineRegistered = true;
                qAddPostRoutine(&SingleMappedSlot::onAppQuit);
            }
            if (ptr) {
                ++generation;
                if (size == allocBytes) {
                    reused = std::exchange(ptr, nullptr);
                    size = 0;
                } else {
                    stalePtr = std::exchange(ptr, nullptr);
                    staleSize = std::exchange(size, 0);
                }
            }
        }
        if (stalePtr && staleSize > 0) {
            munmap(stalePtr, staleSize);
            PerfTrace::record("buf.slot_unmapped", 0, static_cast<std::int64_t>(staleSize), "resize");
        }
        if (reused) {
            PerfTrace::record("buf.slot_reuse", PerfTrace::activeCaptureRequest(), static_cast<std::int64_t>(allocBytes));
            return reused;
        }

        void* mem = mmap(nullptr, allocBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem != MAP_FAILED) {
            PerfTrace::record("buf.mmap_alloc", PerfTrace::activeCaptureRequest(), static_cast<std::int64_t>(allocBytes));
        }
        return mem == MAP_FAILED ? nullptr : mem;
    }

    void release(void* mem, size_t allocBytes)
    {
        if (!mem || allocBytes == 0) return;
        uint64_t scheduledGen = 0;
        bool parked = false;
        if (!shuttingDown.load(std::memory_order_acquire)) {
            const QMutexLocker lock(&mutex);
            if (!ptr && !shuttingDown.load(std::memory_order_acquire)) {
                ptr = mem;
                size = allocBytes;
                scheduledGen = ++generation;
                parked = true;
            }
        }
        if (!parked) {
            munmap(mem, allocBytes);
            PerfTrace::record("buf.slot_unmapped", 0, static_cast<std::int64_t>(allocBytes), "direct");
            return;
        }
        PerfTrace::record("buf.slot_parked", 0, static_cast<std::int64_t>(allocBytes));
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(2000 * NSEC_PER_MSEC)),
                       dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            void* toFree = nullptr;
            size_t toFreeSize = 0;
            {
                const QMutexLocker lock(&mutex);
                if (generation == scheduledGen && ptr) {
                    toFree = std::exchange(ptr, nullptr);
                    toFreeSize = std::exchange(size, 0);
                }
            }
            if (toFree && toFreeSize > 0) {
                munmap(toFree, toFreeSize);
                PerfTrace::record("buf.slot_unmapped", 0, static_cast<std::int64_t>(toFreeSize), "idle_2s");
            }
        });
    }
};

inline void releaseMappedPixels(void* info) noexcept
{
    auto* alloc = static_cast<MappedPixelAllocation*>(info);
    if (!alloc) return;
    if (alloc->ptr && alloc->size > 0) {
        SingleMappedSlot::instance().release(alloc->ptr, alloc->size);
    }
    delete alloc;
}

inline size_t pageSize() noexcept
{
    static const size_t ps = [] {
        const long v = sysconf(_SC_PAGESIZE);
        return v > 0 ? static_cast<size_t>(v) : size_t(16384);
    }();
    return ps;
}

inline QImage allocateImage(size_t width, size_t height, QImage::Format format)
{
    if (width == 0 || height == 0
        || width > static_cast<size_t>(std::numeric_limits<int>::max() / 4)
        || height > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const size_t rowBytes = width * 4;
    const size_t stride = (rowBytes + 63) & ~size_t(63);
    if (height > std::numeric_limits<size_t>::max() / stride) return {};
    const size_t totalBytes = stride * height;
    constexpr size_t kMmapThreshold = 4U * 1024U * 1024U;
    if (totalBytes < kMmapThreshold) {
        return QImage(static_cast<int>(width), static_cast<int>(height), format);
    }

    const size_t ps = pageSize();
    if (totalBytes > std::numeric_limits<size_t>::max() - ps) return {};
    const size_t allocBytes = ((totalBytes + ps - 1) / ps) * ps;
    void* mem = SingleMappedSlot::instance().acquire(allocBytes);
    if (!mem) {
        return {};
    }

    auto* info = new (std::nothrow) MappedPixelAllocation{mem, allocBytes};
    if (!info) {
        SingleMappedSlot::instance().release(mem, allocBytes);
        return {};
    }
    QImage image(static_cast<uchar*>(mem), static_cast<int>(width), static_cast<int>(height),
                 static_cast<qsizetype>(stride), format, &releaseMappedPixels, info);
    if (image.isNull()) {
        releaseMappedPixels(info);
        return {};
    }
    return image;
}

} // namespace detail

inline QImage fromPixelBuffer(CVPixelBufferRef pixelBuffer)
{
    if (!pixelBuffer) return {};
    if (CVPixelBufferGetPixelFormatType(pixelBuffer) != kCVPixelFormatType_32BGRA) return {};
    const size_t width = CVPixelBufferGetWidth(pixelBuffer);
    const size_t height = CVPixelBufferGetHeight(pixelBuffer);
    if (width == 0 || height == 0) return {};

    if (CVPixelBufferLockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        return {};
    }
    const uint8_t* src = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(pixelBuffer));
    const size_t srcStride = CVPixelBufferGetBytesPerRow(pixelBuffer);
    const size_t rowBytes = width * 4;
    if (!src || srcStride < rowBytes) {
        CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
        return {};
    }

    QImage image = detail::allocateImage(width, height, QImage::Format_RGB32);
    if (!image.isNull()) {
        copyRowsParallel(image.bits(), static_cast<size_t>(image.bytesPerLine()),
                         src, srcStride, rowBytes, height);
        image.setColorSpace(QColorSpace::SRgb);
    }
    CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
    return image;
}

inline QImage fromCGImage(CGImageRef source)
{
    if (!source) return {};
    const size_t width = CGImageGetWidth(source);
    const size_t height = CGImageGetHeight(source);
    if (width == 0 || height == 0) return {};

    const CGBitmapInfo bitmapInfo = CGImageGetBitmapInfo(source);
    const CGBitmapInfo byteOrder = bitmapInfo & kCGBitmapByteOrderMask;
    const CGImageAlphaInfo alphaInfo = CGImageGetAlphaInfo(source);
    const bool littleEndian32 = (byteOrder == kCGBitmapByteOrder32Little);
    const bool premulBgra = (alphaInfo == kCGImageAlphaPremultipliedFirst);
    const bool opaqueBgra = (alphaInfo == kCGImageAlphaNoneSkipFirst);
    if (CGImageGetBitsPerComponent(source) == 8
        && CGImageGetBitsPerPixel(source) == 32
        && littleEndian32
        && (premulBgra || opaqueBgra)) {
        if (CFDataRef data = CGDataProviderCopyData(CGImageGetDataProvider(source))) {
            const size_t srcStride = CGImageGetBytesPerRow(source);
            const size_t rowBytes = width * 4;
            const size_t dataLen = static_cast<size_t>(CFDataGetLength(data));
            if (srcStride >= rowBytes && srcStride * height <= dataLen) {
                const QImage::Format fmt = opaqueBgra
                    ? QImage::Format_RGB32
                    : QImage::Format_ARGB32_Premultiplied;
                QImage image = detail::allocateImage(width, height, fmt);
                if (!image.isNull()) {
                    const uint8_t* src = CFDataGetBytePtr(data);
                    copyRowsParallel(image.bits(), static_cast<size_t>(image.bytesPerLine()),
                                     src, srcStride, rowBytes, height);
                    CFRelease(data);
                    image.setColorSpace(qColorSpaceFromCG(CGImageGetColorSpace(source)));
                    return image;
                }
            }
            CFRelease(data);
        }
    }

    QImage image = detail::allocateImage(width, height, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return {};
    }

    CGContextRef bitmap = CGBitmapContextCreate(
        image.bits(), image.width(), image.height(), 8, image.bytesPerLine(), srgbColorSpace(),
        static_cast<std::uint32_t>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
    if (!bitmap) {
        return {};
    }

    CGContextSetBlendMode(bitmap, kCGBlendModeCopy);
    CGContextDrawImage(bitmap, CGRectMake(0, 0, image.width(), image.height()), source);
    CGContextRelease(bitmap);
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}

} // namespace MacImage
