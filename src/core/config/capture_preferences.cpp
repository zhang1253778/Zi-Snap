#include "capture_preferences.h"

#include <QScreen>
#include <QSettings>

namespace {

const auto lastSelectionKey = QStringLiteral("capture/lastSelection");
const auto ocrEngineKey = QStringLiteral("ocr/engine");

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

CapturePreferences CapturePreferences::load()
{
    const QSettings settings;
    CapturePreferences state;
    state.snapToWindows = settings.value(QStringLiteral("capture/snapToWindows"), state.snapToWindows).toBool();
    state.snapToElements = settings.value(QStringLiteral("capture/snapToElements"), state.snapToElements).toBool();
    state.copyAutomatically = settings.value(QStringLiteral("capture/copyAutomatically"), state.copyAutomatically).toBool();
    state.recordHistory = settings.value(QStringLiteral("capture/recordHistory"), state.recordHistory).toBool();
    state.recordFramesPerSecond = qBound(2, settings.value(QStringLiteral("record/fps"), state.recordFramesPerSecond).toInt(), 12);
    state.screenshotCornerRadius = qBound(0, settings.value(QStringLiteral("capture/cornerRadius"), state.screenshotCornerRadius).toInt(), 32);
    state.whiteboard = settings.value(QStringLiteral("demo/whiteboard"), state.whiteboard).toBool();
    const int engine = settings.value(ocrEngineKey, int(state.ocrEngine)).toInt();
    if (engine >= int(OcrEngine::Automatic) && engine <= int(OcrEngine::Tesseract)) {
        state.ocrEngine = OcrEngine(engine);
    }
    const int alignment = settings.value(QStringLiteral("capture/toolbarAlignment"), int(state.toolbarAlignment)).toInt();
    if (alignment == int(ToolbarAlignment::Right) || alignment == int(ToolbarAlignment::Center)) {
        state.toolbarAlignment = static_cast<ToolbarAlignment>(alignment);
    }
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        const auto stored = settings.value(action.shortcutKey, action.defaultShortcut.toString(QKeySequence::PortableText));
        state.shortcuts[int(action.id)] = QKeySequence::fromString(stored.toString(), QKeySequence::PortableText);
    }
    const int theme = settings.value(QStringLiteral("appearance/theme"), int(state.theme)).toInt();
    if (theme == int(Qt::ColorScheme::Light) || theme == int(Qt::ColorScheme::Dark)) {
        state.theme = static_cast<Qt::ColorScheme>(theme);
    }
    return state;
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
    settings.setValue(ocrEngineKey, int(ocrEngine));
    settings.setValue(QStringLiteral("capture/toolbarAlignment"), int(toolbarAlignment));
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        settings.setValue(action.shortcutKey, shortcuts[int(action.id)].toString(QKeySequence::PortableText));
    }
    settings.setValue(QStringLiteral("appearance/theme"), int(theme));
    settings.sync();
    return settings.status() == QSettings::NoError;
}
