#pragma once

#include <QDateTime>
#include <QString>

#include <array>

enum class CaptureOutputKind { Screenshot, Recording, Count };

struct CaptureOutputSettings
{
    QString directory;
    QString nameTemplate;
    int retentionDays = -1;
    bool operator==(const CaptureOutputSettings&) const = default;
};

namespace CaptureOutput {

inline constexpr std::array kinds{CaptureOutputKind::Screenshot, CaptureOutputKind::Recording};
inline constexpr std::array retentionOptions{1, 3, 7, 30, -1};

QString defaultNameTemplate(CaptureOutputKind kind);
QString fileName(CaptureOutputKind kind, const QString& nameTemplate, const QString& suffix,
                 QDateTime time = QDateTime::currentDateTime());
QString suggestedPath(CaptureOutputKind kind, const CaptureOutputSettings& settings, const QString& suffix,
                      QDateTime time = QDateTime::currentDateTime(), bool reserve = false);
void releasePath(const QString& path);

}
