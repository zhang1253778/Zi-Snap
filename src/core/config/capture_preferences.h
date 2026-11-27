#pragma once

#include "actions/action_registry.h"
#include "platform/ocr_backend.h"

#include <QVariantMap>

class QScreen;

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
    GlobalShortcutSequences shortcuts = ActionRegistry::defaultShortcuts();
    Qt::ColorScheme theme = Qt::ColorScheme::Unknown;

    static CapturePreferences load();
    static QVariantMap lastSelection();
    static void setLastSelection(const QScreen& screen, const QRectF& region);
    bool save() const;
};
