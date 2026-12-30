#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

struct OfflineTranslationPackInfo
{
    QString id;
    QString name;
    QString sizeHint;
    QStringList pairIds;
};

struct OfflineTranslationProgress
{
    double fraction = 0.0; // 0.0 .. 1.0
    QString stage;
    bool indeterminate = false;
};

struct OfflineTranslationResult
{
    QString text;
    QStringList parts;
    QString error;
};

namespace OfflineTranslation {

const QList<OfflineTranslationPackInfo>& packs();
QString packName(const QString& packId);
bool isPlatformSupported();
QString unsupportedReason();

QString runtimePath();
QString modelsDirectory();
bool isRuntimeInstalled();
bool isPackInstalled(const QString& packId);
QStringList installedPacks();
bool isAnyPackInstalled();

QStringList resolvePairIds(const QString& sourceLang, const QString& targetLang);
QString missingPackMessage(const QString& sourceLang, const QString& targetLang);
QStringList expectedPackSha256s(const QString& packId);

bool installPackSync(const QString& packId, const std::atomic<bool>& cancelled,
                     const std::function<void(const OfflineTranslationProgress&)>& onProgress = {},
                     QString* error = nullptr);
bool uninstallPack(const QString& packId);
void release();
void setIdleUnloadTimeoutMs(int ms);
int idleUnloadTimeoutMs();

OfflineTranslationResult translateSync(const QString& sourceLang, const QString& targetLang,
                                       const QString& text, const QStringList& parts = {});

} // namespace OfflineTranslation
