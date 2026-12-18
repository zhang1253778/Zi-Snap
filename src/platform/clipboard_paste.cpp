#include "clipboard_paste.h"

#include <QtGlobal>

bool matchesClipboardPasteWindow(bool sameAccessibilityWindow, std::uint32_t savedWindowId, std::uint32_t currentWindowId)
{
    return sameAccessibilityWindow || (savedWindowId != 0 && savedWindowId == currentWindowId);
}

#ifdef Q_OS_WIN
#include <windows.h>

#include <initializer_list>

std::uint64_t clipboardSequenceNumber() { return GetClipboardSequenceNumber(); }

ClipboardPasteTarget foregroundClipboardPasteTarget()
{
    const HWND window = GetForegroundWindow();
    DWORD process = 0;
    const DWORD thread = GetWindowThreadProcessId(window, &process);
    GUITHREADINFO original{sizeof(GUITHREADINFO)};
    if (!thread || process == GetCurrentProcessId() || !GetGUIThreadInfo(thread, &original) || !original.hwndFocus) return {};
    return {
        [window] { SetForegroundWindow(window); },
        [window, thread, focus = original.hwndFocus] {
            using Result = ClipboardPasteResult;
            const HWND currentWindow = GetForegroundWindow();
            if (currentWindow != window) {
                DWORD currentProcess = 0;
                GetWindowThreadProcessId(currentWindow, &currentProcess);
                return !currentProcess || currentProcess == GetCurrentProcessId()
                    ? Result::WaitingForFocus : Result::TargetChanged;
            }
            GUITHREADINFO current{sizeof(GUITHREADINFO)};
            if (!GetGUIThreadInfo(thread, &current) || current.hwndFocus != focus) return Result::WaitingForFocus;
            for (const int key : {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN}) {
                if (GetAsyncKeyState(key) & 0x8000) return Result::WaitingForFocus;
            }
            INPUT keys[4]{};
            for (auto& key : keys) key.type = INPUT_KEYBOARD;
            keys[0].ki.wVk = keys[3].ki.wVk = VK_CONTROL;
            keys[1].ki.wVk = keys[2].ki.wVk = 'V';
            keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
            return SendInput(4, keys, sizeof(INPUT)) == 4 ? Result::Sent : Result::Unavailable;
        }
    };
}
#elif !defined(Q_OS_MACOS)
ClipboardPasteTarget foregroundClipboardPasteTarget() { return {}; }
std::uint64_t clipboardSequenceNumber() { return 0; }
#endif
