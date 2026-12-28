#pragma once

#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#ifdef Q_OS_WIN
#include <mutex>
#include <string>
#endif

namespace OfflineModelDownloader {

using ByteProgress = std::function<void(qint64 received, qint64 total)>;

struct DownloadOptions
{
    QString expectedSha256;
    qint64 maxBytes = 256LL * 1024 * 1024;
    int stallTimeoutMs = 30000;
    bool allowLoopbackHttp = false;
    int connectTimeoutMs = 12000;
    int maxRetries = 0;
    std::function<void(int attemptIndex, int totalAttempts, const QString& url)> onAttempt = {};
};

void configureSystemNetworkProxy();
QStringList githubMirrors(const QString& url, bool allowThirdPartyProxies = false);

QString computeFileSha256(const QString& filePath);
bool verifyFileSha256(const QString& filePath, const QString& expectedHex);
bool writeSha256Sidecar(const QString& filePath, QString* error = nullptr);
bool verifySha256SidecarIfPresent(const QString& filePath, QString* error = nullptr);
bool verifyNativeLibraryBinary(const QString& filePath, QString* error = nullptr);
bool replaceFileAtomically(const QString& stagedPath, const QString& destPath, QString* error = nullptr);

class ScopedDllSearchDirectory final
{
public:
    explicit ScopedDllSearchDirectory(const QString& directory);
    ~ScopedDllSearchDirectory();
    ScopedDllSearchDirectory(const ScopedDllSearchDirectory&) = delete;
    ScopedDllSearchDirectory& operator=(const ScopedDllSearchDirectory&) = delete;

private:
#ifdef Q_OS_WIN
    std::unique_lock<std::mutex> lock_;
    std::wstring previousDirectory_;
    bool changed_ = false;
    void* cookie_ = nullptr;
#endif
};

bool downloadFile(const QString& url, const QString& destPath, const std::atomic<bool>& cancelled,
                  const ByteProgress& progress = {}, QString* error = nullptr,
                  const DownloadOptions& options = {});
bool downloadFile(const QString& url, const QString& destPath, const std::atomic<bool>& cancelled,
                  const ByteProgress& progress, QString* error, int stallTimeoutMs);

bool downloadWithFallback(const QStringList& urls, const QString& destPath, const std::atomic<bool>& cancelled,
                          const ByteProgress& progress = {}, QString* error = nullptr,
                          const DownloadOptions& options = {});
bool downloadWithFallback(const QStringList& urls, const QString& destPath, const std::atomic<bool>& cancelled,
                          const ByteProgress& progress, QString* error, int stallTimeoutMs);

bool extractTarGz(const QString& archivePath, const QString& destDir, QString* error = nullptr,
                  const std::atomic<bool>* cancelled = nullptr);
bool extractZip(const QString& archivePath, const QString& destDir, QString* error = nullptr,
                const std::atomic<bool>* cancelled = nullptr);
bool extractZipPrefixFlat(const QString& archivePath, const QString& entryGlob, const QString& destDir,
                          QString* error = nullptr, const std::atomic<bool>* cancelled = nullptr);
bool extractGzip(const QString& gzPath, const QString& outPath, QString* error = nullptr,
                 const std::atomic<bool>* cancelled = nullptr);
QString findFileRecursive(const QString& rootDir, const QString& fileName);

} // namespace OfflineModelDownloader
