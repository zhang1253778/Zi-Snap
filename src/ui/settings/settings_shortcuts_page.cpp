#include "settings/settings_page_helpers.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <utility>

using namespace SettingsUi;

void SettingsWindow::buildGlobalShortcuts()
{
    auto* resetHotkey = new QPushButton(QStringLiteral("恢复默认"));
    resetHotkey->setObjectName(QStringLiteral("resetGlobalShortcuts"));
    auto* hotkeys = addPage(*pages_, QStringLiteral("全局热键"),
                            QStringLiteral("点击录制热键，Esc 取消，退格或 Delete 清空。"), resetHotkey);
    hotkeys->addWidget(label(QStringLiteral("截图"), "secondary"));
    auto hotkeyGroup = ActionInfo::MenuGroup::Capture;
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        if (hotkeyGroup != action.menuGroup) {
            hotkeys->addWidget(label(QStringLiteral("工具"), "secondary"));
            hotkeyGroup = action.menuGroup;
        }
        const int index = int(action.id);
        const auto& name = action.name;
        auto* control = new QWidget;
        auto* buttons = new QHBoxLayout(control);
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(4);
        auto* record = new QPushButton;
        record->setObjectName(QStringLiteral("shortcutRecord"));
        record->setAccessibleName(name);
        record->setFocusPolicy(Qt::StrongFocus);
        record->setFixedHeight(32);
        auto* editor = new QKeySequenceEdit;
        editor->setObjectName(QStringLiteral("shortcutEditor"));
        editor->setAccessibleName(name);
        editor->setMaximumSequenceLength(1);
        editor->setFixedHeight(32);
        editor->findChild<QLineEdit*>()->setAlignment(Qt::AlignCenter);
        auto* field = new QStackedWidget;
        field->addWidget(record);
        field->addWidget(editor);

        auto* clear = new QPushButton(QStringLiteral("×"));
        clear->setObjectName(QStringLiteral("shortcutClear"));
        clear->setAccessibleName(QStringLiteral("清空%1热键").arg(name));
        clear->setToolTip(clear->accessibleName());
        clear->setFixedSize(28, 32);
        buttons->addWidget(field, 1);
        buttons->addWidget(clear);
        control->setFocusProxy(record);

        auto* message = label({}, "shortcutMessage");
        message->setWordWrap(true);
        message->setTextFormat(Qt::PlainText);
        message->hide();
        shortcutRows_[index] = {field, record, editor, clear, message};
        addRow(*hotkeys, name, control, hotkeyRowHeight, message);
        connect(record, &QPushButton::clicked, this, [this, index] { beginShortcutRecording(index); });
        connect(editor, &QKeySequenceEdit::editingFinished, this, [this, index, editor] {
            if (recordingRow_ != index) return;
            const auto sequence = editor->keySequence();
            endShortcutRecording();
            if (!sequence.isEmpty()) applyShortcut(index, sequence);
        });
        connect(clear, &QPushButton::clicked, this, [this, index] {
            endShortcutRecording();
            applyShortcut(index, {});
        });
    }
    hotkeys->addStretch();
    connect(resetHotkey, &QPushButton::clicked, this, [this] {
        endShortcutRecording();
        auto next = preferences_;
        next.shortcuts = ActionRegistry::defaultShortcuts();
        apply(next, Change::Shortcut);
    });
}

void SettingsWindow::buildSystemKeys()
{
    resetSystemKeys_ = new QPushButton(QStringLiteral("恢复默认"));
    resetSystemKeys_->setObjectName(QStringLiteral("resetSystemKeys"));
    auto* keys = addPage(*pages_, QStringLiteral("系统按键"),
                         QStringLiteral("仅在截图窗口内生效。点击按键框即可自定义改绑，立即保存生效。"), resetSystemKeys_);
    auto* keyGrid = optionGrid(*keys, QStringLiteral("截图与标注"));
    const auto& overlayInfos = ActionRegistry::overlayShortcuts();
    for (int idx = 0; idx < int(OverlayShortcut::Count); ++idx) {
        auto* edit = new QKeySequenceEdit;
        edit->setObjectName(QStringLiteral("systemKey_%1").arg(idx));
        edit->setMaximumSequenceLength(1);
        edit->setClearButtonEnabled(true);
        edit->setKeySequence(preferences_.overlayShortcuts[idx]);
        option(*keyGrid, overlayInfos[idx].name, edit);
        refreshPreferences_.append([this, edit, idx] {
            const QSignalBlocker guard(edit);
            edit->setKeySequence(preferences_.overlayShortcuts[idx]);
        });
        connect(edit, &QKeySequenceEdit::editingFinished, this, [this, edit, idx, overlayInfos] {
            const QKeySequence seq = edit->keySequence();
            if (seq == preferences_.overlayShortcuts[idx]) return;
            if (!seq.isEmpty()) {
                for (int other = 0; other < int(OverlayShortcut::Count); ++other) {
                    if (other != idx && preferences_.overlayShortcuts[other] == seq) {
                        showMessage(QStringLiteral("按键已被「%1」占用。").arg(overlayInfos[other].name));
                        const QSignalBlocker guard(edit);
                        edit->setKeySequence(preferences_.overlayShortcuts[idx]);
                        return;
                    }
                }
            }
            auto next = preferences_;
            next.overlayShortcuts[idx] = seq;
            apply(next);
        });
    }
    connect(resetSystemKeys_, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        next.reset(CapturePreferences::Section::SystemKeys);
        apply(next);
    });
    keys->addStretch();
}

void SettingsWindow::beginShortcutRecording(int row)
{
    endShortcutRecording();

    const auto& control = shortcutRows_[row];
    control.editor->clear();
    control.editor->findChild<QLineEdit*>()->setPlaceholderText(QStringLiteral("按下快捷键"));
    recordingRow_ = row;
    suspendShortcuts_(true);
    showShortcutMessage(row, {});
    control.field->setCurrentWidget(control.editor);
    control.editor->setFocus();
    qApp->installEventFilter(this);
}

void SettingsWindow::endShortcutRecording()
{
    if (recordingRow_ < 0) return;
    const int row = std::exchange(recordingRow_, -1);
    qApp->removeEventFilter(this);
    const auto& control = shortcutRows_[row];
    control.field->setCurrentWidget(control.record);
    suspendShortcuts_(false);
}

bool SettingsWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (recordingRow_ < 0) return false;
    const auto type = event->type();
    const int row = recordingRow_;
    const auto* editor = shortcutRows_[row].editor;
    const auto* widget = qobject_cast<QWidget*>(watched);
    const bool inEditor = widget && (widget == editor || editor->isAncestorOf(widget));
    if (type == QEvent::MouseButtonPress && widget) {
        endShortcutRecording();
        return inEditor;
    }
    if ((watched == this && (type == QEvent::WindowDeactivate || type == QEvent::Hide)) ||
        (type == QEvent::FocusOut && inEditor)) {
        endShortcutRecording();
        return false;
    }
    if (!inEditor || type != QEvent::KeyPress) return false;

    const auto& key = *static_cast<QKeyEvent*>(event);
    if (key.key() == Qt::Key_Escape) {
        endShortcutRecording();
        return true;
    }
    if ((key.key() == Qt::Key_Backspace || key.key() == Qt::Key_Delete) && !key.modifiers()) {
        endShortcutRecording();
        applyShortcut(row, {});
        return true;
    }
    return false;
}

void SettingsWindow::applyShortcut(int row, const QKeySequence& sequence)
{
    if (preferences_.shortcuts[row] == sequence) return;
    if (!sequence.isEmpty()) {
        for (const auto& action : ActionRegistry::actions()) {
            if (!action.supportsGlobalShortcut() || int(action.id) == row || preferences_.shortcuts[int(action.id)] != sequence) continue;
            showShortcutMessage(row, QStringLiteral("热键已分配给「%1」。").arg(action.name));
            return;
        }
    }
    auto next = preferences_;
    next.shortcuts[row] = sequence;
    apply(next, Change::Shortcut, row);
}

void SettingsWindow::updateShortcutRow(int row)
{
    const auto& sequence = preferences_.shortcuts[row];
    auto& control = shortcutRows_[row];
    control.record->setText(sequence.isEmpty() ? QStringLiteral("点击设置") : sequence.toString(QKeySequence::NativeText));
    control.clear->setVisible(!sequence.isEmpty());
}

void SettingsWindow::setShortcutAvailable(int row, bool available)
{
    showShortcutMessage(row, available ? QString{} : QStringLiteral("此热键当前未启用，请重新设置。"));
}

void SettingsWindow::showShortcutMessage(int row, const QString& message)
{
    auto* label = shortcutRows_[row].message;
    label->setText(message);
    label->setVisible(!message.isEmpty());
}
