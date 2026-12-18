#include "capture_preferences.h"

#include "annotation/annotation_document.h"
#include "capture_history.h"

#include <QMutex>
#include <QMutexLocker>
#include <QScreen>
#include <QSettings>

#include <algorithm>
#include <optional>

namespace {

const auto lastSelectionKey = QStringLiteral("capture/lastSelection");
const auto lastClipboardPopupPositionKey = QStringLiteral("clipboard/lastPopupPosition");
const auto screenshotShadowKey = QStringLiteral("capture/screenshotShadow");
const auto ocrEngineKey = QStringLiteral("ocr/engine");
#ifdef Q_OS_MACOS
const auto clipboardShortcutMigratedKey = QStringLiteral("clipboard/shortcutDefaultMigrated");
const QKeySequence legacyClipboardShortcut(Qt::ALT | Qt::Key_V);
#endif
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

struct PreferencesCache
{
    QMutex mutex;
    std::optional<CapturePreferences> preferences;
    std::optional<CapturePreferences::ScreenshotShadow> shadow;
};

PreferencesCache& preferencesCache()
{
    static PreferencesCache cache;
    return cache;
}

template <typename Prefs, typename Defaults, typename Visitor>
void visitScalarPreferences(Prefs& state, Defaults& defaults, Visitor&& visit)
{
    using Section = CapturePreferences::Section;
#ifdef Q_OS_MACOS
    constexpr int maxRecordFps = 60;
#else
    constexpr int maxRecordFps = 30;
#endif
    // Basic
    visit(Section::Basic, QLatin1StringView("capture/snapToWindows"), state.snapToWindows, defaults.snapToWindows);
    visit(Section::Basic, QLatin1StringView("capture/snapToElements"), state.snapToElements, defaults.snapToElements);
    visit(Section::Basic, QLatin1StringView("capture/finishAction"), state.finishAction, defaults.finishAction);
    visit(Section::Basic, QLatin1StringView("capture/cancelConfirmDialog"), state.cancelConfirmDialog, defaults.cancelConfirmDialog);
    visit(Section::Basic, QLatin1StringView("pin/autoOcr"), state.pinAutoOcr, defaults.pinAutoOcr);
    visit(Section::Basic, QLatin1StringView("pin/wheel"), state.pinWheel, defaults.pinWheel);
    visit(Section::Basic, QLatin1StringView("pin/doubleClickClose"), state.pinCloseOnDoubleClick, defaults.pinCloseOnDoubleClick);
    visit(Section::Basic, QLatin1StringView("pin/autoFit"), state.pinAutoFit, defaults.pinAutoFit);
    visit(Section::Basic, QLatin1StringView("demo/whiteboard"), state.whiteboard, defaults.whiteboard);
    visit(Section::Basic, QLatin1StringView("demo/defaultTool"), state.demoDefaultTool, defaults.demoDefaultTool, 0, 2);
    visit(Section::Basic, QLatin1StringView("demo/edgeBehavior"), state.demoEdgeBehavior, defaults.demoEdgeBehavior, 0, 2);
    // Recording
    visit(Section::Recording, QLatin1StringView("record/fps"), state.recordFramesPerSecond, defaults.recordFramesPerSecond, 2, maxRecordFps);
    visit(Section::Recording, QLatin1StringView("record/format"), state.recordingFormat, defaults.recordingFormat);
    visit(Section::Recording, QLatin1StringView("record/systemAudio"), state.recordSystemAudio, defaults.recordSystemAudio);
    visit(Section::Recording, QLatin1StringView("record/microphone"), state.recordMicrophone, defaults.recordMicrophone);
    visit(Section::Recording, QLatin1StringView("record/defaultPierce"), state.recordDefaultPierce, defaults.recordDefaultPierce);
    visit(Section::Recording, QLatin1StringView("record/hideToolbar"), state.hideToolbarInRecord, defaults.hideToolbarInRecord);
    // Output
    visit(Section::Output, QLatin1StringView("capture/copyAutomatically"), state.copyAutomatically, defaults.copyAutomatically);
    visit(Section::Output, QLatin1StringView("capture/recordHistory"), state.recordHistory, defaults.recordHistory);
    visit(Section::Output, QLatin1StringView("capture/cornerRadius"), state.screenshotCornerRadius, defaults.screenshotCornerRadius, 0, 32);
    visit(Section::Output, QLatin1StringView("capture/exportShadow"), state.screenshotExportShadow, defaults.screenshotExportShadow);
    // Recognition
    visit(Section::Recognition, QLatin1StringView("ocr/reflow"), state.ocrReflow, defaults.ocrReflow);
    visit(Section::Recognition, QLatin1StringView("ocr/ppOcrVariant"), state.ppOcrVariant, defaults.ppOcrVariant, 0, 1);
    visit(Section::Recognition, QLatin1StringView("translation/dictionaryMode"), state.dictionaryMode, defaults.dictionaryMode);
    visit(Section::Recognition, QLatin1StringView("translation/newSession"), state.quickTranslateNewSession, defaults.quickTranslateNewSession);
    // Other
    visit(Section::Other, QLatin1StringView("history/hoverPreview"), state.historyHoverPreview, defaults.historyHoverPreview);
    visit(Section::Other, QLatin1StringView("appearance/featureTips"), state.featureTips, defaults.featureTips);
    visit(Section::Other, QLatin1StringView("appearance/shortcutTips"), state.shortcutTips, defaults.shortcutTips);
    visit(Section::Other, QLatin1StringView("capture/pauseHotkeyInFullscreen"), state.pauseHotkeyInFullscreen, defaults.pauseHotkeyInFullscreen);
    visit(Section::Other, QLatin1StringView("capture/silentCapture"), state.silentCapture, defaults.silentCapture);
    visit(Section::Clipboard, QLatin1StringView("history/clipboardEnabled"), state.clipboardHistoryEnabled, defaults.clipboardHistoryEnabled);
    visit(Section::Clipboard, QLatin1StringView("clipboard/autoPaste"), state.clipboardAutoPaste, defaults.clipboardAutoPaste);
    visit(Section::Clipboard, QLatin1StringView("clipboard/hoverPreview"), state.clipboardHoverPreview, defaults.clipboardHoverPreview);
    visit(Section::Clipboard, QLatin1StringView("clipboard/previewLines"), state.clipboardPreviewLines, defaults.clipboardPreviewLines, 1, 5);
    visit(Section::Clipboard, QLatin1StringView("clipboard/transparency"), state.clipboardTransparency, defaults.clipboardTransparency, 0, 30);
    visit(Section::Clipboard, QLatin1StringView("clipboard/popupPosition"), state.clipboardPopupPosition, defaults.clipboardPopupPosition, 0, 2);
    visit(Section::Clipboard, QLatin1StringView("clipboard/movePastedToTop"), state.clipboardMovePastedToTop, defaults.clipboardMovePastedToTop);
    visit(Section::Clipboard, QLatin1StringView("clipboard/entryLimit"), state.clipboardEntryLimit, defaults.clipboardEntryLimit, 20, 300);
    visit(Section::Clipboard, QLatin1StringView("clipboard/diskBudgetMiB"), state.clipboardDiskBudgetMiB, defaults.clipboardDiskBudgetMiB, 64, 1024);
    visit(Section::Clipboard, QLatin1StringView("clipboard/recordText"), state.clipboardRecordText, defaults.clipboardRecordText);
    visit(Section::Clipboard, QLatin1StringView("clipboard/recordImages"), state.clipboardRecordImages, defaults.clipboardRecordImages);
    visit(Section::Clipboard, QLatin1StringView("clipboard/recordFiles"), state.clipboardRecordFiles, defaults.clipboardRecordFiles);
    // Toolbar & initial tools
    visit(Section::Toolbar, QLatin1StringView("initialTools/rectShape"), state.initialTools.rectShape, defaults.initialTools.rectShape, 0, 3);
    visit(Section::Toolbar, QLatin1StringView("initialTools/arrowForm"), state.initialTools.arrowForm, defaults.initialTools.arrowForm, 0, 4);
    visit(Section::Toolbar, QLatin1StringView("initialTools/lineForm"), state.initialTools.lineForm, defaults.initialTools.lineForm, 0, 5);
    visit(Section::Toolbar, QLatin1StringView("initialTools/penForm"), state.initialTools.penForm, defaults.initialTools.penForm, 0, 2);
    visit(Section::Toolbar, QLatin1StringView("initialTools/numberForm"), state.initialTools.numberForm, defaults.initialTools.numberForm, 0, 2);
    visit(Section::Toolbar, QLatin1StringView("initialTools/lineWidth"), state.initialTools.lineWidth, defaults.initialTools.lineWidth, 1, 32);
    visit(Section::Toolbar, QLatin1StringView("initialTools/textSize"), state.initialTools.textSize, defaults.initialTools.textSize, 10, 96);
    visit(Section::Toolbar, QLatin1StringView("initialTools/numberSize"), state.initialTools.numberSize, defaults.initialTools.numberSize, 14, 96);
    visit(Section::Toolbar, QLatin1StringView("initialTools/mosaicSize"), state.initialTools.mosaicSize, defaults.initialTools.mosaicSize, 4, 48);
    visit(Section::Toolbar, QLatin1StringView("appearance/toolbarSize"), state.toolbarAppearance.size, defaults.toolbarAppearance.size);
    visit(Section::Toolbar, QLatin1StringView("appearance/toolbarTheme"), state.toolbarAppearance.theme, defaults.toolbarAppearance.theme);
    visit(Section::Toolbar, QLatin1StringView("appearance/toolbarBackground"), state.toolbarAppearance.background, defaults.toolbarAppearance.background);
    visit(Section::Toolbar, QLatin1StringView("appearance/toolbarForeground"), state.toolbarAppearance.foreground, defaults.toolbarAppearance.foreground);
    visit(Section::Toolbar, QLatin1StringView("appearance/toolbarAccent"), state.toolbarAppearance.accent, defaults.toolbarAppearance.accent);
    // Appearance
    visit(Section::Appearance, QLatin1StringView("pin/showBorder"), state.pinBorder, defaults.pinBorder);
    visit(Section::Appearance, QLatin1StringView("pin/borderColor"), state.pinBorderColor, defaults.pinBorderColor);
    visit(Section::Appearance, QLatin1StringView("pin/borderWidth"), state.pinBorderWidth, defaults.pinBorderWidth);
    visit(Section::Appearance, QLatin1StringView("pin/borderRadius"), state.pinBorderRadius, defaults.pinBorderRadius);
}

struct ScalarPreferenceLoader {
    const QSettings& settings;
    using Section = CapturePreferences::Section;

    void operator()(std::optional<Section>, QLatin1StringView key, bool& field, const bool& def) const
    {
        field = settings.value(key, def).toBool();
    }
    void operator()(std::optional<Section>, QLatin1StringView key, int& field, const int& def) const
    {
        field = settings.value(key, def).toInt();
    }
    void operator()(std::optional<Section>, QLatin1StringView key, int& field, const int& def, int minVal, int maxVal) const
    {
        field = qBound(minVal, settings.value(key, def).toInt(), maxVal);
    }
    void operator()(std::optional<Section>, QLatin1StringView key, QColor& field, const QColor& def) const
    {
        field = settings.value(key, def).value<QColor>();
    }
    template <typename Enum>
    void operator()(std::optional<Section>, QLatin1StringView key, Enum& field, const Enum& def) const
    {
        field = Enum(settings.value(key, int(def)).toInt());
    }
    template <typename Enum>
    void operator()(std::optional<Section>, QLatin1StringView key, Enum& field, const Enum& def, int minVal, int maxVal) const
    {
        field = Enum(qBound(minVal, settings.value(key, int(def)).toInt(), maxVal));
    }
};

struct ScalarPreferenceSaver {
    QSettings& settings;
    using Section = CapturePreferences::Section;

    void operator()(std::optional<Section>, QLatin1StringView key, const bool& field, const bool&) const { settings.setValue(key, field); }
    void operator()(std::optional<Section>, QLatin1StringView key, const int& field, const int&, int = 0, int = 0) const { settings.setValue(key, field); }
    void operator()(std::optional<Section>, QLatin1StringView key, const QColor& field, const QColor&) const { settings.setValue(key, field); }
    template <typename Enum>
    void operator()(std::optional<Section>, QLatin1StringView key, const Enum& field, const Enum&, int = 0, int = 0) const
    {
        settings.setValue(key, int(field));
    }
};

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

std::optional<QPoint> CapturePreferences::lastClipboardPopupPosition()
{
    const auto stored = QSettings().value(lastClipboardPopupPositionKey);
    return stored.canConvert<QPoint>() ? std::optional(stored.toPoint()) : std::nullopt;
}

void CapturePreferences::setLastClipboardPopupPosition(QPoint position)
{
    QSettings().setValue(lastClipboardPopupPositionKey, position);
}

CapturePreferences::ScreenshotShadow CapturePreferences::loadScreenshotShadow()
{
    auto& cache = preferencesCache();
    const QMutexLocker lock(&cache.mutex);
    const auto stored = QSettings().value(screenshotShadowKey).toMap();
    const ScreenshotShadow defaults;
    constexpr int shadowSchemaVersion = 2;
    const bool migrated = stored.value(QStringLiteral("version")).toInt() >= shadowSchemaVersion;
    const ScreenshotShadow shadow = migrated
        ? ScreenshotShadow{
              stored.value(QStringLiteral("enabled"), defaults.enabled).toBool(),
              stored.value(QStringLiteral("color"), defaults.color).value<QColor>(),
          }
        : defaults;
    cache.shadow = shadow;
    return shadow;
}

CapturePreferences::ScreenshotShadow CapturePreferences::currentScreenshotShadow()
{
    auto& cache = preferencesCache();
    const QMutexLocker lock(&cache.mutex);
    if (cache.shadow) return *cache.shadow;
    const auto stored = QSettings().value(screenshotShadowKey).toMap();
    const ScreenshotShadow defaults;
    constexpr int shadowSchemaVersion = 2;
    const bool migrated = stored.value(QStringLiteral("version")).toInt() >= shadowSchemaVersion;
    const ScreenshotShadow shadow = migrated
        ? ScreenshotShadow{
              stored.value(QStringLiteral("enabled"), defaults.enabled).toBool(),
              stored.value(QStringLiteral("color"), defaults.color).value<QColor>(),
          }
        : defaults;
    cache.shadow = shadow;
    return shadow;
}

void CapturePreferences::saveScreenshotShadow(const ScreenshotShadow& shadow)
{
    auto& cache = preferencesCache();
    const QMutexLocker lock(&cache.mutex);
    QSettings settings;
    settings.setValue(screenshotShadowKey, QVariantMap{
        {QStringLiteral("version"), 2},
        {QStringLiteral("enabled"), shadow.enabled},
        {QStringLiteral("color"), shadow.color},
    });
    settings.sync();
    cache.shadow = shadow;
}

void CapturePreferences::invalidateCache()
{
    auto& cache = preferencesCache();
    const QMutexLocker lock(&cache.mutex);
    cache.preferences.reset();
    cache.shadow.reset();
}

void CapturePreferences::InitialToolDefaults::applyTo(AnnotationDocument& document) const
{
    auto& style = document.style();
    style = CaptureAnnotation{.color = defaultAnnotationColor};
    style.shape = rectShape;
    style.arrowForm = arrowForm;
    style.doubleArrow = (arrowForm == ArrowForm::Double);
    style.lineForm = lineForm;
    style.penForm = penForm;
    style.numberForm = numberForm;
    style.letters = (numberForm == NumberForm::Letters);
    style.mosaicBlockSize = mosaicSize;
    document.size(AnnotationTool::Rectangle) = lineWidth;
    document.size(AnnotationTool::Eraser) = 10;
    document.size(AnnotationTool::Text) = textSize;
    document.size(AnnotationTool::Number) = numberSize;
    document.size(AnnotationTool::Mosaic) = mosaicBrushWidths[1];
    document.size(AnnotationTool::Watermark) = 25;
}

CapturePreferences CapturePreferences::load()
{
    auto& cache = preferencesCache();
    const QMutexLocker lock(&cache.mutex);
    QSettings settings;
    CapturePreferences state;
    const CapturePreferences defaults;
    visitScalarPreferences(state, defaults, ScalarPreferenceLoader{settings});
    const int engine = settings.value(ocrEngineKey, int(state.ocrEngine)).toInt();
    if (engine >= int(OcrEngine::Automatic) && engine <= int(OcrEngine::PpOcr)) {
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
        state.toolbarLayout(kind) = CaptureToolbar::decode(items, kind);
    }
    state.toolbarLayouts[int(CaptureToolbar::Kind::Screenshot)] = state.captureToolbar;
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        const auto stored = settings.value(action.shortcutKey, action.defaultShortcut.toString(QKeySequence::PortableText));
        auto shortcut = QKeySequence::fromString(stored.toString(), QKeySequence::PortableText);
#ifdef Q_OS_MACOS
        if (action.id == ActionId::Clipboard && shortcut == legacyClipboardShortcut
            && !settings.value(clipboardShortcutMigratedKey).toBool()) {
            shortcut = action.defaultShortcut;
            settings.setValue(action.shortcutKey, shortcut.toString(QKeySequence::PortableText));
            settings.setValue(clipboardShortcutMigratedKey, true);
        }
#endif
        state.shortcuts[int(action.id)] = shortcut;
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
    cache.preferences = state;
    return state;
}

CapturePreferences CapturePreferences::current()
{
    {
        auto& cache = preferencesCache();
        const QMutexLocker lock(&cache.mutex);
        if (cache.preferences) return *cache.preferences;
    }
    return load();
}

CaptureOutputSettings CapturePreferences::currentOutput(CaptureOutputKind kind)
{
    return current().output(kind);
}

void CapturePreferences::reset(Section section)
{
    const CapturePreferences defaults;
    visitScalarPreferences(*this, defaults, [section](std::optional<Section> fieldSection, QLatin1StringView,
                                                      auto& field, const auto& def, auto...) {
        if (fieldSection == section) field = def;
    });
    switch (section) {
    case Section::Output:
        fileOutput = defaults.fileOutput;
        break;
    case Section::Recognition:
        ocrEngine = defaults.ocrEngine;
        break;
    case Section::Other:
        toolbarAlignment = defaults.toolbarAlignment;
        break;
    case Section::Toolbar:
        captureToolbar = defaults.captureToolbar;
        toolbarLayouts = defaults.toolbarLayouts;
        break;
    case Section::Appearance:
        theme = defaults.theme;
        break;
    case Section::SystemKeys:
        overlayShortcuts = defaults.overlayShortcuts;
        break;
    case Section::Clipboard:
    case Section::Basic:
    case Section::Recording:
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
    QList<CaptureOutputKind> updatedRetention;
    {
        auto& cache = preferencesCache();
        const QMutexLocker lock(&cache.mutex);
        QSettings settings;
        visitScalarPreferences(*this, *this, ScalarPreferenceSaver{settings});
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
#ifdef Q_OS_MACOS
        if (shortcuts[int(ActionId::Clipboard)] == legacyClipboardShortcut) {
            settings.setValue(clipboardShortcutMigratedKey, true);
        }
#endif
        const auto defaultOverlay = ActionRegistry::defaultOverlayShortcuts();
        for (int i = 0; i < int(OverlayShortcut::Count); ++i) {
            const auto key = ActionRegistry::overlayShortcutKey(OverlayShortcut(i));
            if (overlayShortcuts[i] == defaultOverlay[i]) settings.remove(key);
            else settings.setValue(key, overlayShortcuts[i].toString(QKeySequence::PortableText));
        }
        settings.setValue(QStringLiteral("appearance/theme"), int(theme));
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
        cache.preferences = *this;
    }
    for (const auto kind : updatedRetention) pruneSavedCaptures(kind, output(kind).retentionDays);
    return true;
}
