#pragma once

#include <QImage>
#include <QString>

namespace RecordingThumbnail {

QImage read(const QString& path, QSize pixelLimit);

}
