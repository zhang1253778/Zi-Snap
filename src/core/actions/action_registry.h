#pragma once

#include <QKeySequence>
#include <QString>

#include <array>

enum class ActionId {
    Region, FullScreen, Repeat, FocusedWindow, Recording, Demo, LongCapture, QuickTranslate,
    ImageEditor, History, OpenDirectory, Settings, Quit, Count
};

inline constexpr int globalShortcutCount = int(ActionId::ImageEditor);
using GlobalShortcutSequences = std::array<QKeySequence, globalShortcutCount>;

enum class OverlayShortcut {
    Cancel, Copy, Undo, Redo, Save, ToggleColorFormat, CopyColor, Ocr, ScanQr, ToggleToolbar,
    GroupAnnotations, UngroupAnnotations, Count
};
using OverlayShortcutSequences = std::array<QKeySequence, int(OverlayShortcut::Count)>;

struct OverlayShortcutInfo
{
    QString name;
    QKeySequence key;
    QKeySequence::SequenceFormat displayFormat = QKeySequence::NativeText;
};

struct ActionInfo
{
    enum class MenuGroup { Capture, Tools, Application };

    ActionId id;
    QString name;
    MenuGroup menuGroup;
    QString shortcutKey;
    QKeySequence defaultShortcut;

    bool supportsGlobalShortcut() const { return !shortcutKey.isEmpty(); }
};

namespace ActionRegistry {

const std::array<ActionInfo, int(ActionId::Count)>& actions();
const ActionInfo& info(ActionId id);
GlobalShortcutSequences defaultShortcuts();
const std::array<OverlayShortcutInfo, int(OverlayShortcut::Count)>& overlayShortcuts();
OverlayShortcutSequences defaultOverlayShortcuts();
QString overlayShortcutKey(OverlayShortcut id);

} // namespace ActionRegistry
