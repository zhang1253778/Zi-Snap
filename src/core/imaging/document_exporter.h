#pragma once

#include "document_merge.h"

#include <array>

namespace DocumentExporter {

enum class Format { Pdf, Pptx };
struct FormatInfo { Format id; QString label; QString suffix; };
const std::array<FormatInfo, 2>& formats();
QString write(const QString& path, Format format, const DocumentMerge& document, const DocumentMerge::Options& options);

} // namespace DocumentExporter
