#pragma once

#include "config/capture_preferences.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

namespace TestSupport {

inline const auto kClipboardBeforeExport = QStringLiteral("Clipboard before export");

class CoreTestBase : public QObject
{
protected:
    void initCoreTestCase(const QString& orgName)
    {
        QVERIFY(temp_.isValid());
        QCoreApplication::setOrganizationName(orgName);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp_.path());
    }

    void resetCoreTestState()
    {
        QSettings().clear();
        CapturePreferences::invalidateCache();
        QGuiApplication::clipboard()->setText(kClipboardBeforeExport);
    }

    QTemporaryDir temp_;
};

} // namespace TestSupport
