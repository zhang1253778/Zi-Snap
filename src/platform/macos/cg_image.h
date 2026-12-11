#pragma once

#import <CoreGraphics/CoreGraphics.h>

#include <QColorSpace>
#include <QImage>

#include <cstdint>

namespace MacImage {

inline QImage fromCGImage(CGImageRef source)
{
    QImage image(CGImageGetWidth(source), CGImageGetHeight(source),
                 QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull()) {
        return {};
    }

    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef bitmap = CGBitmapContextCreate(
        image.bits(), image.width(), image.height(), 8, image.bytesPerLine(), colorSpace,
        static_cast<std::uint32_t>(kCGImageAlphaPremultipliedLast) | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(colorSpace);
    if (!bitmap) {
        return {};
    }

    CGContextSetBlendMode(bitmap, kCGBlendModeCopy);
    CGContextDrawImage(bitmap, CGRectMake(0, 0, image.width(), image.height()), source);
    CGContextRelease(bitmap);
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}

}
