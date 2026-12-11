#include "clipboard_monitor.h"

#include "config/clipboard_history.h"

#include <QClipboard>
#include <QGuiApplication>

#ifdef Q_OS_MACOS
std::unique_ptr<QObject> monitorMacClipboard(ClipboardHistory& history);
#endif

std::unique_ptr<QObject> monitorClipboard(ClipboardHistory& history)
{
#ifdef Q_OS_MACOS
    if (QGuiApplication::platformName() == QStringLiteral("cocoa")) {
        return monitorMacClipboard(history);
    }
#endif
    auto monitor = std::make_unique<QObject>();
    QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged,
                     monitor.get(), [&history] { history.captureClipboard(); }, Qt::QueuedConnection);
    return monitor;
}
