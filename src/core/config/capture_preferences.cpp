#include "capture_preferences.h"

#include "capture_history.h"

#include <QScreen>
#include <QSettings>

#include <algorithm>

namespace {

const auto lastSelectionKey = QStringLiteral("capture/lastSelection");
const auto screenshotShadowKey = QStringLiteral("capture/screenshotShadow");
const auto ocrEngineKey = QStringLiteral("ocr/engine");
const auto toolbarLayoutKey = QStringLiteral("appearance/captureToolbar");

QString outputKey(CaptureOutputKind kind)
{
    return kind == CaptureOutputKind::Screenshot ? QStringLiteral("output/screenshot/") : QStringLiteral("output/recording/");
}

CaptureOutputSettings readOutput(const QSettings& settings, CaptureOutputKind kind)
{
    const auto key = outputKey(kind);
    const int days = settings.value(key + QStringLiteral("retentionDays"), -1).toInt();
    return {
        settings.value(key + QStringLiteral("directory")).toString(),
        settings.value(key + QStringLiteral("nameTemplate")).toString(),
        std::ranges::find(CaptureOutput::retentionOptions, days) != CaptureOutput::retentionOptions.end() ? days : -1,
    };
}

} // namespace

QVariantMap CapturePreferences::lastSelection()
{
    return QSettings().value(lastSelectionKey).toMap();
}

void CapturePreferences::setLastSelection(const QScreen& screen, const QRectF& region)
{
    QSettings().setValue(lastSelectionKey, QVariantMap{
        {QStringLiteral("screen"), screen.name()},
        {QStringLiteral("serial"), screen.serialNumber()},
        {QStringLiteral("origin"), screen.geometry().topLeft()},
        {QStringLiteral("region"), region}
    });
}

CapturePreferences::ScreenshotShadow CapturePreferences::loadScreenshotShadow()
{
    const auto stored = QSettings().value(screenshotShadowKey).toMap();
    const ScreenshotShadow defaults;
    return {
        stored.value(QStringLiteral("enabled"), defaults.enabled).toBool(),
        stored.value(QStringLiteral("color"), defaults.color).value<QColor>(),
    };
}

void CapturePreferences::saveScreenshotShadow(const ScreenshotShadow& shadow)
{
    QSettings settings;
    settings.setValue(screenshotShadowKey, QVariantMap{
        {QStringLiteral("enabled"), shadow.enabled},
        {QStringLiteral("color"), shadow.color},
    });
    settings.sync();
}

CapturePreferences::LastToolStyle CapturePreferences::loadLastToolStyle()
{
    const QSettings settings;
    LastToolStyle style;
    if (!settings.value(QStringLiteral("lastToolStyle/valid"), false).toBool()) return style;
    style.valid = true;
    const auto color = settings.value(QStringLiteral("lastToolStyle/color"), style.color).value<QColor>();
    if (color.isValid()) style.color = color;
    style.rectShape = AnnotationShape(qBound(0, settings.value(QStringLiteral("lastToolStyle/rectShape"), int(style.rectShape)).toInt(), 3));
    style.arrowForm = ArrowForm(qBound(0, settings.value(QStringLiteral("lastToolStyle/arrowForm"), int(style.arrowForm)).toInt(), 4));
    style.lineForm = LineForm(qBound(0, settings.value(QStringLiteral("lastToolStyle/lineForm"), int(style.lineForm)).toInt(), 5));
    style.penForm = PenForm(qBound(0, settings.value(QStringLiteral("lastToolStyle/penForm"), int(style.penForm)).toInt(), 2));
    style.numberForm = NumberForm(qBound(0, settings.value(QStringLiteral("lastToolStyle/numberForm"), int(style.numberForm)).toInt(), 2));
    style.lineWidth = qBound(1, settings.value(QStringLiteral("lastToolStyle/lineWidth"), style.lineWidth).toInt(), 32);
    style.textSize = qBound(10, settings.value(QStringLiteral("lastToolStyle/textSize"), style.textSize).toInt(), 96);
    style.numberSize = qBound(14, settings.value(QStringLiteral("lastToolStyle/numberSize"), style.numberSize).toInt(), 96);
    style.mosaicSize = qBound(4, settings.value(QStringLiteral("lastToolStyle/mosaicSize"), style.mosaicSize).toInt(), 48);
    const int brushWidth = settings.value(QStringLiteral("lastToolStyle/mosaicBrushWidth"), style.mosaicBrushWidth).toInt();
    if (std::ranges::find(mosaicBrushWidths, brushWidth) != mosaicBrushWidths.end()) style.mosaicBrushWidth = brushWidth;
    return style;
}

void CapturePreferences::saveLastToolStyle(const LastToolStyle& style)
{
    QSettings settings;
    settings.setValue(QStringLiteral("lastToolStyle/valid"), true);
    settings.setValue(QStringLiteral("lastToolStyle/color"), style.color);
    settings.setValue(QStringLiteral("lastToolStyle/rectShape"), int(style.rectShape));
    settings.setValue(QStringLiteral("lastToolStyle/arrowForm"), int(style.arrowForm));
    settings.setValue(QStringLiteral("lastToolStyle/lineForm"), int(style.lineForm));
    settings.setValue(QStringLiteral("lastToolStyle/penForm"), int(style.penForm));
    settings.setValue(QStringLiteral("lastToolStyle/numberForm"), int(style.numberForm));
    settings.setValue(QStringLiteral("lastToolStyle/lineWidth"), style.lineWidth);
    settings.setValue(QStringLiteral("lastToolStyle/textSize"), style.textSize);
    settings.setValue(QStringLiteral("lastToolStyle/numberSize"), style.numberSize);
    settings.setValue(QStringLiteral("lastToolStyle/mosaicSize"), style.mosaicSize);
    settings.setValue(QStringLiteral("lastToolStyle/mosaicBrushWidth"), style.mosaicBrushWidth);
    settings.sync();
}

void CapturePreferences::clearLastToolStyle()
{
    QSettings settings;
    settings.remove(QStringLiteral("lastToolStyle"));
    settings.sync();
}

CapturePreferences CapturePreferences::load()
{
    QSettings settings;
    CapturePreferences state;
    state.snapToWindows = settings.value(QStringLiteral("capture/snapToWindows"), state.snapToWindows).toBool();
    state.snapToElements = settings.value(QStringLiteral("capture/snapToElements"), state.snapToElements).toBool();
    state.copyAutomatically = settings.value(QStringLiteral("capture/copyAutomatically"), state.copyAutomatically).toBool();
    state.recordHistory = settings.value(QStringLiteral("capture/recordHistory"), state.recordHistory).toBool();
    state.recordFramesPerSecond = qBound(2, settings.value(QStringLiteral("record/fps"), state.recordFramesPerSecond).toInt(), 12);
    state.screenshotCornerRadius = qBound(0, settings.value(QStringLiteral("capture/cornerRadius"), state.screenshotCornerRadius).toInt(), 32);
    state.whiteboard = settings.value(QStringLiteral("demo/whiteboard"), state.whiteboard).toBool();
    state.cancelConfirmDialog = settings.value(QStringLiteral("capture/cancelConfirmDialog"), state.cancelConfirmDialog).toBool();
    state.pinAutoOcr = settings.value(QStringLiteral("pin/autoOcr"), state.pinAutoOcr).toBool();
    state.demoDefaultTool = qBound(0, settings.value(QStringLiteral("demo/defaultTool"), state.demoDefaultTool).toInt(), 2);
    state.demoEdgeBehavior = qBound(0, settings.value(QStringLiteral("demo/edgeBehavior"), state.demoEdgeBehavior).toInt(), 2);
    state.finishAction = FinishAction(settings.value(QStringLiteral("capture/finishAction"), int(state.finishAction)).toInt());
    state.pinWheel = PinWheel(settings.value(QStringLiteral("pin/wheel"), int(state.pinWheel)).toInt());
    state.pinCloseOnDoubleClick = settings.value(QStringLiteral("pin/closeOnDoubleClick"), state.pinCloseOnDoubleClick).toBool();
    state.pinAutoFit = settings.value(QStringLiteral("pin/autoFit"), state.pinAutoFit).toBool();
    state.pinBorder = settings.value(QStringLiteral("pin/border"), state.pinBorder).toBool();
    state.pinBorderColor = settings.value(QStringLiteral("pin/borderColor"), state.pinBorderColor).value<QColor>();
    state.pinBorderWidth = settings.value(QStringLiteral("pin/borderWidth"), state.pinBorderWidth).toInt();
    state.pinBorderRadius = settings.value(QStringLiteral("pin/borderRadius"), state.pinBorderRadius).toInt();
    state.recordingFormat = RecordingFormat(settings.value(QStringLiteral("record/format"), int(state.recordingFormat)).toInt());
    state.recordSystemAudio = settings.value(QStringLiteral("record/systemAudio"), state.recordSystemAudio).toBool();
    state.recordMicrophone = settings.value(QStringLiteral("record/microphone"), state.recordMicrophone).toBool();
    state.recordDefaultPierce = settings.value(QStringLiteral("record/defaultPierce"), state.recordDefaultPierce).toBool();
    state.hideToolbarInRecord = settings.value(QStringLiteral("record/hideToolbar"), state.hideToolbarInRecord).toBool();
    state.ocrReflow = settings.value(QStringLiteral("ocr/reflow"), state.ocrReflow).toBool();
    state.dictionaryMode = settings.value(QStringLiteral("translation/dictionaryMode"), state.dictionaryMode).toBool();
    state.quickTranslateNewSession = settings.value(QStringLiteral("translation/newSession"), state.quickTranslateNewSession).toBool();
    state.clipboardHistoryEnabled = settings.value(QStringLiteral("history/clipboardEnabled"), state.clipboardHistoryEnabled).toBool();
    state.historyHoverPreview = settings.value(QStringLiteral("history/hoverPreview"), state.historyHoverPreview).toBool();
    state.featureTips = settings.value(QStringLiteral("appearance/featureTips"), state.featureTips).toBool();
    state.shortcutTips = settings.value(QStringLiteral("appearance/shortcutTips"), state.shortcutTips).toBool();
    state.rememberToolStyle = settings.value(QStringLiteral("capture/rememberToolStyle"), state.rememberToolStyle).toBool();
    state.pauseHotkeyInFullscreen = settings.value(QStringLiteral("capture/pauseHotkeyInFullscreen"), state.pauseHotkeyInFullscreen).toBool();
    state.silentCapture = settings.value(QStringLiteral("capture/silentCapture"), state.silentCapture).toBool();
    state.initialTools.rectShape = AnnotationShape(qBound(0, settings.value(QStringLiteral("initialTools/rectShape"), int(state.initialTools.rectShape)).toInt(), 3));
    state.initialTools.arrowForm = ArrowForm(qBound(0, settings.value(QStringLiteral("initialTools/arrowForm"), int(state.initialTools.arrowForm)).toInt(), 4));
    state.initialTools.lineForm = LineForm(qBound(0, settings.value(QStringLiteral("initialTools/lineForm"), int(state.initialTools.lineForm)).toInt(), 5));
    state.initialTools.penForm = PenForm(qBound(0, settings.value(QStringLiteral("initialTools/penForm"), int(state.initialTools.penForm)).toInt(), 2));
    state.initialTools.numberForm = NumberForm(qBound(0, settings.value(QStringLiteral("initialTools/numberForm"), int(state.initialTools.numberForm)).toInt(), 2));
    state.initialTools.lineWidth = qBound(1, settings.value(QStringLiteral("initialTools/lineWidth"), state.initialTools.lineWidth).toInt(), 32);
    state.initialTools.textSize = qBound(10, settings.value(QStringLiteral("initialTools/textSize"), state.initialTools.textSize).toInt(), 96);
    state.initialTools.numberSize = qBound(14, settings.value(QStringLiteral("initialTools/numberSize"), state.initialTools.numberSize).toInt(), 96);
    state.initialTools.mosaicSize = qBound(4, settings.value(QStringLiteral("initialTools/mosaicSize"), state.initialTools.mosaicSize).toInt(), 48);
    state.toolbarAppearance.size = settings.value(QStringLiteral("appearance/toolbarSize"), state.toolbarAppearance.size).toInt();
    state.toolbarAppearance.theme = CaptureToolbar::Theme(settings.value(QStringLiteral("appearance/toolbarTheme"), int(state.toolbarAppearance.theme)).toInt());
    state.toolbarAppearance.background = settings.value(QStringLiteral("appearance/toolbarBackground"), state.toolbarAppearance.background).value<QColor>();
    state.toolbarAppearance.foreground = settings.value(QStringLiteral("appearance/toolbarForeground"), state.toolbarAppearance.foreground).value<QColor>();
    state.toolbarAppearance.accent = settings.value(QStringLiteral("appearance/toolbarAccent"), state.toolbarAppearance.accent).value<QColor>();
    const int engine = settings.value(ocrEngineKey, int(state.ocrEngine)).toInt();
    if (engine >= int(OcrEngine::Automatic) && engine <= int(OcrEngine::Tesseract)) {
        state.ocrEngine = OcrEngine(engine);
    }
    const int alignment = settings.value(QStringLiteral("capture/toolbarAlignment"), int(state.toolbarAlignment)).toInt();
    if (alignment == int(ToolbarAlignment::Right) || alignment == int(ToolbarAlignment::Center)) {
        state.toolbarAlignment = static_cast<ToolbarAlignment>(alignment);
    }
    for (int k = 0; k < int(CaptureToolbar::Kind::Count); ++k) {
        const auto kind = CaptureToolbar::Kind(k);
        const auto key = kind == CaptureToolbar::Kind::Screenshot
            ? toolbarLayoutKey : QStringLiteral("appearance/toolbarLayout_%1").arg(k);
        if (!settings.contains(key)) continue;
        auto items = settings.value(key).toStringList();
        if (items.removeAll(QStringLiteral("highlight")) > 0) settings.setValue(key, items);
        state.toolbarLayout(kind) = CaptureToolbar::decode(items);
    }
    state.toolbarLayouts[int(CaptureToolbar::Kind::Screenshot)] = state.captureToolbar;
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        const auto stored = settings.value(action.shortcutKey, action.defaultShortcut.toString(QKeySequence::PortableText));
        state.shortcuts[int(action.id)] = QKeySequence::fromString(stored.toString(), QKeySequence::PortableText);
    }
    const auto defaultOverlay = ActionRegistry::defaultOverlayShortcuts();
    for (int i = 0; i < int(OverlayShortcut::Count); ++i) {
        const auto key = ActionRegistry::overlayShortcutKey(OverlayShortcut(i));
        if (settings.contains(key)) {
            state.overlayShortcuts[i] = QKeySequence::fromString(settings.value(key).toString(), QKeySequence::PortableText);
        } else {
            state.overlayShortcuts[i] = defaultOverlay[i];
        }
    }
    const int theme = settings.value(QStringLiteral("appearance/theme"), int(state.theme)).toInt();
    if (theme == int(Qt::ColorScheme::Light) || theme == int(Qt::ColorScheme::Dark)) {
        state.theme = static_cast<Qt::ColorScheme>(theme);
    }
    for (const auto kind : CaptureOutput::kinds) state.output(kind) = readOutput(settings, kind);
    return state;
}

CaptureOutputSettings CapturePreferences::loadOutput(CaptureOutputKind kind)
{
    return readOutput(QSettings(), kind);
}

void CapturePreferences::reset(Section section)
{
    const CapturePreferences defaults;
    switch (section) {
    case Section::Basic:
        snapToWindows = defaults.snapToWindows;
        snapToElements = defaults.snapToElements;
        finishAction = defaults.finishAction;
        cancelConfirmDialog = defaults.cancelConfirmDialog;
        pinAutoOcr = defaults.pinAutoOcr;
        pinWheel = defaults.pinWheel;
        pinCloseOnDoubleClick = defaults.pinCloseOnDoubleClick;
        pinAutoFit = defaults.pinAutoFit;
        whiteboard = defaults.whiteboard;
        demoDefaultTool = defaults.demoDefaultTool;
        demoEdgeBehavior = defaults.demoEdgeBehavior;
        break;
    case Section::Recording:
        recordFramesPerSecond = defaults.recordFramesPerSecond;
        recordingFormat = defaults.recordingFormat;
        recordSystemAudio = defaults.recordSystemAudio;
        recordMicrophone = defaults.recordMicrophone;
        recordDefaultPierce = defaults.recordDefaultPierce;
        hideToolbarInRecord = defaults.hideToolbarInRecord;
        break;
    case Section::Output:
        copyAutomatically = defaults.copyAutomatically;
        recordHistory = defaults.recordHistory;
        screenshotCornerRadius = defaults.screenshotCornerRadius;
        fileOutput = defaults.fileOutput;
        break;
    case Section::Recognition:
        ocrEngine = defaults.ocrEngine;
        ocrReflow = defaults.ocrReflow;
        dictionaryMode = defaults.dictionaryMode;
        quickTranslateNewSession = defaults.quickTranslateNewSession;
        break;
    case Section::Other:
        toolbarAlignment = defaults.toolbarAlignment;
        historyHoverPreview = defaults.historyHoverPreview;
        featureTips = defaults.featureTips;
        shortcutTips = defaults.shortcutTips;
        rememberToolStyle = defaults.rememberToolStyle;
        pauseHotkeyInFullscreen = defaults.pauseHotkeyInFullscreen;
        silentCapture = defaults.silentCapture;
        break;
    case Section::Toolbar:
        captureToolbar = defaults.captureToolbar;
        toolbarLayouts = defaults.toolbarLayouts;
        initialTools = defaults.initialTools;
        toolbarAppearance = defaults.toolbarAppearance;
        break;
    case Section::Appearance:
        theme = defaults.theme;
        pinBorder = defaults.pinBorder;
        pinBorderColor = defaults.pinBorderColor;
        pinBorderWidth = defaults.pinBorderWidth;
        pinBorderRadius = defaults.pinBorderRadius;
        break;
    case Section::SystemKeys:
        overlayShortcuts = defaults.overlayShortcuts;
        break;
    }
}

bool CapturePreferences::atDefaults(Section section) const
{
    auto restored = *this;
    restored.reset(section);
    return restored == *this;
}

bool CapturePreferences::save() const
{
    QSettings settings;
    settings.setValue(QStringLiteral("capture/snapToWindows"), snapToWindows);
    settings.setValue(QStringLiteral("capture/snapToElements"), snapToElements);
    settings.setValue(QStringLiteral("capture/copyAutomatically"), copyAutomatically);
    settings.setValue(QStringLiteral("capture/recordHistory"), recordHistory);
    settings.setValue(QStringLiteral("record/fps"), recordFramesPerSecond);
    settings.setValue(QStringLiteral("capture/cornerRadius"), screenshotCornerRadius);
    settings.setValue(QStringLiteral("demo/whiteboard"), whiteboard);
    settings.setValue(QStringLiteral("capture/cancelConfirmDialog"), cancelConfirmDialog);
    settings.setValue(QStringLiteral("pin/autoOcr"), pinAutoOcr);
    settings.setValue(QStringLiteral("demo/defaultTool"), demoDefaultTool);
    settings.setValue(QStringLiteral("demo/edgeBehavior"), demoEdgeBehavior);
    settings.setValue(QStringLiteral("capture/finishAction"), int(finishAction));
    settings.setValue(QStringLiteral("pin/wheel"), int(pinWheel));
    settings.setValue(QStringLiteral("pin/closeOnDoubleClick"), pinCloseOnDoubleClick);
    settings.setValue(QStringLiteral("pin/autoFit"), pinAutoFit);
    settings.setValue(QStringLiteral("pin/border"), pinBorder);
    settings.setValue(QStringLiteral("pin/borderColor"), pinBorderColor);
    settings.setValue(QStringLiteral("pin/borderWidth"), pinBorderWidth);
    settings.setValue(QStringLiteral("pin/borderRadius"), pinBorderRadius);
    settings.setValue(QStringLiteral("record/format"), int(recordingFormat));
    settings.setValue(QStringLiteral("record/systemAudio"), recordSystemAudio);
    settings.setValue(QStringLiteral("record/microphone"), recordMicrophone);
    settings.setValue(QStringLiteral("record/defaultPierce"), recordDefaultPierce);
    settings.setValue(QStringLiteral("record/hideToolbar"), hideToolbarInRecord);
    settings.setValue(QStringLiteral("ocr/reflow"), ocrReflow);
    settings.setValue(QStringLiteral("translation/dictionaryMode"), dictionaryMode);
    settings.setValue(QStringLiteral("translation/newSession"), quickTranslateNewSession);
    settings.setValue(QStringLiteral("history/clipboardEnabled"), clipboardHistoryEnabled);
    settings.setValue(QStringLiteral("history/hoverPreview"), historyHoverPreview);
    settings.setValue(QStringLiteral("appearance/featureTips"), featureTips);
    settings.setValue(QStringLiteral("appearance/shortcutTips"), shortcutTips);
    settings.setValue(QStringLiteral("capture/rememberToolStyle"), rememberToolStyle);
    settings.setValue(QStringLiteral("capture/pauseHotkeyInFullscreen"), pauseHotkeyInFullscreen);
    settings.setValue(QStringLiteral("capture/silentCapture"), silentCapture);
    settings.setValue(QStringLiteral("initialTools/rectShape"), int(initialTools.rectShape));
    settings.setValue(QStringLiteral("initialTools/arrowForm"), int(initialTools.arrowForm));
    settings.setValue(QStringLiteral("initialTools/lineForm"), int(initialTools.lineForm));
    settings.setValue(QStringLiteral("initialTools/penForm"), int(initialTools.penForm));
    settings.setValue(QStringLiteral("initialTools/numberForm"), int(initialTools.numberForm));
    settings.setValue(QStringLiteral("initialTools/lineWidth"), initialTools.lineWidth);
    settings.setValue(QStringLiteral("initialTools/textSize"), initialTools.textSize);
    settings.setValue(QStringLiteral("initialTools/numberSize"), initialTools.numberSize);
    settings.setValue(QStringLiteral("initialTools/mosaicSize"), initialTools.mosaicSize);
    settings.setValue(QStringLiteral("appearance/toolbarSize"), toolbarAppearance.size);
    settings.setValue(QStringLiteral("appearance/toolbarTheme"), int(toolbarAppearance.theme));
    settings.setValue(QStringLiteral("appearance/toolbarBackground"), toolbarAppearance.background);
    settings.setValue(QStringLiteral("appearance/toolbarForeground"), toolbarAppearance.foreground);
    settings.setValue(QStringLiteral("appearance/toolbarAccent"), toolbarAppearance.accent);
    settings.setValue(ocrEngineKey, int(ocrEngine));
    settings.setValue(QStringLiteral("capture/toolbarAlignment"), int(toolbarAlignment));
    if (captureToolbar == CaptureToolbar::defaults()) {
        settings.remove(toolbarLayoutKey);
    } else {
        settings.setValue(toolbarLayoutKey, CaptureToolbar::encode(captureToolbar));
    }
    for (int k = 1; k < int(CaptureToolbar::Kind::Count); ++k) {
        const auto kindKey = QStringLiteral("appearance/toolbarLayout_%1").arg(k);
        if (toolbarLayouts[k] == CaptureToolbar::defaults(CaptureToolbar::Kind(k))) {
            settings.remove(kindKey);
        } else {
            settings.setValue(kindKey, CaptureToolbar::encode(toolbarLayouts[k]));
        }
    }
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        settings.setValue(action.shortcutKey, shortcuts[int(action.id)].toString(QKeySequence::PortableText));
    }
    const auto defaultOverlay = ActionRegistry::defaultOverlayShortcuts();
    for (int i = 0; i < int(OverlayShortcut::Count); ++i) {
        const auto key = ActionRegistry::overlayShortcutKey(OverlayShortcut(i));
        if (overlayShortcuts[i] == defaultOverlay[i]) settings.remove(key);
        else settings.setValue(key, overlayShortcuts[i].toString(QKeySequence::PortableText));
    }
    settings.setValue(QStringLiteral("appearance/theme"), int(theme));
    QList<CaptureOutputKind> updatedRetention;
    for (const auto kind : CaptureOutput::kinds) {
        const auto& value = output(kind);
        if (readOutput(settings, kind).retentionDays != value.retentionDays) updatedRetention.append(kind);
        const auto key = outputKey(kind);
        settings.setValue(key + QStringLiteral("directory"), value.directory);
        settings.setValue(key + QStringLiteral("nameTemplate"), value.nameTemplate);
        settings.setValue(key + QStringLiteral("retentionDays"), value.retentionDays);
    }
    settings.sync();
    if (settings.status() != QSettings::NoError) return false;
    for (const auto kind : updatedRetention) pruneSavedCaptures(kind, output(kind).retentionDays);
    return true;
}
