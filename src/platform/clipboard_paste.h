#pragma once

#include <cstdint>
#include <functional>

enum class ClipboardPasteResult { Sent, WaitingForFocus, TargetChanged, AccessDenied, NoTargetWindow, Unavailable };

struct ClipboardPasteTarget
{
    std::function<void()> restore;
    std::function<ClipboardPasteResult()> paste;
};

ClipboardPasteTarget foregroundClipboardPasteTarget();
std::uint64_t clipboardSequenceNumber();
bool matchesClipboardPasteWindow(bool sameAccessibilityWindow, std::uint32_t savedWindowId, std::uint32_t currentWindowId);
