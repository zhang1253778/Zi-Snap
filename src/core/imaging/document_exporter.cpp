#include "document_exporter.h"
#include "document_writers.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

const std::array<DocumentExporter::FormatInfo, 2>& DocumentExporter::formats()
{
    static const std::array<FormatInfo, 2> options{{
        {Format::Pdf, QStringLiteral("PDF 文档"), QStringLiteral("pdf")},
        {Format::Pptx, QStringLiteral("PowerPoint 演示文稿"), QStringLiteral("pptx")},
    }};
    return options;
}

QString DocumentExporter::write(const QString& path, Format format, const DocumentMerge& document, const DocumentMerge::Options& options)
{
    if (document.pages().isEmpty()) return QStringLiteral("请先添加图片。");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return QStringLiteral("无法打开保存位置：%1").arg(file.errorString());
    QList<DocumentWriters::Page> pages;
    pages.reserve(document.pages().size());
    for (const auto& source : document.pages()) {
        const auto image = ImageIO::read(source.path);
        if (image.isNull()) return QStringLiteral("第 %1 页无法读取：%2").arg(pages.size() + 1).arg(QFileInfo(source.path).fileName());
        const auto page = DocumentMerge::renderPage(image, image.size(), options);
        auto jpeg = ImageIO::encodeJpeg(page, options.quality);
        if (jpeg.isEmpty()) return QStringLiteral("第 %1 页无法编码为 JPEG。").arg(pages.size() + 1);
        pages.append({std::move(jpeg), page.size()});
    }
    const auto write = format == Format::Pdf ? DocumentWriters::pdf : DocumentWriters::pptx;
    if (!write(file, pages)) return QStringLiteral("无法写入文档，文件可能超出导出格式的限制。");
    if (!file.commit()) return QStringLiteral("无法保存文档：%1").arg(file.errorString());
    return {};
}
