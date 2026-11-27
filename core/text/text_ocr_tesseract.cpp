#include "text_recognition.h"

#include <QBuffer>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

TextRecognition recognizeWithTesseract(const QImage& image)
{
    const auto program = QStandardPaths::findExecutable(QStringLiteral("tesseract"));
    if (program.isEmpty()) {
        return {.error = QStringLiteral("未找到 Tesseract OCR。请将 tesseract 加入 PATH 后重启 Zi-Snap。")};
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG")) return {.error = QStringLiteral("无法转换 OCR 图片。")};
    QProcess languages;
    languages.start(program, {QStringLiteral("--list-langs")});
    QStringList arguments{QStringLiteral("stdin"), QStringLiteral("stdout")};
    if (languages.waitForFinished(4000)) {
        const auto available = languages.readAllStandardOutput().simplified().split(' ');
        QStringList selected;
        for (const auto* language : {"chi_sim", "eng", "jpn"}) {
            if (available.contains(QByteArray(language))) selected.append(QString::fromLatin1(language));
        }
        if (!selected.isEmpty()) arguments << QStringLiteral("-l") << selected.join(u'+');
    } else {
        languages.kill();
        languages.waitForFinished(1000);
    }
    QProcess worker;
    worker.start(program, arguments);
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
