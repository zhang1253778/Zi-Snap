#include "document_merge.h"

#include "coordinate_mapper.h"

#include <QPainter>

#include <algorithm>
#include <functional>

void DocumentMerge::remove(QList<int> rows)
{
    std::ranges::sort(rows, std::greater{});
    for (const int row : rows) pages_.removeAt(row);
}

// Adapted from SnowAir ImageEditMerge::renderPage (Apache-2.0).
QSize DocumentMerge::pageSize(QSize source, const Options& options)
{
    const auto requested = options.pageSize;
    return {qBound(1, requested.width() ? requested.width() : source.width(), maximumPageDimension),
            qBound(1, requested.height() ? requested.height() : source.height(), maximumPageDimension)};
}

QRectF DocumentMerge::imageRect(QSize source, QSize page, const Options& options)
{
    const QSizeF inner(qMax(1, page.width() - options.margin * 2), qMax(1, page.height() - options.margin * 2));
    QSizeF size(source);
    if (!options.pageSize.isNull() || size.width() > inner.width() || size.height() > inner.height()) {
        size.scale(inner, Qt::KeepAspectRatio);
    }
    QRectF result(QPointF{}, size);
    result.moveCenter(QRectF(QPointF{}, page).center());
    return result;
}

QImage DocumentMerge::renderPage(const QImage& image, QSize source, const Options& options, QSize previewLimit)
{
    const auto page = pageSize(source, options);
    const auto size = previewLimit.isEmpty() ? page : page.scaled(previewLimit, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    QImage output(size, QImage::Format_RGB32);
    if (output.isNull()) return {};
    output.fill(Qt::white);
    QPainter painter(&output);
    painter.fillRect(output.rect(), options.background);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto toOutput = CoordinateMapper::between(QRectF(QPointF{}, page), QRectF(output.rect()));
    painter.drawImage(toOutput.mapRect(imageRect(source, page, options)), image, image.rect());
    return output;
}
