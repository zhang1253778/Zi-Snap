#include "application.h"
#include "clipboard_monitor.h"
#include "config/app_logger.h"

#include <QApplication>
#include <QCursor>
#include <utility>

void ZiSnapApplication::showClipboard()
{
    if (overlay_ || capturing_) return;
    cancelClipboardPaste();
    if (clipboardPopup_ && clipboardPopup_->isVisible()) {
        clipboardPopup_->dismiss();
        return;
    }
    clipboardTarget_ = foregroundClipboardPasteTarget();
    if (!clipboardPopup_) {
        clipboardPopup_ = std::make_unique<ClipboardPopup>(clipboardHistory_, ClipboardPopup::Actions{
            .finished = [this](ClipboardPopup::CloseAction action, QString path) {
                using CloseAction = ClipboardPopup::CloseAction;
                auto target = std::exchange(clipboardTarget_, {});
                if (action == CloseAction::ReleaseTarget) return;
                const auto request = ++clipboardPasteRequest_;
                const auto sequence = clipboardSequenceNumber();
                if (target.restore) {
#ifdef Q_OS_MACOS
                    orderWindowsBackOnMac(visibleRegularWindows());
#endif
                    const auto restore = [this, request, focus = target.restore] {
                        if (request == clipboardPasteRequest_ && !overlay_ && !capturing_) focus();
                    };
                    QTimer::singleShot(0, this, restore);
#ifdef Q_OS_MACOS
                    QTimer::singleShot(60, this, restore);
#endif
                }
                if (action != CloseAction::Paste) return;
                const bool promote = preferences_.clipboardMovePastedToTop;
                QTimer::singleShot(40, this, [this, request, sequence, target = std::move(target),
                                             path = std::move(path), promote] {
                    pasteClipboardWhenFocused(request, sequence, target, path, promote, 10);
                });
            },
            .settings = [this] { ensureSettings().selectClipboardSettings(); presentSettings(); },
            .history = [this] { ensureSettings().selectClipboardHistory(); presentSettings(); },
            .translate = [this](const QString& text) { presentSettings(); ensureSettings().selectTranslationPage(text); },
            .edit = [this](QImage image) { openImageEditor(std::move(image)); },
            .applyPreferences = [this](const CapturePreferences& next) { return applyExternalPreferences(next); },
#ifdef Q_OS_MACOS
            .prepareFocusHandoff = [this] {
                if (!clipboardTarget_.restore || overlay_ || capturing_) return;
                beginSuppressRegularActivation(650);
                regularWindowOwnsFocus_ = false;
                parkRegularWindowsForFocusHandoffOnMac(visibleRegularWindows());
                clipboardTarget_.restore();
            },
#endif
            .discardPasteTarget = [this] { clipboardTarget_ = {}; },
        });
    }
#ifdef Q_OS_MACOS
    beginSuppressRegularActivation(650);
    regularWindowOwnsFocus_ = false;
    orderWindowsBackOnMac(visibleRegularWindows());
#endif
    clipboardPopup_->openAt(QCursor::pos());
#ifdef Q_OS_MACOS
    QTimer::singleShot(0, this, [this] {
        if (!regularWindowOwnsFocus_ && !overlay_) orderWindowsBackOnMac(visibleRegularWindows());
    });
#endif
}

void ZiSnapApplication::cancelClipboardPaste()
{
    ++clipboardPasteRequest_;
    if (clipboardTip_) clipboardTip_->hideFor();
}

void ZiSnapApplication::pasteClipboardWhenFocused(quint64 request, std::uint64_t sequence, const ClipboardPasteTarget& target,
                              const QString& path, bool promote, int retries)
{
    if (request != clipboardPasteRequest_ || overlay_ || capturing_) return;
    if (clipboardSequenceNumber() != sequence) {
        showClipboardTip(QStringLiteral("剪贴板已变更，已取消自动粘贴"));
        return;
    }
    using Result = ClipboardPasteResult;
    const auto result = target.paste ? target.paste() : Result::NoTargetWindow;
    if (result == Result::Sent) {
        if (promote) clipboardHistory_.promotePastedEntry(path);
    } else if (result == Result::WaitingForFocus && retries > 0) {
        if (target.restore) target.restore();
        QTimer::singleShot(45, this, [this, request, sequence, target, path, promote, retries] {
            pasteClipboardWhenFocused(request, sequence, target, path, promote, retries - 1);
        });
    } else {
        QString message;
        switch (result) {
        case Result::AccessDenied:
            message = QStringLiteral("已复制。自动粘贴需要为 ZiSnap 开启辅助功能权限");
            break;
        case Result::NoTargetWindow:
            message = QStringLiteral("已复制。请先将光标放在目标应用的输入框，再呼出剪贴板");
            break;
        case Result::TargetChanged:
            message = QStringLiteral("已复制。原应用已切换，请手动粘贴");
            break;
        case Result::WaitingForFocus:
            message = QStringLiteral("已复制。未能恢复原窗口焦点，请手动粘贴");
            break;
        case Result::Unavailable:
            message = QStringLiteral("已复制。系统未能发送粘贴指令，请手动粘贴");
            break;
        case Result::Sent: Q_UNREACHABLE();
        }
        qCInfo(logApp).noquote() << "Quick clipboard paste:" << message;
        showClipboardTip(message);
    }
}

void ZiSnapApplication::showClipboardTip(const QString& text)
{
    if (!clipboardTip_) {
        clipboardTip_ = std::make_unique<FloatingTip>(nullptr, FloatingTip::Placement::PassiveWindow);
        clipboardTip_->setDelayMs(0);
    }
    clipboardTip_->showAt(clipboardPopup_.get(), QCursor::pos(), text);
    QTimer::singleShot(2800, this, [this, request = clipboardPasteRequest_] {
        if (request == clipboardPasteRequest_) clipboardTip_->hideFor();
    });
}

void ZiSnapApplication::updateClipboardMonitor()
{
    if (preferences_.clipboardHistoryEnabled == bool(clipboardMonitor_)) return;
    clipboardMonitor_ = preferences_.clipboardHistoryEnabled ? monitorClipboard(clipboardHistory_) : nullptr;
}
