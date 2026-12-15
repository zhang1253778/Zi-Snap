#include "platform/ocr_backend.h"
#include "model_manager.h"

#include <QBuffer>
#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

namespace {

struct TesseractProbe
{
    QString program;
    QString language;
    QString tessdataDir;
    QString error;
};

QString customTessdataDir()
{
    const QString dir = ModelManager::directory();
    if (dir.isEmpty()) return {};
    const QDir custom(dir);
    if (!custom.exists()) return {};
    if (custom.entryList({QStringLiteral("*.traineddata")}, QDir::Files).isEmpty()) return {};
    return custom.absolutePath();
}

QString waitForProbe(QProcess& process, const QString& operation, int timeoutMs)
{
    if (!process.waitForFinished(timeoutMs)) {
        if (process.error() == QProcess::Timedout) {
            process.kill();
            process.waitForFinished(1000);
            return QStringLiteral("%1超时。").arg(operation);
        }
        return QStringLiteral("无法启动 Tesseract OCR。%1").arg(process.errorString());
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const auto detail = QString::fromUtf8(process.readAllStandardError()).trimmed().left(700);
        return QStringLiteral("%1失败。%2").arg(operation, detail);
    }
    return {};
}

TesseractProbe probeTesseract()
{
    const auto program = QStandardPaths::findExecutable(QStringLiteral("tesseract"));
    if (program.isEmpty()) {
        return {.error = QStringLiteral("未找到 Tesseract OCR。请将 tesseract 加入 PATH 后重启 Zi-Snap。")};
    }
    const QString tessdataDir = customTessdataDir();
    QStringList probeArgs;
    if (!tessdataDir.isEmpty()) probeArgs << QStringLiteral("--tessdata-dir") << tessdataDir;
    probeArgs << QStringLiteral("--list-langs");
    QProcess process;
    process.start(program, probeArgs);
    const auto error = waitForProbe(process, QStringLiteral("读取 Tesseract 语言包列表（tessdata）"), 1500);
    if (!error.isEmpty()) return {.error = error};
    const auto output = QString::fromUtf8(process.readAllStandardOutput());
    QStringList languages;
    if (!output.startsWith(QStringLiteral("List of available languages"))) {
        return {.error = QStringLiteral("Tesseract 未返回识别语言列表。")};
    }
    for (const auto& line : output.section(u'\n', 1).split(u'\n', Qt::SkipEmptyParts)) {
        const auto language = line.trimmed();
        if (!language.isEmpty() && language != QStringLiteral("osd")) languages.append(language);
    }
    if (languages.isEmpty()) {
        return {.error = QStringLiteral("缺少可用的 Tesseract 识别语言包（tessdata）。")};
    }
    QStringList selected;
    for (const auto& language : {QStringLiteral("chi_sim"), QStringLiteral("eng"), QStringLiteral("jpn")}) {
        if (languages.contains(language)) selected.append(language);
    }
    return {program, selected.isEmpty() ? languages.first() : selected.join(u'+'), tessdataDir, {}};
}

class TesseractBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Tesseract; }
    QString unavailableReason() const override;
    TextRecognition recognize(const QImage& image) const override;
};

QString TesseractBackend::unavailableReason() const
{
    const auto [program, language, tessdataDir, error] = probeTesseract();
    if (!error.isEmpty()) return error;

    // The CLI initializes the requested models before printing its parameters.
    QStringList args;
    if (!tessdataDir.isEmpty()) args << QStringLiteral("--tessdata-dir") << tessdataDir;
    args << QStringLiteral("--print-parameters") << QStringLiteral("-l") << language;
    QProcess process;
    process.setStandardOutputFile(QProcess::nullDevice());
    process.start(program, args);
    return waitForProbe(process, QStringLiteral("加载 Tesseract 语言模型（tessdata）"), 5000);
}

TextRecognition TesseractBackend::recognize(const QImage& image) const
{
    const auto [program, language, tessdataDir, error] = probeTesseract();
    if (!error.isEmpty()) return {.error = error};
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG")) return {.error = QStringLiteral("无法转换 OCR 图片。")};
    QStringList args;
    if (!tessdataDir.isEmpty()) args << QStringLiteral("--tessdata-dir") << tessdataDir;
    args << QStringLiteral("stdin") << QStringLiteral("stdout") << QStringLiteral("-l") << language;
    QProcess worker;
    worker.start(program, args);
    if (!worker.waitForStarted(5000)) return {.error = QStringLiteral("无法启动 Tesseract OCR。")};
    worker.write(png);
    worker.closeWriteChannel();
    if (!worker.waitForFinished(30000)) {
        worker.kill();
        worker.waitForFinished(2000);
        return {.error = QStringLiteral("OCR 识别超时。")};
    }
    if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0) {
        const QString error = QString::fromUtf8(worker.readAllStandardError()).trimmed().left(700);
        return {.error = error.isEmpty() ? QStringLiteral("Tesseract OCR 识别失败。") : error};
    }
    return {.text = QString::fromUtf8(worker.readAllStandardOutput()).trimmed()};
}

} // namespace

const OcrBackend& tesseractOcrBackend()
{
    static const TesseractBackend backend;
    return backend;
}
