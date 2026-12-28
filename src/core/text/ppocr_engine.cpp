#include "ppocr_engine.h"

#include "config/app_logger.h"
#include "config/capture_preferences.h"
#include "lw_infer.h"
#include "model_manager.h"
#include "offline_model_downloader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

namespace PpOcrEngine {

namespace {

const auto kReleaseBase = QStringLiteral("https://github.com/lxw112190/lw.PPOCR.C/releases/download/v1.2.0/");
const auto kPackMarker = QStringLiteral("pack.id");
const QStringList kModelFiles{
    QStringLiteral("det.lwm"),
    QStringLiteral("cls.lwm"),
    QStringLiteral("rec.lwm"),
    QStringLiteral("ppocr_keys.txt"),
};

QString folderName(PpOcrVariant variant)
{
    return variant == PpOcrVariant::Small ? QStringLiteral("ppocr-v6-small") : QStringLiteral("ppocr-v6-tiny");
}

QByteArray markerValue(PpOcrVariant variant)
{
    return variant == PpOcrVariant::Small ? QByteArrayLiteral("ppocrv6-small-1.2.0")
                                          : QByteArrayLiteral("ppocrv6-tiny-1.2.0");
}

QString modelArchiveName(PpOcrVariant variant)
{
    return variant == PpOcrVariant::Small
        ? QStringLiteral("lw.PPOCR.C-1.2.0-ppocrv6-small-runtime.zip")
        : QStringLiteral("lw.PPOCR.C-1.2.0-ppocrv6-tiny-runtime.zip");
}

QString runtimeArchiveName()
{
#if defined(Q_OS_MACOS) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("lw.PPOCR.C-1.2.0-java-jni-macos-arm64.tar.gz");
#elif defined(Q_OS_WIN) && (defined(__x86_64__) || defined(_M_X64))
    return QStringLiteral("lw.PPOCR.C-1.2.0-windows-x64-msvc.zip");
#elif defined(Q_OS_LINUX) && defined(__x86_64__)
    return QStringLiteral("lw.PPOCR.C-1.2.0-linux-x86_64.tar.gz");
#else
    return {};
#endif
}

QString runtimeFileName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("liblw_ppocr_c.1.2.0.dylib");
#elif defined(Q_OS_WIN)
    return QStringLiteral("lw_ppocr_c.dll");
#else
    return QStringLiteral("liblw_ppocr_c.so");
#endif
}

QString runtimeDirectory()
{
    return QDir(ModelManager::directory()).filePath(QStringLiteral("ppocr/runtime"));
}

struct LoadedApi
{
    decltype(&lw_ocr_create) create = nullptr;
    decltype(&lw_ocr_free) freeOcr = nullptr;
    decltype(&lw_ocr_get_info) getInfo = nullptr;
    decltype(&lw_ocr_run_bgr_u8) run = nullptr;
    decltype(&lw_ocr_options_init) optionsInit = nullptr;
    decltype(&lw_ocr_info_init) infoInit = nullptr;
    decltype(&lw_ocr_result_init) resultInit = nullptr;
    decltype(&lw_error_init) errorInit = nullptr;
    decltype(&lw_status_string) statusString = nullptr;
};

struct RuntimeState
{
    std::mutex mutex;
    std::unique_ptr<QLibrary> library;
    LoadedApi api;
    lw_ocr* ocr = nullptr;
    PpOcrVariant loadedVariant = PpOcrVariant::Tiny;
    QString loadedModelDir;
    QString loadedRuntimePath;
    std::vector<lw_ocr_line> lines;
    std::vector<char> text;

    ~RuntimeState();
};

RuntimeState& runtimeState()
{
    static RuntimeState state;
    return state;
}

void unloadLocked(RuntimeState& state)
{
    if (state.ocr && state.api.freeOcr) state.api.freeOcr(state.ocr);
    state.ocr = nullptr;
    if (state.library) {
        state.library->unload();
        state.library.reset();
    }
    state.api = {};
    state.loadedModelDir.clear();
    state.loadedRuntimePath.clear();
    std::vector<lw_ocr_line>().swap(state.lines);
    std::vector<char>().swap(state.text);
}

RuntimeState::~RuntimeState()
{
    std::lock_guard<std::mutex> lock(mutex);
    unloadLocked(*this);
}

QString formatLwError(const LoadedApi& api, lw_status status, const lw_error& err)
{
    const QString statusStr = api.statusString ? QString::fromUtf8(api.statusString(status)) : QString{};
    const auto msgLen = strnlen(err.message, LW_ERROR_MESSAGE_CAPACITY);
    const QString msg = QString::fromUtf8(err.message, int(msgLen)).trimmed();
    if (!statusStr.isEmpty() && !msg.isEmpty()) return QStringLiteral("%1：%2").arg(statusStr, msg);
    if (!msg.isEmpty()) return msg;
    if (!statusStr.isEmpty()) return statusStr;
    return QStringLiteral("未知错误");
}

std::optional<PpOcrVariant> resolveInstalledVariant()
{
    const auto preferred = clampVariant(CapturePreferences::current().ppOcrVariant);
    if (isModelInstalled(preferred)) return preferred;
    const auto fallback = preferred == PpOcrVariant::Small ? PpOcrVariant::Tiny : PpOcrVariant::Small;
    if (isModelInstalled(fallback)) return fallback;
    return std::nullopt;
}

bool ensureEngineLocked(RuntimeState& state, PpOcrVariant variant, QString* error)
{
    const QString libPath = runtimePath();
    const QString dir = modelDirectory(variant);
    if (state.ocr && state.loadedVariant == variant && state.loadedModelDir == dir && state.loadedRuntimePath == libPath) {
        return true;
    }
    unloadLocked(state);

    if (!OfflineModelDownloader::verifyNativeLibraryBinary(libPath, error)) {
        return false;
    }

    const OfflineModelDownloader::ScopedDllSearchDirectory dllSearch(runtimeDirectory());
    auto lib = std::make_unique<QLibrary>(libPath);
    if (!lib->load()) {
        qCWarning(logText) << "Failed to load PP-OCRv6 runtime" << libPath << ":" << lib->errorString();
        if (error) *error = QStringLiteral("无法加载 PP-OCRv6 运行库：%1").arg(lib->errorString());
        return false;
    }

    LoadedApi api;
    api.create = reinterpret_cast<decltype(&lw_ocr_create)>(lib->resolve("lw_ocr_create"));
    api.freeOcr = reinterpret_cast<decltype(&lw_ocr_free)>(lib->resolve("lw_ocr_free"));
    api.getInfo = reinterpret_cast<decltype(&lw_ocr_get_info)>(lib->resolve("lw_ocr_get_info"));
    api.run = reinterpret_cast<decltype(&lw_ocr_run_bgr_u8)>(lib->resolve("lw_ocr_run_bgr_u8"));
    api.optionsInit = reinterpret_cast<decltype(&lw_ocr_options_init)>(lib->resolve("lw_ocr_options_init"));
    api.infoInit = reinterpret_cast<decltype(&lw_ocr_info_init)>(lib->resolve("lw_ocr_info_init"));
    api.resultInit = reinterpret_cast<decltype(&lw_ocr_result_init)>(lib->resolve("lw_ocr_result_init"));
    api.errorInit = reinterpret_cast<decltype(&lw_error_init)>(lib->resolve("lw_error_init"));
    api.statusString = reinterpret_cast<decltype(&lw_status_string)>(lib->resolve("lw_status_string"));
    if (!api.create || !api.freeOcr || !api.getInfo || !api.run
        || !api.optionsInit || !api.infoInit || !api.resultInit || !api.errorInit) {
        lib->unload();
        if (error) *error = QStringLiteral("PP-OCRv6 运行库符号不完整，请重新下载模型。");
        return false;
    }

    const QByteArray det = QDir(dir).filePath(QStringLiteral("det.lwm")).toUtf8();
    const QByteArray cls = QDir(dir).filePath(QStringLiteral("cls.lwm")).toUtf8();
    const QByteArray rec = QDir(dir).filePath(QStringLiteral("rec.lwm")).toUtf8();
    const QByteArray dict = QDir(dir).filePath(QStringLiteral("ppocr_keys.txt")).toUtf8();

    lw_ocr_options options{};
    api.optionsInit(&options);
    lw_error lwErr{};
    api.errorInit(&lwErr);
    lw_ocr* handle = nullptr;
    const lw_status status = api.create(det.constData(), cls.constData(), rec.constData(), dict.constData(),
                                        &options, &handle, &lwErr);
    if (status != LW_STATUS_OK || !handle) {
        lib->unload();
        if (error) *error = QStringLiteral("PP-OCRv6 初始化失败：%1").arg(formatLwError(api, status, lwErr));
        return false;
    }

    lw_ocr_info info{};
    api.infoInit(&info);
    if (api.getInfo(handle, &info) != LW_STATUS_OK) {
        api.freeOcr(handle);
        lib->unload();
        if (error) *error = QStringLiteral("无法获取 PP-OCRv6 引擎容量信息。");
        return false;
    }
    constexpr size_t kMaxLineCap = 65536;
    constexpr size_t kMaxTextCap = 16 * 1024 * 1024;
    const size_t lineCap = std::clamp<size_t>(info.max_line_capacity, 256, kMaxLineCap);
    const size_t textCap = std::clamp<size_t>(info.max_text_capacity, 32768, kMaxTextCap);

    state.library = std::move(lib);
    state.api = api;
    state.ocr = handle;
    state.loadedVariant = variant;
    state.loadedModelDir = dir;
    state.loadedRuntimePath = libPath;
    state.lines.resize(lineCap);
    state.text.resize(textCap);
    return true;
}

class PpOcrBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::PpOcr; }

    QString unavailableReason() const override
    {
        if (!isPlatformSupported()) return unsupportedReason();
        if (!isAnyInstalled()) {
            return QStringLiteral("尚未下载 PP-OCRv6 离线模型，请先在「功能设置 → 识别与翻译」中下载。");
        }
        return {};
    }

    TextRecognition recognize(const QImage& image) const override
    {
        if (image.isNull()) return {.error = QStringLiteral("输入图像为空。")};
        const QString reason = unavailableReason();
        if (!reason.isEmpty()) return {.error = reason};

        std::shared_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
        const auto variant = resolveInstalledVariant();
        if (!variant) {
            return {.error = QStringLiteral("未检测到可用的 PP-OCRv6 模型文件。")};
        }

        auto& state = runtimeState();
        std::lock_guard<std::mutex> lock(state.mutex);
        QString initError;
        if (!ensureEngineLocked(state, *variant, &initError)) {
            return {.error = initError};
        }

        QImage input = image;
        qreal invScale = 1.0;
        const int longSide = qMax(image.width(), image.height());
        if (longSide < 960 && image.height() >= image.width() && longSide > 0) {
            const qreal factor = qMin(960.0 / longSide, 3.0);
            const int scaledW = qRound(image.width() * factor);
            const int scaledH = qRound(image.height() * factor);
            if (qint64(scaledW) * scaledH <= 4000000) {
                input = image.scaled(scaledW, scaledH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                invScale = 1.0 / factor;
            }
        }
        const QImage bgr = input.convertToFormat(QImage::Format_BGR888);
        if (bgr.isNull()) return {.error = QStringLiteral("无法转换图像格式。")};

        lw_ocr_result result{};
        state.api.resultInit(&result);
        lw_error lwErr{};
        state.api.errorInit(&lwErr);
        const lw_status status = state.api.run(
            state.ocr,
            bgr.constBits(),
            static_cast<uint64_t>(bgr.sizeInBytes()),
            static_cast<uint32_t>(bgr.width()),
            static_cast<uint32_t>(bgr.height()),
            static_cast<uint32_t>(bgr.bytesPerLine()),
            state.lines.data(),
            static_cast<uint32_t>(state.lines.size()),
            state.text.data(),
            static_cast<uint64_t>(state.text.size()),
            &result,
            &lwErr);
        if (status != LW_STATUS_OK) {
            return {.error = QStringLiteral("PP-OCRv6 识别失败：%1").arg(formatLwError(state.api, status, lwErr))};
        }

        const uint32_t count = std::min<uint32_t>(result.line_count, uint32_t(state.lines.size()));
        const qreal fw = image.width();
        const qreal fh = image.height();
        QStringList joined;
        QList<OcrTextBlock> blocks;
        blocks.reserve(int(count));

        for (uint32_t i = 0; i < count; ++i) {
            const auto& line = state.lines[i];
            if (line.recognition_score < 0.5f) continue;
            if (line.text_length == 0
                || line.text_offset > state.text.size()
                || line.text_length > state.text.size() - line.text_offset
                || line.text_length > uint64_t(std::numeric_limits<int>::max())) {
                continue;
            }
            const QString text = QString::fromUtf8(state.text.data() + line.text_offset, int(line.text_length)).trimmed();
            if (text.isEmpty()) continue;

            const qreal xs[4] = {line.box.x1 * invScale, line.box.x2 * invScale, line.box.x3 * invScale, line.box.x4 * invScale};
            const qreal ys[4] = {line.box.y1 * invScale, line.box.y2 * invScale, line.box.y3 * invScale, line.box.y4 * invScale};
            const qreal minX = *std::min_element(std::begin(xs), std::end(xs));
            const qreal maxX = *std::max_element(std::begin(xs), std::end(xs));
            const qreal minY = *std::min_element(std::begin(ys), std::end(ys));
            const qreal maxY = *std::max_element(std::begin(ys), std::end(ys));
            const qreal w = maxX - minX;
            const qreal h = maxY - minY;
            if (text.size() == 1 && line.recognition_score < 0.95f && qAbs(w - h) <= 0.35 * qMax(w, h)) {
                continue;
            }
            const qreal pad = qMin(w, h) * 0.12;
            const qreal x0 = qBound(0.0, minX - pad, fw);
            const qreal y0 = qBound(0.0, minY - pad, fh);
            const qreal x1 = qBound(x0, maxX + pad, fw);
            const qreal y1 = qBound(y0, maxY + pad, fh);
            const QRectF bounds(x0, y0, qMax(2.0, x1 - x0), qMax(2.0, y1 - y0));

            joined.append(text);
            blocks.append({text, bounds, bounds.height()});
        }

        return {joined.join(u'\n'), {}, QStringLiteral("PP-OCRv6"), std::move(blocks)};
    }
};

} // namespace

const QList<PpOcrVariantInfo>& variants()
{
    static const QList<PpOcrVariantInfo> list{
        {PpOcrVariant::Tiny, QStringLiteral("tiny"), QStringLiteral("轻量"), QStringLiteral("约 7MB"),
         QStringLiteral("速度最快，适合日常中英文截图识别")},
        {PpOcrVariant::Small, QStringLiteral("small"), QStringLiteral("标准"), QStringLiteral("约 31MB"),
         QStringLiteral("精度更高，支持更多语言（含日文假名）")},
    };
    return list;
}

PpOcrVariant clampVariant(int value)
{
    return value == int(PpOcrVariant::Small) ? PpOcrVariant::Small : PpOcrVariant::Tiny;
}

QString variantLabel(PpOcrVariant variant)
{
    return variant == PpOcrVariant::Small ? QStringLiteral("标准") : QStringLiteral("轻量");
}

bool isPlatformSupported()
{
    return !runtimeArchiveName().isEmpty();
}

QString unsupportedReason()
{
    return QStringLiteral("当前 CPU 架构暂未提供 PP-OCRv6 预编译运行库，请使用系统原生文字识别。");
}

QString runtimeArchiveSha256()
{
#if defined(Q_OS_MACOS) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("4bdfca43503cc2d35bca17d81bdf3f36b0544307e45353d7290f0ed956227d2e");
#elif defined(Q_OS_WIN) && (defined(__x86_64__) || defined(_M_X64))
    return QStringLiteral("085a90a560921e05ab4b8f3906398c16a70096b9f5444b8a3bda257fae2243c3");
#elif defined(Q_OS_LINUX) && defined(__x86_64__)
    return QStringLiteral("590d630f48f73b09e518c18a983893e0a3a49347dccd398a0ae7a3f531d31d73");
#else
    return {};
#endif
}

QString modelArchiveSha256(PpOcrVariant variant)
{
    return variant == PpOcrVariant::Small
        ? QStringLiteral("4520dff9b947903bc6cbc4cb5a65aaa094d4f8a0973b6ee62ee8a42a268f4240")
        : QStringLiteral("47c8d23fb82310d57763edcb234e9b6f754942acc99741e6eb7cbd2f4afec6c9");
}

QString runtimePath()
{
    return QDir(runtimeDirectory()).filePath(runtimeFileName());
}

QString modelDirectory(PpOcrVariant variant)
{
    return QDir(ModelManager::directory()).filePath(QStringLiteral("ppocr/models/") + folderName(variant));
}

bool isRuntimeInstalled()
{
    const QFileInfo info(runtimePath());
    return info.isFile() && info.size() > 100 * 1024;
}

bool isModelInstalled(PpOcrVariant variant)
{
    const QDir dir(modelDirectory(variant));
    if (!dir.exists()) return false;
    for (const auto& name : kModelFiles) {
        const QFileInfo info(dir.filePath(name));
        if (!info.isFile() || info.size() <= 0) return false;
    }
    QFile marker(dir.filePath(kPackMarker));
    if (!marker.open(QIODevice::ReadOnly)) return false;
    return marker.readAll().trimmed() == markerValue(variant);
}

bool isInstalled(PpOcrVariant variant)
{
    return isRuntimeInstalled() && isModelInstalled(variant);
}

bool isAnyInstalled()
{
    return isRuntimeInstalled() && (isModelInstalled(PpOcrVariant::Tiny) || isModelInstalled(PpOcrVariant::Small));
}

bool installSync(PpOcrVariant variant, const std::atomic<bool>& cancelled,
                 const std::function<void(const PpOcrDownloadProgress&)>& onProgress,
                 QString* error)
{
    if (!isPlatformSupported()) {
        if (error) *error = unsupportedReason();
        return false;
    }
    if (isInstalled(variant)) {
        if (onProgress) onProgress({1.0, QStringLiteral("已安装")});
        return true;
    }

    const bool needRuntime = !isRuntimeInstalled();
    const bool needModel = !isModelInstalled(variant);
    const double runtimeWeight = needRuntime ? 0.35 : 0.0;
    const double modelWeight = needModel ? (1.0 - runtimeWeight) : 0.0;
    double baseFraction = 0.0;

    if (needRuntime) {
        const QString rDir = runtimeDirectory();
        const QString tmpDir = QDir(rDir).filePath(QStringLiteral("_pkg"));
        QDir(tmpDir).removeRecursively();
        QDir().mkpath(tmpDir);
        const QString archiveName = runtimeArchiveName();
        const QString archivePath = QDir(tmpDir).filePath(archiveName);

        if (onProgress) onProgress({0.0, QStringLiteral("正在连接并下载 PP-OCRv6 运行库…"), true});
        const QString expectedRuntimeSha = runtimeArchiveSha256();
        OfflineModelDownloader::DownloadOptions runtimeOptions;
        runtimeOptions.expectedSha256 = expectedRuntimeSha;
        runtimeOptions.connectTimeoutMs = 10000;
        runtimeOptions.stallTimeoutMs = 30000;
        runtimeOptions.onAttempt = [&](int index, int total, const QString&) {
            if (!onProgress) return;
            if (index == 0) {
                onProgress({0.0, QStringLiteral("正在连接并下载 PP-OCRv6 运行库…"), true});
            } else {
                onProgress({0.0, QStringLiteral("直连较慢，正在切换镜像下载运行库（%1/%2）…").arg(index + 1).arg(total), true});
            }
        };
        // Mirrors are allowed only when the archive is pinned with its official SHA-256 digest.
        const bool downloaded = OfflineModelDownloader::downloadWithFallback(
            OfflineModelDownloader::githubMirrors(kReleaseBase + archiveName, !expectedRuntimeSha.isEmpty()),
            archivePath,
            cancelled,
            [&](qint64 got, qint64 total) {
                if (!onProgress) return;
                if (got <= 0) {
                    onProgress({0.0, QStringLiteral("正在连接并下载 PP-OCRv6 运行库…"), true});
                    return;
                }
                const double part = total > 0 ? double(got) / double(total) : 0.0;
                const int pct = total > 0 ? qBound(0, qRound(part * 100.0), 100) : 0;
                onProgress({part * runtimeWeight * 0.85,
                            total > 0 ? QStringLiteral("正在下载运行库（%1%）…").arg(pct)
                                      : QStringLiteral("正在下载运行库…"),
                            total <= 0});
            },
            error,
            runtimeOptions);
        if (!downloaded) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        if (onProgress) onProgress({runtimeWeight * 0.9, QStringLiteral("正在校验并解压运行库…"), false});
        const QString extractDir = QDir(tmpDir).filePath(QStringLiteral("x"));
        const bool extracted = archiveName.endsWith(QStringLiteral(".tar.gz"))
            ? OfflineModelDownloader::extractTarGz(archivePath, extractDir, error, &cancelled)
            : OfflineModelDownloader::extractZip(archivePath, extractDir, error, &cancelled);
        if (!extracted) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        const QString srcLib = OfflineModelDownloader::findFileRecursive(extractDir, runtimeFileName());
        if (srcLib.isEmpty()) {
            QDir(tmpDir).removeRecursively();
            if (error) *error = QStringLiteral("运行库压缩包中缺少 %1。").arg(runtimeFileName());
            return false;
        }
        if (!OfflineModelDownloader::verifyNativeLibraryBinary(srcLib, error)) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        {
            std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
            release();
            const QString stagedLib = runtimePath() + QStringLiteral(".staging");
            QFile::remove(stagedLib);
            if (!QFile::copy(srcLib, stagedLib)
                || !OfflineModelDownloader::replaceFileAtomically(stagedLib, runtimePath(), error)
                || !OfflineModelDownloader::writeSha256Sidecar(runtimePath(), error)) {
                QFile::remove(stagedLib);
                QDir(tmpDir).removeRecursively();
                if (error && error->isEmpty()) *error = QStringLiteral("无法写入 PP-OCRv6 运行库。");
                return false;
            }
#ifdef Q_OS_WIN
            // Copy optional bundled MSVC runtime companions (never ucrtbase / api-ms-win-*)
            // so lw_ppocr_c.dll loads cleanly even on minimal Windows systems.
            static const QStringList kCompanionDlls{
                QStringLiteral("msvcp140.dll"),
                QStringLiteral("msvcp140_1.dll"),
                QStringLiteral("msvcp140_2.dll"),
                QStringLiteral("msvcp140_atomic_wait.dll"),
                QStringLiteral("msvcp140_codecvt_ids.dll"),
                QStringLiteral("vcruntime140.dll"),
                QStringLiteral("vcruntime140_1.dll"),
            };
            for (const auto& dllName : kCompanionDlls) {
                const QString srcDll = OfflineModelDownloader::findFileRecursive(extractDir, dllName);
                if (srcDll.isEmpty()) continue;
                const QString dstDll = QDir(rDir).filePath(dllName);
                const QString stagedDll = dstDll + QStringLiteral(".staging");
                QFile::remove(stagedDll);
                if (QFile::copy(srcDll, stagedDll)) {
                    QString dllErr;
                    if (!OfflineModelDownloader::replaceFileAtomically(stagedDll, dstDll, &dllErr)) {
                        QFile::remove(stagedDll);
                        qCWarning(logText) << "Failed to stage companion DLL" << dllName << ":" << dllErr;
                    }
                }
            }
#endif
        }
        QDir(tmpDir).removeRecursively();
        baseFraction = runtimeWeight;
    }

    if (needModel) {
        const QString mDir = modelDirectory(variant);
        const QString tmpDir = QDir(mDir).filePath(QStringLiteral("_pkg"));
        QDir(tmpDir).removeRecursively();
        QDir().mkpath(tmpDir);
        const QString archiveName = modelArchiveName(variant);
        const QString archivePath = QDir(tmpDir).filePath(archiveName);

        if (onProgress) onProgress({baseFraction, QStringLiteral("正在连接并下载 PP-OCRv6 %1模型…").arg(variantLabel(variant)), true});
        const QString expectedModelSha = modelArchiveSha256(variant);
        OfflineModelDownloader::DownloadOptions modelOptions;
        modelOptions.expectedSha256 = expectedModelSha;
        modelOptions.connectTimeoutMs = 10000;
        modelOptions.stallTimeoutMs = 30000;
        modelOptions.onAttempt = [&](int index, int total, const QString&) {
            if (!onProgress) return;
            if (index == 0) {
                onProgress({baseFraction, QStringLiteral("正在连接并下载 PP-OCRv6 %1模型…").arg(variantLabel(variant)), true});
            } else {
                onProgress({baseFraction,
                            QStringLiteral("直连较慢，正在切换镜像下载%1模型（%2/%3）…")
                                .arg(variantLabel(variant)).arg(index + 1).arg(total),
                            true});
            }
        };
        const bool downloaded = OfflineModelDownloader::downloadWithFallback(
            OfflineModelDownloader::githubMirrors(kReleaseBase + archiveName, !expectedModelSha.isEmpty()),
            archivePath,
            cancelled,
            [&](qint64 got, qint64 total) {
                if (!onProgress) return;
                if (got <= 0) {
                    onProgress({baseFraction, QStringLiteral("正在连接并下载 PP-OCRv6 %1模型…").arg(variantLabel(variant)), true});
                    return;
                }
                const double part = total > 0 ? double(got) / double(total) : 0.0;
                const int pct = total > 0 ? qBound(0, qRound(part * 100.0), 100) : 0;
                onProgress({baseFraction + part * modelWeight * 0.85,
                            total > 0 ? QStringLiteral("正在下载%1模型（%2%）…").arg(variantLabel(variant)).arg(pct)
                                      : QStringLiteral("正在下载%1模型…").arg(variantLabel(variant)),
                            total <= 0});
            },
            error,
            modelOptions);
        if (!downloaded) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        if (onProgress) onProgress({baseFraction + modelWeight * 0.9, QStringLiteral("正在校验并解压模型文件…"), false});
        const QString extractDir = QDir(tmpDir).filePath(QStringLiteral("x"));
        if (!OfflineModelDownloader::extractZip(archivePath, extractDir, error, &cancelled)) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        {
            std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
            release();
            for (const auto& file : kModelFiles) {
                const QString src = OfflineModelDownloader::findFileRecursive(extractDir, file);
                if (src.isEmpty()) {
                    QDir(tmpDir).removeRecursively();
                    if (error) *error = QStringLiteral("模型包缺少文件：%1").arg(file);
                    return false;
                }
                const QString dst = QDir(mDir).filePath(file);
                const QString staged = dst + QStringLiteral(".staging");
                QFile::remove(staged);
                if (!QFile::copy(src, staged) || !OfflineModelDownloader::replaceFileAtomically(staged, dst, error)) {
                    QFile::remove(staged);
                    QDir(tmpDir).removeRecursively();
                    if (error && error->isEmpty()) *error = QStringLiteral("模型文件写入失败：%1").arg(file);
                    return false;
                }
            }
            QDir(tmpDir).removeRecursively();
            const QString markerPath = QDir(mDir).filePath(kPackMarker);
            const QString stagedMarker = markerPath + QStringLiteral(".staging");
            QFile marker(stagedMarker);
            if (!marker.open(QIODevice::WriteOnly | QIODevice::Truncate)
                || marker.write(markerValue(variant)) != markerValue(variant).size()
                || !marker.flush()) {
                marker.close();
                QFile::remove(stagedMarker);
                if (error) *error = QStringLiteral("无法写入模型安装标记。");
                return false;
            }
            marker.close();
            if (!OfflineModelDownloader::replaceFileAtomically(stagedMarker, markerPath, error)) {
                QFile::remove(stagedMarker);
                return false;
            }
        }
    }

    if (onProgress) onProgress({1.0, QStringLiteral("安装完成")});
    return true;
}

bool uninstall(PpOcrVariant variant)
{
    std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
    release();
    bool ok = true;
    QDir modelDir(modelDirectory(variant));
    if (modelDir.exists()) ok = modelDir.removeRecursively();
    if (ok && !isModelInstalled(PpOcrVariant::Tiny) && !isModelInstalled(PpOcrVariant::Small)) {
        QDir rootDir(QDir(ModelManager::directory()).filePath(QStringLiteral("ppocr")));
        if (rootDir.exists()) ok = rootDir.removeRecursively();
    }
    return ok;
}

void release()
{
    auto& state = runtimeState();
    std::lock_guard<std::mutex> lock(state.mutex);
    unloadLocked(state);
}

const OcrBackend& backend()
{
    static const PpOcrBackend instance;
    return instance;
}

} // namespace PpOcrEngine
