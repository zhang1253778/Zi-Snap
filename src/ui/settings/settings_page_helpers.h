#pragma once

#include "settings/settings_controls.h"
#include "settings/settings_window.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

namespace SettingsUi {

inline constexpr int sidebarWidth = 200;
inline constexpr int sidebarInset = 18;
inline constexpr int navigationHeight = 36;
inline constexpr int navigationGap = 4;
inline constexpr int contentInset = 20;
inline constexpr int compactRowHeight = 44;
inline constexpr int hotkeyRowHeight = 50;

enum FeatureTab { Basic, Recording, Output, Recognition, Clipboard, Other };

struct FeatureTabInfo {
    const char* title;
    CapturePreferences::Section section;
};

inline constexpr FeatureTabInfo featureTabInfo[] = {
    {"基本功能", CapturePreferences::Section::Basic},
    {"视频录制", CapturePreferences::Section::Recording},
    {"文件输出", CapturePreferences::Section::Output},
    {"识别模型", CapturePreferences::Section::Recognition},
    {"剪贴板", CapturePreferences::Section::Clipboard},
    {"其他功能", CapturePreferences::Section::Other},
};

inline QLabel* label(const QString& text, const char* role)
{
    auto* widget = new QLabel(text);
    const QString roleName = QString::fromLatin1(role);
    widget->setObjectName(roleName);
    widget->setProperty("role", roleName);
    return widget;
}

inline QVBoxLayout* addScrollPageIn(QWidget& host, QMargins margins)
{
    auto* outer = new QVBoxLayout(&host);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* scroll = new QScrollArea(&host);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(new QWidget);
    auto* layout = new QVBoxLayout(scroll->widget());
    layout->setContentsMargins(margins);
    layout->setSpacing(12);
    outer->addWidget(scroll);
    return layout;
}

inline QVBoxLayout* addScrollPage(QStackedWidget& pages, QMargins margins)
{
    auto* scroll = new QScrollArea(&pages);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(new QWidget);
    auto* layout = new QVBoxLayout(scroll->widget());
    layout->setContentsMargins(margins);
    layout->setSpacing(12);
    pages.addWidget(scroll);
    return layout;
}

inline QVBoxLayout* addPageIn(QWidget& host, const QString& title, const QString& description = {},
                              QPushButton* headerAction = nullptr)
{
    auto* layout = addScrollPageIn(host, {contentInset, contentInset, contentInset, contentInset});
    auto* header = new QHBoxLayout;
    header->addWidget(label(title, "pageTitle"));
    header->addStretch();
    if (headerAction) {
        headerAction->setMinimumHeight(32);
        header->addWidget(headerAction);
    }
    layout->addLayout(header);
    if (!description.isEmpty()) {
        layout->addWidget(label(description, "secondary"));
    }
    layout->addSpacing(12);
    return layout;
}

inline QVBoxLayout* addPage(QStackedWidget& pages, const QString& title, const QString& description = {},
                            QPushButton* headerAction = nullptr)
{
    auto* layout = addScrollPage(pages, {contentInset, contentInset, contentInset, contentInset});
    auto* header = new QHBoxLayout;
    header->addWidget(label(title, "pageTitle"));
    header->addStretch();
    if (headerAction) {
        headerAction->setMinimumHeight(32);
        header->addWidget(headerAction);
    }
    layout->addLayout(header);
    if (!description.isEmpty()) {
        layout->addWidget(label(description, "secondary"));
    }
    layout->addSpacing(12);
    return layout;
}

inline QTabBar* settingsTabs(const QString& name, const QString& accessibleName)
{
    auto* tabs = new SegmentedTabBar(SegmentedTabBar::TrackStyle::Canvas);
    tabs->setObjectName(name);
    tabs->setAccessibleName(accessibleName);
    return tabs;
}

inline void addRow(QVBoxLayout& page, const QString& name, QWidget* control, int rowHeight = compactRowHeight,
                   QLabel* message = nullptr)
{
    auto* row = new QFrame;
    row->setObjectName(QStringLiteral("settingRow"));
    row->setMinimumHeight(rowHeight);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(15, 5, 8, 5);
    auto* title = new QLabel(name);
    title->setWordWrap(true);
    title->setBuddy(control);
    if (message) {
        auto* text = new QVBoxLayout;
        text->setSpacing(3);
        text->addWidget(title);
        text->addWidget(message);
        layout->addLayout(text, 1);
    } else {
        layout->addWidget(title, 1);
    }
    control->setAccessibleName(name);
    if (qobject_cast<QCheckBox*>(control)) {
        layout->addSpacing(8);
    } else {
        control->setFixedWidth(160);
        control->setMinimumHeight(32);
    }
    layout->addWidget(control);
    page.addWidget(row);
}

inline QFrame* featureField(const QString& name, QWidget* control)
{
    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("featureField"));
    auto* content = new QVBoxLayout(card);
    content->setContentsMargins(12, 9, 12, 10);
    content->setSpacing(6);
    auto* title = label(name, "featureFieldLabel");
    title->setBuddy(control);
    title->setWordWrap(true);
    control->setAccessibleName(name);
    control->setMinimumHeight(32);
    content->addWidget(title);
    content->addWidget(control);
    return card;
}

inline QGridLayout* optionGrid(QVBoxLayout& page, const QString& title = {})
{
    if (!title.isEmpty()) page.addWidget(label(title, "secondary"));
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(12);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    page.addLayout(grid);
    return grid;
}

inline void option(QGridLayout& grid, const QString& title, QWidget* control, const QString& help = {})
{
    const int index = grid.count();
    grid.addWidget(settingsOption(title, control, help), index / 2, index % 2);
}

} // namespace SettingsUi

template <typename T>
QComboBox* SettingsWindow::preferenceChoice(const char* name, T CapturePreferences::* member, const QStringList& labels)
{
    auto* control = new SettingsComboBox;
    control->setObjectName(QString::fromLatin1(name));
    for (int index = 0; index < labels.size(); ++index) control->addItem(labels.at(index), index);
    refreshPreferences_.append([this, control, member] {
        const QSignalBlocker guard(control);
        control->setCurrentIndex(control->findData(int(preferences_.*member)));
    });
    connect(control, &QComboBox::currentIndexChanged, this, [this, control, member] {
        auto next = preferences_;
        next.*member = T(control->currentData().toInt());
        apply(next);
    });
    return control;
}
