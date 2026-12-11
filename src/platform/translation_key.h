#pragma once

#include <QString>

QString loadTranslationKey(const QString& endpoint);
bool saveTranslationKey(const QString& endpoint, const QString& key);
