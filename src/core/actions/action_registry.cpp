#include "action_registry.h"

#include <algorithm>

const std::array<ActionInfo, int(ActionId::Count)>& ActionRegistry::actions()
{
    using Group = ActionInfo::MenuGroup;
#ifdef Q_OS_MACOS
    static const QKeySequence regionShortcut(Qt::META | Qt::ALT | Qt::Key_A);
    static const QKeySequence clipboardShortcut(Qt::META | Qt::ALT | Qt::Key_V);
#else
    static const QKeySequence regionShortcut(Qt::CTRL | Qt::Key_1);
    static const QKeySequence clipboardShortcut(Qt::CTRL | Qt::ALT | Qt::Key_V);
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
        {ActionId::Clipboard, QStringLiteral("快捷剪贴板"), Group::Tools, QStringLiteral("clipboard/shortcut"), clipboardShortcut},
        {ActionId::History, QStringLiteral("历史记录"), Group::Tools, {}, {}},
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
        {QStringLiteral("取消截图"), QKeySequence(Qt::Key_Escape)},
        {QStringLiteral("复制选区"), QKeySequence(Qt::Key_Return)},
        {QStringLiteral("撤销标注"), QKeySequence(QKeySequence::Undo)},
        {QStringLiteral("重做标注"), QKeySequence(QKeySequence::Redo)},
        {QStringLiteral("保存选区"), QKeySequence(QKeySequence::Save)},
        {QStringLiteral("切换色值格式（放大镜）"), QKeySequence(Qt::Key_Tab)},
        {QStringLiteral("复制色值（放大镜）"), QKeySequence(QKeySequence::Copy)},
        {QStringLiteral("文字识别（截图）"), QKeySequence(Qt::Key_W)},
        {QStringLiteral("手动识别二维码（截图）"), QKeySequence(Qt::Key_Q)},
        {QStringLiteral("收起／展开截图工具栏"), QKeySequence(Qt::Key_F1)},
        {QStringLiteral("编组标注"), QKeySequence(Qt::CTRL | Qt::Key_G)},
        {QStringLiteral("取消标注编组"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G)},
    }};
    return shortcuts;
}

OverlayShortcutSequences ActionRegistry::defaultOverlayShortcuts()
{
    OverlayShortcutSequences sequences;
    const auto& infos = overlayShortcuts();
    for (int i = 0; i < int(OverlayShortcut::Count); ++i) {
        sequences[i] = infos[i].key;
    }
    return sequences;
}

QString ActionRegistry::overlayShortcutKey(OverlayShortcut id)
{
    static constexpr std::array<const char*, int(OverlayShortcut::Count)> keys{
        "overlayShortcuts/cancel",
        "overlayShortcuts/copy",
        "overlayShortcuts/undo",
        "overlayShortcuts/redo",
        "overlayShortcuts/save",
        "overlayShortcuts/toggleColorFormat",
        "overlayShortcuts/copyColor",
        "overlayShortcuts/ocr",
        "overlayShortcuts/scanQr",
        "overlayShortcuts/toggleToolbar",
        "overlayShortcuts/groupAnnotations",
        "overlayShortcuts/ungroupAnnotations",
    };
    return QString::fromLatin1(keys[int(id)]);
}
