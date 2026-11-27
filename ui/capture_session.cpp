#include "capture_session.h"

#include "config/capture_history.h"
#include "capture/capture_media.h"
#include "image_workspace.h"
#include "platform/screen_capture.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

#include <array>
#include <memory>

namespace {

class CaptureSession final : public QWidget
{
public:
    CaptureSession(QScreen& screen, QRectF region, bool recording, int framesPerSecond)
        : QWidget(nullptr, Qt::Tool | Qt::WindowStaysOnTopHint), screen_(&screen),
          originalDisplay_(screen.geometry()), region_(region), recording_(recording),
          fps_(qBound(2, framesPerSecond, 12))
    {
        setAttribute(Qt::WA_DeleteOnClose);
#ifdef Q_OS_MACOS
        if (recording_) setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
        setObjectName(recording_ ? QStringLiteral("recordingControls") : QStringLiteral("longCaptureControls"));
        setWindowTitle(recording_ ? QStringLiteral("Zi-Snap · 屏幕录制") : QStringLiteral("Zi-Snap · 滚动长截图"));
        auto* layout = new QVBoxLayout(this);
        status_ = new QLabel(recording_ ? QStringLiteral("点击开始录制，录制结束后选择保存位置。")
                                       : QStringLiteral("点击开始后，在原页面向下滚动。每次保留至少三分之一的重叠。"));
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        if (recording_) {
            format_ = new QComboBox;
#ifdef Q_OS_MACOS
            format_->addItem(QStringLiteral("MP4 视频"), int(RecordingFormat::Mp4));
            format_->addItem(QStringLiteral("GIF 动图"), int(RecordingFormat::Gif));
            systemAudio_ = new QCheckBox(QStringLiteral("系统声音"));
            microphone_ = new QCheckBox(QStringLiteral("麦克风"));
            layout->addWidget(format_);
            auto* audioOptions = new QHBoxLayout;
            audioOptions->addWidget(systemAudio_);
            audioOptions->addWidget(microphone_);
            audioOptions->addStretch();
            layout->addLayout(audioOptions);
            connect(format_, &QComboBox::currentIndexChanged, this, [this] { updateAudioOptions(); });
            updateAudioOptions();
#else
            format_->addItem(QStringLiteral("AVI 视频"), int(RecordingFormat::Avi));
            format_->addItem(QStringLiteral("GIF 动图"), int(RecordingFormat::Gif));
            layout->addWidget(format_);
#endif
        } else {
            autoScroll_ = new QCheckBox(QStringLiteral("自动滚动"));
            connect(autoScroll_, &QCheckBox::toggled, this, [this] { scrollWait_ = 0; });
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
        finish_ = new QPushButton(recording_ ? QStringLiteral("结束并保存") : QStringLiteral("完成并预览"));
        pause_->setEnabled(false);
        finish_->setEnabled(false);
        actions->addWidget(start_);
        actions->addWidget(pause_);
        actions->addWidget(finish_);
        if (recording_) {
            discard_ = new QPushButton(QStringLiteral("放弃录制"));
            discard_->hide();
            actions->addWidget(discard_);
            connect(discard_, &QPushButton::clicked, this, &QWidget::close);
        } else {
            undo_ = new QPushButton(QStringLiteral("撤销上一段"));
            undo_->setEnabled(false);
            actions->addWidget(undo_);
            connect(undo_, &QPushButton::clicked, this, &CaptureSession::undoLongCapture);
        }
        layout->addLayout(actions);
        connect(start_, &QPushButton::clicked, this, &CaptureSession::begin);
        connect(pause_, &QPushButton::clicked, this, [this] {
            if (!running_) {
                begin();
                return;
            }
            stop();
            pause_->setText(QStringLiteral("继续"));
            status_->setText(recording_ ? QStringLiteral("录制已暂停。") : QStringLiteral("采集已暂停。"));
        });
        connect(finish_, &QPushButton::clicked, this, &CaptureSession::complete);
        connect(&timer_, &QTimer::timeout, this, &CaptureSession::sample);
        connect(&screen, &QScreen::geometryChanged, this, [this] { displayChanged(); });
        connect(&screen, &QObject::destroyed, this, [this] { displayChanged(); });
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
                start_->setEnabled(false);
                status_->setText(QStringLiteral("此系统无法从采集画面排除控制栏。请缩小选区后重试。"));
            }
        } else {
            move(screen.availableGeometry().topLeft() + QPoint(16, 16));
        }
    }

protected:
    void closeEvent(QCloseEvent* event) override
    {
        if (!writer_ || writer_->frames() == 0) {
            stop();
            QWidget::closeEvent(event);
            return;
        }
        event->ignore();
        if (dialogOpen_) return;
        prepareRecordingExport();
        const QScopedValueRollback dialogOpen(dialogOpen_, true);
        QMessageBox confirm(QMessageBox::Question, QStringLiteral("放弃录制"),
                            QStringLiteral("这段录制尚未保存。确定放弃吗？"), QMessageBox::NoButton, this);
        auto* keep = confirm.addButton(QStringLiteral("保留录制"), QMessageBox::RejectRole);
        auto* discard = confirm.addButton(QStringLiteral("放弃录制"), QMessageBox::DestructiveRole);
        confirm.setDefaultButton(keep);
        confirm.setEscapeButton(keep);
        confirm.exec();
        if (confirm.clickedButton() == discard) {
            writer_.reset();
            event->accept();
        }
    }

private:
    void begin()
    {
#ifdef Q_OS_MACOS
        if (!writer_ && recording_ && selectedFormat() == RecordingFormat::Mp4 && microphone_->isChecked()) {
            start_->setEnabled(false);
            format_->setEnabled(false);
            systemAudio_->setEnabled(false);
            microphone_->setEnabled(false);
            status_->setText(QStringLiteral("等待麦克风授权…"));
            const int generation = generation_;
            requestMicrophoneCaptureAccess(*this, [this, generation](bool granted) {
                if (generation != generation_) return;
                if (granted) {
                    beginCapture();
                    return;
                }
                start_->setEnabled(true);
                format_->setEnabled(true);
                updateAudioOptions();
                status_->setText(QStringLiteral("请在系统设置的「隐私与安全性 → 麦克风」中允许 Zi-Snap，或取消勾选麦克风后重试。"));
            });
            return;
        }
#endif
        beginCapture();
    }

    void beginCapture()
    {
        if (!screen_ || screen_->geometry() != originalDisplay_) {
            displayChanged();
            return;
        }
        if (format_) format_->setEnabled(false);
        if (systemAudio_) systemAudio_->setEnabled(false);
        if (microphone_) microphone_->setEnabled(false);
        start_->setEnabled(false);
        if (writer_ && audioSelected()) startRecordingAudio();
        else beginSampling();
    }

    void beginSampling()
    {
        if (recording_ && selectedFormat() == RecordingFormat::Mp4) clock_.invalidate();
        else clock_.restart();
        pause_->setText(QStringLiteral("暂停"));
        pause_->setEnabled(true);
        running_ = true;
        ++generation_;
        status_->setText(recording_ ? QStringLiteral("正在录制画面…") : QStringLiteral("正在采集。请缓慢向下滚动。"));
        timer_.start(recording_ ? 1000 / fps_ : 330);
        sample();
    }

    void stop()
    {
        if (running_ && recording_ && clock_.isValid()) recordingTimeMs_ += clock_.elapsed();
        timer_.stop();
        running_ = false;
        ++generation_;
        scrollWait_ = 0;
        if (writer_) writer_->stopAudio();
    }

    void displayChanged()
    {
        stop();
        start_->setEnabled(false);
        pause_->setEnabled(false);
        if (discard_ && !discard_->isHidden()) return;
        status_->setText(QStringLiteral("显示器已变化。可以完成并保存已采集的内容。"));
    }

    void sample()
    {
        if (!screen_ || !running_) return;
        if (!screenExcluded_ && frameGeometry().intersects(region_.toAlignedRect())) {
            stop();
            pause_->setText(QStringLiteral("继续"));
            status_->setText(QStringLiteral("控制栏进入了选区。请移开后继续。"));
            return;
        }
        if (pending_) {
            if (pendingTime_.elapsed() > 6000) {
                stop();
                pause_->setEnabled(false);
                status_->setText(QStringLiteral("采集屏幕超时。"));
            }
            return;
        }
        const int generation = generation_;
        pending_ = true;
        pendingTime_.restart();
        captureScreen(*screen_, *this, false, [this, generation](ScreenCapture capture) {
            pending_ = false;
            if (!running_ || generation != generation_ || !screen_) return;
            if (capture.image.isNull()) {
                stop();
                pause_->setText(QStringLiteral("继续"));
                status_->setText(capture.error.isEmpty() ? QStringLiteral("无法获取画面。") : capture.error);
                return;
            }
            const qreal sx = qreal(capture.image.width()) / originalDisplay_.width();
            const qreal sy = qreal(capture.image.height()) / originalDisplay_.height();
            const QRectF local = region_.translated(-originalDisplay_.topLeft());
            const auto pixels = QRectF(local.x()*sx, local.y()*sy, local.width()*sx, local.height()*sy)
                .toAlignedRect().intersected(capture.image.rect());
            if (pixels.isEmpty()) {
                displayChanged();
                return;
            }
            const auto frame = capture.image.copy(pixels);
            if (recording_) recordFrame(frame);
            else stitchFrame(frame);
        });
    }

    void recordFrame(const QImage& frame)
    {
        if (!writer_) {
            writer_ = createVideoRecording(selectedFormat(), frame.size(), fps_,
#ifdef Q_OS_MACOS
                                           systemAudio_->isChecked(), microphone_->isChecked()
#else
                                           false, false
#endif
            );
            if (audioSelected()) {
                stop();
                startRecordingAudio();
                return;
            }
        }
        auto timestamp = recordingTimeMs_;
        if (clock_.isValid()) {
            timestamp += clock_.elapsed();
        } else {
            clock_.start();
            if (audioSelected()) writer_->beginAudioSegment(timestamp);
        }
        const bool added = writer_->add(frame, timestamp);
        if (!added) {
            if (writer_->frames() > 0) {
                prepareRecordingExport();
                status_->setText(QStringLiteral("暂存无法继续。可以保存已录制的内容。"));
            } else {
                stop();
                pause_->setEnabled(false);
                writer_.reset();
                start_->setEnabled(true);
                format_->setEnabled(true);
                updateAudioOptions();
                status_->setText(QStringLiteral("无法暂存录制。请检查磁盘空间后重试。"));
            }
            return;
        }
        finish_->setEnabled(writer_->frames() > 0);
        status_->setText(QStringLiteral("正在录制 · %1 秒 · %2")
            .arg(timestamp / 1000.0, 0, 'f', 1).arg(writer_->formatName()));
    }

    void startRecordingAudio()
    {
        pause_->setEnabled(false);
        status_->setText(QStringLiteral("正在准备音轨。如出现系统授权提示，请处理后等待录制开始。"));
        const int generation = generation_;
        QTimer::singleShot(15000, this, [this, generation] {
            if (generation == generation_) {
                audioStartFailed(QStringLiteral("等待音轨启动超时。请处理系统授权提示后重试。"));
            }
        });
        writer_->startAudio(*this, [this, generation](bool started) {
            if (generation != generation_) return;
            if (started) beginSampling();
            else audioStartFailed(QStringLiteral("无法启动所选音轨。请检查系统录屏或麦克风权限后重试。"));
        });
    }

    void audioStartFailed(const QString& message)
    {
        if (writer_->frames() > 0) {
            prepareRecordingExport();
            status_->setText(message + QStringLiteral("已保留此前录制内容，可以保存。"));
            return;
        }
        stop();
        writer_.reset();
        start_->setEnabled(true);
        format_->setEnabled(true);
        updateAudioOptions();
        status_->setText(message);
    }

    RecordingFormat selectedFormat() const
    {
        return RecordingFormat(format_->currentData().toInt());
    }

    bool audioSelected() const
    {
#ifdef Q_OS_MACOS
        return selectedFormat() == RecordingFormat::Mp4 && (systemAudio_->isChecked() || microphone_->isChecked());
#else
        return false;
#endif
    }

    void updateAudioOptions()
    {
#ifdef Q_OS_MACOS
        const bool enabled = selectedFormat() == RecordingFormat::Mp4;
        systemAudio_->setEnabled(enabled);
        microphone_->setEnabled(enabled && microphoneCaptureAvailable());
#endif
    }

    void stitchFrame(const QImage& frame)
    {
        using Result = LongImage::Append;
        switch (long_.append(frame)) {
        case Result::Added: {
            ++frames_;
            updateLongPreview();
            finish_->setEnabled(true);
            status_->setText(QStringLiteral("已采集 %1 段。可以继续向下滚动。").arg(frames_));
            scrollNext();
            break;
        }
        case Result::Unchanged:
            if (scrollWait_ == 0) {
                scrollNext();
            } else if (++scrollWait_ > 3) {
                autoScroll_->setChecked(false);
                status_->setText(QStringLiteral("页面没有继续滚动，已保留长图。可以结束或手动滚动。"));
            }
            break;
        case Result::NoOverlap:
            autoScroll_->setChecked(false);
            status_->setText(QStringLiteral("无法可靠拼接，已保留现有长图。请回退一些，再小幅向下滚动。"));
            break;
        case Result::Limit:
            stop();
            autoScroll_->setChecked(false);
            pause_->setEnabled(false);
            status_->setText(QStringLiteral("长图达到尺寸上限。可以完成并保存。"));
            break;
        }
    }

    void scrollNext()
    {
        scrollWait_ = 0;
        if (!autoScroll_->isChecked()) return;
        const auto pointer = QCursor::pos();
        if (!region_.contains(pointer) || frameGeometry().contains(pointer) || QApplication::widgetAt(pointer)) {
            status_->setText(QStringLiteral("请将鼠标移到选区内的可滚动页面。"));
            return;
        }
        if (!scrollCaptureTarget()) {
            autoScroll_->setChecked(false);
            status_->setText(QStringLiteral("无法自动滚动。请检查系统辅助功能权限，或手动滚动。"));
            return;
        }
        scrollWait_ = 1;
    }

    void updateLongPreview()
    {
        preview_->setPixmap(QPixmap::fromImage(long_.image(QSize(370, 125))));
        undo_->setEnabled(long_.canUndo());
    }

    void undoLongCapture()
    {
        stop();
        autoScroll_->setChecked(false);
        long_.undo();
        --frames_;
        updateLongPreview();
        pause_->setText(QStringLiteral("继续"));
        pause_->setEnabled(screen_ && screen_->geometry() == originalDisplay_);
        status_->setText(QStringLiteral("已撤销上一段。请回到上一段的位置，再继续采集。"));
    }

    void prepareRecordingExport()
    {
        if (!discard_->isHidden()) return;
        stop();
        pause_->setEnabled(false);
        finish_->setEnabled(true);
        finish_->setText(QStringLiteral("保存 %1").arg(writer_->formatName()));
        discard_->show();
        status_->setText(QStringLiteral("录制已停止。请选择保存位置。"));
    }

    void saveRecording()
    {
        if (dialogOpen_) return;
        prepareRecordingExport();
        const QScopedValueRollback dialogOpen(dialogOpen_, true);
        const auto missingAudio = writer_->missingAudioTracks();
        if (!missingAudio.isEmpty()
            && QMessageBox::warning(this, QStringLiteral("录制缺少音轨"),
                    QStringLiteral("没有录到%1。仍要保存吗？").arg(missingAudio.join(QStringLiteral("、"))),
                    QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Save) return;
        QFileDialog dialog(this, QStringLiteral("保存录屏"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        const auto format = writer_->formatName();
        const auto suffix = writer_->suffix();
        dialog.setNameFilter(QStringLiteral("%1 文件 (*.%2)").arg(format, suffix));
        dialog.setDefaultSuffix(suffix);
        dialog.selectFile(path_.isEmpty() ? QDir(screenshotDirectory()).filePath(
            QStringLiteral("Zi-Snap.%1").arg(suffix)) : path_);
        if (dialog.exec() != QDialog::Accepted) return;
        path_ = dialog.selectedFiles().first();
        if (!writer_->save(path_)) {
            finish_->setText(QStringLiteral("重试或另存为"));
            status_->setText(QStringLiteral("保存失败，录制已保留。请选择可写的位置后重试。"));
            return;
        }
        writer_.reset();
        close();
    }

    void complete()
    {
        if (recording_) {
            saveRecording();
            return;
        }
        stop();
        pause_->setEnabled(false);
        auto image = long_.image();
        if (image.isNull()) {
            status_->setText(QStringLiteral("无法合成长图。"));
            return;
        }
        showImageEditor(std::move(image));
        close();
    }

    QPointer<QScreen> screen_;
    QRect originalDisplay_;
    QRectF region_;
    bool recording_;
    int fps_;
    QTimer timer_;
    QElapsedTimer clock_;
    QElapsedTimer pendingTime_;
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
    std::unique_ptr<VideoRecording> writer_;
    LongImage long_;
    int frames_ = 0;
    qint64 recordingTimeMs_ = 0;
    int generation_ = 0;
    int scrollWait_ = 0;
    bool screenExcluded_ = false;
    bool pending_ = false;
    bool running_ = false;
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
