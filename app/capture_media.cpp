#include "capture_media.h"

#include <QBuffer>
#include <QPainter>
#include <QtEndian>

#include <cmath>

namespace {

int overlapShift(const QImage& previous, const QImage& next)
{
    const int height = next.height();
    const int width = qMin(52, next.width());
    const auto gray = [width, height](const QImage& image) {
        return image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_Grayscale8);
    };
    const auto a = gray(previous);
    const auto b = gray(next);
    const int xStep = qMax(1, width / 10);
    const auto error = [&](int shift, int rows) {
        const int overlap = height - shift;
        int difference = 0;
        int sampled = 0;
        int minValue = 255;
        int maxValue = 0;
        for (int row = 1; row <= rows; ++row) {
            const int y = (row * overlap) / (rows + 1);
            const auto* first = a.constScanLine(y + shift);
            const auto* second = b.constScanLine(y);
            for (int x = width / 8; x < width - width / 8; x += xStep) {
                difference += std::abs(int(first[x]) - int(second[x]));
                minValue = qMin(minValue, int(first[x]));
                maxValue = qMax(maxValue, int(first[x]));
                ++sampled;
            }
        }
        return qMakePair(sampled ? qreal(difference) / sampled : 255.0, maxValue - minValue);
    };
    if (error(0, 21).first < 2.5) return 0;
    const int minOverlap = qMax(24, height / 4);
    int best = -1;
    qreal lowest = 12;
    for (int shift = 1; shift <= height - minOverlap; ++shift) {
        const auto [score, spread] = error(shift, 17);
        if (spread >= 12 && score + 0.4 < lowest) {
            best = shift;
            lowest = score;
        }
    }
    return best > 0 && error(best, 37).first < 12 ? best : -1;
}

} // namespace

LongImage::Append LongImage::append(const QImage& frame)
{
    if (frame.isNull() || (!previous_.isNull() && frame.size() != previous_.size())) return Append::NoOverlap;
    const int shift = previous_.isNull() ? frame.height() : overlapShift(previous_, frame);
    if (shift == 0) return Append::Unchanged;
    if (shift < 0) return Append::NoOverlap;
    if (qint64(height_ + shift) * frame.width() > 70'000'000 || height_ + shift > 30'000) return Append::Limit;
    strips_.append(shift == frame.height() ? frame : frame.copy(0, frame.height() - shift, frame.width(), shift));
    height_ += shift;
    previous_ = frame;
    return Append::Added;
}

QImage LongImage::image() const
{
    if (strips_.isEmpty()) return {};
    QImage result(previous_.width(), height_, QImage::Format_RGB32);
    if (result.isNull()) return {};
    QPainter painter(&result);
    int y = 0;
    for (const auto& strip : strips_) {
        painter.drawImage(0, y, strip);
        y += strip.height();
    }
    return result;
}

AviRecording::AviRecording(const QString& path, QSize size, int fps)
    : file_(path), size_(size), fps_(fps)
{
    if (size_.isEmpty() || qint64(size_.width()) * size_.height() > 70'000'000
        || size_.width() > 32767 || size_.height() > 32767 || fps_ <= 0
        || !file_.open(QIODevice::WriteOnly)) return;
    tag("RIFF");
    riffSize_ = file_.pos();
    number(0);
    tag("AVI ");
    qint64 header = 0;
    list("hdrl", header);
    tag("avih"); number(56);
    number(1'000'000 / fps_); number(0); number(0); number(0x10);
    frameOffset_ = file_.pos();
    number(0); number(0); number(1); number(0);
    number(size_.width()); number(size_.height());
    for (int i = 0; i < 4; ++i) number(0);
    qint64 stream = 0;
    list("strl", stream);
    tag("strh"); number(56); tag("vids"); tag("MJPG");
    number(0); small(0); small(0); number(0);
    number(1); number(fps_); number(0);
    streamFrames_ = file_.pos();
    number(0); number(0); number(0xffffffff); number(0);
    small(0); small(0); small(size_.width()); small(size_.height());
    tag("strf"); number(40); number(40); number(size_.width()); number(size_.height());
    small(1); small(24); tag("MJPG");
    number(size_.width() * size_.height() * 3);
    for (int i = 0; i < 4; ++i) number(0);
    patch(stream, quint32(file_.pos() - stream - 4));
    patch(header, quint32(file_.pos() - header - 4));
    list("movi", movieSize_);
}

bool AviRecording::add(const QImage& frame, int count)
{
    if (!isOpen() || failed_ || frame.size() != size_ || count < 1) return false;
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    if (!frame.save(&buffer, "JPEG", 80)) return false;
    largest_ = qMax(largest_, quint32(jpeg.size()));
    if (file_.pos() + qint64(count) * (jpeg.size() + 25) + index_.size() * 16 > 1'900'000'000) return false;
    for (int i = 0; i < count; ++i) {
        index_.append({quint32(file_.pos() - movieSize_ - 4), quint32(jpeg.size())});
        tag("00dc");
        number(quint32(jpeg.size()));
        failed_ = failed_ || file_.write(jpeg) != jpeg.size();
        if (jpeg.size() % 2) failed_ = failed_ || !file_.putChar('\0');
    }
    return !failed_;
}

bool AviRecording::finish()
{
    if (!isOpen() || index_.isEmpty() || failed_) return false;
    patch(movieSize_, quint32(file_.pos() - movieSize_ - 4));
    tag("idx1");
    number(quint32(index_.size() * 16));
    for (const auto& entry : index_) {
        tag("00dc"); number(0x10); number(entry.first); number(entry.second);
    }
    patch(riffSize_, quint32(file_.pos() - 8));
    patch(frameOffset_, quint32(index_.size()));
    patch(frameOffset_ + 12, largest_);
    patch(streamFrames_, quint32(index_.size()));
    patch(streamFrames_ + 4, largest_);
    return !failed_ && file_.commit();
}

void AviRecording::tag(const char* bytes)
{
    failed_ = failed_ || file_.write(bytes, 4) != 4;
}

void AviRecording::number(quint32 value)
{
    const auto converted = qToLittleEndian(value);
    failed_ = failed_ || file_.write(reinterpret_cast<const char*>(&converted), sizeof(converted)) != sizeof(converted);
}

void AviRecording::small(quint16 value)
{
    const auto converted = qToLittleEndian(value);
    failed_ = failed_ || file_.write(reinterpret_cast<const char*>(&converted), sizeof(converted)) != sizeof(converted);
}

void AviRecording::patch(qint64 offset, quint32 value)
{
    const auto end = file_.pos();
    failed_ = failed_ || !file_.seek(offset);
    number(value);
    failed_ = failed_ || !file_.seek(end);
}

void AviRecording::list(const char* type, qint64& sizeOffset)
{
    tag("LIST");
    sizeOffset = file_.pos();
    number(0);
    tag(type);
}
