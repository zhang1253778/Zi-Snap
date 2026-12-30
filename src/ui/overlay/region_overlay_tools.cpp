#include "overlay/region_overlay.h"

#include "annotation/annotation_canvas.h"
#include "common/qr_result_card.h"
#include "config/perf_trace.h"
#include "editor/editor_image_files.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "text/capture_ocr_view.h"
#include "text/capture_translation_view.h"
#include "theme/theme_manager.h"

#include <QCloseEvent>
#include <QDialog>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>

#include <algorithm>
#include <utility>

namespace {

constexpr int qrBadgeSize = 36;

} // namespace

void RegionOverlay::enableTools(ToolHandler handler, std::function<void()> openTranslationSettings)
{
    toolHandler_ = std::move(handler);
    openTranslationSettings_ = std::move(openTranslationSettings);
    toolsEnabled_ = true;
    if (toolbarBuilt_ && !enabledButtonsAdded_) {
        addEnabledToolButtons();
        if (toolbar_->isVisible()) placeToolbar();
    }
}

void RegionOverlay::addEnabledToolButtons()
{
    if (enabledButtonsAdded_ || demo_) return;
    enabledButtonsAdded_ = true;
    using CaptureToolbar::Item;
    const auto add = [this](Item item, auto callback) {
        if (preferences_.captureToolbar.contains(item)) {
            connect(addToolbarButton(item), &QToolButton::clicked, this, std::move(callback));
        }
    };
    const auto dispatch = [this](CaptureTool tool) { return [this, tool] { useTool(tool); }; };
    add(Item::Record, dispatch(CaptureTool::Record));
    add(Item::Pin, dispatch(CaptureTool::Pin));
    add(Item::Ocr, [this] { startOcr(); });
    if (auto* ocrButton = static_cast<QToolButton*>(toolbarItems_.value(Item::Ocr))) ocrButton->setCheckable(true);
    add(Item::Translate, [this] { startTranslation(openTranslationSettings_); });
    add(Item::Long, dispatch(CaptureTool::Long));
    add(Item::Editor, dispatch(CaptureTool::Editor));
    orderToolbar();
}

QrResultCard& RegionOverlay::ensureQrCard()
{
    if (!qrCard_) qrCard_ = new QrResultCard(this);
    return *qrCard_;
}

void RegionOverlay::useTool(CaptureTool tool)
{
    if (!isVisible() || !toolHandler_ || confirmed_.isEmpty() || pressed_ || canvas_->dragging() || saveDialog_) return;
    auto handler = toolHandler_;
    const auto position = confirmed_.translated(geometry().topLeft());
    if (tool == CaptureTool::Long || tool == CaptureTool::Record) {
        close();
        handler(tool, {}, position);
        return;
    }
    canvas_->finishText();
    auto image = selectionImage();
    if (image.isNull()) return;
    if (tool == CaptureTool::Pin) {
        ExportService::recordPinnedCapture(image, preferences_, exportContext());
    } else if (tool == CaptureTool::Editor) {
        ExportService::rememberSelection(exportContext());
        // Open Editor before closing overlay so macOS does not bounce activation back to the previous app.
        handler(tool, std::move(image), position);
        close();
        return;
    }
    close();
    handler(tool, std::move(image), position);
}

void RegionOverlay::invalidateQr()
{
    if (demo_) return;
    qrScanner_.invalidate();
    manualQrPending_ = false;
    dismissQrCard();
    for (auto* badge : qrBadges_) {
        badge->hide();
        badge->deleteLater();
    }
    qrBadges_.clear();
}

void RegionOverlay::scanQrSelection()
{
    if (demo_) return;
    invalidateQr();
    if (pressed_ || canvas_->tool() || nextTool_ || ocr_ || translation_) return;
    const auto pixels = pixelBounds(confirmed_);
    if (!pixels.isEmpty()) qrScanner_.scan(screenImage_, pixels, 250);
}

void RegionOverlay::scanQrManually()
{
    if (confirmed_.isEmpty() || pressed_ || canvas_->dragging() || canvas_->editingText() || saveDialog_ || translation_) return;
    if (dismissOcr()) placeToolbar();
    if (canvas_->tool()) canvas_->setTool(std::nullopt);
    invalidateQr();
    manualQrPending_ = true;
    ensureQrCard().showStatusAt(QRect(confirmed_.center().toPoint(), QSize(1, 1)), QStringLiteral("正在识别二维码…"));
    qrScanner_.scan(screenImage_, pixelBounds(confirmed_));
}

void RegionOverlay::showQrResults(const QList<QrCodeResult>& results)
{
    const bool manual = std::exchange(manualQrPending_, false);
    const auto toView = pixelsToView();
    for (const auto& result : results) {
        auto* badge = new QPushButton(this);
        badge->setObjectName(QStringLiteral("qrBadge"));
        badge->setAccessibleName(QStringLiteral("查看二维码内容"));
        badge->setFocusPolicy(Qt::NoFocus);
        badge->setCursor(Qt::PointingHandCursor);
        badge->setCheckable(true);
        badge->setFixedSize(qrBadgeSize, qrBadgeSize);
        badge->setIconSize(QSize(24, 24));
        themes_.bindIcon(badge, SnowAirIcon::Qrcode, 24, ThemeManager::IconRole::OnAccent);
        connect(badge, &QPushButton::clicked, this, [this, badge, result] { toggleQrCard(badge, result); });

        const auto center = toView.map(result.bounds.center());
        badge->move(qBound(0, qRound(center.x() - qrBadgeSize / 2.0), qMax(0, width() - qrBadgeSize)),
                    qBound(0, qRound(center.y() - qrBadgeSize / 2.0), qMax(0, height() - qrBadgeSize)));
        qrBadges_.append(badge);
        badge->show();
        badge->raise();
    }
    if (!manual) return;
    if (results.isEmpty()) {
        ensureQrCard().showStatusAt(QRect(confirmed_.center().toPoint(), QSize(1, 1)), QStringLiteral("未识别到二维码"));
        return;
    }
    const auto largest = std::ranges::max_element(results, {}, [](const QrCodeResult& result) {
        return result.bounds.width() * result.bounds.height();
    });
    toggleQrCard(qrBadges_.at(largest - results.begin()), *largest);
}

void RegionOverlay::toggleQrCard(QPushButton* badge, const QrCodeResult& result)
{
    const bool sameBadge = badge == activeQrBadge_;
    dismissQrCard();
    if (sameBadge) return;
    activeQrBadge_ = badge;
    badge->setChecked(true);
    activeQrCorners_ = pixelsToView().map(result.corners);
    ensureQrCard().showAt(badge->geometry(), result);
    update();
}

bool RegionOverlay::dismissQrCard()
{
    if (!qrCard_ || !qrCard_->isVisible()) return false;
    if (auto* badge = std::exchange(activeQrBadge_, nullptr)) badge->setChecked(false);
    if (std::exchange(manualQrPending_, false)) qrScanner_.invalidate();
    activeQrCorners_.clear();
    qrCard_->hide();
    update();
    return true;
}

bool RegionOverlay::prepareTextLayer()
{
    if (!isVisible() || confirmed_.isEmpty() || pressed_ || canvas_->dragging() || saveDialog_ || ocr_ || translation_) return false;
    if (canvas_->tool()) canvas_->setTool(std::nullopt);
    invalidateQr();
    hideToolbar();
    return true;
}

RegionOverlay::TextSelection RegionOverlay::textSelection() const
{
    const auto pixels = pixelBounds(confirmed_);
    auto selection = confirmed_.toAlignedRect().adjusted(3, 3, -3, -3);
    if (selection.isEmpty()) selection = confirmed_.toAlignedRect();
    const auto imageRect = pixelsToView().mapRect(QRectF(pixels)).translated(-QPointF(selection.topLeft()));
    return {selection, pixels, CoordinateMapper::between(QRectF(QPointF{}, pixels.size()), imageRect)};
}

void RegionOverlay::startOcr()
{
    if (dismissOcr()) {
        confirmSelection();
        return;
    }
    if (canvas_->editingText()) return;
    if (!prepareTextLayer()) return;
    const auto [selection, pixels, imageToView] = textSelection();
    const auto* cached = ocrCache_ && ocrCache_->pixels == pixels ? &*ocrCache_ : nullptr;
    auto original = CoordinateMapper::cropImage(screenImage_, pixels, screenImage_.rect());
    ocr_ = new CaptureOcrView(*this, themes_, selection, std::move(original), imageToView, preferences_.ocrEngine,
                             cached ? &cached->result : nullptr, cached ? cached->draft : std::nullopt);
    connect(ocr_, &CaptureOcrView::recognitionReady, this, [this, pixels](const TextRecognition& result) {
        if (result.error.isEmpty()) ocrCache_ = OcrCache{pixels, result};
    });
    connect(ocr_, &CaptureOcrView::finishRequested, this, [this, view = QPointer(ocr_)] {
        if (view && view == ocr_ && view->copyText()) close();
    }, Qt::QueuedConnection);
    connect(ocr_, &CaptureOcrView::dismissRequested, this, [this, view = QPointer(ocr_)] {
        if (view && view == ocr_ && dismissOcr()) confirmSelection();
    }, Qt::QueuedConnection);
    if (auto* ocrButton = static_cast<QToolButton*>(toolbarItems_.value(CaptureToolbar::Item::Ocr))) ocrButton->setChecked(true);
    placeToolbar();
    setCursor(Qt::ArrowCursor);
    setFocus(Qt::OtherFocusReason);
    update();
}

bool RegionOverlay::dismissOcr()
{
    if (!ocr_) return false;
    auto* view = std::exchange(ocr_, nullptr);
    if (ocrCache_ && ocrCache_->pixels == pixelBounds(confirmed_)) ocrCache_->draft = view->draft();
    if (auto* ocrButton = static_cast<QToolButton*>(toolbarItems_.value(CaptureToolbar::Item::Ocr))) ocrButton->setChecked(false);
    view->hide();
    view->deleteLater();
    update();
    return true;
}

void RegionOverlay::startTranslation(const std::function<void()>& openSettings)
{
    dismissOcr();
    if (!prepareTextLayer()) return;
    const auto [selection, pixels, imageToView] = textSelection();
    const auto* cached = ocrCache_ && ocrCache_->pixels == pixels ? &ocrCache_->result : nullptr;
    translation_ = new CaptureTranslationView(*this, themes_, selection, screenImage_, pixels, imageToView,
                                               preferences_.ocrEngine, openSettings, cached);
    placeSelectionInfo();
    setCursor(Qt::ArrowCursor);
    setFocus(Qt::OtherFocusReason);
    translation_->start();
    update();
}

bool RegionOverlay::dismissTranslation()
{
    if (!translation_) return false;
    auto* view = std::exchange(translation_, nullptr);
    view->dismiss();
    view->deleteLater();
    update();
    return true;
}

QImage RegionOverlay::selectionImage() const
{
    return confirmed_.isEmpty() ? QImage{} : canvas_->render(confirmed_);
}

ExportContext RegionOverlay::exportContext() const
{
    if (demo_) return {};
    const QColor exportShadow = preferences_.screenshotExportShadow
        ? (shadow_.enabled ? shadow_.color : QColor(0, 0, 0, 72))
        : QColor{};
    return {cornerRadius_, screen(), confirmed_, exportShadow};
}

void RegionOverlay::copySelection()
{
    if (!saveDialog_ && !confirmed_.isEmpty() && !pressed_ && !canvas_->dragging()) {
        canvas_->finishText();
        if (ExportService::finishCapture(selectionImage(), preferences_, exportContext())) {
            if (!perfFirstToolEffective_) {
                perfFirstToolEffective_ = true;
                PerfTrace::record("T7.first_tool_effective", perfRequest_, 0, "copy");
            }
            PerfTrace::record("T8.export_done", perfRequest_, static_cast<std::int64_t>(preferences_.finishAction));
            close();
        }
        else {
            QMessageBox::warning(this, QStringLiteral("完成截图"), QStringLiteral("保存或复制失败，请检查输出目录，或使用保存按钮另选位置。"));
        }
    }
}

void RegionOverlay::saveSelection()
{
    if (saveDialog_ || confirmed_.isEmpty() || pressed_ || canvas_->dragging()) return;
    canvas_->finishText();

    auto* dialog = EditorImageFiles::imageSaveDialog(*this, QStringLiteral("保存截图"),
        preferences_.output(CaptureOutputKind::Screenshot));
    connect(dialog, &QFileDialog::finished, this, [this, dialog](int result) {
        if (saveDialog_ != dialog) return;
        saveDialog_.clear();
        if (result != QDialog::Accepted) {
            activateWindow();
            return;
        }
        const QString path = dialog->selectedFiles().value(0);
        if (!path.isEmpty()) writeSelection(path);
    });
    saveDialog_ = dialog;
    dialog->open();
}

void RegionOverlay::writeSelection(const QString& path)
{
    if (!ExportService::saveImage(path, selectionImage(), preferences_, exportContext())) {
        auto* warning = new QMessageBox(QMessageBox::Warning, QStringLiteral("保存截图"),
                                       QStringLiteral("保存失败，请检查目录写入权限。"), QMessageBox::Ok, this);
        warning->setAttribute(Qt::WA_DeleteOnClose);
        connect(warning, &QMessageBox::finished, this, &RegionOverlay::activateWindow);
        warning->open();
        return;
    }
    close();
}

void RegionOverlay::closeEvent(QCloseEvent* event)
{
    PerfTrace::record("T8.close_begin", perfRequest_);
    hoverTimer_.stop();
    hoverProbe_.disconnect(this);
    invalidateQr();
    dismissOcr();
    dismissTranslation();
    if (auto* dialog = saveDialog_.data()) {
        saveDialog_.clear();
        dialog->reject();
    }
    canvas_->clear();
    ocrCache_.reset();
    windows_.clear();
    findElement_ = {};
    screenImage_ = {};
    PerfTrace::record("T8.image_released", perfRequest_);
    auto finished = std::exchange(finished_, {});
    if (finished) {
        finished();
    }
    QWidget::closeEvent(event);
}
