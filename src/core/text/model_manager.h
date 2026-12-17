#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <shared_mutex>

struct ModelComponentInfo
{
    QString id;
    QString name;
    QString description;
    bool installed = false;
    QStringList badges;
};

namespace ModelManager {

std::shared_mutex& storageMutex();

QString defaultDirectory();
QString directory();
bool setDirectory(const QString& path);
bool migrateDirectory(const QString& targetPath, QString* error = nullptr);
int cleanupStaleTempFiles();
QStringList installedTesseractLanguages();
QList<ModelComponentInfo> components();

} // namespace ModelManager
