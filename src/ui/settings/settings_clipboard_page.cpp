#include "settings/settings_page_helpers.h"

#include "theme/theme_manager.h"

#include <QButtonGroup>

using namespace SettingsUi;

void SettingsWindow::buildClipboard(QVBoxLayout& page, ThemeManager& themes)
{
    addRow(page, QStringLiteral("记录剪贴板历史"),
           preferenceToggle(themes, "clipboardHistoryEnabled", &CapturePreferences::clipboardHistoryEnabled),
           compactRowHeight, label(QStringLiteral("新复制的内容保存在本机。关闭后暂停记录，已有历史仍可使用。"), "secondary"));
    addRow(page, QStringLiteral("选中后自动粘贴"),
           preferenceToggle(themes, "clipboardAutoPaste", &CapturePreferences::clipboardAutoPaste));
#ifdef Q_OS_MACOS
    auto* clipboardPermission = accessibilityPermissionButton();
    clipboardPermission->setToolTip(QStringLiteral("自动粘贴需要 macOS 辅助功能权限"));
    addRow(page, QStringLiteral("辅助功能权限"), clipboardPermission);
#endif
    addRow(page, QStringLiteral("记录文本和链接"),
           preferenceToggle(themes, "clipboardRecordText", &CapturePreferences::clipboardRecordText));
    addRow(page, QStringLiteral("记录图片"),
           preferenceToggle(themes, "clipboardRecordImages", &CapturePreferences::clipboardRecordImages));
    addRow(page, QStringLiteral("记录文件"),
           preferenceToggle(themes, "clipboardRecordFiles", &CapturePreferences::clipboardRecordFiles));
    addRow(page, QStringLiteral("悬停预览"),
           preferenceToggle(themes, "quickClipboardHoverPreview", &CapturePreferences::clipboardHoverPreview));
    auto* clipboardShortcut = new QPushButton(QStringLiteral("设置呼出快捷键"));
    connect(clipboardShortcut, &QPushButton::clicked, this, [this] { navigation_->button(globalShortcutsPage_)->setChecked(true); });
    addRow(page, QStringLiteral("快捷键"), clipboardShortcut);
    auto* entryLimit = preferenceNumber("clipboardEntryLimit", &CapturePreferences::clipboardEntryLimit, 20, 300);
    entryLimit->setFixedWidth(140);
    entryLimit->setSuffix(QStringLiteral(" 条"));
    addRow(page, QStringLiteral("保留条数"), entryLimit);
    auto* diskBudget = preferenceNumber("clipboardDiskBudgetMiB", &CapturePreferences::clipboardDiskBudgetMiB, 64, 1024);
    diskBudget->setFixedWidth(140);
    diskBudget->setSuffix(QStringLiteral(" MiB"));
    addRow(page, QStringLiteral("磁盘预算"), diskBudget);
    auto* manageClipboard = new QPushButton(QStringLiteral("管理与清理历史"));
    connect(manageClipboard, &QPushButton::clicked, this, &SettingsWindow::selectClipboardHistory);
    addRow(page, QStringLiteral("本机历史"), manageClipboard);
    page.addStretch();
}
