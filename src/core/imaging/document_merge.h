#pragma once

#include "image_io.h"

#include <QColor>
#include <QRectF>

class DocumentMerge
{
public:
    struct Options {
        QSize pageSize{0, 0}; // Zero uses the corresponding image dimension.
        int margin = 0;
        QColor background = Qt::white;
        int quality = 100;
    };

    static constexpr int maximumPageDimension = 10000;
    static constexpr int maximumMargin = 400;

    const QList<ImageIO::FileImage>& pages() const { return pages_; }
    void append(QList<ImageIO::FileImage> pages) { pages_.append(std::move(pages)); }
    void move(qsizetype source, qsizetype destination) { pages_.move(source, destination); }
    void remove(QList<int> rows);
    static QSize pageSize(QSize source, const Options& options);
    static QRectF imageRect(QSize source, QSize page, const Options& options);
    static QImage renderPage(const QImage& image, QSize source, const Options& options, QSize previewLimit = {});

private:
    QList<ImageIO::FileImage> pages_;
};
