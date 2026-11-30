#include "theme_manager.h"

#include <QApplication>
#include <QPalette>
#include <QStyleHints>

ThemeManager::ThemeManager(QApplication& app, Qt::ColorScheme preference)
    : app_(app), preference_(preference), system_(app.styleHints()->colorScheme())
{
    connect(app.styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme scheme) {
        system_ = scheme;
        apply();
    });
    apply();
}

void ThemeManager::setPreference(Qt::ColorScheme preference)
{
    preference_ = preference;
    apply();
}

QColor ThemeManager::iconColor(IconRole role) const
{
    const bool dark = effective_ == Qt::ColorScheme::Dark;
    switch (role) {
    case IconRole::Toolbar: return QColor(dark ? "#e5e5e5" : "#515151");
    case IconRole::Secondary: return QColor(dark ? "#a1a1aa" : "#52525b");
    case IconRole::Confirm: return QColor("#24a749");
    case IconRole::Cancel: return QColor("#e84a4d");
    }
    Q_UNREACHABLE();
}

void ThemeManager::apply()
{
    const auto requested = preference_ == Qt::ColorScheme::Unknown ? system_ : preference_;
    const bool dark = requested == Qt::ColorScheme::Dark;
    const auto resolved = dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
    if (effective_ == resolved) return;
    effective_ = resolved;

    const QString foreground = dark ? QStringLiteral("#fafafa") : QStringLiteral("#18181b");
    const QString secondary = iconColor(IconRole::Secondary).name();
    const QString card = dark ? QStringLiteral("#171717") : QStringLiteral("#ffffff");
    const QString border = dark ? QStringLiteral("#404040") : QStringLiteral("#e4e4e7");
    const QString selected = dark ? QStringLiteral("#424242") : QStringLiteral("#e5e5e5");
    const QString canvas = dark ? QStringLiteral("#262626") : QStringLiteral("#f3f3f3");
    QPalette palette = app_.palette();
    palette.setColor(QPalette::Window, QColor(canvas));
    palette.setColor(QPalette::WindowText, QColor(foreground));
    palette.setColor(QPalette::Base, QColor(card));
    palette.setColor(QPalette::AlternateBase, QColor(canvas));
    palette.setColor(QPalette::Text, QColor(foreground));
    palette.setColor(QPalette::Button, QColor(card));
    palette.setColor(QPalette::ButtonText, QColor(foreground));
    palette.setColor(QPalette::Highlight, QColor(selected));
    palette.setColor(QPalette::HighlightedText, QColor(foreground));
    palette.setColor(QPalette::PlaceholderText, QColor(secondary));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(secondary));
    app_.setPalette(palette);

    const auto windows = QStringLiteral(R"QSS(
        QWidget#imageEditor, QWidget#pinnedImage, QWidget#textTools,
        QWidget#recordingControls, QWidget#longCaptureControls { background: %1; }
        QFrame#qrResultCard { background: %2; border: 1px solid %3; border-radius: 10px; }
        QPushButton, QComboBox, QLineEdit, QPlainTextEdit, QMenu {
            background: %2; color: %4; border: 1px solid %3; border-radius: 8px;
        }
        QPushButton { padding: 4px 10px; }
        QPushButton:hover, QComboBox:hover, QMenu::item:selected { background: %6; }
        QPushButton:disabled { color: %5; }
        QCheckBox, QLabel { color: %4; }
        QComboBox QAbstractItemView { background: %2; color: %4; selection-background-color: %6; }
        QWidget#settingsWindow { background: %1; }
        #settingsWindow QFrame#settingsCard { background: %2; border-radius: 16px; }
        #settingsWindow QScrollArea, #settingsWindow QScrollArea > QWidget > QWidget { background: transparent; }
        #settingsWindow QFrame#settingRow { border: 1px solid %3; border-radius: 14px; background: %2; }
        #settingsWindow QListWidget#captureHistory {
            color: %4; background: %2; alternate-background-color: %1;
            selection-color: %4; selection-background-color: %6;
            border: 1px solid %3; border-radius: 8px;
        }
        #settingsWindow QLabel, #settingsWindow QPushButton, #settingsWindow QComboBox, #settingsWindow QCheckBox, #settingsWindow QLineEdit { color: %4; font-size: 13px; }
        #settingsWindow QLabel#secondary, #settingsWindow QLabel#version { color: %5; font-size: 12px; }
        #settingsWindow QLabel#version { font-size: 11px; }
        #settingsWindow QLabel#brandMark { color: #34c759; }
        #settingsWindow QLabel#brandText { font-size: 16px; }
        #settingsWindow QLabel#pageTitle { font-size: 18px; }
        #settingsWindow QLabel#keyValue { color: %5; }
        #settingsWindow QLabel#message, #settingsWindow QLabel#shortcutMessage { color: %7; }
        #settingsWindow QLabel#message { padding: 6px 20px 12px; }
        #settingsWindow QPushButton, #settingsWindow QComboBox, #settingsWindow QKeySequenceEdit QLineEdit, #settingsWindow QLineEdit#historyFilter {
            border: 1px solid %3; border-radius: 8px; padding: 0 10px; background: %2;
        }
        #settingsWindow QComboBox, #settingsWindow QKeySequenceEdit QLineEdit, #settingsWindow QLineEdit#historyFilter { min-height: 30px; }
        #settingsWindow QPushButton#shortcutClear { padding: 0; }
        #settingsWindow QPushButton#shortcutRecord:focus { border-color: %5; }
        #settingsWindow QPushButton:hover, #settingsWindow QComboBox:hover { background: %6; }
        #settingsWindow QPushButton:disabled { color: %5; background: %2; }
        #settingsWindow QPushButton#navigationItem {
            border: 0; border-radius: 10px; text-align: left; background: transparent; color: %5;
        }
        #settingsWindow QPushButton#navigationItem:hover, #settingsWindow QPushButton#navigationItem:checked { background: %6; color: %4; }
    )QSS").arg(canvas, card, border, foreground, secondary, selected,
                dark ? QStringLiteral("#f39a64") : QStringLiteral("#a94b18"));
    const auto capture = QStringLiteral(R"QSS(
        QFrame#captureToolbar, QFrame#annotationOptions {
            background: %1; border: 1px solid %2; border-radius: 10px;
        }
        QFrame#captureToolbarDivider { background: %2; }
        #captureToolbar QToolButton, #annotationOptions QToolButton {
            border: 0; border-radius: 8px; background: transparent; color: %4;
        }
        #captureToolbar QToolButton:hover, #captureToolbar QToolButton:focus, #captureToolbar QToolButton:checked,
        #annotationOptions QToolButton:hover, #annotationOptions QToolButton:focus, #annotationOptions QToolButton:checked {
            background: %3;
        }
        #annotationOptions QLabel, #annotationOptions QSpinBox { color: %4; }
        #annotationOptions QSpinBox {
            border: 1px solid %2; border-radius: 6px; padding: 2px 3px; background: %1;
        }
    )QSS").arg(dark ? "#262626" : "#ffffff", dark ? "#4b4b4b" : "#e0e0e0",
               dark ? "#424242" : "#f2f2f2", iconColor(IconRole::Toolbar).name());
    app_.setStyleSheet(windows + capture);
    emit themeChanged();
}
