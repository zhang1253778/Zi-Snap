#include "capture_media.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

struct FrameMatch
{
    int shift;
    int footerRows = 0;
};

struct StationaryMargins
{
    int top = 0;
    int bottom = 0;
    bool identical = false;
};

StationaryMargins findStationaryMargins(const QImage& a, const QImage& b, int width, int height)
{
    const auto stationary = [&](int y) {
        const auto* first = a.constScanLine(y);
        const auto* second = b.constScanLine(y);
        int difference = 0;
        for (int x = 0; x < width; ++x) difference += std::abs(int(first[x]) - int(second[x]));
        return difference <= width;
    };
    int top = 0;
    while (top < height && stationary(top)) ++top;
    if (top == height) return {height, height, true};
    int bottom = height;
    while (bottom > top && stationary(bottom - 1)) --bottom;
    // Thin coincidental matches at a viewport edge are unlikely to be fixed UI.
    if (top < 6) top = 0;
    if (height - bottom < 6) bottom = height;
    return {top, bottom, false};
}

std::vector<int> selectSampleColumns(const QImage& a, const QImage& b, int width, int top, int body)
{
    // Identify columns that actually changed between frames so static sidebars or
    // fixed scrollbar tracks do not dilute or distort the overlap score.
    std::vector<int> colDiff(size_t(width), 0);
    const int probeRows = qMin(body, 64);
    for (int row = 0; row < probeRows; ++row) {
        const int y = top + ((2 * row + 1) * body) / (2 * probeRows);
        const auto* first = a.constScanLine(y);
        const auto* second = b.constScanLine(y);
        for (int x = 0; x < width; ++x) colDiff[size_t(x)] += std::abs(int(first[x]) - int(second[x]));
    }
    std::vector<int> activeCols;
    activeCols.reserve(size_t(width));
    const int activeThreshold = (probeRows * 3) / 2;
    for (int x = 0; x < width; ++x) {
        if (colDiff[size_t(x)] > activeThreshold) activeCols.push_back(x);
    }
    if (int(activeCols.size()) < qMax(4, width / 6)) {
        activeCols.clear();
        for (int x = 0; x < width; ++x) activeCols.push_back(x);
    }
    std::vector<int> sampleCols;
    const int targetCols = qMin<int>(32, int(activeCols.size()));
    sampleCols.reserve(size_t(targetCols));
    for (int i = 0; i < targetCols; ++i) {
        const size_t idx = size_t(((2 * i + 1) * int(activeCols.size())) / (2 * targetCols));
        sampleCols.push_back(activeCols[idx]);
    }
    return sampleCols;
}

FrameMatch matchFrames(const QImage& previous, const QImage& next)
{
    const int height = next.height();
    const int width = qMin(112, next.width());
    if (width <= 0 || height <= 0) return {-1};
    const auto gray = [width, height](const QImage& image) {
        return image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_Grayscale8);
    };
    const auto a = gray(previous);
    const auto b = gray(next);

    const auto margins = findStationaryMargins(a, b, width, height);
    if (margins.identical) return {0};
    const int top = margins.top;
    const int bottom = margins.bottom;
    const int body = bottom - top;
    const int minOverlap = qMax(24, body / 4);
    if (body <= minOverlap) return {-1};

    const auto sampleCols = selectSampleColumns(a, b, width, top, body);
    const size_t colCount = sampleCols.size();
    const size_t keepCols = colCount >= 8 ? qMax<size_t>(4, (colCount * 85) / 100) : colCount;
    std::vector<int> colErrors(colCount, 0);
    std::vector<int> colMin(colCount, 255);
    std::vector<int> colMax(colCount, 0);

    const auto score = [&](int shift, int maxRows) -> qreal {
        const int overlap = body - shift;
        const int rows = qMin(overlap, maxRows);
        std::fill(colErrors.begin(), colErrors.end(), 0);
        std::fill(colMin.begin(), colMin.end(), 255);
        std::fill(colMax.begin(), colMax.end(), 0);
        for (int row = 0; row < rows; ++row) {
            const int y = top + ((2 * row + 1) * overlap) / (2 * rows);
            const auto* first = a.constScanLine(y + shift);
            const auto* second = b.constScanLine(y);
            for (size_t c = 0; c < colCount; ++c) {
                const int x = sampleCols[c];
                const int v1 = int(first[x]);
                const int v2 = int(second[x]);
                colErrors[c] += std::abs(v1 - v2);
                colMin[c] = qMin(colMin[c], v1);
                colMax[c] = qMax(colMax[c], v1);
            }
        }
        int maxVerticalRange = 0;
        for (size_t c = 0; c < colCount; ++c) maxVerticalRange = qMax(maxVerticalRange, colMax[c] - colMin[c]);
        if (maxVerticalRange < 12) return 255.0;
        // Trim the worst ~15% of columns so a moving scrollbar thumb or blinking cursor
        // cannot break an otherwise exact overlap match.
        if (keepCols < colCount) {
            std::nth_element(colErrors.begin(), colErrors.begin() + ptrdiff_t(keepCols), colErrors.end());
        }
        qint64 total = 0;
        for (size_t c = 0; c < keepCols; ++c) total += colErrors[c];
        return qreal(total) / qreal(keepCols * size_t(rows));
    };

    int best = -1;
    qreal lowest = 255;
    qreal secondLowest = 255;
    for (int shift = 1; shift <= body - minOverlap; ++shift) {
        const auto error = score(shift, 36);
        if (error < lowest) {
            secondLowest = lowest;
            lowest = error;
            best = shift;
        } else {
            secondLowest = qMin(secondLowest, error);
        }
    }
    if (best < 1 || lowest >= 10 || secondLowest - lowest < 0.75 || score(best, 192) >= 10) return {-1};
    return {best, height - bottom};
}

} // namespace

LongImage::Append LongImage::append(const QImage& frame)
{
    if (frame.isNull() || (!previous_.isNull() && frame.size() != previous_.size())) return Append::NoOverlap;
    const auto [shift, footerRows] = previous_.isNull() ? FrameMatch{frame.height()} : matchFrames(previous_, frame);
    if (shift == 0) return Append::Unchanged;
    if (shift < 0) return Append::NoOverlap;
    if (qint64(height_ + shift) * frame.width() > 70'000'000 || height_ + shift > 30'000) return Append::Limit;
    if (!previous_.isNull()) undo_ = Snapshot{strips_, previous_, height_};
    // Replace the previous fixed footer with the new content and a single copy of the footer.
    for (int remaining = footerRows; remaining > 0;) {
        const int rows = strips_.last().height();
        if (remaining < rows) {
            strips_.last() = strips_.last().copy(0, 0, frame.width(), rows - remaining);
            break;
        }
        remaining -= rows;
        strips_.removeLast();
    }
    const int appendedRows = shift + footerRows;
    strips_.append(shift == frame.height() ? frame
                                         : frame.copy(0, frame.height() - appendedRows, frame.width(), appendedRows));
    height_ += shift;
    previous_ = frame;
    return Append::Added;
}

void LongImage::undo()
{
    strips_ = std::move(undo_->strips);
    previous_ = std::move(undo_->previous);
    height_ = undo_->height;
    undo_.reset();
}

void LongImage::clear()
{
    strips_.clear();
    previous_ = {};
    height_ = 0;
    undo_.reset();
}

QImage LongImage::image(QSize bounds) const
{
    if (strips_.isEmpty()) return {};
    const QSize size(previous_.width(), height_);
    QSize target = bounds.isEmpty() ? size : size.scaled(bounds, Qt::KeepAspectRatio).boundedTo(size);
    target = target.expandedTo(QSize(1, 1));
    QImage result(target, QImage::Format_RGB32);
    if (result.isNull()) return {};
    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.scale(qreal(target.width()) / size.width(), qreal(target.height()) / size.height());
    int y = 0;
    for (const auto& strip : strips_) {
        painter.drawImage(QRect(0, y, strip.width(), strip.height()), strip, strip.rect());
        y += strip.height();
    }
    painter.end();
    if (bounds.isEmpty()) result.setDevicePixelRatio(strips_.first().devicePixelRatio());
    return result;
}
