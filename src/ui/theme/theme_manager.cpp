#include "theme_manager.h"

#include <QApplication>
#include <QPalette>
#include <QStyleHints>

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
    t.editorFloatHover = QColor(dark ? "#3a3a3a" : "#d4d4d8");
    t.editorFloatCard = QColor(dark ? "#171717" : "#ffffff");
    t.editorDivider = QColor(dark ? "#222222" : "#e7e4e4");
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
    const bool dark = effective_ == Qt::ColorScheme::Dark;
    using Theme = CaptureToolbar::Theme;
    const bool toolbarDark = toolbarAppearance_.theme == Theme::Dark || (toolbarAppearance_.theme == Theme::Follow && dark);
    switch (role) {
    case IconRole::Toolbar: return toolbarAppearance_.theme == Theme::Custom ? toolbarAppearance_.foreground
                                                                         : QColor(toolbarDark ? "#e0e0e5" : "#515151");
    case IconRole::Secondary: return tokens_.secondary.isValid() ? tokens_.secondary : QColor(dark ? "#a3a3a3" : "#71717a");
    case IconRole::Confirm:
    case IconRole::Active: return toolbarAppearance_.theme == Theme::Custom ? toolbarAppearance_.accent : QColor("#34c759");
    case IconRole::Cancel: return QColor("#ff383c");
    case IconRole::OnAccent: return Qt::white;
    case IconRole::Primary: return tokens_.foreground.isValid() ? tokens_.foreground : QColor(dark ? "#fafafa" : "#09090b");
    }
    Q_UNREACHABLE();
}

void ThemeManager::apply(bool force)
{
    const auto requested = preference_ == Qt::ColorScheme::Unknown ? system_ : preference_;
    const bool dark = requested == Qt::ColorScheme::Dark;
    const auto resolved = dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
    if (!force && effective_ == resolved) return;
    effective_ = resolved;
    tokens_ = tokensFor(effective_, toolbarAppearance_);

    const QString foreground = tokens_.foreground.name();
    const QString secondary = tokens_.secondary.name();
    const QString faint = tokens_.faint.name();
    const QString card = tokens_.card.name();
    const QString surface = tokens_.surface.name();
    const QString border = tokens_.border.name();
    const QString subtleBorder = tokens_.sidebarBorder.name();
    const QString selected = tokens_.hover.name();
    const QString outlineHover = tokens_.outlineHover.name();
    const QString popoverBg = tokens_.popoverBg.name();
    const QString popoverSel = tokens_.popoverSelected.name();
    const QString canvas = tokens_.canvas.name();
    QPalette palette = app_.palette();
    palette.setColor(QPalette::Window, QColor(canvas));
    palette.setColor(QPalette::WindowText, QColor(foreground));
    palette.setColor(QPalette::Base, QColor(card));
    palette.setColor(QPalette::AlternateBase, QColor(surface));
    palette.setColor(QPalette::Text, QColor(foreground));
    palette.setColor(QPalette::Link, QColor(dark ? "#73baff" : "#0068c9"));
    palette.setColor(QPalette::Button, QColor(card));
    palette.setColor(QPalette::ButtonText, QColor(foreground));
    palette.setColor(QPalette::Highlight, QColor(selected));
    palette.setColor(QPalette::HighlightedText, QColor(foreground));
    palette.setColor(QPalette::PlaceholderText, QColor(secondary));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(secondary));
    app_.setPalette(palette);

    const auto windows = QStringLiteral(R"QSS(
        QWidget#imageEditor, QWidget#textTools { background: %1; }
        QFrame#qrResultCard { background: %2; border: 1px solid %3; border-radius: 10px; }
        QPushButton, QComboBox, QLineEdit, QPlainTextEdit, QMenu {
            background: %2; color: %4; border: 1px solid %3; border-radius: 8px;
        }
        QPushButton { padding: 4px 12px; }
        QPushButton:hover, QComboBox:hover, QMenu::item:selected { background: %6; }
        QPushButton:disabled { color: %5; }
        QPushButton[buttonVariant="primary"] {
            background: %8; color: %9; border: 0; border-radius: 10px; padding: 0 16px; min-height: 32px;
        }
        QPushButton[buttonVariant="primary"]:hover { background: %10; }
        QPushButton[buttonVariant="primary"]:disabled { background: %6; color: %5; }
        QPushButton[buttonVariant="outline"] {
            background: %2; color: %4; border: 1px solid %3; border-radius: 10px; padding: 0 16px; min-height: 32px;
        }
        QPushButton[buttonVariant="outline"]:hover { background: %11; }
        QPushButton[buttonVariant="outline"]:disabled { color: %5; background: %2; }
        QPushButton[buttonVariant="ghost"] {
            background: transparent; color: %5; border: 0; border-radius: 10px; padding: 0 12px; min-height: 32px;
        }
        QPushButton[buttonVariant="ghost"]:hover { background: %6; color: %4; }
        QPushButton[buttonVariant="destructive"] {
            background: #ef4444; color: #ffffff; border: 0; border-radius: 10px; padding: 0 16px; min-height: 32px;
        }
        QPushButton[buttonVariant="destructive"]:hover { background: #dc2626; }
        QPushButton[buttonVariant="destructive"]:disabled { background: %6; color: %5; }
        QPushButton#qrBadge {
            background: #2fb24f; border: 2px solid white; border-radius: 10px; padding: 0;
        }
        QPushButton#qrBadge:hover, QPushButton#qrBadge:checked { background: #36c95a; }
        #qrResultBubble QPlainTextEdit { background: transparent; border: 0; padding: 0; }
        #qrResultBubble QPushButton { background: transparent; border: 0; border-radius: 6px; padding: 0; }
        #qrResultBubble QPushButton:hover, #qrResultBubble QPushButton:focus { background: %6; }
        QWidget#captureTranslationText { background: transparent; border: 0; }
        QPlainTextEdit#captureTranslationPlainText { background: %2; border: 0; border-radius: 0; }
        QFrame#captureTranslationControls, QFrame#captureOcrControls {
            background: %12; border: 1px solid %13; border-radius: 10px;
        }
        #captureTranslationControls QPushButton, #captureOcrControls QPushButton { background: transparent; border: 0; min-height: 22px; }
        #captureTranslationControls QPushButton:hover, #captureTranslationControls QPushButton:focus,
        #captureOcrControls QPushButton:hover, #captureOcrControls QPushButton:focus,
        #captureOcrControls QPushButton:checked { background: %6; }
        #captureTranslationControls QPushButton:pressed, #captureOcrControls QPushButton:pressed {
            background: rgba(52, 199, 89, 0.22);
        }
        #captureOcrControls QPushButton { padding: 0; border-radius: 6px; }
        QPushButton#toggleCaptureOcrReflow { font-size: 12px; }
        QLabel#captureOcrStatus { padding: 3px 5px; font-size: 12px; }
        QTextEdit#captureOcrPlainText { background: %2; color: %4; }
        QTextEdit#captureOcrParagraph, QTextEdit#captureOcrPlainText {
            border: 0; selection-background-color: #1890ff; selection-color: white;
        }
        QCheckBox, QLabel { color: %4; }
        QComboBox QAbstractItemView { background: %14; color: %4; selection-background-color: %15; }
        QWidget#settingsWindow { background: %1; }
        #settingsWindow QFrame#settingsCard { background: %2; border-radius: 16px; }
        #settingsWindow QScrollArea, #settingsWindow QScrollArea > QWidget > QWidget { background: transparent; }
        #settingsWindow QFrame#settingsOption, #settingsWindow QFrame#pluginCard {
            border: 1px solid %3; border-radius: 14px; background: %2;
        }
        #settingsWindow QFrame#pluginCard { border-radius: 10px; background: transparent; }
        #settingsWindow QSpinBox {
            background: %2; color: %4; border: 1px solid %3; border-radius: 8px;
            padding: 3px 8px; font-size: 13px; min-height: 24px;
        }
        #settingsWindow QPushButton#settingHelp {
            border: 0; border-radius: 9px; padding: 0; background: transparent; color: %16;
        }
        #settingsWindow QPushButton#settingHelp:hover { background: transparent; color: %4; }
        #settingsWindow QPushButton#toolbarThemeChoice {
            text-align: left; border-radius: 10px; padding: 6px 10px; background: %2; border: 1px solid %3;
        }
        #settingsWindow QPushButton#toolbarThemeChoice:hover { background: %11; }
        #settingsWindow QPushButton#toolbarThemeChoice:checked { border: 1px solid #34c759; }
        #settingsWindow QLabel#settingUnavailable { color: %5; font-size: 11px; }
        #settingsWindow QLabel#pluginTitle { font-size: 13px; }
        #settingsWindow QLabel#pluginStatus { font-size: 12px; color: %5; }
        #settingsWindow QLabel#aboutVersionBadge {
            background: %2; color: %5; border: 1px solid %3; border-radius: 11px;
            padding: 2px 10px; font-size: 11px;
        }
        #settingsWindow QLabel#aboutPlatformBadge {
            background: %17; color: %18; border: 1px solid %19; border-radius: 11px;
            padding: 2px 10px; font-size: 11px;
        }
        #settingsWindow QFrame#settingRow { border: 1px solid %3; border-radius: 14px; background: %2; }
        #settingsWindow QTabBar[segmentedTabs="true"], #imageEditor QTabBar[segmentedTabs="true"] {
            background: %20; border-radius: 10px;
        }
        QTabBar[segmentedTabs="true"]::tab {
            background: transparent; color: %5; border: 0; border-radius: 10px;
            min-height: 32px; padding: 0 12px; font-size: 13px;
        }
        QTabBar[segmentedTabs="true"]::tab:hover { background: %6; color: %4; }
        QTabBar[segmentedTabs="true"]::tab:selected { background: %8; color: %9; }
        QFrame#editorCanvas, QFrame#collageCanvas { background: %2; border: 0; border-radius: 20px; }
        #imageEditor QFrame#editorToolbar, #imageEditor QFrame#collageLayersPanel {
            background: %21; border: 0; border-radius: 10px;
        }
        #imageEditor QFrame#editorToolbar QPushButton, #imageEditor QFrame#editorToolbar QToolButton {
            background: transparent; border: 0; border-radius: 8px; padding: 0 5px; color: %4;
        }
        #imageEditor QFrame#editorToolbar QPushButton:hover, #imageEditor QFrame#editorToolbar QToolButton:hover {
            background: %6;
        }
        #imageEditor QFrame#editorToolbar QPushButton:checked, #imageEditor QFrame#editorToolbar QToolButton:checked {
            background: transparent; color: #34c759;
        }
        #imageEditor QFrame#editorToolbar QPushButton:disabled { color: %5; }
        #imageEditor QScrollArea, #imageEditor QScrollArea > QWidget > QWidget { background: transparent; }
        #imageEditor QLabel[editorSection="true"], #imageEditor QLabel#collageHeading { font-size: 13px; color: %5; }
        #imageEditor QLabel[editorStatus="true"], #imageEditor QLabel#collageStatus { font-size: 12px; color: %5; }
        #imageEditor QLabel[editorEmptyTitle="true"] { font-size: 18px; }
        #imageEditor QLabel#editorImageSize, #imageEditor QSpinBox {
            background: %22; color: %4; border: 0; border-radius: 5px; padding: 3px 6px;
        }
        #imageEditor QSpinBox::up-button, #imageEditor QSpinBox::down-button { width: 1px; border: 0; }
        #imageEditor QSpinBox::up-arrow, #imageEditor QSpinBox::down-arrow { width: 0; height: 0; }
        #imageEditor QSpinBox QLineEdit { background: transparent; color: %4; border: 0; padding: 0; }
        #imageEditor #editorInspector QPushButton { min-height: 28px; padding: 2px 8px; border-radius: 8px; }
        #imageEditor #collageLayersPanel QPushButton { padding: 0; }
        #imageEditor QListWidget#collageLayers { background: transparent; border: 0; color: %4; }
        #imageEditor QListWidget#collageLayers::item { margin: 2px 0; padding: 4px 3px; border-radius: 5px; background: %2; }
        #imageEditor QListWidget#collageLayers::item:selected { background: %6; color: %4; border: 1px solid #34c759; }
        #imageEditor QListWidget#documentMergePages { border: 0; background: transparent; color: %4; }
        #imageEditor QListWidget#documentMergePages::item {
            background: %20; border: 0; border-radius: 16px; padding: 6px;
        }
        #imageEditor QListWidget#documentMergePages::item:selected {
            background: %20; color: %4; border: 2px solid #34c759;
        }
        #imageEditor QComboBox[settingsCombo="true"] { padding: 0 24px 0 8px; }
        #imageEditor QComboBox[settingsCombo="true"]::drop-down { width: 24px; border: 0; }
        #imageEditor QComboBox[settingsCombo="true"]::down-arrow { width: 0; height: 0; }
        #imageEditor QPushButton[collagePreset="true"]:checked { background: %8; color: %9; border-color: %8; }
        #imageEditor QPushButton[collageSwatch="true"] { padding: 0; border-radius: 4px; }
        #imageEditor QPushButton[collageSwatch="true"]:checked { border: 1px solid #34c759; }
        #imageEditor QPushButton[editorPrimary="true"]:enabled { background: %8; color: %9; border: 0; border-radius: 10px; }
        #imageEditor QPushButton[editorPrimary="true"]:hover:enabled { background: %10; }
        #imageEditor QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: %13; }
        #imageEditor QSlider::sub-page:horizontal { background: transparent; border-radius: 2px; }
        #imageEditor QSlider::handle:horizontal { margin: -5px 0; width: 14px; border-radius: 7px; background: %23; }
        #imageEditor QSlider::sub-page:horizontal:disabled, #imageEditor QSlider::handle:horizontal:disabled { background: %5; }
        #settingsWindow QFrame#featureField { border: 1px solid %3; border-radius: 14px; background: %2; }
        #settingsWindow QLabel#featureFieldLabel { font-size: 13px; }
        #settingsWindow QFrame#featureField QLineEdit { padding: 0 10px; }
        #settingsWindow QListWidget[toolbarGrid="true"] {
            background: %2; border: 1px solid %3; border-radius: 14px; padding: 8px;
        }
        #settingsWindow QListWidget[toolbarGrid="true"]::item {
            background: %2; border: 1px solid %3; border-radius: 10px; margin: 3px; padding: 4px;
        }
        #settingsWindow QListWidget[toolbarGrid="true"]::item:hover,
        #settingsWindow QListWidget[toolbarGrid="true"]::item:selected { background: %11; }
        #settingsWindow QScrollBar:vertical, #captureHistoryPage QScrollBar:vertical, #imageEditor QScrollBar:vertical {
            background: transparent; width: 4px; margin: 0;
        }
        #settingsWindow QScrollBar::handle:vertical, #captureHistoryPage QScrollBar::handle:vertical,
        #imageEditor QScrollBar::handle:vertical {
            background: transparent; border-radius: 2px; min-height: 24px;
        }
        #settingsWindow QScrollBar::handle:vertical:hover, #captureHistoryPage QScrollBar::handle:vertical:hover,
        #imageEditor QScrollBar::handle:vertical:hover {
            background: %13;
        }
        #settingsWindow QScrollBar::add-line, #settingsWindow QScrollBar::sub-line,
        #captureHistoryPage QScrollBar::add-line, #captureHistoryPage QScrollBar::sub-line,
        #imageEditor QScrollBar::add-line, #imageEditor QScrollBar::sub-line { height: 0; }
        #settingsWindow QScrollBar::add-page, #settingsWindow QScrollBar::sub-page,
        #captureHistoryPage QScrollBar::add-page, #captureHistoryPage QScrollBar::sub-page,
        #imageEditor QScrollBar::add-page, #imageEditor QScrollBar::sub-page { background: transparent; }
        QFrame#captureHistoryCard, QFrame#historyPreview {
            background: %2; border: 1px solid %3; border-radius: 10px;
        }
        #captureHistoryCard QLabel#historyThumbnail, #captureHistoryCard QLabel#clipboardCardText {
            background: %24; color: %5; border-radius: 8px; font-size: 12px;
        }
        #captureHistoryCard QLabel#historyCardName { font-size: 11px; color: %5; }
        #captureHistoryCard QToolButton {
            background: transparent; color: %5; border: 0; border-radius: 6px; padding: 0;
        }
        #captureHistoryCard QToolButton:hover, #captureHistoryCard QToolButton:focus { background: %6; }
        #captureHistoryPage QLabel#historyEmpty { color: %5; }
        #settingsWindow QLabel#clipboardCardType { color: %4; font-size: 12px; }
        #captureHistoryCard QToolButton#historyRestoreClipboard {
            color: %4; border: 1px solid %3; border-radius: 8px; font-size: 11px;
        }
        #historyPreview QPlainTextEdit#historyPreviewText { border: 0; background: transparent; color: %4; }
        #settingsWindow QPushButton#historyEditTags {
            background: %20; color: %5; border: 0; border-radius: 4px; padding: 0 6px; font-size: 11px;
        }
        #settingsWindow QPushButton#historyEditTags:hover,
        #settingsWindow QPushButton#historyEditTags:focus { background: %6; color: %4; }
        #captureHistoryPage QDateEdit {
            background: %2; color: %4; border: 1px solid %3; border-radius: 8px; padding-left: 8px;
        }
        #captureHistoryPage QDateEdit::drop-down { width: 21px; border: 0; }
        #captureHistoryPage QDateEdit::down-arrow { width: 0; height: 0; }
        #settingsWindow QLabel, #settingsWindow QPushButton, #settingsWindow QComboBox, #settingsWindow QCheckBox, #settingsWindow QLineEdit { color: %4; font-size: 13px; }
        #settingsWindow QLabel#secondary, #settingsWindow QLabel#version { color: %5; font-size: 12px; }
        #settingsWindow QLabel#version { font-size: 11px; color: %16; }
        #settingsWindow QLabel#brandMark { color: #34c759; font-size: 40px; }
        #settingsWindow QLabel#brandText { font-size: 16px; }
        #settingsWindow QLabel#pageTitle { font-size: 18px; }
        #settingsWindow QLabel#keyValue { color: %5; }
        #settingsWindow QLabel[keycap="true"] { border: 1px solid %3; border-radius: 8px; }
        #settingsWindow QLabel#message, #settingsWindow QLabel#shortcutMessage { color: %7; }
        #settingsWindow QLabel#message { padding: 6px 20px 12px; }
        #settingsWindow QPushButton, #settingsWindow QComboBox, #settingsWindow QKeySequenceEdit QLineEdit,
        #settingsWindow QLineEdit#historyFilter {
            border: 1px solid %3; border-radius: 10px; padding: 0 12px; background: %2;
        }
        #settingsWindow QComboBox, #settingsWindow QKeySequenceEdit QLineEdit,
        #settingsWindow QLineEdit#historyFilter { border-radius: 8px; min-height: 30px; }
        #settingsWindow QPushButton#shortcutClear { padding: 0; border-radius: 8px; }
        #settingsWindow QPushButton#shortcutRecord { border-radius: 8px; }
        #settingsWindow QPushButton#shortcutRecord:focus { border-color: %5; }
        #settingsWindow QPushButton#shortcutRecord[recording="true"] {
            background: #0fdc78; color: #ffffff; border: 0;
        }
        #settingsWindow QPushButton:hover, #settingsWindow QComboBox:hover { background: %11; }
        #settingsWindow QPushButton[buttonVariant="primary"] {
            background: %8; color: %9; border: 0; border-radius: 10px; padding: 0 16px;
        }
        #settingsWindow QPushButton[buttonVariant="primary"]:hover { background: %10; }
        #settingsWindow QPushButton[buttonVariant="destructive"] {
            background: #ef4444; color: #ffffff; border: 0; border-radius: 10px; padding: 0 16px;
        }
        #settingsWindow QPushButton[buttonVariant="destructive"]:hover { background: #dc2626; }
        #settingsWindow QPushButton[buttonVariant="ghost"] {
            background: transparent; color: %5; border: 0; border-radius: 10px;
        }
        #settingsWindow QPushButton[buttonVariant="ghost"]:hover { background: %6; color: %4; }
        #settingsWindow QPushButton:disabled { color: %5; background: %2; }
        #settingsWindow QComboBox[settingsCombo="true"] { padding: 0 28px 0 10px; }
        #settingsWindow QComboBox[settingsCombo="true"]::drop-down { width: 24px; border: 0; }
        #settingsWindow QComboBox[settingsCombo="true"]::down-arrow { width: 0; height: 0; }
        #settingsWindow QComboBox[settingsCombo="true"]:focus { border-color: %5; }
        #settingsWindow QComboBox[settingsCombo="true"]:disabled { color: %5; }
        QMenu#settingsComboPopup {
            background: %14; border: 1px solid %3; border-radius: 8px; padding: 2px; font-size: 13px;
        }
        QMenu#settingsComboPopup QPushButton#settingsComboPopupCurrent {
            background: %15; border: 0; border-radius: 6px; padding: 0;
        }
        QMenu#settingsComboPopup::item { margin: 2px; padding: 6px 6px; border-radius: 6px; }
        QMenu#settingsComboPopup::item:selected { background: %15; color: %4; }
        #settingsWindow QPushButton#navigationItem {
            border: 0; border-radius: 10px; text-align: left; background: transparent;
            color: %5; font-size: 14px; padding: 0 12px;
        }
        #settingsWindow QPushButton#navigationItem:hover, #settingsWindow QPushButton#navigationItem:checked {
            background: %6; color: %4;
        }
    )QSS").arg(canvas, card, border, foreground, secondary, selected,
                dark ? QStringLiteral("#f39a64") : QStringLiteral("#a94b18"),
                tokens_.primary.name(), tokens_.primaryForeground.name(), tokens_.primaryHover.name())
          .arg(outlineHover, cssRgba(withAlpha(tokens_.toolbarBg, 180)), subtleBorder,
                popoverBg, popoverSel, faint,
                tokens_.successBg.name(), tokens_.successFg.name(), tokens_.successBorder.name())
          .arg(surface, cssRgba(tokens_.editorFloatBg), tokens_.editorInputBg.name(),
                tokens_.editorSliderThumb.name(), dark ? QStringLiteral("#111111") : surface);

    const QString toolbarBgCss = tokens_.toolbarBg.name();
    const QString toolbarBorderCss = cssRgba(tokens_.toolbarBorder);
    const QString toolbarHoverCss = tokens_.toolbarHover.name();
    const QString toolbarFgCss = tokens_.toolbarForeground.name();
    const QString toolbarAccentCss = tokens_.toolbarAccent.name();
    const QString infoHudBgCss = cssRgba(tokens_.infoHudBg);
    const QString infoHudFgCss = cssRgba(tokens_.infoHudFg);

    const auto capture = QStringLiteral(R"QSS(
        QFrame#captureToolbar, QFrame#annotationOptions, QToolButton#captureToolbarExpand {
            background: %1; border: 1px solid %2; border-radius: 10px;
        }
        QFrame#captureSelectionInfo {
            background: %6; border: 0; border-radius: 10px;
        }
        PopoverBubble#annotationOptions { background: transparent; border: 0; }
        QFrame#captureToolbarDivider { background: %2; }
        QLabel#longCaptureStatus { color: %4; font-size: 11px; }
        QLabel#longCapturePreview { background: %1; border: 1px solid %2; border-radius: 10px; }
        QLabel#recordingNotice { background: %1; color: %4; border: 1px solid %2; border-radius: 8px; padding: 5px 8px; }
        QComboBox#recordingFormat { padding: 0 24px 0 8px; font-size: 12px; }
        QComboBox#recordingFormat::drop-down { width: 24px; border: 0; }
        QComboBox#recordingFormat::down-arrow { width: 0; height: 0; }
        #captureToolbar QToolButton, #annotationOptions QToolButton, #toolPickerPopover QToolButton {
            border: 0; border-radius: 8px; background: transparent; color: %4;
        }
        #captureToolbar QToolButton:hover, #captureToolbar QToolButton:focus,
        #annotationOptions QToolButton:hover, #annotationOptions QToolButton:focus,
        #toolPickerPopover QToolButton:hover, #toolPickerPopover QToolButton:focus {
            background: %3;
        }
        #captureToolbar QToolButton:checked, #annotationOptions QToolButton:checked, #toolPickerPopover QToolButton:checked {
            background: transparent; color: %5;
        }
        #captureToolbar QToolButton:checked:hover, #annotationOptions QToolButton:checked:hover,
        #toolPickerPopover QToolButton:checked:hover {
            background: %3;
        }
        #captureToolbar QToolButton#toolbarDragHandle:hover,
        #captureToolbar QToolButton#toolbarDragHandle:focus,
        #captureToolbar QToolButton#captureToolbarGrip:hover,
        #captureToolbar QToolButton#captureToolbarGrip:focus { background: transparent; }
        #recordingControls QToolButton:disabled { background: transparent; }
        QToolButton#captureToolbarExpand:hover, QToolButton#captureToolbarExpand:focus { background: %3; }
        #captureSelectionInfo QLabel { color: %7; font-size: 13px; }
        #captureSelectionInfo QToolButton { border: 0; border-radius: 6px; background: transparent; color: %7; }
        #captureSelectionInfo QToolButton:hover, #captureSelectionInfo QToolButton:focus { background: rgba(255, 255, 255, 0.14); }
        #captureSelectionInfo QToolButton:checked { background: transparent; color: %5; }
        #annotationOptions QLabel, #annotationOptions QSpinBox { color: %4; }
        #annotationOptions QSpinBox, #captureSelectionInfo QSpinBox {
            border: 1px solid %2; border-radius: 6px; padding: 2px 3px; background: %1;
        }
        #annotationOptions QLineEdit#annotationWatermarkText {
            border: 0; border-radius: 6px; padding: 4px 8px; background: %3; color: %4; font-size: 12px;
        }
    )QSS").arg(toolbarBgCss, toolbarBorderCss, toolbarHoverCss, toolbarFgCss, toolbarAccentCss,
               infoHudBgCss, infoHudFgCss);

    const auto translation = QStringLiteral(R"QSS(
        #quickTranslation QPushButton {
            border: 0; border-radius: 8px; padding: 4px 8px; background: transparent;
        }
        #quickTranslation QPushButton:hover, #quickTranslation QPushButton:focus { background: %4; }
        #quickTranslation QLabel#quickTranslationEmpty { font-size: 22px; color: %2; }
        #quickTranslation QLabel#quickOriginalBubble, #quickTranslation QLabel#quickTranslationBubble {
            border-radius: 10px; padding: 8px 12px; font-size: 13px;
        }
        #quickTranslation QLabel#quickOriginalBubble { background: %5; color: %6; }
        #quickTranslation QLabel#quickTranslationBubble { background: %7; color: %2; }
        #quickTranslation QFrame#quickTranslationComposer {
            background: %7; border: 1px solid %1; border-radius: 24px;
        }
        #quickTranslation QPlainTextEdit#quickTranslationInput { background: transparent; border: 0; font-size: 13px; }
        #quickTranslation QLabel#quickTranslationProviderLabel { color: %3; font-size: 12px; }
        #quickTranslation QLabel#quickTranslationInputStatus { color: %3; font-size: 11px; }
        #quickTranslation QPushButton#quickTranslationSend { border-radius: 18px; background: #0fdc78; padding: 0; }
        #quickTranslation QPushButton#quickTranslationSend:hover, #quickTranslation QPushButton#quickTranslationSend:focus {
            background: #22c55e;
        }
        #quickTranslation QPushButton#quickTranslationSend:disabled { background: %4; }
    )QSS").arg(border, foreground, secondary, selected,
                 tokens_.primary.name(), tokens_.primaryForeground.name(), surface);
    app_.setStyleSheet(windows + capture + translation);
    emit themeChanged();
}
