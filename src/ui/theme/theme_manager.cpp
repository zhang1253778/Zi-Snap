#include "theme_manager.h"

#include <QApplication>
#include <QPalette>
#include <QStyleHints>
#include <QWidget>

namespace {

ThemeManager* activeThemeManager = nullptr;

QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

QString cssRgba(const QColor& c)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(QString::number(c.alphaF(), 'f', 3));
}

void applyPalette(QApplication& app, const ThemeManager::Tokens& t, bool dark)
{
    QPalette palette = app.palette();
    palette.setColor(QPalette::Window, t.canvas);
    palette.setColor(QPalette::WindowText, t.foreground);
    palette.setColor(QPalette::Base, t.card);
    palette.setColor(QPalette::AlternateBase, t.surface);
    palette.setColor(QPalette::Text, t.foreground);
    palette.setColor(QPalette::Link, QColor(dark ? "#73baff" : "#0068c9"));
    palette.setColor(QPalette::Button, t.card);
    palette.setColor(QPalette::ButtonText, t.foreground);
    palette.setColor(QPalette::Highlight, t.hover);
    palette.setColor(QPalette::HighlightedText, t.foreground);
    palette.setColor(QPalette::PlaceholderText, t.secondary);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, t.secondary);
    app.setPalette(palette);
}

QString expandTokens(const QString& qss, const ThemeManager::Tokens& t, bool dark)
{
    const std::pair<QLatin1StringView, QString> table[] = {
        {QLatin1StringView("canvas"), t.canvas.name()},
        {QLatin1StringView("card"), t.card.name()},
        {QLatin1StringView("surface"), t.surface.name()},
        {QLatin1StringView("border"), t.border.name()},
        {QLatin1StringView("subtleBorder"), t.sidebarBorder.name()},
        {QLatin1StringView("foreground"), t.foreground.name()},
        {QLatin1StringView("secondary"), t.secondary.name()},
        {QLatin1StringView("faint"), t.faint.name()},
        {QLatin1StringView("selected"), t.hover.name()},
        {QLatin1StringView("outlineHover"), t.outlineHover.name()},
        {QLatin1StringView("popoverBg"), t.popoverBg.name()},
        {QLatin1StringView("popoverSel"), t.popoverSelected.name()},
        {QLatin1StringView("primary"), t.primary.name()},
        {QLatin1StringView("primaryFg"), t.primaryForeground.name()},
        {QLatin1StringView("primaryHover"), t.primaryHover.name()},
        {QLatin1StringView("accent"), t.accent.name()},
        {QLatin1StringView("destructive"), t.destructive.name()},
        {QLatin1StringView("destructiveHover"), t.destructiveHover.name()},
        {QLatin1StringView("warning"), dark ? QStringLiteral("#f39a64") : QStringLiteral("#a94b18")},
        {QLatin1StringView("successBg"), t.successBg.name()},
        {QLatin1StringView("successFg"), t.successFg.name()},
        {QLatin1StringView("successBorder"), t.successBorder.name()},
        {QLatin1StringView("overlayBarBg"), cssRgba(withAlpha(t.toolbarBg, 180))},
        {QLatin1StringView("editorFloatBg"), cssRgba(t.editorFloatBg)},
        {QLatin1StringView("editorInputBg"), t.editorInputBg.name()},
        {QLatin1StringView("editorSliderThumb"), t.editorSliderThumb.name()},
        {QLatin1StringView("historyThumbBg"), dark ? QStringLiteral("#111111") : t.surface.name()},
        {QLatin1StringView("toolbarBg"), t.toolbarBg.name()},
        {QLatin1StringView("toolbarBorder"), cssRgba(t.toolbarBorder)},
        {QLatin1StringView("toolbarHover"), t.toolbarHover.name()},
        {QLatin1StringView("toolbarFg"), t.toolbarForeground.name()},
        {QLatin1StringView("toolbarAccent"), t.toolbarAccent.name()},
        {QLatin1StringView("infoHudBg"), cssRgba(t.infoHudBg)},
        {QLatin1StringView("infoHudFg"), cssRgba(t.infoHudFg)},
        {QLatin1StringView("hoverTipFg"), t.hoverTipFg.name()},
    };
    QString out;
    out.reserve(qss.size() + 256);
    qsizetype pos = 0;
    const qsizetype len = qss.size();
    while (pos < len) {
        const qsizetype open = qss.indexOf(QLatin1StringView("{{"), pos);
        if (open < 0) {
            out.append(QStringView(qss).sliced(pos));
            break;
        }
        out.append(QStringView(qss).sliced(pos, open - pos));
        const qsizetype close = qss.indexOf(QLatin1StringView("}}"), open + 2);
        if (close < 0) {
            out.append(QStringView(qss).sliced(open));
            break;
        }
        const QStringView token = QStringView(qss).sliced(open + 2, close - open - 2);
        bool replaced = false;
        for (const auto& [key, value] : table) {
            if (token == key) {
                out.append(value);
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            out.append(QStringView(qss).sliced(open, close + 2 - open));
        }
        pos = close + 2;
    }
    return out;
}

QString buildBaseQss()
{
    return QStringLiteral(R"QSS(
        QWidget#imageEditor, QWidget#textTools { background: {{canvas}}; }
        QFrame#confirmDialogCard { border: 1px solid {{border}}; border-radius: 14px; background: {{card}}; }
        QLabel#confirmDialogBody { color: {{secondary}}; font-size: 12px; }
        QPushButton, QComboBox, QLineEdit, QPlainTextEdit, QMenu {
            background: {{card}}; color: {{foreground}}; border: 1px solid {{border}}; border-radius: 8px;
        }
        QPushButton { padding: 4px 12px; }
        QPushButton:hover, QComboBox:hover, QMenu::item:selected { background: {{selected}}; }
        QPushButton:disabled { color: {{secondary}}; }
        QPushButton[buttonVariant="primary"] {
            background: {{primary}}; color: {{primaryFg}}; border: 0; border-radius: 10px; padding: 0 16px; min-height: 32px;
        }
        QPushButton[buttonVariant="primary"]:hover { background: {{primaryHover}}; }
        QPushButton[buttonVariant="primary"]:disabled { background: {{selected}}; color: {{secondary}}; }
        QPushButton[buttonVariant="outline"] {
            background: {{card}}; color: {{foreground}}; border: 1px solid {{border}}; border-radius: 10px; padding: 0 16px; min-height: 32px;
        }
        QPushButton[buttonVariant="outline"]:hover { background: {{outlineHover}}; }
        QPushButton[buttonVariant="outline"]:disabled { color: {{secondary}}; background: {{card}}; }
        QPushButton[buttonVariant="ghost"] {
            background: transparent; color: {{secondary}}; border: 0; border-radius: 10px; padding: 0 12px; min-height: 32px;
        }
        QPushButton[buttonVariant="ghost"]:hover { background: {{selected}}; color: {{foreground}}; }
        QPushButton[buttonVariant="destructive"] {
            background: {{destructive}}; color: #ffffff; border: 0; border-radius: 10px; padding: 0 16px; min-height: 32px;
        }
        QPushButton[buttonVariant="destructive"]:hover { background: {{destructiveHover}}; }
        QPushButton[buttonVariant="destructive"]:disabled { background: {{selected}}; color: {{secondary}}; }
        QPushButton#qrBadge {
            background: #2fb24f; border: 2px solid white; border-radius: 10px; padding: 0;
        }
        QPushButton#qrBadge:hover, QPushButton#qrBadge:checked { background: #36c95a; }
        #qrResultBubble QPlainTextEdit { background: transparent; border: 0; padding: 0; }
        #qrResultBubble QPushButton { background: transparent; border: 0; border-radius: 6px; padding: 0; }
        #qrResultBubble QPushButton:hover, #qrResultBubble QPushButton:focus { background: {{selected}}; }
        QWidget#captureTranslationText { background: transparent; border: 0; }
        QPlainTextEdit#captureTranslationPlainText { background: {{card}}; border: 0; border-radius: 0; }
        QFrame#captureTranslationControls, QFrame#captureOcrControls {
            background: {{overlayBarBg}}; border: 1px solid {{subtleBorder}}; border-radius: 10px;
        }
        #captureTranslationControls QPushButton, #captureOcrControls QPushButton { background: transparent; border: 0; min-height: 22px; }
        #captureTranslationControls QPushButton:hover, #captureTranslationControls QPushButton:focus,
        #captureOcrControls QPushButton:hover, #captureOcrControls QPushButton:focus,
        #captureOcrControls QPushButton:checked { background: {{selected}}; }
        #captureTranslationControls QPushButton:pressed, #captureOcrControls QPushButton:pressed {
            background: rgba(52, 199, 89, 0.22);
        }
        #captureOcrControls QPushButton { padding: 0; border-radius: 6px; }
        QPushButton#toggleCaptureOcrReflow { font-size: 12px; }
        QLabel#captureOcrStatus { padding: 3px 5px; font-size: 12px; }
        QTextEdit#captureOcrPlainText { background: {{card}}; color: {{foreground}}; }
        QTextEdit#captureOcrParagraph, QTextEdit#captureOcrPlainText {
            border: 0; selection-background-color: #1890ff; selection-color: white;
        }
        QCheckBox, QLabel { color: {{foreground}}; }
        QLabel#settingHelpText { color: {{hoverTipFg}}; font-size: 12px; }
        QComboBox QAbstractItemView { background: {{popoverBg}}; color: {{foreground}}; selection-background-color: {{popoverSel}}; }
        QComboBox[settingsCombo="true"]::drop-down { width: 0; border: 0; }
        QComboBox[settingsCombo="true"]::down-arrow { width: 0; height: 0; }
        QMenu#settingsComboPopup {
            background: {{popoverBg}}; border: 1px solid {{border}}; border-radius: 8px; padding: 2px; font-size: 13px;
        }
        QMenu#settingsComboPopup QPushButton#settingsComboPopupCurrent {
            background: {{popoverSel}}; border: 0; border-radius: 6px; padding: 0;
        }
        QMenu#settingsComboPopup::item { margin: 2px; padding: 6px 6px; border-radius: 6px; }
        QMenu#settingsComboPopup::item:selected { background: {{popoverSel}}; color: {{foreground}}; }
        QTabBar[segmentedTabs="true"]::tab {
            background: transparent; color: {{secondary}}; border: 0; border-radius: 10px;
            min-height: 32px; padding: 0 12px; font-size: 13px;
        }
        QTabBar[segmentedTabs="true"]::tab:hover { background: {{selected}}; color: {{foreground}}; }
        QTabBar[segmentedTabs="true"]::tab:selected { background: {{primary}}; color: {{primaryFg}}; }
        #settingsWindow QScrollBar:vertical, #captureHistoryPage QScrollBar:vertical, #imageEditor QScrollBar:vertical {
            background: transparent; width: 4px; margin: 0;
        }
        #settingsWindow QScrollBar::handle:vertical, #captureHistoryPage QScrollBar::handle:vertical,
        #imageEditor QScrollBar::handle:vertical {
            background: transparent; border-radius: 2px; min-height: 24px;
        }
        #settingsWindow QScrollBar::handle:vertical:hover, #captureHistoryPage QScrollBar::handle:vertical:hover,
        #imageEditor QScrollBar::handle:vertical:hover {
            background: {{subtleBorder}};
        }
        #settingsWindow QScrollBar::add-line, #settingsWindow QScrollBar::sub-line,
        #captureHistoryPage QScrollBar::add-line, #captureHistoryPage QScrollBar::sub-line,
        #imageEditor QScrollBar::add-line, #imageEditor QScrollBar::sub-line { height: 0; }
        #settingsWindow QScrollBar::add-page, #settingsWindow QScrollBar::sub-page,
        #captureHistoryPage QScrollBar::add-page, #captureHistoryPage QScrollBar::sub-page,
        #imageEditor QScrollBar::add-page, #imageEditor QScrollBar::sub-page { background: transparent; }
    )QSS");
}

QString buildEditorQss()
{
    return QStringLiteral(R"QSS(
        #imageEditor QTabBar[segmentedTabs="true"] { background: {{surface}}; border-radius: 10px; }
        QFrame#editorCanvas, QFrame#collageCanvas { background: {{card}}; border: 0; border-radius: 20px; }
        #imageEditor QFrame#editorToolbar, #imageEditor QFrame#collageLayersPanel {
            background: {{editorFloatBg}}; border: 0; border-radius: 10px;
        }
        #imageEditor QFrame#editorToolbar QPushButton, #imageEditor QFrame#editorToolbar QToolButton {
            background: transparent; border: 0; border-radius: 8px; padding: 0 5px; color: {{foreground}};
        }
        #imageEditor QFrame#editorToolbar QPushButton:hover, #imageEditor QFrame#editorToolbar QToolButton:hover {
            background: {{selected}};
        }
        #imageEditor QFrame#editorToolbar QPushButton:checked, #imageEditor QFrame#editorToolbar QToolButton:checked {
            background: transparent; color: {{accent}};
        }
        #imageEditor QFrame#editorToolbar QPushButton:disabled { color: {{secondary}}; }
        #imageEditor QScrollArea, #imageEditor QScrollArea > QWidget > QWidget { background: transparent; }
        #imageEditor QLabel[editorSection="true"], #imageEditor QLabel#collageHeading { font-size: 13px; color: {{secondary}}; }
        #imageEditor QLabel[editorStatus="true"], #imageEditor QLabel#collageStatus { font-size: 12px; color: {{secondary}}; }
        #imageEditor QLabel[editorEmptyTitle="true"] { font-size: 18px; }
        #imageEditor QSpinBox {
            background: {{editorInputBg}}; color: {{foreground}}; border: 0; border-radius: 5px; padding: 3px 6px;
        }
        #imageEditor QSpinBox:disabled {
            background: {{surface}}; color: {{faint}};
        }
        #imageEditor QSpinBox::up-button, #imageEditor QSpinBox::down-button { width: 1px; border: 0; }
        #imageEditor QSpinBox::up-arrow, #imageEditor QSpinBox::down-arrow { width: 0; height: 0; }
        #imageEditor QSpinBox QLineEdit { background: transparent; color: {{foreground}}; border: 0; padding: 0; }
        #imageEditor QSpinBox QLineEdit:disabled { color: {{faint}}; }
        #imageEditor #editorInspector QPushButton { min-height: 28px; padding: 2px 8px; border-radius: 8px; }
        #imageEditor #collageLayersPanel QPushButton { padding: 0; }
        #imageEditor QListWidget#collageLayers { background: transparent; border: 0; color: {{foreground}}; }
        #imageEditor QListWidget#collageLayers::item { margin: 2px 0; padding: 4px 3px; border-radius: 5px; background: {{card}}; }
        #imageEditor QListWidget#collageLayers::item:selected { background: {{selected}}; color: {{foreground}}; border: 1px solid {{accent}}; }
        #imageEditor QListWidget#documentMergePages { border: 0; background: transparent; color: {{foreground}}; }
        #imageEditor QListWidget#documentMergePages::item { background: {{surface}}; border: 0; border-radius: 16px; padding: 6px; }
        #imageEditor QListWidget#documentMergePages::item:selected { background: {{surface}}; color: {{foreground}}; border: 2px solid {{accent}}; }
        #imageEditor QComboBox[settingsCombo="true"] { padding: 0 24px 0 8px; }
        #imageEditor QPushButton[collagePreset="true"]:checked { background: {{primary}}; color: {{primaryFg}}; border-color: {{primary}}; }
        #imageEditor QPushButton[collageSwatch="true"] { padding: 0; border-radius: 4px; }
        #imageEditor QPushButton[collageSwatch="true"]:checked { border: 1px solid {{accent}}; }
        #imageEditor QPushButton[editorPrimary="true"]:enabled { background: {{primary}}; color: {{primaryFg}}; border: 0; border-radius: 10px; }
        #imageEditor QPushButton[editorPrimary="true"]:hover:enabled { background: {{primaryHover}}; }
        #imageEditor QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: {{subtleBorder}}; }
        #imageEditor QSlider::sub-page:horizontal { background: transparent; border-radius: 2px; }
        #imageEditor QSlider::handle:horizontal { margin: -5px 0; width: 14px; border-radius: 7px; background: {{editorSliderThumb}}; }
        #imageEditor QSlider::sub-page:horizontal:disabled, #imageEditor QSlider::handle:horizontal:disabled { background: {{secondary}}; }
    )QSS");
}

QString buildHistoryQss()
{
    return QStringLiteral(R"QSS(
        QFrame#captureHistoryCard, QFrame#historyPreview, QFrame#clipboardPopup {
            background: {{card}}; border: 1px solid {{border}}; border-radius: 10px;
        }
        #clipboardPopup QPushButton { padding: 0; }
        #clipboardPopup QPushButton:hover,
        #clipboardPopup QPushButton:focus { border-color: {{secondary}}; background: {{outlineHover}}; }
        #clipboardPopup QPushButton:pressed { background: {{selected}}; }
        #clipboardPopup QPushButton:checked {
            background: {{successBg}}; border-color: {{successBorder}}; color: {{successFg}};
        }
        #clipboardPopup QPushButton:checked:hover,
        #clipboardPopup QPushButton:checked:focus { border-color: {{successFg}}; }
        #clipboardPopup QPushButton:checked:pressed { background: {{successBorder}}; }
        #clipboardPopup QLineEdit { min-height: 24px; }
        #clipboardPopup QListWidget {
            background: {{card}}; alternate-background-color: {{surface}};
            border: 1px solid {{border}}; border-radius: 6px;
        }
        #clipboardPopup QListWidget::item:selected { background: {{selected}}; color: {{foreground}}; }
        #captureHistoryCard QLabel#historyThumbnail, #captureHistoryCard QLabel#clipboardCardText {
            background: {{historyThumbBg}}; color: {{secondary}}; border-radius: 8px; font-size: 12px;
        }
        #captureHistoryCard QLabel#historyCardName { font-size: 11px; color: {{secondary}}; }
        #captureHistoryCard QToolButton {
            background: transparent; color: {{secondary}}; border: 0; border-radius: 6px; padding: 0;
        }
        #captureHistoryCard QToolButton:hover, #captureHistoryCard QToolButton:focus { background: {{selected}}; }
        #captureHistoryPage QLabel#historyEmpty { color: {{secondary}}; }
        #settingsWindow QLabel#clipboardCardType { color: {{foreground}}; font-size: 12px; }
        #captureHistoryCard QToolButton#historyRestoreClipboard {
            color: {{foreground}}; border: 1px solid {{border}}; border-radius: 8px; font-size: 11px;
        }
        #historyPreview QPlainTextEdit#historyPreviewText { border: 0; background: transparent; color: {{foreground}}; }
        #settingsWindow QPushButton#historyEditTags {
            background: {{surface}}; color: {{secondary}}; border: 0; border-radius: 4px; padding: 0 6px; font-size: 11px;
        }
        #settingsWindow QPushButton#historyEditTags:hover,
        #settingsWindow QPushButton#historyEditTags:focus { background: {{selected}}; color: {{foreground}}; }
        #captureHistoryPage QDateEdit {
            background: {{card}}; color: {{foreground}}; border: 1px solid {{border}}; border-radius: 8px; padding-left: 8px;
        }
        #captureHistoryPage QDateEdit::drop-down { width: 21px; border: 0; }
        #captureHistoryPage QDateEdit::down-arrow { width: 0; height: 0; }
    )QSS");
}

QString buildSettingsQss()
{
    return QStringLiteral(R"QSS(
        QWidget#settingsWindow { background: {{canvas}}; }
        #settingsWindow QFrame#settingsCard { background: {{card}}; border-radius: 16px; }
        #settingsWindow QScrollArea, #settingsWindow QScrollArea > QWidget > QWidget { background: transparent; }
        #settingsWindow QFrame#settingsOption,
        #settingsWindow QFrame#settingRow, #settingsWindow QFrame#featureField {
            border: 1px solid {{border}}; border-radius: 14px; background: {{card}};
        }
        #settingsWindow QSpinBox {
            background: {{card}}; color: {{foreground}}; border: 1px solid {{border}}; border-radius: 8px;
            padding: 0; font-size: 13px; min-height: 30px;
        }
        #settingsWindow QSpinBox:focus { border-color: {{secondary}}; }
        #settingsWindow QSpinBox:disabled { color: {{faint}}; background: {{surface}}; }
        #settingsWindow QSpinBox QLineEdit {
            background: transparent; color: {{foreground}}; border: 0; padding: 0; margin: 0;
            selection-background-color: {{selected}}; selection-color: {{foreground}};
        }
        #settingsWindow QSpinBox QLineEdit:disabled { color: {{faint}}; }
        #settingsWindow QSpinBox::up-button, #settingsWindow QSpinBox::down-button { width: 0; border: 0; }
        #settingsWindow QSpinBox::up-arrow, #settingsWindow QSpinBox::down-arrow { width: 0; height: 0; }
        #settingsWindow QPushButton#settingHelp {
            border: 0; border-radius: 9px; padding: 0; background: transparent; color: {{faint}};
        }
        #settingsWindow QPushButton#settingHelp:hover { background: transparent; color: {{foreground}}; }
        #settingsWindow QPushButton#toolbarThemeChoice {
            text-align: left; border-radius: 10px; padding: 6px 10px; background: {{card}}; border: 1px solid {{border}};
        }
        #settingsWindow QPushButton#toolbarThemeChoice:hover { background: {{outlineHover}}; }
        #settingsWindow QPushButton#toolbarThemeChoice:checked { border: 1px solid {{accent}}; }
        #settingsWindow QFrame#settingsDivider { background: {{border}}; }
        #settingsWindow QFrame#ocrConfigCard,
        #settingsWindow QFrame#translationConfigCard {
            border: 1px solid {{border}}; border-radius: 14px; background: {{card}};
        }
        #settingsWindow QLabel#ocrFieldLabel,
        #settingsWindow QLabel#translationFieldLabel,
        #settingsWindow QLabel#openAiAdvancedSummary { color: {{secondary}}; font-size: 12px; }
        #settingsWindow QLabel#openAiTemperatureValue { color: {{foreground}}; font-size: 12px; }
        #settingsWindow QPushButton#openAiAdvancedToggle,
        #settingsWindow QPushButton#ocrJumpToPpOcr { padding: 2px 8px; font-size: 12px; }
        #settingsWindow QFrame#translationConfigCard QLineEdit,
        #settingsWindow QFrame#translationConfigCard QPlainTextEdit {
            background: {{surface}}; color: {{foreground}}; border: 1px solid {{border}};
            border-radius: 8px; padding: 6px 10px; font-size: 13px;
        }
        #settingsWindow QFrame#translationConfigCard QLineEdit:focus,
        #settingsWindow QFrame#translationConfigCard QPlainTextEdit:focus {
            border-color: {{secondary}}; background: {{card}};
        }
        #settingsWindow QLabel#ocrStatus,
        #settingsWindow QLabel#translationStatus { color: {{secondary}}; font-size: 12px; }
        #settingsWindow QLabel[statusTone="ok"] { color: {{successFg}}; }
        #settingsWindow QLabel[statusTone="error"] { color: {{warning}}; }
        #settingsWindow QProgressBar {
            background: {{surface}}; border: 0; border-radius: 3px;
        }
        #settingsWindow QProgressBar::chunk {
            background: {{accent}}; border-radius: 3px;
        }
        #settingsWindow QLabel#featureFieldLabel { font-size: 13px; }
        #settingsWindow QLabel#historyDirectoryPath { font-size: 12px; color: {{secondary}}; }
        #settingsWindow QLabel#aboutVersionBadge {
            background: {{card}}; color: {{secondary}}; border: 1px solid {{border}}; border-radius: 11px;
            padding: 2px 10px; font-size: 11px;
        }
        #settingsWindow QLabel#aboutPlatformBadge {
            background: {{successBg}}; color: {{successFg}}; border: 1px solid {{successBorder}}; border-radius: 11px;
            padding: 2px 10px; font-size: 11px;
        }
        #settingsWindow QTabBar[segmentedTabs="true"] { background: {{surface}}; border-radius: 10px; }
        #settingsWindow QFrame#featureField QLineEdit { padding: 0 10px; }
        #settingsWindow QListWidget[toolbarGrid="true"] {
            background: {{card}}; border: 1px solid {{border}}; border-radius: 14px; padding: 8px;
        }
        #settingsWindow QListWidget[toolbarGrid="true"]::item {
            background: {{card}}; border: 1px solid {{border}}; border-radius: 10px; margin: 3px; padding: 4px;
        }
        #settingsWindow QListWidget[toolbarGrid="true"]::item:hover { background: {{outlineHover}}; }
        #settingsWindow QListWidget[toolbarGrid="true"]::item:selected {
            background: {{outlineHover}}; border: 1px solid {{accent}};
        }
        #settingsWindow QLabel, #settingsWindow QPushButton, #settingsWindow QComboBox, #settingsWindow QCheckBox, #settingsWindow QLineEdit {
            color: {{foreground}}; font-size: 13px;
        }
        QLabel#settingHelpText, #settingsWindow QLabel#settingHelpText { color: {{hoverTipFg}}; font-size: 12px; }
        #settingsWindow QLabel#secondary, #settingsWindow QLabel[role="secondary"], #settingsWindow QLabel#version { color: {{secondary}}; font-size: 12px; }
        #settingsWindow QLabel#version { font-size: 11px; color: {{faint}}; }
        #settingsWindow QLabel#brandText { font-size: 16px; }
        #settingsWindow QLabel#aboutBrandTitle { font-size: 34px; font-weight: 600; color: {{foreground}}; }
        #settingsWindow QLabel#pageTitle { font-size: 18px; }
        #settingsWindow QLabel#keyValue { color: {{secondary}}; }
        #settingsWindow QLabel#message, #settingsWindow QLabel#shortcutMessage { color: {{warning}}; }
        #settingsWindow QLabel#message { padding: 6px 20px 12px; }
        #settingsWindow QPushButton, #settingsWindow QComboBox, #settingsWindow QKeySequenceEdit QLineEdit,
        #settingsWindow QLineEdit#historyFilter {
            border: 1px solid {{border}}; border-radius: 10px; padding: 0 12px; background: {{card}};
        }
        #settingsWindow QComboBox, #settingsWindow QKeySequenceEdit QLineEdit,
        #settingsWindow QLineEdit#historyFilter { border-radius: 8px; min-height: 30px; }
        #settingsWindow QPushButton#shortcutClear { padding: 0; border-radius: 8px; }
        #settingsWindow QPushButton#shortcutRecord { border-radius: 8px; }
        #settingsWindow QPushButton#shortcutRecord:focus { border-color: {{secondary}}; }
        #settingsWindow QPushButton:hover, #settingsWindow QComboBox:hover { background: {{outlineHover}}; }
        #settingsWindow QPushButton[buttonVariant="primary"] {
            background: {{primary}}; color: {{primaryFg}}; border: 0; border-radius: 10px; padding: 0 16px;
        }
        #settingsWindow QPushButton[buttonVariant="primary"]:hover { background: {{primaryHover}}; }
        #settingsWindow QPushButton[buttonVariant="primary"]:disabled { background: {{selected}}; color: {{secondary}}; }
        #settingsWindow QPushButton[buttonVariant="destructive"] {
            background: {{destructive}}; color: #ffffff; border: 0; border-radius: 10px; padding: 0 16px;
        }
        #settingsWindow QPushButton[buttonVariant="destructive"]:hover { background: {{destructiveHover}}; }
        #settingsWindow QPushButton[buttonVariant="destructive"]:disabled { background: {{selected}}; color: {{secondary}}; }
        #settingsWindow QPushButton[buttonVariant="ghost"] {
            background: transparent; color: {{secondary}}; border: 0; border-radius: 10px;
        }
        #settingsWindow QPushButton[buttonVariant="ghost"]:hover { background: {{selected}}; color: {{foreground}}; }
        #settingsWindow QPushButton[buttonVariant="ghost"]:disabled { background: transparent; color: {{faint}}; }
        #settingsWindow QPushButton[buttonVariant="toggle"]:checked {
            background: {{primary}}; color: {{primaryFg}}; border-color: {{primary}};
        }
        #settingsWindow QPushButton[buttonVariant="toggle"]:checked:hover { background: {{primaryHover}}; }
        #settingsWindow QPushButton:disabled { color: {{secondary}}; background: {{card}}; }
        #settingsWindow QComboBox[settingsCombo="true"] { padding: 0 28px 0 10px; }
        #settingsWindow QComboBox[settingsCombo="true"]:focus { border-color: {{secondary}}; }
        #settingsWindow QComboBox[settingsCombo="true"]:disabled { color: {{secondary}}; }
        QMenu#settingsComboPopup {
            background: {{popoverBg}}; border: 1px solid {{border}}; border-radius: 8px; padding: 2px; font-size: 13px;
        }
        QMenu#settingsComboPopup QPushButton#settingsComboPopupCurrent {
            background: {{popoverSel}}; border: 0; border-radius: 6px; padding: 0;
        }
        QMenu#settingsComboPopup::item { margin: 2px; padding: 6px 6px; border-radius: 6px; }
        QMenu#settingsComboPopup::item:selected { background: {{popoverSel}}; color: {{foreground}}; }
        #settingsWindow QPushButton#navigationItem {
            border: 0; border-radius: 10px; text-align: left; background: transparent;
            color: {{secondary}}; font-size: 14px; padding: 0 12px;
        }
        #settingsWindow QPushButton#navigationItem:hover, #settingsWindow QPushButton#navigationItem:checked {
            background: {{selected}}; color: {{foreground}};
        }
    )QSS");
}

QString buildCaptureQss()
{
    return QStringLiteral(R"QSS(
        QFrame#captureToolbar, QFrame#annotationOptions, QToolButton#captureToolbarExpand {
            background: {{toolbarBg}}; border: 1px solid {{toolbarBorder}}; border-radius: 10px;
        }
        QFrame#captureSelectionInfo { background: {{infoHudBg}}; border: 0; border-radius: 10px; }
        PopoverBubble#annotationOptions { background: transparent; border: 0; }
        QFrame#captureToolbarDivider { background: {{toolbarBorder}}; }
        QLabel#longCaptureStatus { color: {{toolbarFg}}; font-size: 11px; }
        QLabel#longCapturePreview { background: {{toolbarBg}}; border: 1px solid {{toolbarBorder}}; border-radius: 10px; }
        QLabel#recordingDuration { color: {{toolbarFg}}; padding: 0 4px; }
        QLabel#recordingNotice { background: {{toolbarBg}}; color: {{toolbarFg}}; border: 1px solid {{toolbarBorder}}; border-radius: 8px; padding: 5px 8px; }
        QComboBox#recordingFormat {
            background: {{toolbarHover}}; color: {{toolbarFg}}; border: 1px solid {{toolbarBorder}};
            border-radius: 8px; padding: 0 26px 0 10px; font-size: 12px;
        }
        QComboBox#recordingFormat:disabled { color: {{secondary}}; }
        #captureToolbar QToolButton, #annotationOptions QToolButton, #toolPickerPopover QToolButton {
            border: 0; border-radius: 8px; background: transparent; color: {{toolbarFg}};
        }
        #captureToolbar QToolButton:hover, #captureToolbar QToolButton:focus,
        #annotationOptions QToolButton:hover, #annotationOptions QToolButton:focus,
        #toolPickerPopover QToolButton:hover, #toolPickerPopover QToolButton:focus {
            background: {{toolbarHover}};
        }
        #captureToolbar QToolButton:checked, #annotationOptions QToolButton:checked, #toolPickerPopover QToolButton:checked {
            background: transparent; color: {{toolbarAccent}};
        }
        #captureToolbar QToolButton:checked:hover, #annotationOptions QToolButton:checked:hover,
        #toolPickerPopover QToolButton:checked:hover {
            background: {{toolbarHover}};
        }
        #captureToolbar QToolButton#toolbarDragHandle:hover,
        #captureToolbar QToolButton#toolbarDragHandle:focus,
        #captureToolbar QToolButton#captureToolbarGrip:hover,
        #captureToolbar QToolButton#captureToolbarGrip:focus { background: transparent; }
        #recordingControls QToolButton:disabled { background: transparent; }
        QToolButton#captureToolbarExpand:hover, QToolButton#captureToolbarExpand:focus { background: {{toolbarHover}}; }
        #captureSelectionInfo QLabel { color: {{infoHudFg}}; font-size: 13px; }
        #captureSelectionInfo QToolButton { border: 0; border-radius: 6px; background: transparent; color: {{infoHudFg}}; }
        #captureSelectionInfo QToolButton:hover, #captureSelectionInfo QToolButton:focus { background: rgba(255, 255, 255, 0.14); }
        #captureSelectionInfo QToolButton:checked { background: transparent; color: {{toolbarAccent}}; }
        #annotationOptions QLabel, #annotationOptions QSpinBox { color: {{toolbarFg}}; }
        #annotationOptions QSpinBox, #captureSelectionInfo QSpinBox {
            border: 1px solid {{toolbarBorder}}; border-radius: 6px; padding: 2px 3px; background: {{toolbarBg}};
        }
        #annotationOptions QLineEdit#annotationWatermarkText {
            border: 0; border-radius: 6px; padding: 4px 8px; background: {{toolbarHover}}; color: {{toolbarFg}}; font-size: 12px;
        }
    )QSS");
}

QString buildTranslationQss()
{
    return QStringLiteral(R"QSS(
        #quickTranslation QPushButton {
            border: 0; border-radius: 8px; padding: 4px 8px; background: transparent;
        }
        #quickTranslation QPushButton:hover, #quickTranslation QPushButton:focus { background: {{selected}}; }
        #quickTranslation QLabel#quickTranslationEmpty { font-size: 22px; color: {{foreground}}; }
        #quickTranslation QLabel#quickOriginalBubble, #quickTranslation QLabel#quickTranslationBubble {
            border-radius: 10px; padding: 8px 12px; font-size: 13px;
        }
        #quickTranslation QLabel#quickOriginalBubble { background: {{primary}}; color: {{primaryFg}}; }
        #quickTranslation QLabel#quickTranslationBubble { background: {{surface}}; color: {{foreground}}; }
        #quickTranslation QFrame#quickTranslationComposer {
            background: {{surface}}; border: 1px solid {{border}}; border-radius: 24px;
        }
        #quickTranslation QPlainTextEdit#quickTranslationInput { background: transparent; border: 0; font-size: 13px; }
        #quickTranslation QLabel#quickTranslationProviderLabel { color: {{secondary}}; font-size: 12px; }
        #quickTranslation QLabel#quickAutoNewSessionLabel { color: {{secondary}}; font-size: 12px; }
        #quickTranslation QLabel#quickTranslationInputStatus { color: {{secondary}}; font-size: 11px; }
        #quickTranslation QPushButton#quickTranslationSend { border-radius: 18px; background: #0fdc78; padding: 0; }
        #quickTranslation QPushButton#quickTranslationSend:hover, #quickTranslation QPushButton#quickTranslationSend:focus {
            background: #22c55e;
        }
        #quickTranslation QPushButton#quickTranslationSend:disabled { background: {{selected}}; }
    )QSS");
}

} // namespace

ThemeManager::ThemeManager(QApplication& app, Qt::ColorScheme preference)
    : app_(app), preference_(preference), system_(app.styleHints()->colorScheme()),
      previousActive_(activeThemeManager)
{
    activeThemeManager = this;
    connect(app.styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme scheme) {
        system_ = scheme;
        apply();
    });
    apply();
}

ThemeManager::~ThemeManager()
{
    if (activeThemeManager == this) activeThemeManager = previousActive_;
}

ThemeManager* ThemeManager::active()
{
    return activeThemeManager;
}

ThemeManager::Tokens ThemeManager::resolvedTokens(const QWidget& widget)
{
    if (const auto* manager = active()) return manager->tokens();
    const bool dark = widget.palette().color(QPalette::Window).lightness() < 128;
    return tokensFor(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

ThemeManager::Tokens ThemeManager::tokensFor(Qt::ColorScheme scheme, const CaptureToolbar::Appearance& toolbar)
{
    const bool dark = scheme == Qt::ColorScheme::Dark;
    using ToolbarTheme = CaptureToolbar::Theme;
    const bool toolbarDark = toolbar.theme == ToolbarTheme::Dark
        || (toolbar.theme == ToolbarTheme::Follow && dark);

    Tokens t;
    t.canvas = QColor(dark ? "#262626" : "#f3f3f3");
    t.card = QColor(dark ? "#171717" : "#ffffff");
    t.surface = QColor(dark ? "#262626" : "#f5f4f4");
    t.border = QColor(dark ? "#222222" : "#e7e4e4");
    t.sidebarBorder = QColor(dark ? "#333333" : "#e7e4e4");
    t.foreground = QColor(dark ? "#fafafa" : "#09090b");
    t.secondary = QColor(dark ? "#a3a3a3" : "#71717a");
    t.faint = QColor(dark ? "#737373" : "#a1a1aa");
    t.hover = QColor(dark ? "#333333" : "#e5e5e5");
    t.outlineHover = QColor(dark ? "#0f0f0f" : "#f5f4f4");
    t.popoverBg = QColor(dark ? "#262626" : "#ffffff");
    t.popoverSelected = QColor(dark ? "#424242" : "#f5f4f4");
    t.primary = QColor(dark ? "#fafafa" : "#18181b");
    t.primaryHover = QColor(dark ? "#e5e5e5" : "#27272a");
    t.primaryForeground = QColor(dark ? "#171717" : "#fafafa");
    t.accent = QColor("#34c759");
    t.destructive = QColor("#ef4444");
    t.destructiveHover = QColor("#dc2626");
    t.successBg = QColor(dark ? "#14311f" : "#f0fdf4");
    t.successBorder = QColor(dark ? "#1f4f32" : "#bbf7d0");
    t.successFg = QColor(dark ? "#34c759" : "#15803d");

    t.toolbarBg = toolbar.theme == ToolbarTheme::Custom
        ? toolbar.background : QColor(toolbarDark ? "#1e1e1f" : "#ffffff");
    t.toolbarHover = toolbar.theme == ToolbarTheme::Custom
        ? (t.toolbarBg.lightness() < 128 ? t.toolbarBg.lighter(145) : t.toolbarBg.darker(108))
        : QColor(toolbarDark ? "#333333" : "#e5e5e5");
    t.toolbarForeground = toolbar.theme == ToolbarTheme::Custom
        ? toolbar.foreground : QColor(toolbarDark ? "#e0e0e5" : "#515151");
    t.toolbarAccent = toolbar.theme == ToolbarTheme::Custom ? toolbar.accent : QColor("#34c759");
    t.toolbarBorder = withAlpha(t.toolbarForeground, 0x26);
    t.infoHudBg = QColor(0x1e, 0x1e, 0x1e, 0xbf);
    t.infoHudFg = QColor(255, 255, 255, 0xe6);
    t.infoHudMuted = QColor(255, 255, 255, 0xb3);
    t.sliderTrack = t.toolbarHover;
    t.sliderFill = t.toolbarAccent;
    t.sliderThumb = t.toolbarForeground;

    t.editorGridLine = dark ? QColor(255, 255, 255, 13) : QColor(0, 0, 0, 13);
    t.editorSnapGuide = dark ? QColor(255, 255, 255, 128) : QColor(0, 0, 0, 128);
    t.editorBoardHint = QColor(dark ? "#333333" : "#bfbfbf");
    t.editorBoardEdge = dark ? QColor(255, 255, 255, 31) : QColor("#bdbdc2");
    t.editorFloatBg = dark ? QColor(35, 35, 35, 242) : QColor(233, 233, 233, 242);
    t.editorCardLine = QColor(dark ? "#333333" : "#d4d4d8");
    t.editorTrackBg = QColor(dark ? "#232323" : "#e5e5e5");
    t.editorInputBg = QColor(dark ? "#232323" : "#fafafa");
    t.editorSliderThumb = QColor(dark ? "#d9d9d9" : "#52525b");

    t.menuBg = QColor(dark ? "#1f1f1f" : "#ffffff");
    t.menuBorder = dark ? QColor(255, 255, 255, 26) : QColor(0, 0, 0, 26);
    t.menuForeground = dark ? QColor(245, 245, 245, 230) : QColor(11, 12, 14, 224);
    t.menuHoverBg = QColor(dark ? "#363635" : "#f4f4f5");
    t.menuHoverForeground = QColor(dark ? "#ffffff" : "#0b0c0e");
    t.menuSeparator = dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 13);

    t.tipBg = QColor(dark ? "#1f1f1f" : "#18181b");
    t.tipBorder = dark ? QColor(255, 255, 255, 30) : QColor(255, 255, 255, 20);
    t.tipForeground = QColor("#fafafa");
    t.hoverTipBg = QColor(dark ? "#e5e5e5" : "#262626");
    t.hoverTipFg = QColor(dark ? "#262626" : "#ffffff");
    return t;
}

void ThemeManager::setPreference(Qt::ColorScheme preference)
{
    preference_ = preference;
    apply();
}

void ThemeManager::setToolbarAppearance(const CaptureToolbar::Appearance& appearance)
{
    if (toolbarAppearance_ == appearance) return;
    toolbarAppearance_ = appearance;
    apply(true);
}

QColor ThemeManager::settingToggleTrack(bool checked) const
{
    if (checked) return QColor("#0fdc78");
    return QColor(effective_ == Qt::ColorScheme::Dark ? "#424242" : "#e5e5e5");
}

QColor ThemeManager::iconColor(IconRole role) const
{
    switch (role) {
    case IconRole::Toolbar: return tokens_.toolbarForeground;
    case IconRole::Secondary: return tokens_.secondary;
    case IconRole::Confirm:
    case IconRole::Active: return tokens_.toolbarAccent;
    case IconRole::Cancel: return QColor("#ff383c");
    case IconRole::OnAccent: return Qt::white;
    case IconRole::Primary: return tokens_.foreground;
    }
    Q_UNREACHABLE();
}

QString ThemeManager::scopedStyleSheet(StyleScope scope, bool dark) const
{
    switch (scope) {
    case StyleScope::Settings:
        return expandTokens(buildSettingsQss() + buildHistoryQss() + buildTranslationQss(), tokens_, dark);
    case StyleScope::Editor:
        return expandTokens(buildEditorQss(), tokens_, dark);
    case StyleScope::History:
        return expandTokens(buildHistoryQss(), tokens_, dark);
    }
    return {};
}

void ThemeManager::attachScope(QWidget& target, StyleScope scope)
{
    scopedTargets_.removeIf([&target](const ScopedTarget& entry) {
        return entry.widget.isNull() || entry.widget.data() == &target;
    });
    scopedTargets_.append(ScopedTarget{QPointer<QWidget>(&target), scope});
    const bool dark = effective_ == Qt::ColorScheme::Dark;
    target.setStyleSheet(scopedStyleSheet(scope, dark));
}

void ThemeManager::apply(bool force)
{
    const auto requested = preference_ == Qt::ColorScheme::Unknown ? system_ : preference_;
    const bool dark = requested == Qt::ColorScheme::Dark;
    const auto resolved = dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
    if (!force && effective_ == resolved) return;
    effective_ = resolved;
    tokens_ = tokensFor(effective_, toolbarAppearance_);

    applyPalette(app_, tokens_, dark);
    // Keep global app stylesheet minimal (Base + Capture) so idle memory stays low and
    // RegionOverlay polish never pays for Settings/Editor/History/Translation rules.
    const QString globalSheet = expandTokens(buildBaseQss() + buildCaptureQss(), tokens_, dark);
    app_.setStyleSheet(globalSheet);

    scopedTargets_.removeIf([](const ScopedTarget& entry) { return entry.widget.isNull(); });
    for (const auto& entry : scopedTargets_) {
        entry.widget->setStyleSheet(scopedStyleSheet(entry.scope, dark));
    }
    emit themeChanged();
}
