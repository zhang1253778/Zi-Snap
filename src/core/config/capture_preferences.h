#pragma once

#include "actions/action_registry.h"
#include "actions/capture_toolbar.h"
#include "config/capture_output.h"
#include "capture/capture_media.h"
#include "platform/ocr_backend.h"

#include <QVariantMap>

class QScreen;

struct CapturePreferences
{
    enum class ToolbarAlignment { Left = 0, Right = 1, Center = 2 };
    enum class PinWheel { Zoom, Crop, Opacity };
    enum class FinishAction { CopyImage, SaveCopyImage, SaveCopyFile };
    enum class Section { Basic, Recording, Output, Recognition, Other, Toolbar, Appearance, SystemKeys };

    struct InitialToolDefaults
    {
        AnnotationShape rectShape = AnnotationShape::Rectangle;
        ArrowForm arrowForm = ArrowForm::Default;
        LineForm lineForm = LineForm::Plain;
        PenForm penForm = PenForm::Regular;
        NumberForm numberForm = NumberForm::Digits;
        int lineWidth = 4;
        int textSize = 24;
        int numberSize = 32;
        int mosaicSize = 16;
        bool operator==(const InitialToolDefaults&) const = default;
    };

    struct LastToolStyle
    {
        bool valid = false;
        QColor color = defaultAnnotationColor;
        AnnotationShape rectShape = AnnotationShape::Rectangle;
        ArrowForm arrowForm = ArrowForm::Default;
        LineForm lineForm = LineForm::Plain;
        PenForm penForm = PenForm::Regular;
        NumberForm numberForm = NumberForm::Digits;
        int lineWidth = 4;
        int textSize = 24;
        int numberSize = 32;
        int mosaicSize = 16;
        int mosaicBrushWidth = mosaicBrushWidths[1];
        bool operator==(const LastToolStyle&) const = default;
    };

    struct ScreenshotShadow
    {
        bool enabled = false;
        QColor color{0, 0, 0, 64};
        bool operator==(const ScreenshotShadow&) const = default;
    };

    bool snapToWindows = true;
    bool snapToElements = true;
    bool copyAutomatically = false;
    bool recordHistory = true;
    int recordFramesPerSecond = 6;
    int screenshotCornerRadius = 0;
    bool whiteboard = false;
    bool cancelConfirmDialog = false;
    bool pinAutoOcr = false;
    int demoDefaultTool = 0; // 0 = laser, 1 = pen, 2 = none
    int demoEdgeBehavior = 0; // 0 = snap, 1 = auto-hide, 2 = off
    FinishAction finishAction = FinishAction::CopyImage;
    PinWheel pinWheel = PinWheel::Zoom;
    bool pinCloseOnDoubleClick = false;
    bool pinAutoFit = true;
    bool pinBorder = true;
    QColor pinBorderColor = QColor("#34c759");
    int pinBorderWidth = 2;
    int pinBorderRadius = 7;
    RecordingFormat recordingFormat = supportedRecordingFormats().front().id;
    bool recordSystemAudio = false;
    bool recordMicrophone = false;
    bool recordDefaultPierce = false;
    bool hideToolbarInRecord = false;
    bool ocrReflow = false;
    bool dictionaryMode = false;
    bool quickTranslateNewSession = false;
    bool clipboardHistoryEnabled = false;
    bool historyHoverPreview = true;
    bool featureTips = true;
    bool shortcutTips = true;
    bool rememberToolStyle = true;
    bool pauseHotkeyInFullscreen = false;
    bool silentCapture = false;
    OcrEngine ocrEngine = OcrEngine::Automatic;
    ToolbarAlignment toolbarAlignment = ToolbarAlignment::Left;
    CaptureToolbar::Layout captureToolbar = CaptureToolbar::defaults();
    std::array<CaptureToolbar::Layout, int(CaptureToolbar::Kind::Count)> toolbarLayouts{
        CaptureToolbar::defaults(CaptureToolbar::Kind::Screenshot),
        CaptureToolbar::defaults(CaptureToolbar::Kind::Recording),
        CaptureToolbar::defaults(CaptureToolbar::Kind::Demo),
        CaptureToolbar::defaults(CaptureToolbar::Kind::Pin),
    };
    InitialToolDefaults initialTools;
    CaptureToolbar::Appearance toolbarAppearance;
    GlobalShortcutSequences shortcuts = ActionRegistry::defaultShortcuts();
    OverlayShortcutSequences overlayShortcuts = ActionRegistry::defaultOverlayShortcuts();
    Qt::ColorScheme theme = Qt::ColorScheme::Unknown;
    std::array<CaptureOutputSettings, int(CaptureOutputKind::Count)> fileOutput;

    CaptureOutputSettings& output(CaptureOutputKind kind) { return fileOutput[int(kind)]; }
    const CaptureOutputSettings& output(CaptureOutputKind kind) const { return fileOutput[int(kind)]; }
    CaptureToolbar::Layout& toolbarLayout(CaptureToolbar::Kind kind)
    {
        return kind == CaptureToolbar::Kind::Screenshot ? captureToolbar : toolbarLayouts[int(kind)];
    }
    const CaptureToolbar::Layout& toolbarLayout(CaptureToolbar::Kind kind) const
    {
        return kind == CaptureToolbar::Kind::Screenshot ? captureToolbar : toolbarLayouts[int(kind)];
    }

    static CapturePreferences load();
    static CaptureOutputSettings loadOutput(CaptureOutputKind kind);
    static QVariantMap lastSelection();
    static void setLastSelection(const QScreen& screen, const QRectF& region);
    static ScreenshotShadow loadScreenshotShadow();
    static void saveScreenshotShadow(const ScreenshotShadow& shadow);
    static LastToolStyle loadLastToolStyle();
    static void saveLastToolStyle(const LastToolStyle& style);
    static void clearLastToolStyle();
    bool save() const;
    void reset(Section section);
    bool atDefaults(Section section) const;
    bool operator==(const CapturePreferences&) const = default;
};
