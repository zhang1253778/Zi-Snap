#include "capture_session.h"

#include "config/capture_history.h"
#include "capture_recording.h"
#include "image_workspace.h"
#include "platform/screen_capture.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScreen>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <array>
#include <utility>

namespace {

class CaptureSession final : public QWidget
{
    using Controller = CaptureSessionController;
    using State = Controller::State;

public:
    CaptureSession(QScreen& screen, QRectF region, bool recording, int framesPerSecond)
        : QWidget(nullptr, Qt::Tool | Qt::WindowStaysOnTopHint), screen_(&screen),
          region_(region), recording_(recording),
          controller_(makeCaptureSessionController(recording ? Controller::Mode::Recording : Controller::Mode::LongCapture,
                                                   region, screen.geometry(), framesPerSecond, {
            .capture = [this](QObject& context, auto finished) {
                captureScreen(*screen_, context, false, std::move(finished));
            },
            .controlsOverlap = [this] { return !screenExcluded_ && frameGeometry().intersects(region_.toAlignedRect()); },
            .scroll = [this] { return scrollPageUnderCursor(); },
#ifdef Q_OS_MACOS
            .requestMicrophoneAccess = requestMicrophoneCaptureAccess,
#endif
          }))
    {
        setAttribute(Qt::WA_DeleteOnClose);
#ifdef Q_OS_MACOS
        if (recording_) setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
        setObjectName(recording_ ? QStringLiteral("recordingControls") : QStringLiteral("longCaptureControls"));
        setWindowTitle(recording_ ? QStringLiteral("Zi-Snap · 屏幕录制") : QStringLiteral("Zi-Snap · 滚动长截图"));
        auto* layout = new QVBoxLayout(this);
        status_ = new QLabel;
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        if (recording_) {
            format_ = new QComboBox;
            for (const auto& format : supportedRecordingFormats()) {
                format_->addItem(format.label, int(format.id));
            }
            layout->addWidget(format_);
#ifdef Q_OS_MACOS
            systemAudio_ = new QCheckBox(QStringLiteral("系统声音"));
            microphone_ = new QCheckBox(QStringLiteral("麦克风"));
            auto* audioOptions = new QHBoxLayout;
            audioOptions->addWidget(systemAudio_);
            audioOptions->addWidget(microphone_);
            audioOptions->addStretch();
            layout->addLayout(audioOptions);
            connect(format_, &QComboBox::currentIndexChanged, this, [this] { updateAudioOptions(); });
#endif
        } else {
            autoScroll_ = new QCheckBox(QStringLiteral("自动滚动"));
            connect(autoScroll_, &QCheckBox::toggled, &controller_, &Controller::setAutoScroll);
            connect(&controller_, &Controller::previewChanged, this, [this] {
                preview_->setPixmap(QPixmap::fromImage(controller_.preview(QSize(370, preview_->height()))));
            });
            layout->addWidget(autoScroll_);
            preview_ = new QLabel;
            preview_->setObjectName(QStringLiteral("longCapturePreview"));
            preview_->setAlignment(Qt::AlignCenter);
            preview_->setFixedHeight(125);
            layout->addWidget(preview_);
        }
        auto* actions = new QHBoxLayout;
        start_ = new QPushButton(QStringLiteral("开始"));
        pause_ = new QPushButton(QStringLiteral("暂停"));
        finish_ = new QPushButton(recording_ ? QString() : QStringLiteral("完成并预览"));
        actions->addWidget(start_);
        actions->addWidget(pause_);
        actions->addWidget(finish_);
        if (recording_) {
            discard_ = new QPushButton(QStringLiteral("放弃录制"));
            actions->addWidget(discard_);
            connect(discard_, &QPushButton::clicked, this, &QWidget::close);
        } else {
            undo_ = new QPushButton(QStringLiteral("撤销上一段"));
            actions->addWidget(undo_);
            connect(undo_, &QPushButton::clicked, &controller_, &Controller::undoLongCapture);
        }
        layout->addLayout(actions);
        connect(start_, &QPushButton::clicked, this, [this] {
            Controller::RecordingOptions options;
            if (recording_) {
                options.format = selectedFormat();
#ifdef Q_OS_MACOS
                options.systemAudio = systemAudio_->isChecked();
                options.microphone = microphone_->isChecked();
#endif
            }
            controller_.start(options);
        });
        connect(pause_, &QPushButton::clicked, &controller_, &Controller::togglePause);
        connect(finish_, &QPushButton::clicked, this, &CaptureSession::complete);
        connect(&controller_, &Controller::changed, this, &CaptureSession::render);
        connect(&screen, &QScreen::geometryChanged, this, [this](const QRect& geometry) {
            if (!QCoreApplication::closingDown()) controller_.displayChanged(geometry);
        });
        connect(&screen, &QObject::destroyed, this, [this] {
            if (!QCoreApplication::closingDown()) controller_.displayChanged({});
        });
        render();
        resize(395, recording_ ? 205 : 245);
        screenExcluded_ = excludeCaptureControls(*this);
        if (!screenExcluded_) {
            const QRect work = screen.availableGeometry();
            const QRect blocked = region.toAlignedRect();
            const int gap = 16;
            const std::array candidates{
                QPoint(work.left() + gap, work.top() + gap),
                QPoint(work.right() - width() - gap, work.top() + gap),
                QPoint(work.left() + gap, work.bottom() - height() - gap),
                QPoint(work.right() - width() - gap, work.bottom() - height() - gap)
            };
            bool placed = false;
            for (auto* display : QApplication::screens()) {
                if (display == &screen) continue;
                const auto area = display->availableGeometry();
                if (!area.contains(QRect(area.topLeft(), size()))) continue;
                move(area.topLeft());
                placed = true;
                break;
            }
            for (const auto point : candidates) {
                if (placed) break;
                if (!work.contains(QRect(point, size())) || blocked.intersects(QRect(point, size()))) continue;
                move(point);
                placed = true;
            }
            if (!placed) {
                controlsPlaced_ = false;
                render();
            }
        } else {
            move(screen.availableGeometry().topLeft() + QPoint(16, 16));
        }
    }

    ~CaptureSession() override
    {
        if (screen_) disconnect(screen_, nullptr, this, nullptr);
        disconnect(&controller_, nullptr, this, nullptr);
    }

protected:
    void closeEvent(QCloseEvent* event) override
    {
        if (!recording_ || !controller_.hasContent()) {
            controller_.discard();
            QWidget::closeEvent(event);
            return;
        }
        event->ignore();
        if (dialogOpen_) return;
        controller_.prepareRecordingExport();
        const QScopedValueRollback dialogOpen(dialogOpen_, true);
        QMessageBox confirm(QMessageBox::Question, QStringLiteral("放弃录制"),
                            QStringLiteral("这段录制尚未保存。确定放弃吗？"), QMessageBox::NoButton, this);
        auto* keep = confirm.addButton(QStringLiteral("保留录制"), QMessageBox::RejectRole);
        auto* discard = confirm.addButton(QStringLiteral("放弃录制"), QMessageBox::DestructiveRole);
        confirm.setDefaultButton(keep);
        confirm.setEscapeButton(keep);
        confirm.exec();
        if (confirm.clickedButton() == discard) {
            controller_.discard();
            event->accept();
        }
    }

private:
    Controller::ScrollResult scrollPageUnderCursor() const
    {
        using Result = Controller::ScrollResult;
        const auto pointer = QCursor::pos();
        if (!region_.contains(pointer) || frameGeometry().contains(pointer) || QApplication::widgetAt(pointer)) {
            return Result::PointerOutsideTarget;
        }
        return scrollCaptureTarget() ? Result::Scrolled : Result::Unavailable;
    }

    RecordingFormat selectedFormat() const
    {
        return RecordingFormat(format_->currentData().toInt());
    }

    void updateAudioOptions()
    {
#ifdef Q_OS_MACOS
        const bool enabled = controller_.state() == State::Idle && selectedFormat() == RecordingFormat::Mp4;
        systemAudio_->setEnabled(enabled);
        microphone_->setEnabled(enabled && microphoneCaptureAvailable());
#endif
    }

    void render()
    {
        const auto state = controller_.state();
        const bool idle = state == State::Idle;
        const bool active = state == State::Capturing;
        status_->setText(idle && !controlsPlaced_
            ? QStringLiteral("此系统无法从采集画面排除控制栏。请缩小选区后重试。")
            : controller_.status());
        start_->setEnabled(idle && controlsPlaced_);
        if (active || idle) pause_->setText(QStringLiteral("暂停"));
        else if (state == State::Paused) pause_->setText(QStringLiteral("继续"));
        pause_->setEnabled(active || state == State::Paused);
        finish_->setEnabled(state != State::Finished && controller_.hasContent());
        if (recording_) {
            format_->setEnabled(idle);
            updateAudioOptions();
            const bool ready = state == State::ReadyToExport;
            const bool retry = state == State::ExportFailed;
            discard_->setVisible(ready || retry);
            finish_->setText(retry ? QStringLiteral("重试或另存为")
                            : ready ? QStringLiteral("保存 %1").arg(controller_.recordingFormatName())
                                    : QStringLiteral("结束并保存"));
        } else {
            const QSignalBlocker block(autoScroll_);
            autoScroll_->setChecked(controller_.autoScroll());
            undo_->setEnabled(controller_.canUndo());
        }
    }

    void saveRecording()
    {
        if (dialogOpen_) return;
        controller_.prepareRecordingExport();
        const QScopedValueRollback dialogOpen(dialogOpen_, true);
        const auto missingAudio = controller_.missingAudioTracks();
        if (!missingAudio.isEmpty()
            && QMessageBox::warning(this, QStringLiteral("录制缺少音轨"),
                    QStringLiteral("没有录到%1。仍要保存吗？").arg(missingAudio.join(QStringLiteral("、"))),
                    QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Save) return;
        QFileDialog dialog(this, QStringLiteral("保存录屏"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        const auto format = controller_.recordingFormatName();
        const auto suffix = controller_.recordingSuffix();
        dialog.setNameFilter(QStringLiteral("%1 文件 (*.%2)").arg(format, suffix));
        dialog.setDefaultSuffix(suffix);
        dialog.selectFile(path_.isEmpty() ? QDir(screenshotDirectory()).filePath(
            QStringLiteral("Zi-Snap.%1").arg(suffix)) : path_);
        if (dialog.exec() != QDialog::Accepted) return;
        path_ = dialog.selectedFiles().first();
        if (controller_.saveRecording(path_)) close();
    }

    void complete()
    {
        if (recording_) {
            saveRecording();
            return;
        }
        auto image = controller_.finishLongCapture();
        if (image.isNull()) return;
        showImageEditor(std::move(image));
        close();
    }

    QPointer<QScreen> screen_;
    const QRectF region_;
    const bool recording_;
    Controller controller_;
    QLabel* status_;
    QLabel* preview_ = nullptr;
    QCheckBox* autoScroll_ = nullptr;
    QPushButton* start_;
    QPushButton* pause_;
    QPushButton* finish_;
    QComboBox* format_ = nullptr;
    QCheckBox* systemAudio_ = nullptr;
    QCheckBox* microphone_ = nullptr;
    QPushButton* discard_ = nullptr;
    QPushButton* undo_ = nullptr;
    QString path_;
    bool screenExcluded_ = false;
    bool controlsPlaced_ = true;
    bool dialogOpen_ = false;
};

} // namespace

QWidget* showCaptureSession(QRectF region, bool recording, int framesPerSecond)
{
    if (auto* screen = QApplication::screenAt(region.center().toPoint())) {
        auto* session = new CaptureSession(*screen, region, recording, framesPerSecond);
        session->show();
        return session;
    }
    return nullptr;
}
