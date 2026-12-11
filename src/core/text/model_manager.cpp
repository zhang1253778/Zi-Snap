#include "model_manager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace {

const auto modelDirKey = QStringLiteral("plugins/modelDirectory");

QStringList scanTrainedData(const QString& dirPath)
{
    QStringList langs;
    QDir dir(dirPath);
    if (!dir.exists()) return langs;
    const auto files = dir.entryList({QStringLiteral("*.traineddata")}, QDir::Files, QDir::Name);
    for (const auto& file : files) {
        const QString stem = QFileInfo(file).completeBaseName();
        if (!stem.isEmpty() && stem != QStringLiteral("osd") && !langs.contains(stem)) {
            langs.append(stem);
        }
    }
    return langs;
}

} // namespace

QString ModelManager::defaultDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(base).filePath(QStringLiteral("models"));
}

QString ModelManager::directory()
{
    const QString stored = QSettings().value(modelDirKey).toString().trimmed();
    return stored.isEmpty() ? defaultDirectory() : stored;
}

bool ModelManager::setDirectory(const QString& path)
{
    const QString clean = QDir::cleanPath(path.trimmed());
    if (clean.isEmpty()) return false;
    if (!QDir().mkpath(clean)) return false;
    QSettings settings;
    settings.setValue(modelDirKey, clean);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool ModelManager::migrateDirectory(const QString& targetPath, QString* error)
{
    const QString cleanTarget = QDir::cleanPath(targetPath.trimmed());
    const QString current = QDir::cleanPath(directory());
    if (cleanTarget.isEmpty()) {
        if (error) *error = QStringLiteral("目标目录无效。");
        return false;
    }
    if (cleanTarget == current) return setDirectory(cleanTarget);
    if (!QDir().mkpath(cleanTarget)) {
        if (error) *error = QStringLiteral("无法创建目标目录。");
        return false;
    }

    QDir src(current);
    if (src.exists()) {
        const auto entries = src.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
        for (const auto& entry : entries) {
            const QString dest = QDir(cleanTarget).filePath(entry.fileName());
            if (QFile::exists(dest)) continue;
            if (!QFile::copy(entry.absoluteFilePath(), dest)) {
                if (error) *error = QStringLiteral("迁移模型文件失败：%1").arg(entry.fileName());
                return false;
            }
        }
    }
    return setDirectory(cleanTarget);
}

QStringList ModelManager::installedTesseractLanguages()
{
    QStringList langs = scanTrainedData(directory());
    const QString tessPrefix = qEnvironmentVariable("TESSDATA_PREFIX");
    if (!tessPrefix.isEmpty()) {
        for (const auto& lang : scanTrainedData(tessPrefix)) {
            if (!langs.contains(lang)) langs.append(lang);
        }
    }
    for (const auto* candidate : {"/opt/homebrew/share/tessdata", "/usr/local/share/tessdata"}) {
        for (const auto& lang : scanTrainedData(QString::fromLatin1(candidate))) {
            if (!langs.contains(lang)) langs.append(lang);
        }
    }
    return langs;
}

QList<ModelComponentInfo> ModelManager::components()
{
    QList<ModelComponentInfo> list;
#ifdef Q_OS_MACOS
    list.append({
        QStringLiteral("vision-ocr"),
        QStringLiteral("Apple Vision 文字识别"),
        QStringLiteral("使用 macOS 系统原生离线神经网络文字识别，开箱即用，无需额外下载模型。"),
        true,
        {QStringLiteral("系统内置"), QStringLiteral("中英日韩")},
    });
#endif
    const auto tessLangs = installedTesseractLanguages();
    list.append({
        QStringLiteral("tesseract-ocr"),
        QStringLiteral("Tesseract 文字识别语言包"),
        QStringLiteral("扫描自定义组件目录与系统 tessdata 中的 .traineddata 模型文件。"),
        !tessLangs.isEmpty(),
        tessLangs.isEmpty() ? QStringList{} : tessLangs.mid(0, 6),
    });
    return list;
}
