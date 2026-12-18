#pragma once

#include <QImage>
#include <QStringList>

#include <functional>

class QFileDialog;
class QMimeData;
class QWidget;
struct CaptureOutputSettings;

namespace EditorImageFiles {

QStringList localPaths(const QMimeData& mime);
void choose(QWidget& owner, std::function<void(const QStringList&)> selected);
QFileDialog* imageSaveDialog(QWidget& owner, const QString& title, const CaptureOutputSettings& output);
QFileDialog* saveImage(QWidget& owner, std::function<QImage()> render, bool applyScreenshotRadius,
               std::function<void(bool)> completed = {});
void chooseDestination(QWidget& owner, const QString& title, const QString& filter, const QString& suffix,
          std::function<void(const QString&)> selected);

} // namespace EditorImageFiles
