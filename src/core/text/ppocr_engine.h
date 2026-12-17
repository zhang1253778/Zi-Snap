#pragma once

#include "platform/ocr_backend.h"

#include <QList>
#include <QString>

#include <atomic>
#include <functional>

enum class PpOcrVariant { Tiny = 0, Small = 1 };

struct PpOcrVariantInfo
{
    PpOcrVariant variant;
    QString id;
    QString name;
    QString sizeHint;
    QString description;
};

struct PpOcrDownloadProgress
{
    double fraction = 0.0; // 0.0 .. 1.0
    QString stage;
};

namespace PpOcrEngine {

const QList<PpOcrVariantInfo>& variants();
PpOcrVariant clampVariant(int value);
QString variantLabel(PpOcrVariant variant);
bool isPlatformSupported();
QString unsupportedReason();

QString runtimePath();
QString modelDirectory(PpOcrVariant variant);
bool isRuntimeInstalled();
bool isModelInstalled(PpOcrVariant variant);
bool isInstalled(PpOcrVariant variant);
bool isAnyInstalled();

bool installSync(PpOcrVariant variant, const std::atomic<bool>& cancelled,
                 const std::function<void(const PpOcrDownloadProgress&)>& onProgress = {},
                 QString* error = nullptr);
bool uninstall(PpOcrVariant variant);
void release();

const OcrBackend& backend();

} // namespace PpOcrEngine
