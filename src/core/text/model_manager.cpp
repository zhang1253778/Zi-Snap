#include "model_manager.h"
#include "offline_translation.h"
#include "ppocr_engine.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

#include <mutex>

namespace {

const auto modelDirKey = QStringLiteral("plugins/modelDirectory");

std::mutex& settingsMutex()
{
    static std::mutex mutex;
    return mutex;
}

QString normalizedAbsolutePath(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

bool isSameOrSubpath(const QString& candidate, const QString& base)
{
    if (candidate.isEmpty() || base.isEmpty()) return false;
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    if (candidate.compare(base, cs) == 0) return true;
    const QString prefix = base.endsWith(u'/') ? base : (base + u'/');
    return candidate.startsWith(prefix, cs);
}

QStringList scanTrainedData(const QString& dirPath)
{
    QStringList langs;
    QDir dir(dirPath);
    if (!dir.exists()) return langs;
    const auto files = dir.entryList({QStringLiteral("*.traineddata")}, QDir::Files | QDir::NoSymLinks, QDir::Name);
    for (const auto& file : files) {
        const QString stem = QFileInfo(file).completeBaseName();
        if (!stem.isEmpty() && stem != QStringLiteral("osd") && !langs.contains(stem)) {
            langs.append(stem);
        }
    }
    return langs;
}

bool copyDirectoryRecursively(const QString& sourceDir, const QString& destDir, QString* error)
{
    QDir src(sourceDir);
    if (!src.exists()) return true;
    if (!QDir().mkpath(destDir)) {
        if (error) *error = QStringLiteral("无法创建目标子目录：%1").arg(destDir);
        return false;
    }
    const auto entries = src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const auto& entry : entries) {
        if (entry.isSymLink()) continue;
        const QString dest = QDir(destDir).filePath(entry.fileName());
        if (entry.isDir()) {
            if (!copyDirectoryRecursively(entry.absoluteFilePath(), dest, error)) return false;
        } else {
            if (QFile::exists(dest)) continue;
            if (!QFile::copy(entry.absoluteFilePath(), dest)) {
                if (error) *error = QStringLiteral("迁移模型文件失败：%1").arg(entry.fileName());
                return false;
            }
        }
    }
    return true;
}

} // namespace

std::shared_mutex& ModelManager::storageMutex()
{
    static std::shared_mutex mutex;
    return mutex;
}

QString ModelManager::defaultDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(base).filePath(QStringLiteral("models"));
}

QString ModelManager::directory()
{
    std::lock_guard<std::mutex> lock(settingsMutex());
    const QString stored = QSettings().value(modelDirKey).toString().trimmed();
    return stored.isEmpty() ? defaultDirectory() : stored;
}

bool ModelManager::setDirectory(const QString& path)
{
    const QString clean = QDir::cleanPath(path.trimmed());
    if (clean.isEmpty()) return false;
    if (!QDir().mkpath(clean)) return false;
    std::lock_guard<std::mutex> lock(settingsMutex());
    QSettings settings;
    settings.setValue(modelDirKey, clean);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool ModelManager::migrateDirectory(const QString& targetPath, QString* error)
{
    const QString cleanTarget = QDir::cleanPath(targetPath.trimmed());
    if (cleanTarget.isEmpty()) {
        if (error) *error = QStringLiteral("目标目录无效。");
        return false;
    }

    std::unique_lock<std::shared_mutex> storageLock(storageMutex());
    const QString current = QDir::cleanPath(directory());
    const QString absCurrent = normalizedAbsolutePath(current);
    const QString absTarget = normalizedAbsolutePath(cleanTarget);
    if (absTarget == absCurrent) return setDirectory(cleanTarget);
    if (isSameOrSubpath(absTarget, absCurrent)) {
        if (error) *error = QStringLiteral("目标目录不能位于当前模型目录内部。");
        return false;
    }
    if (!QDir().mkpath(cleanTarget)) {
        if (error) *error = QStringLiteral("无法创建目标目录。");
        return false;
    }

    PpOcrEngine::release();
    OfflineTranslation::release();
    if (!copyDirectoryRecursively(current, cleanTarget, error)) {
        return false;
    }
    return setDirectory(cleanTarget);
}

int ModelManager::cleanupStaleTempFiles()
{
    std::unique_lock<std::shared_mutex> storageLock(storageMutex());
    const QString root = directory();
    if (!QDir(root).exists()) return 0;

    int removed = 0;
    QStringList staleDirs;
    QStringList staleFiles;
    QDirIterator it(root, QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo info(path);
        const QString name = info.fileName();
        if (info.isDir() && name == QLatin1String("_pkg")) {
            staleDirs.append(path);
        } else if (info.isFile()
                   && (name.endsWith(QLatin1String(".part"))
                       || name.endsWith(QLatin1String(".tmp"))
                       || name.endsWith(QLatin1String(".staging")))) {
            staleFiles.append(path);
        }
    }
    for (const auto& dirPath : staleDirs) {
        if (QDir(dirPath).exists() && QDir(dirPath).removeRecursively()) ++removed;
    }
    for (const auto& filePath : staleFiles) {
        if (QFile::exists(filePath) && QFile::remove(filePath)) ++removed;
    }
    return removed;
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
#if defined(Q_OS_MACOS)
    const auto candidates = {"/opt/homebrew/share/tessdata", "/usr/local/share/tessdata"};
#elif defined(Q_OS_LINUX)
    const auto candidates = {
        "/usr/share/tesseract-ocr/5/tessdata",
        "/usr/share/tesseract-ocr/4.00/tessdata",
        "/usr/share/tessdata",
        "/usr/local/share/tessdata",
    };
#else
    const auto candidates = {"C:/Program Files/Tesseract-OCR/tessdata"};
#endif
    for (const auto* candidate : candidates) {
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
#elif defined(Q_OS_WIN)
    list.append({
        QStringLiteral("windows-ocr"),
        QStringLiteral("Windows 系统文字识别"),
        QStringLiteral("使用 Windows 原生离线 OCR 引擎，支持系统已安装的语言包。"),
        true,
        {QStringLiteral("系统内置")},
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
