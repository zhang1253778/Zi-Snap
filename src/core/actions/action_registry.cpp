#include "action_registry.h"

#include <algorithm>

const std::array<ActionInfo, int(ActionId::Count)>& ActionRegistry::actions()
{
    using Group = ActionInfo::MenuGroup;
#ifdef Q_OS_MACOS
    static const QKeySequence regionShortcut(Qt::META | Qt::ALT | Qt::Key_A);
#else
    static const QKeySequence regionShortcut(Qt::CTRL | Qt::Key_1);
#endif
    static const std::array<ActionInfo, int(ActionId::Count)> registry{{
        {ActionId::Region, QStringLiteral("区域截图"), Group::Capture, QStringLiteral("capture/shortcut"), regionShortcut},
        {ActionId::FullScreen, QStringLiteral("截取全屏"), Group::Capture, QStringLiteral("capture/fullScreenShortcut"), {}},
        {ActionId::Repeat, QStringLiteral("重复截图"), Group::Capture, QStringLiteral("capture/repeatShortcut"), {}},
        {ActionId::FocusedWindow, QStringLiteral("截取焦点窗口"), Group::Capture, QStringLiteral("capture/focusedWindowShortcut"), {}},
        {ActionId::LongCapture, QStringLiteral("滚动长截图"), Group::Capture, QStringLiteral("capture/longShortcut"), {}},
        {ActionId::Recording, QStringLiteral("屏幕录制"), Group::Capture, QStringLiteral("record/shortcut"), {}},
        {ActionId::Demo, QStringLiteral("演示画布"), Group::Capture, QStringLiteral("demo/shortcut"), {}},
        {ActionId::ImageEditor, QStringLiteral("图片编辑"), Group::Tools, {}, {}},
        {ActionId::QuickTranslate, QStringLiteral("快捷翻译"), Group::Tools, QStringLiteral("translation/shortcut"), {}},
        {ActionId::History, QStringLiteral("截图历史"), Group::Tools, {}, {}},
        {ActionId::OpenDirectory, QStringLiteral("打开截图目录"), Group::Tools, {}, {}},
        {ActionId::Settings, QStringLiteral("设置中心"), Group::Application, {}, {}},
        {ActionId::Quit, QStringLiteral("退出"), Group::Application, {}, {}},
    }};
    return registry;
}

const ActionInfo& ActionRegistry::info(ActionId id)
{
    return *std::ranges::find(actions(), id, &ActionInfo::id);
}

GlobalShortcutSequences ActionRegistry::defaultShortcuts()
{
    GlobalShortcutSequences sequences;
    for (const auto& action : actions()) {
        if (action.supportsGlobalShortcut()) sequences[int(action.id)] = action.defaultShortcut;
    }
    return sequences;
}

const std::array<OverlayShortcutInfo, int(OverlayShortcut::Count)>& ActionRegistry::overlayShortcuts()
{
    static const std::array<OverlayShortcutInfo, int(OverlayShortcut::Count)> shortcuts{{
        {QStringLiteral("取消截图"), QKeySequence(Qt::Key_Escape), QKeySequence::PortableText},
        {QStringLiteral("复制选区"), QKeySequence(Qt::Key_Return), QKeySequence::PortableText},
        {QStringLiteral("撤销标注"), QKeySequence(QKeySequence::Undo)},
        {QStringLiteral("保存选区"), QKeySequence(QKeySequence::Save)},
    }};
    return shortcuts;
}
