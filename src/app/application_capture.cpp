#include "application.h"
#include "capture/capture_session.h"
#include "capture/long_capture.h"
#include "config/perf_trace.h"
#include "editor/image_workspace.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"

#include <QApplication>
#include <QCursor>
#include <QMessageBox>
#include <QScreen>

CaptureTarget ZiSnapApplication::resolveRepeatTarget() const
{
    const auto stored = CapturePreferences::lastSelection();
    const auto region = stored.value(QStringLiteral("region")).toRectF();
    if (region.isEmpty()) return {};
    QList<QScreen*> matches;
    const QString serial = stored.value(QStringLiteral("serial")).toString();
    for (auto* display : QApplication::screens()) {
        if (display->name() != stored.value(QStringLiteral("screen")).toString()) continue;
        if (!serial.isEmpty() && display->serialNumber() != serial) continue;
        matches.append(display);
    }
    if (matches.size() > 1 && stored.contains(QStringLiteral("origin"))) {
        const auto origin = stored.value(QStringLiteral("origin")).toPoint();
        matches.removeIf([origin](const QScreen* display) { return display->geometry().topLeft() != origin; });
    }
    if (matches.size() != 1) return {};
    auto* display = matches.first();
    const auto clipped = region.intersected(QRectF(QPointF(), display->size()));
    if (clipped.width() < 3 || clipped.height() < 3) return {};
    return {display, clipped};
}

CaptureTarget ZiSnapApplication::resolveCaptureTarget(ActionId mode, QString& error) const
{
    if (mode == ActionId::FocusedWindow) {
        const auto target = focusedCaptureTarget();
        if (!target.screen) error = QStringLiteral("未找到可截图的前台窗口。请切换到目标应用后再试。");
        return target;
    }
    if (mode == ActionId::Repeat) {
        if (CapturePreferences::lastSelection().value(QStringLiteral("region")).toRectF().isEmpty()) {
            error = QStringLiteral("还没有可重复的选区。请先完成一次复制或保存。");
            return {};
        }
        const auto target = resolveRepeatTarget();
        if (!target.screen) error = QStringLiteral("上一次截图的显示器或选区已不可用。");
        return target;
    }
    CaptureTarget target{QApplication::screenAt(QCursor::pos()), {}};
    if (!target.screen) {
        error = QStringLiteral("无法找到鼠标所在的显示器。");
        return {};
    }
    if (mode == ActionId::FullScreen) target.region = QRectF(QPointF(), target.screen->size());
    return target;
}

void ZiSnapApplication::finishSilentCapture(QScreen& screen, QRectF initialRegion, const QImage& screenImage)
{
    const QRectF bounds(QPointF(), screen.size());
    const QRect pixels = CoordinateMapper::toImagePixels(initialRegion, bounds, screenImage.size());
    const auto cropped = CoordinateMapper::cropImage(screenImage, pixels, screenImage.rect());
    const auto shadow = CapturePreferences::currentScreenshotShadow();
    const QColor exportShadow = preferences_.screenshotExportShadow
        ? (shadow.enabled ? shadow.color : QColor(0, 0, 0, 72))
        : QColor{};
    const ExportContext context{
        .cornerRadius = preferences_.screenshotCornerRadius,
        .screen = &screen,
        .region = initialRegion,
        .shadowColor = exportShadow,
    };
    capturing_ = false;
    if (!ExportService::finishCapture(cropped, preferences_, context)) {
        showCaptureError(QStringLiteral("静默截图导出失败，请检查保存目录权限。"));
    }
}

void ZiSnapApplication::openRegionOverlay(QScreen& screen, ScreenCapture capture, QRectF initialRegion,
                       std::optional<CaptureTool> nextTool)
{
    const quint64 req = captureRequest_;
    PerfTrace::record("T5.open_begin", req);
    const QPointer<ZiSnapApplication> owner(this);
    auto* overlay = new RegionOverlay(themes_, screen, std::move(capture.image),
        std::move(capture.windows), preferences_, [owner, req] {
            PerfTrace::record("T8.overlay_finished", req);
            if (!owner) return;
            owner->overlay_.clear();
            owner->capturing_ = false;
#ifdef Q_OS_MACOS
            owner->finishOverlayMacFocus();
#endif
        }, std::move(capture.findElement));
#ifdef Q_OS_MACOS
    connect(overlay, &QObject::destroyed, this, [owner] {
        QTimer::singleShot(0, owner.data(), [owner] {
            if (owner && !owner->overlay_ && !owner->hasOpenRegularWindow()) {
                flushClosedNativeWindows();
            }
        });
    });
#endif
    PerfTrace::record("T5.construct_end", req);
    overlay_ = overlay;
    overlay->enableTools([owner](CaptureTool tool, QImage image, QRectF position) {
        if (owner) owner->openCaptureTool(tool, std::move(image), position);
    }, [owner] {
        if (!owner) return;
        owner->showSettings();
        owner->ensureSettings().selectTranslationSettings();
    });
    PerfTrace::record("T5.enable_tools_end", req);
    if (nextTool) overlay->selectForTool(*nextTool);
    if (!initialRegion.isEmpty()) overlay->selectRegion(initialRegion);
#ifdef Q_OS_MACOS
    beginSuppressRegularActivation(650);
    const auto regularWindows = visibleRegularWindows();
    if (!regularWindows.isEmpty()) orderWindowsBelowRememberedApp(regularWindows);
    if (!nextTool) setScreenshotOverlayLevel(*overlay);
    PerfTrace::record("T5.level_end", req);
#endif
    PerfTrace::record("T5.before_show", req);
    overlay->show();
    PerfTrace::record("T5.show_end", req);
#ifdef Q_OS_MACOS
    overlay->setFocus();
    activateScreenshotOverlay(*overlay);
    if (!regularWindows.isEmpty()) orderWindowsBelowRememberedApp(regularWindows);
#else
    overlay->raise();
    overlay->activateWindow();
    overlay->setFocus();
#endif
    PerfTrace::record("T5.focus_end", req);
    overlay->repaint();
}

void ZiSnapApplication::startCapture(ActionId mode, bool fromUi)
{
    if (QApplication::activeModalWidget()) return;
    const bool hadOverlay = bool(overlay_);
    if (mode == ActionId::Region && overlay_) {
        replacingOverlay_ = true;
        overlay_->close();
        replacingOverlay_ = false;
    }
    if (capturing_) return;
    cancelClipboardPaste();
    if (clipboardPopup_ && clipboardPopup_->isVisible()) clipboardPopup_->dismissSilently();
    if (mode == ActionId::Recording && showRecordingControls()) return;
#ifdef Q_OS_MACOS
    if (!hadOverlay) rememberForegroundAppBeforeCapture();
#endif
    if (mode == ActionId::Demo) {
        showDemo();
        return;
    }
    std::optional<CaptureTool> nextTool;
    if (mode == ActionId::Recording) nextTool = CaptureTool::Record;
    if (mode == ActionId::LongCapture) nextTool = CaptureTool::Long;

    QString targetError;
    const CaptureTarget target = resolveCaptureTarget(mode, targetError);
    const QPointer<QScreen> screen = target.screen;
    if (!screen) {
        showCaptureError(targetError);
        return;
    }

    const bool silentDirect = preferences_.silentCapture && !nextTool
        && (mode == ActionId::FullScreen || mode == ActionId::Repeat || mode == ActionId::FocusedWindow)
        && !target.region.isEmpty();
    capturing_ = true;
    const auto request = ++captureRequest_;
    PerfTrace::setActiveCaptureRequest(request);
    const auto triggerSource = PerfTrace::consumeTrigger(
        request, fromUi ? PerfTrace::TriggerSource::SettingsUi : PerfTrace::TriggerSource::Other);
    PerfTrace::record("T1.start_capture", request, static_cast<std::int64_t>(mode),
                      PerfTrace::triggerSourceName(triggerSource));
    captureTimeout_.start(12000);
    const bool needsDelay = fromUi;
    auto beginCapture = [this, screen, initialRegion = target.region, request, nextTool, silentDirect] {
        if (request != captureRequest_) return;
        if (!screen) {
            captureTimeout_.stop();
            capturing_ = false;
            showCaptureError(QStringLiteral("显示器已断开，请重试。"));
            return;
        }
        auto includedWindows = !silentDirect && !nextTool ? visiblePinnedImages() : QList<QWidget*>{};
        const bool includeRecording = !silentDirect && !nextTool && recordingControls_ && recordingControls_->isVisible();
        for (auto* top : QApplication::topLevelWidgets()) {
            if (!top->isVisible() || top->isMinimized()) continue;
            if (isRegularAppWindow(top)) {
                includedWindows.append(top);
                continue;
            }
            if (includeRecording) {
                const auto name = top->objectName();
                if (top == recordingControls_
                    || name == QLatin1String("captureSelectionFrame")
                    || name == QLatin1String("recordingAnnotationOverlay")) {
                    includedWindows.append(top);
                }
            }
        }
        captureScreen(*screen, *this, !silentDirect && preferences_.snapToWindows,
            [this, screen, initialRegion, request, nextTool, silentDirect](ScreenCapture capture) {
                if (request != captureRequest_) {
                    PerfTrace::record("capture.stale_callback", request);
                    return;
                }
                captureTimeout_.stop();
                if (capture.image.isNull() || !screen) {
                    capturing_ = false;
                    showCaptureError(capture.error.isEmpty()
                        ? QStringLiteral("显示器已断开，请重试。") : capture.error);
                    return;
                }
                if (silentDirect) {
#ifdef Q_OS_MACOS
                    clearRememberedForegroundApp();
#endif
                    finishSilentCapture(*screen, initialRegion, capture.image);
                }
                else openRegionOverlay(*screen, std::move(capture), initialRegion, nextTool);
            }, preferences_.snapToElements, includedWindows);
    };
    // Wait for the tray menu to close before reading the screen.
    if (needsDelay) QTimer::singleShot(100, this, std::move(beginCapture));
    else beginCapture();
}

void ZiSnapApplication::showDemo()
{
    auto* screen = QApplication::screenAt(QCursor::pos());
    if (!screen) return;
    QImage image(screen->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(preferences_.whiteboard ? QColor(Qt::white) : QColor(0, 0, 0, 1));
    capturing_ = true;
    const QPointer<ZiSnapApplication> owner(this);
    auto* demo = new RegionOverlay(themes_, *screen, std::move(image), {}, preferences_, [owner] {
        if (owner) {
            owner->overlay_.clear();
            owner->capturing_ = false;
#ifdef Q_OS_MACOS
            owner->finishOverlayMacFocus();
#endif
        }
    }, {}, true);
#ifdef Q_OS_MACOS
    connect(demo, &QObject::destroyed, this, [owner] {
        QTimer::singleShot(0, owner.data(), [owner] {
            if (owner && !owner->overlay_ && !owner->hasOpenRegularWindow()) {
                flushClosedNativeWindows();
            }
        });
    });
#endif
    overlay_ = demo;
#ifdef Q_OS_MACOS
    beginSuppressRegularActivation(650);
    orderWindowsBelowRememberedApp(visibleRegularWindows());
#endif
    demo->show();
    demo->raise();
    demo->activateWindow();
    demo->setFocus();
#ifdef Q_OS_MACOS
    activateScreenshotOverlay(*demo);
    orderWindowsBelowRememberedApp(visibleRegularWindows());
#endif
}

bool ZiSnapApplication::showRecordingControls()
{
    if (!recordingControls_) return false;
    recordingControls_->showNormal();
    recordingControls_->raise();
    recordingControls_->activateWindow();
    return true;
}

void ZiSnapApplication::openCaptureTool(CaptureTool tool, QImage image, QRectF position)
{
    switch (tool) {
    case CaptureTool::Pin: showPinnedImage(std::move(image), position); break;
    case CaptureTool::Long: showLongCapture(themes_, position); break;
    case CaptureTool::Record:
        if (!showRecordingControls()) {
            recordingControls_ = showRecordingSession(themes_, position, preferences_.recordFramesPerSecond);
            if (recordingControls_) {
                if (applicationMenu_) applicationMenu_->setActive(true);
                connect(recordingControls_, &QObject::destroyed, this, [this] {
                    if (!cleanedUp_ && applicationMenu_) applicationMenu_->setActive(false);
                });
            }
        }
        break;
    case CaptureTool::Editor:
        openImageEditor(std::move(image));
        break;
    }
}

void ZiSnapApplication::showCaptureError(const QString& error)
{
#ifdef Q_OS_MACOS
    clearRememberedForegroundApp();
#endif
    auto* dialog = new QMessageBox(QMessageBox::Warning, QStringLiteral("Zi-Snap 截图失败"),
                                   error, QMessageBox::Ok,
                                   settings_ && settings_->isVisible() ? settings_.data() : nullptr);
    dialog->setTextFormat(Qt::PlainText);
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
