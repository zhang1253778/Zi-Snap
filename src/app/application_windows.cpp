#include "application.h"
#include "editor/image_workspace.h"

#include <QApplication>
#include <QEvent>
#include <QMessageBox>

bool ZiSnapApplication::isRegularAppWindow(const QWidget* widget)
{
    if (!widget || !widget->isWindow()) return false;
    if (widget->testAttribute(Qt::WA_DontShowOnScreen)) return false;
    const auto type = widget->windowType();
    if (type != Qt::Window && type != Qt::Widget) return false;
    return !widget->windowFlags().testFlag(Qt::FramelessWindowHint);
}

#ifdef Q_OS_MACOS
static bool isFloatingToolWindow(const QWidget* widget)
{
    if (!widget || !widget->isWindow()) return false;
    const auto name = widget->objectName();
    return name == QLatin1String("pinnedImage")
        || name == QLatin1String("clipboardPopup")
        || name == QLatin1String("longCaptureControls")
        || name == QLatin1String("recordingControls");
}
#endif

bool ZiSnapApplication::eventFilter(QObject* watched, QEvent* event)
{
    if (QCoreApplication::closingDown()) return false;
    const auto type = event->type();
    if (type == QEvent::MouseButtonPress) {
        if (auto* widget = qobject_cast<QWidget*>(watched); widget && isRegularAppWindow(widget->window())) cancelClipboardPaste();
        return false;
    }
#ifdef Q_OS_MACOS
    if (type == QEvent::ApplicationDeactivate) {
        regularWindowOwnsFocus_ = false;
        return false;
    }
#endif
    if (type != QEvent::Show && type != QEvent::Hide && type != QEvent::Close && type != QEvent::WindowActivate
        && type != QEvent::DevicePixelRatioChange && type != QEvent::ScreenChangeInternal) {
        return false;
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    if (!widget) return false;
#ifdef Q_OS_MACOS
    if ((overlay_ || !regularWindowOwnsFocus_) && widget->isWindow() && widget->windowType() == Qt::Dialog
        && (type == QEvent::Show || type == QEvent::Hide)) {
        QTimer::singleShot(0, this, [this] {
            if (overlay_) orderWindowsBelowRememberedApp(visibleRegularWindows());
            else if (!regularWindowOwnsFocus_) orderWindowsBackOnMac(visibleRegularWindows());
        });
        return false;
    }
    if (isFloatingToolWindow(widget)) {
        if (type == QEvent::WindowActivate && !regularWindowOwnsFocus_) {
            orderWindowsBackOnMac(visibleRegularWindows());
        } else if (type == QEvent::Close && !regularWindowOwnsFocus_) {
            finishFloatingToolMacFocus();
        }
        return false;
    }
#endif
    if (!isRegularAppWindow(widget)) return false;
    if (type == QEvent::DevicePixelRatioChange || type == QEvent::ScreenChangeInternal) {
        applyNativeWindowChrome(*widget, themes_.effectiveScheme() == Qt::ColorScheme::Dark);
        return false;
    }
    if (type == QEvent::WindowActivate) {
#ifdef Q_OS_MACOS
        if (suppressRegularActivation_ == 0 && !overlay_) {
            regularWindowOwnsFocus_ = true;
            clearRememberedForegroundApp();
        }
#endif
        return false;
    }
    if (type == QEvent::Show) {
        if (widget == settings_.data()) settingsReleaseTimer_.stop();
        applyNativeWindowChrome(*widget, themes_.effectiveScheme() == Qt::ColorScheme::Dark);
#ifdef Q_OS_MACOS
        regularWindowOwnsFocus_ = true;
        clearRememberedForegroundApp();
#endif
        dockSyncTimer_.stop();
        if (trayAvailable_ && applicationMenu_) {
            const bool wasHidden = !dockIconVisible_;
            dockIconVisible_ = true;
            if (wasHidden) applicationMenu_->setDockIconVisible(true);
            if (!presentingWindow_) applicationMenu_->bringWindowToFront(*widget);
        }
    } else {
        if (widget == settings_.data() && (type == QEvent::Hide || type == QEvent::Close)) {
            QTimer::singleShot(0, this, &ZiSnapApplication::scheduleSettingsRelease);
        }
        if (trayAvailable_) dockSyncTimer_.start();
    }
    return false;
}

void ZiSnapApplication::syncRegularWindowChrome()
{
    const bool dark = themes_.effectiveScheme() == Qt::ColorScheme::Dark;
    for (auto* top : QApplication::topLevelWidgets()) {
        if (isRegularAppWindow(top) && top->testAttribute(Qt::WA_WState_Created)) {
            applyNativeWindowChrome(*top, dark);
        }
    }
}

bool ZiSnapApplication::hasOpenRegularWindow() const
{
    for (const auto* top : QApplication::topLevelWidgets()) {
        if (isRegularAppWindow(top) && !top->isHidden()) return true;
    }
    return false;
}

void ZiSnapApplication::syncDockIconVisibility()
{
    if (QCoreApplication::closingDown() || !applicationMenu_ || !trayAvailable_) return;
    const bool visible = hasOpenRegularWindow();
    if (visible == dockIconVisible_) return;
    dockIconVisible_ = visible;
    applicationMenu_->setDockIconVisible(visible);
}

void ZiSnapApplication::showSettings()
{
#ifdef Q_OS_MACOS
    clearRememberedForegroundApp();
#endif
    if (overlay_) {
        overlay_->close();
    } else if (capturing_) {
        ++captureRequest_;
        captureTimeout_.stop();
        capturing_ = false;
    }
    presentSettings();
}

void ZiSnapApplication::presentWindow(QWidget& window)
{
    cancelClipboardPaste();
#ifdef Q_OS_MACOS
    regularWindowOwnsFocus_ = true;
    clearRememberedForegroundApp();
#endif
    dockSyncTimer_.stop();
    const bool previous = presentingWindow_;
    presentingWindow_ = true;
    if (trayAvailable_ && applicationMenu_) {
        dockIconVisible_ = true;
        applicationMenu_->setDockIconVisible(true);
        applicationMenu_->bringWindowToFront(window);
    } else {
        if (window.isMinimized()) window.showNormal();
        else if (!window.isVisible()) window.show();
        window.raise();
        window.activateWindow();
    }
    presentingWindow_ = previous;
}

void ZiSnapApplication::openImageEditor(QImage image)
{
#ifdef Q_OS_MACOS
    clearRememberedForegroundApp();
#endif
    const bool previous = presentingWindow_;
    presentingWindow_ = true;
    auto* editor = showImageEditor(std::move(image));
    presentingWindow_ = previous;
    if (editor) presentWindow(*editor);
}

void ZiSnapApplication::handleReopen()
{
#ifdef Q_OS_MACOS
    regularWindowOwnsFocus_ = true;
    clearRememberedForegroundApp();
#endif
    QList<QWidget*> visibleWindows;
    QWidget* minimizedWindow = nullptr;
    for (auto* top : QApplication::topLevelWidgets()) {
        if (!isRegularAppWindow(top) || top->isHidden()) continue;
        if (top->isMinimized()) {
            if (!minimizedWindow) minimizedWindow = top;
        } else {
            visibleWindows.append(top);
        }
    }
    if (visibleWindows.size() == 1) {
        presentWindow(*visibleWindows.first());
        return;
    }
    if (visibleWindows.size() > 1) {
        if (auto* active = QApplication::activeWindow(); visibleWindows.contains(active)) {
            presentWindow(*active);
        } else if (trayAvailable_ && applicationMenu_) {
            dockSyncTimer_.stop();
            dockIconVisible_ = true;
            applicationMenu_->setDockIconVisible(true);
            applicationMenu_->activateApplication();
        }
        return;
    }
    if (minimizedWindow) {
        presentWindow(*minimizedWindow);
        return;
    }
    showSettings();
}

void ZiSnapApplication::requestQuit()
{
    if (recordingControls_) {
        showRecordingControls();
        if (!recordingControls_->close()) return;
    }
    if (overlay_) overlay_->close();
    QList<QPointer<QWidget>> closing;
    for (auto* top : QApplication::topLevelWidgets()) {
        if (!top || top == settings_.data() || !top->isVisible()) continue;
        closing.append(top);
    }
    for (const auto& win : closing) {
        if (win && !win->close()) return;
    }
    QApplication::quit();
}

void ZiSnapApplication::presentSettings()
{
    presentWindow(ensureSettings());
}

#ifdef Q_OS_MACOS
QList<QWidget*> ZiSnapApplication::visibleRegularWindows() const
{
    QList<QWidget*> regularWindows;
    for (auto* top : QApplication::topLevelWidgets()) {
        if (isRegularAppWindow(top) && top->isVisible() && !top->isMinimized()) {
            regularWindows.append(top);
        }
    }
    return regularWindows;
}

void ZiSnapApplication::beginSuppressRegularActivation(int durationMs)
{
    ++suppressRegularActivation_;
    QTimer::singleShot(durationMs, this, [this] {
        if (suppressRegularActivation_ > 0) --suppressRegularActivation_;
    });
}

void ZiSnapApplication::finishOverlayMacFocus()
{
    if (replacingOverlay_) return;
    beginSuppressRegularActivation();
    const auto regularWindows = visibleRegularWindows();
    // Synchronously park background regular windows and hand activation back to the remembered app
    // BEFORE QWidget::closeEvent orders out the overlay NSWindow, so AppKit never flashes Settings.
    restoreForegroundAppAfterCapture(regularWindows);
}

void ZiSnapApplication::finishFloatingToolMacFocus()
{
    beginSuppressRegularActivation();
    orderWindowsBackOnMac(visibleRegularWindows());
    QTimer::singleShot(0, this, [this] {
        if (!regularWindowOwnsFocus_ && !overlay_) {
            restoreLastExternalAppOnMac(visibleRegularWindows());
        }
    });
}

#endif
