#include "offline_model_downloader.h"
#include "config/app_logger.h"
#include "safe_archive.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <array>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace OfflineModelDownloader {

namespace {

bool isAllowedDownloadUrl(const QUrl& url, bool allowLoopbackHttp)
{
    if (!url.isValid() || url.host().isEmpty()) return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https")) return true;
    if (allowLoopbackHttp && scheme == QLatin1String("http")) {
        const QString host = url.host().toLower();
        return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1");
    }
    return false;
}

QString sidecarPathFor(const QString& filePath)
{
    return filePath + QStringLiteral(".sha256");
}

bool hasExpectedNativeMagic(const QByteArray& header)
{
    if (header.size() < 4) return false;
    const auto* b = reinterpret_cast<const unsigned char*>(header.constData());
#if defined(Q_OS_MACOS)
    const uint32_t magic = (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | uint32_t(b[3]);
    return magic == 0xFEEDFACFu || magic == 0xCFFAEDFEu || magic == 0xCAFEBABEu || magic == 0xBEBAFECA;
#elif defined(Q_OS_WIN)
    return b[0] == 'M' && b[1] == 'Z';
#else
    return b[0] == 0x7Fu && b[1] == 'E' && b[2] == 'L' && b[3] == 'F';
#endif
}

} // namespace

void configureSystemNetworkProxy()
{
    QNetworkProxyFactory::setUseSystemConfiguration(true);
}

QStringList githubMirrors(const QString& url, bool allowThirdPartyProxies)
{
    QStringList out{url};
    if (!allowThirdPartyProxies) return out;
    static const QStringList prefixes{
        QStringLiteral("https://gh-proxy.com/"),
        QStringLiteral("https://ghfast.top/"),
        QStringLiteral("https://ghproxy.net/"),
        QStringLiteral("https://gh.llkk.cc/"),
    };
    out.reserve(prefixes.size() + 1);
    for (const auto& prefix : prefixes) out.append(prefix + url);
    return out;
}

QString computeFileSha256(const QString& filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) return {};
    return QString::fromLatin1(hash.result().toHex());
}

bool verifyFileSha256(const QString& filePath, const QString& expectedHex)
{
    const QString expected = expectedHex.trimmed().toLower();
    if (expected.size() != 64) return false;
    const QString actual = computeFileSha256(filePath);
    return !actual.isEmpty() && actual == expected;
}

bool writeSha256Sidecar(const QString& filePath, QString* error)
{
    const QString hex = computeFileSha256(filePath);
    if (hex.isEmpty()) {
        if (error) *error = QStringLiteral("无法计算文件校验摘要。");
        return false;
    }
    QSaveFile sidecar(sidecarPathFor(filePath));
    if (!sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("无法写入校验摘要文件：%1").arg(sidecar.errorString());
        return false;
    }
    const QByteArray payload = hex.toLatin1() + '\n';
    if (sidecar.write(payload) != payload.size() || !sidecar.commit()) {
        sidecar.cancelWriting();
        if (error) *error = QStringLiteral("保存校验摘要文件失败。");
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(sidecarPathFor(filePath), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return true;
}

bool verifySha256SidecarIfPresent(const QString& filePath, QString* error)
{
    const QString sidecarPath = sidecarPathFor(filePath);
    const QFileInfo sidecarInfo(sidecarPath);
    if (!sidecarInfo.exists()) return true;
    if (sidecarInfo.isSymLink() || !sidecarInfo.isFile()) {
        if (error) *error = QStringLiteral("校验摘要文件异常，请重新下载组件。");
        return false;
    }
    QFile sidecar(sidecarPath);
    if (!sidecar.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法读取组件校验摘要。");
        return false;
    }
    const QString expected = QString::fromLatin1(sidecar.read(128)).trimmed();
    if (!verifyFileSha256(filePath, expected)) {
        if (error) *error = QStringLiteral("本地组件完整性校验失败（文件可能已被篡改或损坏），请重新下载。");
        return false;
    }
    return true;
}

bool verifyNativeLibraryBinary(const QString& filePath, QString* error)
{
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile() || info.isSymLink()) {
        if (error) *error = QStringLiteral("本地运行库文件缺失或为非法链接，请重新下载。");
        return false;
    }
    if (info.size() < 64 * 1024) {
        if (error) *error = QStringLiteral("本地运行库文件大小异常，请重新下载。");
        return false;
    }
#ifndef Q_OS_WIN
    if (info.permissions().testFlag(QFileDevice::WriteOther)) {
        if (error) *error = QStringLiteral("本地运行库权限不安全（允许其他用户写入），已拒绝加载。");
        return false;
    }
#endif
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法读取本地运行库：%1").arg(file.errorString());
        return false;
    }
    const QByteArray header = file.read(4);
    file.close();
    if (!hasExpectedNativeMagic(header)) {
        if (error) *error = QStringLiteral("本地运行库二进制格式无效，请重新下载。");
        return false;
    }
    return verifySha256SidecarIfPresent(filePath, error);
}

bool replaceFileAtomically(const QString& stagedPath, const QString& destPath, QString* error)
{
    return SafeArchive::replaceFileAtomically(stagedPath, destPath, error);
}

#ifdef Q_OS_WIN
namespace {
std::mutex& dllSearchMutex()
{
    static std::mutex mutex;
    return mutex;
}
} // namespace
#endif

ScopedDllSearchDirectory::ScopedDllSearchDirectory(const QString& directory)
{
#ifdef Q_OS_WIN
    if (!directory.isEmpty()) {
        lock_ = std::unique_lock<std::mutex>(dllSearchMutex());
        const DWORD prevLen = GetDllDirectoryW(0, nullptr);
        if (prevLen > 1) {
            previousDirectory_.resize(prevLen);
            const DWORD copied = GetDllDirectoryW(prevLen, previousDirectory_.data());
            previousDirectory_.resize(copied);
        }
        const auto wide = QDir::toNativeSeparators(directory).toStdWString();
        // SetDllDirectoryW is honored by QLibrary::load() (LoadLibraryW); AddDllDirectory
        // additionally covers LoadLibraryEx calls using LOAD_LIBRARY_SEARCH_USER_DIRS.
        changed_ = SetDllDirectoryW(wide.c_str()) != FALSE;
        cookie_ = AddDllDirectory(wide.c_str());
    }
#else
    Q_UNUSED(directory);
#endif
}

ScopedDllSearchDirectory::~ScopedDllSearchDirectory()
{
#ifdef Q_OS_WIN
    if (cookie_) {
        RemoveDllDirectory(cookie_);
        cookie_ = nullptr;
    }
    if (changed_) {
        SetDllDirectoryW(previousDirectory_.empty() ? nullptr : previousDirectory_.c_str());
        changed_ = false;
    }
#endif
}

namespace {

bool downloadFileOnce(const QUrl& parsedUrl, const QString& destPath, const std::atomic<bool>& cancelled,
                      const ByteProgress& progress, QString* error, const DownloadOptions& options, bool* retryable)
{
    if (retryable) *retryable = false;
    const QFileInfo info(destPath);
    const QString partPath = destPath + QStringLiteral(".part");
    QFile::remove(partPath);
    QFile outFile(partPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("无法写入临时文件：%1").arg(outFile.errorString());
        return false;
    }

    QNetworkAccessManager manager;
    QNetworkRequest request{parsedUrl};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(8);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Zi-Snap/1.0"));

    const int stallMs = qMax(1000, options.stallTimeoutMs);
    const int initialTimeoutMs = options.connectTimeoutMs > 0
        ? qMin(qMax(1000, options.connectTimeoutMs), stallMs)
        : stallMs;

    qCInfo(logText) << "Downloading asset" << info.fileName() << "from host" << parsedUrl.host();
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QTimer stallTimer;
    stallTimer.setSingleShot(true);
    stallTimer.setInterval(initialTimeoutMs);
    QTimer cancelTimer;
    cancelTimer.setInterval(50);

    bool timedOut = false;
    bool writeError = false;
    bool sizeExceeded = false;
    bool receivedPayload = false;
    qint64 totalBytes = 0;
    qint64 receivedBytes = 0;
    qint64 writtenBytes = 0;
    QCryptographicHash sha256(QCryptographicHash::Sha256);

    auto appendData = [&](const QByteArray& chunk) {
        if (chunk.isEmpty() || writeError || sizeExceeded) return;
        writtenBytes += chunk.size();
        if (options.maxBytes > 0 && writtenBytes > options.maxBytes) {
            sizeExceeded = true;
            reply->abort();
            return;
        }
        sha256.addData(chunk);
        if (outFile.write(chunk) != chunk.size()) {
            writeError = true;
            reply->abort();
        }
    };

    QObject::connect(&stallTimer, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        reply->abort();
    });
    QObject::connect(&cancelTimer, &QTimer::timeout, &loop, [&] {
        if (cancelled.load()) reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, [&](qint64 got, qint64 total) {
        if (options.maxBytes > 0 && ((total > 0 && total > options.maxBytes) || got > options.maxBytes)) {
            sizeExceeded = true;
            reply->abort();
            return;
        }
        const bool advanced = got > receivedBytes;
        receivedBytes = got;
        totalBytes = total > 0 ? total : totalBytes;
        if (advanced) {
            if (!receivedPayload) {
                receivedPayload = true;
                stallTimer.setInterval(stallMs);
            }
            stallTimer.start();
        }
        if (progress) progress(got, totalBytes);
    });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        if (cancelled.load()) {
            reply->abort();
            return;
        }
        const QByteArray chunk = reply->readAll();
        if (!chunk.isEmpty()) {
            if (!receivedPayload) {
                receivedPayload = true;
                stallTimer.setInterval(stallMs);
            }
            stallTimer.start();
            appendData(chunk);
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

    stallTimer.start();
    cancelTimer.start();
    loop.exec();
    stallTimer.stop();
    cancelTimer.stop();

    if (reply->isOpen()) appendData(reply->readAll());
    outFile.flush();
    outFile.close();

    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto netError = reply->error();
    const auto netErrorString = reply->errorString();
    reply->deleteLater();

    if (cancelled.load()) {
        QFile::remove(partPath);
        qCInfo(logText) << "Download cancelled for" << info.fileName();
        if (error) *error = QStringLiteral("已取消下载。");
        return false;
    }
    if (sizeExceeded) {
        QFile::remove(partPath);
        qCWarning(logText) << "Download exceeded size cap for" << info.fileName() << "from" << parsedUrl.host();
        if (error) *error = QStringLiteral("下载文件体积超过安全上限。");
        return false;
    }
    if (writeError) {
        QFile::remove(partPath);
        qCWarning(logText) << "Disk write error while downloading" << info.fileName();
        if (error) *error = QStringLiteral("写入磁盘失败，请检查剩余空间。");
        return false;
    }
    if (timedOut) {
        QFile::remove(partPath);
        if (retryable) *retryable = true;
        qCWarning(logText) << "Download timed out for" << info.fileName() << "from" << parsedUrl.host()
                           << "after receiving" << writtenBytes << "bytes";
        if (error) *error = QStringLiteral("下载超时，请检查网络后重试。");
        return false;
    }
    if (netError != QNetworkReply::NoError || (httpStatus >= 400)) {
        QFile::remove(partPath);
        if (retryable) *retryable = (httpStatus == 0 || httpStatus == 408 || httpStatus == 429 || httpStatus >= 500);
        qCWarning(logText) << "Download failed for" << info.fileName() << "from" << parsedUrl.host()
                           << "http=" << httpStatus << "err=" << netErrorString;
        if (error) {
            *error = httpStatus >= 400
                ? QStringLiteral("下载失败（HTTP %1）。").arg(httpStatus)
                : QStringLiteral("下载失败：%1").arg(netErrorString);
        }
        return false;
    }
    if (writtenBytes <= 0 || QFileInfo(partPath).size() <= 0) {
        QFile::remove(partPath);
        if (retryable) *retryable = true;
        qCWarning(logText) << "Empty download response for" << info.fileName() << "from" << parsedUrl.host();
        if (error) *error = QStringLiteral("下载得到空文件。");
        return false;
    }
    if (!options.expectedSha256.trimmed().isEmpty()) {
        const QString expected = options.expectedSha256.trimmed().toLower();
        const QString actual = QString::fromLatin1(sha256.result().toHex());
        if (actual != expected) {
            QFile::remove(partPath);
            if (retryable) *retryable = true;
            qCWarning(logText) << "SHA-256 mismatch for" << info.fileName() << "from" << parsedUrl.host();
            if (error) *error = QStringLiteral("下载文件完整性校验失败（SHA-256 不匹配）。");
            return false;
        }
    }
    if (!SafeArchive::replaceFileAtomically(partPath, destPath, error)) {
        QFile::remove(partPath);
        return false;
    }
    qCInfo(logText) << "Downloaded" << info.fileName() << "(" << writtenBytes << "bytes) from" << parsedUrl.host();
    if (progress) progress(receivedBytes > 0 ? receivedBytes : writtenBytes,
                           totalBytes > 0 ? totalBytes : writtenBytes);
    return true;
}

} // namespace

bool downloadFile(const QString& url, const QString& destPath, const std::atomic<bool>& cancelled,
                  const ByteProgress& progress, QString* error, const DownloadOptions& options)
{
    if (cancelled.load()) {
        if (error) *error = QStringLiteral("已取消下载。");
        return false;
    }
    const QUrl parsedUrl(url);
    if (!isAllowedDownloadUrl(parsedUrl, options.allowLoopbackHttp)) {
        if (error) *error = QStringLiteral("拒绝不安全的下载地址（仅允许 HTTPS）。");
        return false;
    }
    const QFileInfo info(destPath);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) *error = QStringLiteral("无法创建下载目录：%1").arg(info.absolutePath());
        return false;
    }

    const int retries = qBound(0, options.maxRetries, 5);
    QString lastError;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        if (cancelled.load()) {
            if (error) *error = QStringLiteral("已取消下载。");
            return false;
        }
        bool retryable = false;
        QString attemptError;
        if (downloadFileOnce(parsedUrl, destPath, cancelled, progress, &attemptError, options, &retryable)) {
            return true;
        }
        lastError = attemptError;
        if (!retryable || attempt >= retries || cancelled.load()) break;
        const int backoffMs = 800 * (attempt + 1);
        qCInfo(logText) << "Retrying download (" << (attempt + 1) << "/" << retries << ") for"
                        << info.fileName() << "from" << parsedUrl.host() << "in" << backoffMs << "ms";
        QElapsedTimer timer;
        timer.start();
        while (!cancelled.load() && timer.elapsed() < backoffMs) {
            QThread::msleep(50);
        }
    }
    if (error) *error = lastError;
    return false;
}

bool downloadFile(const QString& url, const QString& destPath, const std::atomic<bool>& cancelled,
                  const ByteProgress& progress, QString* error, int stallTimeoutMs)
{
    DownloadOptions options;
    options.stallTimeoutMs = stallTimeoutMs;
    return downloadFile(url, destPath, cancelled, progress, error, options);
}

bool downloadWithFallback(const QStringList& urls, const QString& destPath, const std::atomic<bool>& cancelled,
                          const ByteProgress& progress, QString* error, const DownloadOptions& options)
{
    QString lastError;
    const int total = int(urls.size());
    for (int i = 0; i < total; ++i) {
        const auto& url = urls.at(i);
        if (cancelled.load()) {
            if (error) *error = QStringLiteral("已取消下载。");
            return false;
        }
        if (options.onAttempt) options.onAttempt(i, total, url);
        QString attemptError;
        if (downloadFile(url, destPath, cancelled, progress, &attemptError, options)) {
            return true;
        }
        lastError = attemptError;
        if (i + 1 < total && !cancelled.load()) {
            qCInfo(logText) << "Mirror attempt" << (i + 1) << "of" << total << "failed; trying next mirror";
        }
    }
    if (error) *error = lastError.isEmpty() ? QStringLiteral("下载失败，请检查网络后重试。") : lastError;
    return false;
}

bool downloadWithFallback(const QStringList& urls, const QString& destPath, const std::atomic<bool>& cancelled,
                          const ByteProgress& progress, QString* error, int stallTimeoutMs)
{
    DownloadOptions options;
    options.stallTimeoutMs = stallTimeoutMs;
    return downloadWithFallback(urls, destPath, cancelled, progress, error, options);
}

bool extractTarGz(const QString& archivePath, const QString& destDir, QString* error,
                  const std::atomic<bool>* cancelled)
{
    SafeArchive::ExtractOptions options;
    options.cancelled = cancelled;
    return SafeArchive::extractTarGz(archivePath, destDir, options, error);
}

bool extractZip(const QString& archivePath, const QString& destDir, QString* error,
                const std::atomic<bool>* cancelled)
{
    SafeArchive::ExtractOptions options;
    options.cancelled = cancelled;
    return SafeArchive::extractZip(archivePath, destDir, options, error);
}

bool extractZipPrefixFlat(const QString& archivePath, const QString& entryGlob, const QString& destDir,
                          QString* error, const std::atomic<bool>* cancelled)
{
    SafeArchive::ExtractOptions options;
    options.cancelled = cancelled;
    return SafeArchive::extractZipPrefixFlat(archivePath, entryGlob, destDir, options, error);
}

bool extractGzip(const QString& gzPath, const QString& outPath, QString* error,
                 const std::atomic<bool>* cancelled)
{
    SafeArchive::ExtractOptions options;
    options.cancelled = cancelled;
    if (!SafeArchive::extractGzip(gzPath, outPath, options, error)) return false;
    if (QFileInfo(outPath).size() <= 64) {
        QFile::remove(outPath);
        if (error) *error = QStringLiteral("解压后的模型文件无效。");
        return false;
    }
    return true;
}

QString findFileRecursive(const QString& rootDir, const QString& fileName)
{
    QDirIterator it(rootDir, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo info(path);
        if (info.isSymLink()) continue;
        if (info.fileName().compare(fileName, Qt::CaseInsensitive) == 0) {
            return path;
        }
    }
    return {};
}

} // namespace OfflineModelDownloader
