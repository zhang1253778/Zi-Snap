#pragma once

#include <QString>

#include <atomic>

namespace SafeArchive {

struct ExtractOptions
{
    qint64 maxTotalBytes = 512LL * 1024 * 1024;
    int maxEntries = 4096;
    const std::atomic<bool>* cancelled = nullptr;
};

bool replaceFileAtomically(const QString& stagedPath, const QString& destPath, QString* error = nullptr);

bool extractGzip(const QString& gzPath, const QString& outPath, const ExtractOptions& options = {},
                 QString* error = nullptr);
bool extractTarGz(const QString& archivePath, const QString& destDir, const ExtractOptions& options = {},
                  QString* error = nullptr);
bool extractZip(const QString& archivePath, const QString& destDir, const ExtractOptions& options = {},
                QString* error = nullptr);
bool extractZipPrefixFlat(const QString& archivePath, const QString& entryGlob, const QString& destDir,
                          const ExtractOptions& options = {}, QString* error = nullptr);

} // namespace SafeArchive
