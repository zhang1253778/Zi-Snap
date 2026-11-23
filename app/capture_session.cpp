#include "capture_session.h"

#include "capture_history.h"
#include "capture_media.h"
#include "image_workspace.h"
#include "screen_capture.h"

#include <QApplication>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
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
        setObjectName(recording_ ? QStringLiteral("recordingControls") : QStringLiteral("longCaptureControls"));
        setWindowTitle(recording_ ? QStringLiteral("Zi-Snap · 屏幕录制") : QStringLiteral("Zi-Snap · 滚动长截图"));
        auto* layout = new QVBoxLayout(this);
        status_ = new QLabel(recording_ ? QStringLiteral("选择 AVI 保存位置后开始录制画面。")
                                        : QStringLiteral("点击开始后，在原页面向下滚动。每次保留至少三分之一的重叠。"));
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        if (!recording_) {
            preview_ = new QLabel;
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
        layout->addLayout(actions);
        connect(start_, &QPushButton::clicked, this, [this] {
            if (recording_) chooseOutput();
            else begin();
        });
        connect(pause_, &QPushButton::clicked, this, [this] {
            if (running_) stop();
            else begin();
            pause_->setText(running_ ? QStringLiteral("暂停") : QStringLiteral("继续"));
        });
        connect(finish_, &QPushButton::clicked, this, &CaptureSession::complete);
        connect(&timer_, &QTimer::timeout, this, &CaptureSession::sample);
        connect(&screen, &QScreen::geometryChanged, this, [this] { displayChanged(); });
        connect(&screen, &QObject::destroyed, this, [this] { displayChanged(); });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
            stop();
            if (writer_ && writer_->frames() > 0) saveRecording();
        });
        resize(395, recording_ ? 110 : 215);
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
        stop();
        if (writer_ && writer_->frames() > 0 && !saveRecording()) {
            event->ignore();
            return;
        }
        QWidget::closeEvent(event);
    }

private:
    void chooseOutput()
    {
        auto* dialog = new QFileDialog(this, QStringLiteral("保存录屏"), screenshotDirectory());
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setAcceptMode(QFileDialog::AcceptSave);
        dialog->setNameFilter(QStringLiteral("AVI 视频 (*.avi)"));
        dialog->setDefaultSuffix(QStringLiteral("avi"));
        dialog->selectFile(QStringLiteral("Zi-Snap.avi"));
        connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) {
            path_ = path;
            begin();
        });
        dialog->open();
    }

    void begin()
    {
        if (!screen_ || screen_->geometry() != originalDisplay_) {
            displayChanged();
            return;
        }
        start_->setEnabled(false);
        pause_->setEnabled(true);
        running_ = true;
        ++generation_;
        frameBase_ = writer_ ? writer_->frames() : 0;
        clock_.restart();
        status_->setText(recording_ ? QStringLiteral("正在录制画面…") : QStringLiteral("正在采集。请缓慢向下滚动。"));
        timer_.start(recording_ ? 1000 / fps_ : 330);
        sample();
    }

    void stop()
    {
        timer_.stop();
        running_ = false;
        ++generation_;
    }

    void displayChanged()
    {
        stop();
        start_->setEnabled(false);
        pause_->setEnabled(false);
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
        if (!writer_) writer_ = std::make_unique<AviRecording>(path_, frame.size(), fps_);
        const int expected = frameBase_ + int(clock_.elapsed() * fps_ / 1000) + 1;
        const int count = qBound(0, expected - writer_->frames(), 5 * fps_);
        if (count > 0 && !writer_->add(frame, count)) {
            stop();
            pause_->setEnabled(false);
            status_->setText(QStringLiteral("已停止录制：文件达到上限或无法写入。"));
            return;
        }
        finish_->setEnabled(writer_->frames() > 0);
        status_->setText(QStringLiteral("正在录制 · %1 秒 · AVI").arg(writer_->frames() / qreal(fps_), 0, 'f', 1));
    }

    void stitchFrame(const QImage& frame)
    {
        using Result = LongImage::Append;
        switch (long_.append(frame)) {
        case Result::Added: {
            ++frames_;
            preview_->setPixmap(QPixmap::fromImage(frame.scaled(370, 125, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
            finish_->setEnabled(true);
            status_->setText(QStringLiteral("已采集 %1 段。可以继续向下滚动。").arg(frames_));
            break;
        }
        case Result::Unchanged:
            break;
        case Result::NoOverlap:
            status_->setText(QStringLiteral("未找到重叠内容。请往上退一些，再小幅向下滚动。"));
            break;
        case Result::Limit:
            stop();
            pause_->setEnabled(false);
            status_->setText(QStringLiteral("长图达到尺寸上限。可以完成并保存。"));
            break;
        }
    }

    bool saveRecording()
    {
        if (!writer_) return false;
        const bool saved = writer_->finish();
        writer_.reset();
        if (!saved) {
            finish_->setEnabled(false);
            status_->setText(QStringLiteral("无法保存 AVI。"));
        }
        return saved;
    }

    void complete()
    {
        stop();
        pause_->setEnabled(false);
        if (recording_) {
            if (saveRecording()) close();
            return;
        }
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
    QPushButton* start_;
    QPushButton* pause_;
    QPushButton* finish_;
    QString path_;
    std::unique_ptr<AviRecording> writer_;
    LongImage long_;
    int frames_ = 0;
    int frameBase_ = 0;
    int generation_ = 0;
    bool screenExcluded_ = false;
    bool pending_ = false;
    bool running_ = false;
};

} // namespace

void showCaptureSession(QRectF region, bool recording, int framesPerSecond)
{
    if (auto* screen = QApplication::screenAt(region.center().toPoint())) {
        (new CaptureSession(*screen, region, recording, framesPerSecond))->show();
    }
}
