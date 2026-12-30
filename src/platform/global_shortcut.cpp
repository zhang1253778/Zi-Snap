#include "global_shortcut.h"
#include "config/perf_trace.h"

#include <QCoreApplication>

#include <array>
#include <utility>

#ifdef Q_OS_MACOS
#include <Carbon/Carbon.h>
#elif defined(Q_OS_WIN)
#include <QAbstractNativeEventFilter>
#include <qt_windows.h>
#endif

namespace {

#ifdef Q_OS_MACOS
constexpr OSType shortcutSignature = 0x5a534e50; // ZSNP
UInt32 nextMacHotkeyId = 0;

int macKey(Qt::Key key)
{
    constexpr std::array letters{
        kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F,
        kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L,
        kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
        kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X,
        kVK_ANSI_Y, kVK_ANSI_Z
    };
    constexpr std::array digits{
        kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5,
        kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9
    };
    constexpr std::array functions{
        kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6,
        kVK_F7, kVK_F8, kVK_F9, kVK_F10, kVK_F11, kVK_F12
    };
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return letters[key - Qt::Key_A];
    if (key >= Qt::Key_0 && key <= Qt::Key_9) return digits[key - Qt::Key_0];
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return functions[key - Qt::Key_F1];
    if (key == Qt::Key_Space) return kVK_Space;
    return -1;
}
#elif defined(Q_OS_WIN)
int nextWindowsHotkeyPair = 1;

int windowsKey(Qt::Key key)
{
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) return key;
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return VK_F1 + key - Qt::Key_F1;
    if (key == Qt::Key_Space) return VK_SPACE;
    return -1;
}
#endif

} // namespace

struct GlobalShortcut::Native
#ifdef Q_OS_WIN
    : QAbstractNativeEventFilter
#endif
{
    std::function<void()> activated;
#ifdef Q_OS_MACOS
    EventHandlerRef handler = nullptr;
    EventHotKeyRef registration = nullptr;
    UInt32 activeId = 0;
#elif defined(Q_OS_WIN)
    const int firstId = std::exchange(nextWindowsHotkeyPair, nextWindowsHotkeyPair + 2);
    int activeId = 0;

    bool nativeEventFilter(const QByteArray& type, void* event, qintptr*) override
    {
        if (type != "windows_dispatcher_MSG" && type != "windows_generic_MSG") return false;
        const auto* message = static_cast<MSG*>(event);
        if (message->message != WM_HOTKEY || !activeId || message->wParam != WPARAM(activeId)) return false;
        PerfTrace::stashTrigger(PerfTrace::TriggerSource::GlobalHotkey);
        activated();
        return true;
    }
#endif
};

GlobalShortcut::GlobalShortcut(std::function<void()> activated) : native_(std::make_unique<Native>())
{
    native_->activated = std::move(activated);
#ifdef Q_OS_MACOS
    const EventTypeSpec type{kEventClassKeyboard, kEventHotKeyPressed};
    InstallEventHandler(GetApplicationEventTarget(), +[](EventHandlerCallRef, EventRef event, void* data) -> OSStatus {
        auto& self = *static_cast<Native*>(data);
        EventHotKeyID id{};
        if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                              nullptr, sizeof(id), nullptr, &id) != noErr ||
            id.signature != shortcutSignature || id.id != self.activeId) return eventNotHandledErr;
        PerfTrace::stashTrigger(PerfTrace::TriggerSource::GlobalHotkey);
        self.activated();
        return noErr;
    }, 1, &type, native_.get(), &native_->handler);
#elif defined(Q_OS_WIN)
    QCoreApplication::instance()->installNativeEventFilter(native_.get());
#endif
}

GlobalShortcut::~GlobalShortcut()
{
    setSequence({});
#ifdef Q_OS_MACOS
    if (native_->handler) RemoveEventHandler(native_->handler);
#elif defined(Q_OS_WIN)
    QCoreApplication::instance()->removeNativeEventFilter(native_.get());
#endif
}

GlobalShortcut::Result GlobalShortcut::setSequence(const QKeySequence& sequence)
{
    if (sequence == sequence_) return Result::Applied;
    if (sequence.count() > 1) return Result::Unsupported;

    if (sequence.isEmpty()) {
#ifdef Q_OS_MACOS
        if (native_->registration) UnregisterEventHotKey(std::exchange(native_->registration, nullptr));
        native_->activeId = 0;
#elif defined(Q_OS_WIN)
        if (native_->activeId) UnregisterHotKey(nullptr, std::exchange(native_->activeId, 0));
#endif
        sequence_ = QKeySequence{};
        return Result::Applied;
    }

    const auto modifiers = sequence[0].keyboardModifiers();
    const auto key = sequence[0].key();
    constexpr auto supported = Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier | Qt::ShiftModifier;
    if ((modifiers & ~supported) || (!modifiers && (key < Qt::Key_F1 || key > Qt::Key_F12)))
        return Result::Unsupported;

#ifdef Q_OS_MACOS
    const int virtualKey = macKey(key);
    if (virtualKey < 0) return Result::Unsupported;
    if (!native_->handler) return Result::Unavailable;
    UInt32 flags = 0;
    if (modifiers & Qt::ControlModifier) flags |= cmdKey;
    if (modifiers & Qt::MetaModifier) flags |= controlKey;
    if (modifiers & Qt::AltModifier) flags |= optionKey;
    if (modifiers & Qt::ShiftModifier) flags |= shiftKey;
    const EventHotKeyID id{shortcutSignature, ++nextMacHotkeyId};
    EventHotKeyRef replacement = nullptr;
    if (RegisterEventHotKey(virtualKey, flags, id, GetApplicationEventTarget(), kEventHotKeyExclusive, &replacement) != noErr)
        return Result::Unavailable;
    if (native_->registration) UnregisterEventHotKey(native_->registration);
    native_->registration = replacement;
    native_->activeId = id.id;
#elif defined(Q_OS_WIN)
    const int virtualKey = windowsKey(key);
    if (virtualKey < 0) return Result::Unsupported;
    UINT flags = MOD_NOREPEAT;
    if (modifiers & Qt::ControlModifier) flags |= MOD_CONTROL;
    if (modifiers & Qt::MetaModifier) flags |= MOD_WIN;
    if (modifiers & Qt::AltModifier) flags |= MOD_ALT;
    if (modifiers & Qt::ShiftModifier) flags |= MOD_SHIFT;
    const int id = native_->activeId == native_->firstId ? native_->firstId + 1 : native_->firstId;
    if (!RegisterHotKey(nullptr, id, flags, UINT(virtualKey))) return Result::Unavailable;
    if (native_->activeId) UnregisterHotKey(nullptr, native_->activeId);
    native_->activeId = id;
#else
    return Result::Unavailable;
#endif
    sequence_ = sequence;
    return Result::Applied;
}
