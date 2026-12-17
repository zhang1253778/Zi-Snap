#include "offline_translation.h"

#include "model_manager.h"
#include "offline_model_downloader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>

#include <cstdlib>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

#ifdef Q_OS_WIN
#include <objbase.h>
#endif

namespace OfflineTranslation {

namespace {

const auto kGcsBase = QStringLiteral("https://storage.googleapis.com/moz-fx-translations-data--303e-prod-translations-data/");
const auto kBergamotNupkgUrl = QStringLiteral(
    "https://api.nuget.org/v3-flatcontainer/bergamottranslatorsharp/0.5.1/bergamottranslatorsharp.0.5.1.nupkg");
const auto kConfigFileName = QStringLiteral("config.intgemm8bitalpha.yml");

struct PairAssetSpec
{
    QString pairId;
    QString modelGz;
    QString lexGz;
    QString vocabGz;
    QString srcVocabGz;
    QString trgVocabGz;
};

struct PackAssetSpec
{
    OfflineTranslationPackInfo info;
    QList<PairAssetSpec> pairs;
};

PairAssetSpec pairShared(const QString& pairId, const QString& dir, const QString& stem)
{
    return {
        pairId,
        dir + QStringLiteral("/model.") + stem + QStringLiteral(".intgemm.alphas.bin.gz"),
        dir + QStringLiteral("/lex.50.50.") + stem + QStringLiteral(".s2t.bin.gz"),
        dir + QStringLiteral("/vocab.") + stem + QStringLiteral(".spm.gz"),
        {},
        {},
    };
}

PairAssetSpec pairSplit(const QString& pairId, const QString& dir, const QString& stem)
{
    return {
        pairId,
        dir + QStringLiteral("/model.") + stem + QStringLiteral(".intgemm.alphas.bin.gz"),
        dir + QStringLiteral("/lex.50.50.") + stem + QStringLiteral(".s2t.bin.gz"),
        {},
        dir + QStringLiteral("/srcvocab.") + stem + QStringLiteral(".spm.gz"),
        dir + QStringLiteral("/trgvocab.") + stem + QStringLiteral(".spm.gz"),
    };
}

const QList<PackAssetSpec>& allSpecs()
{
    static const QList<PackAssetSpec> specs{
        {{QStringLiteral("zh-en"), QStringLiteral("中英互译"), QStringLiteral("约 83MB"),
          {QStringLiteral("zh-en"), QStringLiteral("en-zh")}},
         {pairShared(QStringLiteral("zh-en"), QStringLiteral("models/zh-en/cjk_icu_base_LQeOIbF7Sbq3XA8lsRPotw/exported"), QStringLiteral("zhen")),
          pairSplit(QStringLiteral("en-zh"), QStringLiteral("models/en-zh/llmaat_finetune10M_qe8_f2_ByQcSxGXQRqGi-UTxYE43g/exported"), QStringLiteral("enzh"))}},
        {{QStringLiteral("zh-Hant"), QStringLiteral("繁英互译"), QStringLiteral("约 71MB"),
          {QStringLiteral("zh_hant-en"), QStringLiteral("en-zh_hant")}},
         {pairSplit(QStringLiteral("zh_hant-en"), QStringLiteral("models/zh_hant-en/zh_hant_openlid_zh_tw_lr0002_WJi5Ozi7SZWC6hgfD5GhTA/exported"), QStringLiteral("zh_hanten")),
          pairSplit(QStringLiteral("en-zh_hant"), QStringLiteral("models/en-zh_hant/zh_hant_llmaat_finetune10M_qe8_f2_aQ8azdOMQOSBVjBDOVDIZQ/exported"), QStringLiteral("enzh_hant"))}},
        {{QStringLiteral("ja"), QStringLiteral("日英互译"), QStringLiteral("约 81MB"),
          {QStringLiteral("ja-en"), QStringLiteral("en-ja")}},
         {pairShared(QStringLiteral("ja-en"), QStringLiteral("models/ja-en/cjk_icu_base_U4VUAW3STh-bF0Sr-dX69g/exported"), QStringLiteral("jaen")),
          pairSplit(QStringLiteral("en-ja"), QStringLiteral("models/en-ja/llmaat_finetune10M_qe8_f2_ApiGGQIwTKuF9i_k3n9Q2Q/exported"), QStringLiteral("enja"))}},
        {{QStringLiteral("ko"), QStringLiteral("韩英互译"), QStringLiteral("约 94MB"),
          {QStringLiteral("ko-en"), QStringLiteral("en-ko")}},
         {pairShared(QStringLiteral("ko-en"), QStringLiteral("models/ko-en/cjk_icu_base_BnKgBdd0Rzq87oUYN3L9-A/exported"), QStringLiteral("koen")),
          pairShared(QStringLiteral("en-ko"), QStringLiteral("models/en-ko/cjk_hplt2_Fzrv_XPwTs6KVNkktUeuOA/exported"), QStringLiteral("enko"))}},
        {{QStringLiteral("ru"), QStringLiteral("俄英互译"), QStringLiteral("约 45MB"),
          {QStringLiteral("ru-en"), QStringLiteral("en-ru")}},
         {pairShared(QStringLiteral("ru-en"), QStringLiteral("models/ru-en/spring-2024_QrcdYgbwS7e7xbhtOSdoNQ/exported"), QStringLiteral("ruen")),
          pairShared(QStringLiteral("en-ru"), QStringLiteral("models/en-ru/student_base_AYqN3ysXRp2EGkEqeaA5Rg/exported"), QStringLiteral("enru"))}},
        {{QStringLiteral("fr"), QStringLiteral("法英互译"), QStringLiteral("约 50MB"),
          {QStringLiteral("fr-en"), QStringLiteral("en-fr")}},
         {pairShared(QStringLiteral("fr-en"), QStringLiteral("models/fr-en/retrain_hr_EFgIftH_RrCyzl5gjemVNg/exported"), QStringLiteral("fren")),
          pairShared(QStringLiteral("en-fr"), QStringLiteral("models/en-fr/retrain_hr_NLIxDbE1TBGyOTI-zwZagw/exported"), QStringLiteral("enfr"))}},
        {{QStringLiteral("es"), QStringLiteral("西英互译"), QStringLiteral("约 50MB"),
          {QStringLiteral("es-en"), QStringLiteral("en-es")}},
         {pairShared(QStringLiteral("es-en"), QStringLiteral("models/es-en/retrain_hr_HbNjJ60BTwmVTbhfFxuduA/exported"), QStringLiteral("esen")),
          pairShared(QStringLiteral("en-es"), QStringLiteral("models/en-es/retrain_hr_fix_names_CUAEXUHoQum_cFqh-ZAryw/exported"), QStringLiteral("enes"))}},
        {{QStringLiteral("de"), QStringLiteral("德英互译"), QStringLiteral("约 49MB"),
          {QStringLiteral("de-en"), QStringLiteral("en-de")}},
         {pairShared(QStringLiteral("de-en"), QStringLiteral("models/de-en/retrain_hr2_WZOW24i4QJmIib61LeHfwg/exported"), QStringLiteral("deen")),
          pairShared(QStringLiteral("en-de"), QStringLiteral("models/en-de/retrain_hr_fix_names_SCgGhxUPQ2WAECHLRtzrMg/exported"), QStringLiteral("ende"))}},
    };
    return specs;
}

const PackAssetSpec* specById(const QString& packId)
{
    for (const auto& spec : allSpecs()) {
        if (spec.info.id == packId) return &spec;
    }
    return nullptr;
}

QString runtimeRid()
{
#if defined(Q_OS_MACOS) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("osx-arm64");
#elif defined(Q_OS_MACOS) && (defined(__x86_64__) || defined(_M_X64))
    return QStringLiteral("osx-x64");
#elif defined(Q_OS_WIN) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("win-arm64");
#elif defined(Q_OS_WIN) && (defined(__x86_64__) || defined(_M_X64))
    return QStringLiteral("win-x64");
#elif defined(Q_OS_LINUX) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("linux-arm64");
#elif defined(Q_OS_LINUX) && defined(__x86_64__)
    return QStringLiteral("linux-x64");
#else
    return {};
#endif
}

QString runtimeFileName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("libbergamot.dylib");
#elif defined(Q_OS_WIN)
    return QStringLiteral("bergamot.dll");
#else
    return QStringLiteral("libbergamot.so");
#endif
}

QString rootDirectory()
{
    return QDir(ModelManager::directory()).filePath(QStringLiteral("translate"));
}

QString runtimeDirectory()
{
    return QDir(rootDirectory()).filePath(QStringLiteral("runtime"));
}

QString pairConfigPath(const QString& pairId)
{
    return QDir(QDir(modelsDirectory()).filePath(pairId)).filePath(kConfigFileName);
}

QString baseLangCode(const QString& lang)
{
    const QString lower = lang.trimmed().toLower();
    if (lower == QStringLiteral("zh") || lower == QStringLiteral("zh-cn") || lower == QStringLiteral("zh-hans")) {
        return QStringLiteral("zh");
    }
    if (lower == QStringLiteral("zh-tw") || lower == QStringLiteral("zh-hant") || lower == QStringLiteral("zh_hant")) {
        return QStringLiteral("zh_hant");
    }
    return lower;
}

QString packNameForPair(const QString& pairId)
{
    for (const auto& spec : allSpecs()) {
        if (spec.info.pairIds.contains(pairId)) return spec.info.name;
    }
    return pairId;
}

bool writeConfigForPairDir(const QString& pairDir)
{
    const QDir dir(pairDir);
    QString model, lex, vocab0, vocab1, sharedVocab;
    for (const auto& entry : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
        const QString name = entry.fileName();
        if (name.startsWith(QStringLiteral("model.")) && name.endsWith(QStringLiteral(".bin"))) model = name;
        else if (name.startsWith(QStringLiteral("lex.")) && name.endsWith(QStringLiteral(".bin"))) lex = name;
        else if (name.startsWith(QStringLiteral("vocab.")) && name.endsWith(QStringLiteral(".spm"))) sharedVocab = name;
        else if (name.startsWith(QStringLiteral("srcvocab.")) && name.endsWith(QStringLiteral(".spm"))) vocab0 = name;
        else if (name.startsWith(QStringLiteral("trgvocab.")) && name.endsWith(QStringLiteral(".spm"))) vocab1 = name;
    }
    if (model.isEmpty() || lex.isEmpty()) return false;
    if (!sharedVocab.isEmpty()) vocab0 = vocab1 = sharedVocab;
    if (vocab0.isEmpty() || vocab1.isEmpty()) return false;

    QByteArray yml;
    yml += "relative-paths: true\nmodels:\n- " + model.toUtf8();
    yml += "\nvocabs:\n- " + vocab0.toUtf8();
    yml += "\n- " + vocab1.toUtf8();
    yml += "\nshortlist:\n- " + lex.toUtf8();
    yml += "\n- false\n"
           "beam-size: 1\n"
           "normalize: 1.0\n"
           "word-penalty: 0\n"
           "max-length-break: 128\n"
           "mini-batch-words: 1024\n"
           "workspace: 128\n"
           "max-length-factor: 2.0\n"
           "skip-cost: true\n"
           "cpu-threads: 0\n"
           "quiet: true\n"
           "quiet-translation: true\n"
           "gemm-precision: int8shiftAlphaAll\n"
           "alignment: soft\n";

    QFile file(dir.filePath(kConfigFileName));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return file.write(yml) == yml.size();
}

using BergInitFn = void* (*)(const char** configPaths, int numPaths);
using BergTranslateFn = char* (*)(void* translator, const char* text, bool html);
using BergFreeFn = void (*)(void* translator);

struct LoadedBergamot
{
    std::mutex mutex;
    std::unique_ptr<QLibrary> library;
    BergInitFn init = nullptr;
    BergTranslateFn translate = nullptr;
    BergFreeFn freeHandle = nullptr;
    void* handle = nullptr;
    QString key;
    QString loadedRuntimePath;

    ~LoadedBergamot();
};

LoadedBergamot& engineState()
{
    static LoadedBergamot state;
    return state;
}

void unloadLocked(LoadedBergamot& state)
{
    if (state.handle && state.freeHandle) state.freeHandle(state.handle);
    state.handle = nullptr;
    if (state.library) {
        state.library->unload();
        state.library.reset();
    }
    state.init = nullptr;
    state.translate = nullptr;
    state.freeHandle = nullptr;
    state.key.clear();
    state.loadedRuntimePath.clear();
}

LoadedBergamot::~LoadedBergamot()
{
    std::lock_guard<std::mutex> lock(mutex);
    unloadLocked(*this);
}

void freeTranslatedBuffer(char* raw)
{
    if (!raw) return;
#ifdef Q_OS_WIN
    CoTaskMemFree(raw);
#else
    std::free(raw);
#endif
}

bool acquireEngineLocked(LoadedBergamot& state, const QString& key, const QList<QByteArray>& configPaths, QString* error)
{
    const QString libPath = runtimePath();
    if (state.handle && state.key == key && state.loadedRuntimePath == libPath) {
        return true;
    }
    unloadLocked(state);

    if (!OfflineModelDownloader::verifyNativeLibraryBinary(libPath, error)) {
        return false;
    }

    const OfflineModelDownloader::ScopedDllSearchDirectory dllSearch(runtimeDirectory());
    auto lib = std::make_unique<QLibrary>(libPath);
    if (!lib->load()) {
        if (error) *error = QStringLiteral("无法加载离线翻译运行库：%1").arg(lib->errorString());
        return false;
    }
    auto initFn = reinterpret_cast<BergInitFn>(lib->resolve("translator_initialize"));
    auto translateFn = reinterpret_cast<BergTranslateFn>(lib->resolve("translator_translate"));
    auto freeFn = reinterpret_cast<BergFreeFn>(lib->resolve("translator_free"));
    if (!initFn || !translateFn || !freeFn) {
        lib->unload();
        if (error) *error = QStringLiteral("离线翻译运行库符号不完整，请重新下载语言包。");
        return false;
    }

    std::vector<const char*> cpaths;
    cpaths.reserve(size_t(configPaths.size()));
    for (const auto& path : configPaths) cpaths.push_back(path.constData());

    void* handle = initFn(cpaths.data(), int(cpaths.size()));
    if (!handle) {
        lib->unload();
        if (error) *error = QStringLiteral("离线翻译引擎初始化失败，请检查语言包文件是否完整。");
        return false;
    }

    state.library = std::move(lib);
    state.init = initFn;
    state.translate = translateFn;
    state.freeHandle = freeFn;
    state.handle = handle;
    state.key = key;
    state.loadedRuntimePath = libPath;
    return true;
}

QString translateSingleLocked(LoadedBergamot& state, const QString& input)
{
    if (input.trimmed().isEmpty()) return input;
    const QByteArray utf8 = input.toUtf8();
    char* raw = state.translate(state.handle, utf8.constData(), false);
    if (!raw) return {};
    QString translated = QString::fromUtf8(raw);
    freeTranslatedBuffer(raw);
    return translated;
}

} // namespace

const QList<OfflineTranslationPackInfo>& packs()
{
    static const QList<OfflineTranslationPackInfo> list = [] {
        QList<OfflineTranslationPackInfo> out;
        for (const auto& spec : allSpecs()) out.append(spec.info);
        return out;
    }();
    return list;
}

QString packName(const QString& packId)
{
    if (const auto* spec = specById(packId)) return spec->info.name;
    return packId;
}

bool isPlatformSupported()
{
    return !runtimeRid().isEmpty();
}

QString unsupportedReason()
{
    return QStringLiteral("当前系统架构暂未提供离线翻译预编译运行库。");
}

QString runtimePath()
{
    return QDir(runtimeDirectory()).filePath(runtimeFileName());
}

QString modelsDirectory()
{
    return QDir(rootDirectory()).filePath(QStringLiteral("models"));
}

bool isRuntimeInstalled()
{
    const QFileInfo info(runtimePath());
    return info.isFile() && info.size() > 512 * 1024;
}

bool isPackInstalled(const QString& packId)
{
    if (!isRuntimeInstalled()) return false;
    const auto* spec = specById(packId);
    if (!spec) return false;
    for (const auto& pair : spec->pairs) {
        const QFileInfo cfg(pairConfigPath(pair.pairId));
        if (!cfg.isFile() || cfg.size() <= 0) return false;
    }
    return true;
}

QStringList installedPacks()
{
    QStringList out;
    if (!isRuntimeInstalled()) return out;
    for (const auto& spec : allSpecs()) {
        if (isPackInstalled(spec.info.id)) out.append(spec.info.id);
    }
    return out;
}

bool isAnyPackInstalled()
{
    return !installedPacks().isEmpty();
}

QStringList resolvePairIds(const QString& sourceLang, const QString& targetLang)
{
    const QString s = baseLangCode(sourceLang);
    const QString t = baseLangCode(targetLang);
    if (s.isEmpty() || t.isEmpty() || s == t || s == QStringLiteral("auto") || t == QStringLiteral("auto")) {
        return {};
    }
    if (t == QStringLiteral("en")) return {s + QStringLiteral("-en")};
    if (s == QStringLiteral("en")) return {QStringLiteral("en-") + t};
    return {s + QStringLiteral("-en"), QStringLiteral("en-") + t};
}

QString missingPackMessage(const QString& sourceLang, const QString& targetLang)
{
    if (!isPlatformSupported()) return unsupportedReason();
    if (!isRuntimeInstalled()) {
        return QStringLiteral("离线翻译尚未安装，请先在「功能设置 → 识别与翻译」中下载离线翻译语言包。");
    }
    const auto pairs = resolvePairIds(sourceLang, targetLang);
    if (pairs.isEmpty()) {
        return QStringLiteral("离线翻译暂不支持该语言方向（请指定源语言与目标语言）。");
    }
    QStringList missing;
    for (const auto& pairId : pairs) {
        const QFileInfo cfg(pairConfigPath(pairId));
        if (!cfg.isFile() || cfg.size() <= 0) {
            const QString name = packNameForPair(pairId);
            if (!missing.contains(name)) missing.append(name);
        }
    }
    if (!missing.isEmpty()) {
        return QStringLiteral("缺少离线语言包（%1），请先在「功能设置 → 识别与翻译」中下载。").arg(missing.join(QStringLiteral("、")));
    }
    return {};
}

bool installPackSync(const QString& packId, const std::atomic<bool>& cancelled,
                     const std::function<void(const OfflineTranslationProgress&)>& onProgress,
                     QString* error)
{
    if (!isPlatformSupported()) {
        if (error) *error = unsupportedReason();
        return false;
    }
    const auto* spec = specById(packId);
    if (!spec) {
        if (error) *error = QStringLiteral("未知的离线翻译语言包：%1").arg(packId);
        return false;
    }
    if (isPackInstalled(packId)) {
        if (onProgress) onProgress({1.0, QStringLiteral("已安装")});
        return true;
    }

    const bool needRuntime = !isRuntimeInstalled();
    const double runtimeWeight = needRuntime ? 0.45 : 0.0;
    const double modelsWeight = 1.0 - runtimeWeight;
    double baseFraction = 0.0;

    if (needRuntime) {
        const QString rDir = runtimeDirectory();
        const QString tmpDir = QDir(rDir).filePath(QStringLiteral("_pkg"));
        QDir(tmpDir).removeRecursively();
        QDir().mkpath(tmpDir);
        const QString nupkgPath = QDir(tmpDir).filePath(QStringLiteral("bergamot.nupkg"));

        if (onProgress) onProgress({0.0, QStringLiteral("正在下载离线翻译引擎…")});
        const bool downloaded = OfflineModelDownloader::downloadFile(
            kBergamotNupkgUrl,
            nupkgPath,
            cancelled,
            [&](qint64 got, qint64 total) {
                if (!onProgress) return;
                const double part = total > 0 ? double(got) / double(total) : 0.0;
                const int pct = total > 0 ? qBound(0, qRound(part * 100.0), 100) : 0;
                onProgress({part * runtimeWeight * 0.85,
                            total > 0 ? QStringLiteral("正在下载离线翻译引擎（%1%）…").arg(pct)
                                      : QStringLiteral("正在下载离线翻译引擎…")});
            },
            error,
            45000);
        if (!downloaded) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        if (onProgress) onProgress({runtimeWeight * 0.9, QStringLiteral("正在解压离线翻译引擎…")});
        const QString stageDir = QDir(tmpDir).filePath(QStringLiteral("native"));
        const QString glob = QStringLiteral("runtimes/%1/native/*").arg(runtimeRid());
        if (!OfflineModelDownloader::extractZipPrefixFlat(nupkgPath, glob, stageDir, error, &cancelled)) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        const QString stagedRuntime = QDir(stageDir).filePath(runtimeFileName());
        if (!OfflineModelDownloader::verifyNativeLibraryBinary(stagedRuntime, error)) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        {
            std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
            release();
            QDir().mkpath(rDir);
            for (const auto& entry : QDir(stageDir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
                const QString dst = QDir(rDir).filePath(entry.fileName());
                const QString staged = dst + QStringLiteral(".staging");
                QFile::remove(staged);
                if (!QFile::copy(entry.absoluteFilePath(), staged)
                    || !OfflineModelDownloader::replaceFileAtomically(staged, dst, error)) {
                    QFile::remove(staged);
                    QDir(tmpDir).removeRecursively();
                    return false;
                }
            }
            if (!OfflineModelDownloader::writeSha256Sidecar(runtimePath(), error)) {
                QDir(tmpDir).removeRecursively();
                return false;
            }
        }
        QDir(tmpDir).removeRecursively();
        if (!isRuntimeInstalled()) {
            if (error) *error = QStringLiteral("引擎包中未找到当前平台运行库（%1）。").arg(runtimeRid());
            return false;
        }
        baseFraction = runtimeWeight;
    }

    // Count total model files across all pairs in this pack.
    int totalItems = 0;
    for (const auto& pair : spec->pairs) {
        totalItems += 2 + (!pair.vocabGz.isEmpty() ? 1 : 0)
            + (!pair.srcVocabGz.isEmpty() ? 1 : 0) + (!pair.trgVocabGz.isEmpty() ? 1 : 0);
    }
    int doneItems = 0;

    for (const auto& pair : spec->pairs) {
        const QString pairDir = QDir(modelsDirectory()).filePath(pair.pairId);
        const bool pairPreexisted = QFileInfo(pairConfigPath(pair.pairId)).isFile();
        auto cleanupPartialPair = [&] {
            if (!pairPreexisted) QDir(pairDir).removeRecursively();
        };
        QDir().mkpath(pairDir);
        const QStringList relPaths{pair.modelGz, pair.lexGz, pair.vocabGz, pair.srcVocabGz, pair.trgVocabGz};
        for (const auto& rel : relPaths) {
            if (rel.isEmpty()) continue;
            if (cancelled.load()) {
                cleanupPartialPair();
                if (error) *error = QStringLiteral("已取消下载。");
                return false;
            }
            const QString gzName = QFileInfo(rel).fileName();
            const QString outName = gzName.endsWith(QStringLiteral(".gz")) ? gzName.left(gzName.size() - 3) : gzName;
            const QString gzPath = QDir(pairDir).filePath(gzName);
            const QString outPath = QDir(pairDir).filePath(outName);

            if (!QFileInfo(outPath).isFile() || QFileInfo(outPath).size() <= 64) {
                const double itemStart = baseFraction + modelsWeight * (double(doneItems) / qMax(1, totalItems));
                const double itemSpan = modelsWeight / qMax(1, totalItems);
                if (onProgress) {
                    onProgress({itemStart, QStringLiteral("正在下载 %1 模型（%2/%3）…")
                                               .arg(spec->info.name).arg(doneItems + 1).arg(totalItems)});
                }
                const bool ok = OfflineModelDownloader::downloadFile(
                    kGcsBase + rel,
                    gzPath,
                    cancelled,
                    [&](qint64 got, qint64 total) {
                        if (!onProgress) return;
                        const double part = total > 0 ? double(got) / double(total) : 0.0;
                        const int pct = total > 0 ? qBound(0, qRound(part * 100.0), 100) : 0;
                        onProgress({itemStart + part * itemSpan * 0.85,
                                    total > 0 ? QStringLiteral("正在下载 %1（%2/%3 · %4%）…")
                                                    .arg(spec->info.name).arg(doneItems + 1).arg(totalItems).arg(pct)
                                              : QStringLiteral("正在下载 %1（%2/%3）…")
                                                    .arg(spec->info.name).arg(doneItems + 1).arg(totalItems)});
                    },
                    error,
                    45000);
                if (!ok) {
                    QFile::remove(gzPath);
                    cleanupPartialPair();
                    return false;
                }
                if (onProgress) {
                    onProgress({itemStart + itemSpan * 0.9,
                                QStringLiteral("正在解压 %1 模型（%2/%3）…")
                                    .arg(spec->info.name).arg(doneItems + 1).arg(totalItems)});
                }
                if (!OfflineModelDownloader::extractGzip(gzPath, outPath, error, &cancelled)) {
                    QFile::remove(gzPath);
                    cleanupPartialPair();
                    return false;
                }
                QFile::remove(gzPath);
            }
            ++doneItems;
        }
        {
            std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
            if (!writeConfigForPairDir(pairDir)) {
                cleanupPartialPair();
                if (error) *error = QStringLiteral("无法生成语言包配置：%1").arg(pair.pairId);
                return false;
            }
        }
    }

    if (onProgress) onProgress({1.0, QStringLiteral("安装完成")});
    return true;
}

bool uninstallPack(const QString& packId)
{
    const auto* spec = specById(packId);
    if (!spec) return false;
    std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
    release();
    bool ok = true;
    for (const auto& pair : spec->pairs) {
        QDir pairDir(QDir(modelsDirectory()).filePath(pair.pairId));
        if (pairDir.exists() && !pairDir.removeRecursively()) ok = false;
    }
    if (ok && !isAnyPackInstalled()) {
        QDir rootDir(rootDirectory());
        if (rootDir.exists() && !rootDir.removeRecursively()) ok = false;
    }
    return ok;
}

void release()
{
    auto& state = engineState();
    std::lock_guard<std::mutex> lock(state.mutex);
    unloadLocked(state);
}

OfflineTranslationResult translateSync(const QString& sourceLang, const QString& targetLang,
                                       const QString& text, const QStringList& parts)
{
    std::shared_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
    const QString missing = missingPackMessage(sourceLang, targetLang);
    if (!missing.isEmpty()) return {.error = missing};

    const auto pairs = resolvePairIds(sourceLang, targetLang);
    QList<QByteArray> configs;
    configs.reserve(pairs.size());
    for (const auto& pairId : pairs) {
        configs.append(pairConfigPath(pairId).toUtf8());
    }
    const QString key = pairs.join(u',');

    auto& state = engineState();
    std::lock_guard<std::mutex> lock(state.mutex);
    QString initError;
    if (!acquireEngineLocked(state, key, configs, &initError)) {
        return {.error = initError};
    }

    if (parts.isEmpty()) {
        const QStringList lines = text.split(u'\n');
        QStringList outLines;
        outLines.reserve(lines.size());
        for (const auto& line : lines) {
            outLines.append(translateSingleLocked(state, line));
        }
        const QString joined = outLines.join(u'\n');
        if (joined.trimmed().isEmpty()) {
            return {.error = QStringLiteral("离线翻译未返回有效译文。")};
        }
        return {.text = joined};
    }

    QStringList translatedParts;
    translatedParts.reserve(parts.size());
    for (const auto& part : parts) {
        translatedParts.append(translateSingleLocked(state, part));
    }
    const QString joined = translatedParts.join(QStringLiteral("\n\n"));
    if (joined.trimmed().isEmpty()) {
        return {.error = QStringLiteral("离线翻译未返回有效译文。")};
    }
    return {.text = joined, .parts = std::move(translatedParts)};
}

} // namespace OfflineTranslation
