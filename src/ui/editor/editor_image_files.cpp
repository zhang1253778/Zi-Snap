#include "editor_image_files.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

namespace {

constexpr auto outputKind = CaptureOutputKind::Screenshot;

void configureDestination(QFileDialog& dialog, const QString& filter, const QString& suffix, const CaptureOutputSettings& output)
{
    dialog.setAttribute(Qt::WA_DeleteOnClose);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter(filter);
    dialog.selectFile(CaptureOutput::suggestedPath(outputKind, output, suffix));
}

class ImageSaveDialog final : public QFileDialog
{
public:
    ImageSaveDialog(QWidget& owner, const QString& title) : QFileDialog(&owner, title)
    {
        setOption(QFileDialog::DontUseNativeDialog);
    }

protected:
    void accept() override
    {
        const auto path = selectedFiles().value(0);
        if (!path.isEmpty() && !QFileInfo(path).isDir()) {
            const auto destination = ImageIO::pathForSaveFilter(path, selectedNameFilter());
            // QFileDialog must check for overwrite against the final file name.
            if (destination != path) selectFile(destination);
        }
        QFileDialog::accept();
    }
};

}

QStringList EditorImageFiles::localPaths(const QMimeData& mime)
{
    QStringList paths;
    for (const auto& url : mime.urls()) {
        if (url.isLocalFile()) paths.append(url.toLocalFile());
    }
    return paths;
}

void EditorImageFiles::choose(QWidget& owner, std::function<void(const QStringList&)> selected)
{
    auto* dialog = new QFileDialog(&owner, QStringLiteral("添加图片"), screenshotDirectory());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFiles);
    dialog->setNameFilter(ImageIO::openFilter());
    QObject::connect(dialog, &QFileDialog::filesSelected, &owner, std::move(selected));
    dialog->open();
}

void EditorImageFiles::chooseSingle(QWidget& owner, const QString& title, std::function<void(const QString&)> selected)
{
    auto* dialog = new QFileDialog(&owner, title, screenshotDirectory());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setNameFilter(ImageIO::openFilter());
    QObject::connect(dialog, &QFileDialog::fileSelected, &owner, std::move(selected));
    dialog->open();
}

QFileDialog* EditorImageFiles::imageSaveDialog(QWidget& owner, const QString& title, const CaptureOutputSettings& output)
{
    auto* dialog = new ImageSaveDialog(owner, title);
    configureDestination(*dialog, ImageIO::saveFilter(), QStringLiteral("png"), output);
    return dialog;
}

void EditorImageFiles::saveImage(QWidget& owner, std::function<QImage()> render, bool applyScreenshotRadius,
                                 std::function<void(bool)> completed)
{
    auto* dialog = imageSaveDialog(owner, QStringLiteral("保存图片"), CapturePreferences::currentOutput(outputKind));
    QObject::connect(dialog, &QFileDialog::fileSelected, &owner,
        [render = std::move(render), applyScreenshotRadius, completed = std::move(completed)](const QString& path) {
            const auto preferences = CapturePreferences::current();
            const bool saved = ExportService::saveImage(
                path, render(), preferences,
                {.cornerRadius = applyScreenshotRadius ? preferences.screenshotCornerRadius : 0});
            if (completed) completed(saved);
        });
    dialog->open();
}

void EditorImageFiles::chooseDestination(QWidget& owner, const QString& title, const QString& filter, const QString& suffix,
                                        std::function<void(const QString&)> selected)
{
    auto* dialog = new QFileDialog(&owner, title);
    configureDestination(*dialog, filter, suffix, CapturePreferences::currentOutput(outputKind));
    dialog->setDefaultSuffix(suffix);
    QObject::connect(dialog, &QFileDialog::fileSelected, &owner, std::move(selected));
    dialog->open();
}
