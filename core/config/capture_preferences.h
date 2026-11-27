#pragma once

#include "platform/ocr_backend.h"

#include <QKeySequence>
#include <QVariantMap>

#include <array>

class QScreen;
enum class CaptureMode { Region, FullScreen, Repeat, FocusedWindow, Recording, Demo, Count };
inline constexpr int captureModeCount = int(CaptureMode::Count);

struct CapturePreferences
{
    enum class ToolbarAlignment { Left = 0, Right = 1, Center = 2 };

    bool snapToWindows = true;
    bool snapToElements = true;
    bool copyAutomatically = false;
    bool recordHistory = true;
    int recordFramesPerSecond = 6;
    int screenshotCornerRadius = 0;
    bool whiteboard = false;
    OcrEngine ocrEngine = OcrEngine::Automatic;
    ToolbarAlignment toolbarAlignment = ToolbarAlignment::Left;
    std::array<QKeySequence, captureModeCount> shortcuts{defaultShortcut()};
    Qt::ColorScheme theme = Qt::ColorScheme::Unknown;

    static QKeySequence defaultShortcut();
    static CapturePreferences load();
    static QVariantMap lastSelection();
    static void setLastSelection(const QScreen& screen, const QRectF& region);
    bool save() const;
};
