#pragma once

#include <QList>
#include <QString>
#include <QStringList>

struct ModelComponentInfo
{
    QString id;
    QString name;
    QString description;
    bool installed = false;
    QStringList badges;
};

namespace ModelManager {

QString defaultDirectory();
QString directory();
bool setDirectory(const QString& path);
bool migrateDirectory(const QString& targetPath, QString* error = nullptr);
QStringList installedTesseractLanguages();
QList<ModelComponentInfo> components();

} // namespace ModelManager
