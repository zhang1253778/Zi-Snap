#include "capture/capture_session.h"

#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "capture_recording.h"
#include "platform/screen_capture.h"
#include "theme/theme_manager.h"
#include "overlay/capture_toolbar_widgets.h"
#include "common/floating_tip.h"
#include "capture/recording_annotation_overlay.h"
#include "settings/settings_controls.h"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFrame>
#include <QLabel>
#include <QMessageBox>
#include <QMoveEvent>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScreen>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

#include <array>
#include <utility>

namespace {

class RecordingControls final : public QWidget
{
    using Controller = CaptureSessionController;
    using State = Controller::State;

public:
    RecordingControls(ThemeManager& themes, QScreen& screen, QRectF region, int framesPerSecond)
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
          themes_(themes), screen_(&screen), region_(region),
          controller_(makeCaptureSessionController(Controller::Mode::Recording,
                                                   region, screen.geometry(), framesPerSecond, {
            .capture = [this](QObject& context, auto finished) {
                captureScreen(*screen_, context, false, std::move(finished));
            },
            .controlsOverlap = [this] { return overlapsSelection(); },
#ifdef Q_OS_MACOS
            .requestMicrophoneAccess = requestMicrophoneCaptureAccess,
#endif
          }))
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_TranslucentBackground);
#ifdef Q_OS_MACOS
        setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
        setObjectName(QStringLiteral("recordingControls"));
        setWindowTitle(QStringLiteral("Zi-Snap · 屏幕录制"));
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(3);
        layout->setSizeConstraint(QLayout::SetFixedSize);
        auto* bar = new QFrame(this);
        auto* row = CaptureToolbarWidgets::initialize(*bar);
        row->setSpacing(4);
        layout->addWidget(bar);

        using Item = CaptureToolbar::Item;
        using Role = ThemeManager::IconRole;
        tip_ = new FloatingTip(this);
        auto* grip = CaptureToolbarWidgets::dragHandle(themes, *bar);
        grip->setObjectName(QStringLiteral("recordingGrip"));
        grip->setToolTip({});
        row->addWidget(grip);
        const auto add = [this, bar, row](const char* name, const QString& label) {
            auto* button = new QToolButton(bar);
            button->setObjectName(QString::fromLatin1(name));
            button->setAccessibleName(label);
            button->setToolTip(label);
            button->setFixedSize(32, 34);
            button->setIconSize(QSize(22, 22));
            tip_->bind(button, [button] { return button->accessibleName(); });
            row->addWidget(button);
            return button;
        };

        toggle_ = add("recordingToggle", QStringLiteral("开始录制"));
        toggle_->setCheckable(true);
        connect(toggle_, &QToolButton::clicked, this, &RecordingControls::toggleRecording);

        duration_ = new QLabel(bar);
        duration_->setObjectName(QStringLiteral("recordingDuration"));
        duration_->setAccessibleName(QStringLiteral("录制时长"));
        duration_->setAlignment(Qt::AlignCenter);
        auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        font.setPixelSize(13);
        font.setWeight(QFont::DemiBold);
        duration_->setFont(font);
        duration_->setMinimumWidth(duration_->fontMetrics().horizontalAdvance(QStringLiteral("00:00:00")) + 8);
        row->addWidget(duration_);
        row->addWidget(CaptureToolbarWidgets::divider(*bar), 0, Qt::AlignVCenter);

        format_ = new SettingsComboBox(bar);
        format_->setObjectName(QStringLiteral("recordingFormat"));
        format_->setAccessibleName(QStringLiteral("录制格式"));
        format_->setFixedSize(104, 32);
        for (const auto& format : supportedRecordingFormats()) {
            format_->addItem(format.label, int(format.id));
        }
        const auto preferences = CapturePreferences::load();
        format_->setCurrentIndex(format_->findData(int(preferences.recordingFormat)));
        row->addWidget(format_);
#ifdef Q_OS_MACOS
        systemAudio_ = add("recordingSystemAudio", QStringLiteral("系统声音"));
        microphone_ = add("recordingMicrophone", QStringLiteral("麦克风"));
        for (auto* button : {systemAudio_, microphone_}) {
            button->setCheckable(true);
            connect(button, &QToolButton::toggled, this, &RecordingControls::refreshAudioIcons);
        }
        systemAudio_->setChecked(preferences.recordSystemAudio);
        microphone_->setChecked(preferences.recordMicrophone && microphoneCaptureAvailable());
        connect(format_, &QComboBox::currentIndexChanged, this, &RecordingControls::updateAudioOptions);
#endif
        row->addWidget(CaptureToolbarWidgets::divider(*bar), 0, Qt::AlignVCenter);

        const auto bindToggleIcon = [&themes](QToolButton* btn, wchar_t glyph, int sz) {
            const auto refresh = [&themes, btn, glyph, sz] {
                const auto role = btn->isChecked() ? Role::Active : Role::Toolbar;
                btn->setIcon(snowAirIcon(glyph, sz, themes.iconColor(role)));
            };
            connect(btn, &QToolButton::toggled, btn, [refresh](bool) { refresh(); });
            connect(&themes, &ThemeManager::themeChanged, btn, refresh);
            refresh();
        };

        annotate_ = add("recordingAnnotate", QStringLiteral("录屏标注"));
        annotate_->setCheckable(true);
        bindToggleIcon(annotate_, SnowAirIcon::Pen, 20);
        connect(annotate_, &QToolButton::toggled, this, [this](bool enabled) {
            if (enabled) {
                if (!annotOverlay_) {
                    annotOverlay_ = new RecordingAnnotationOverlay(region_.toAlignedRect());
                }
                annotOverlay_->setMouseThrough(mouseThrough_ && mouseThrough_->isChecked());
                annotOverlay_->show();
                annotOverlay_->raise();
            } else if (annotOverlay_) {
                annotOverlay_->hide();
            }
        });

        mouseThrough_ = add("recordingMouseThrough", QStringLiteral("鼠标穿透"));
        mouseThrough_->setCheckable(true);
        mouseThrough_->setChecked(preferences.recordDefaultPierce);
        hideToolbarInRecord_ = preferences.hideToolbarInRecord;
        bindToggleIcon(mouseThrough_, SnowAirIcon::Pierce, 20);
        connect(mouseThrough_, &QToolButton::toggled, this, [this](bool enabled) {
            if (annotOverlay_) annotOverlay_->setMouseThrough(enabled);
        });

        row->addWidget(CaptureToolbarWidgets::divider(*bar), 0, Qt::AlignVCenter);

        auto* cancel = add("recordingCancel", QStringLiteral("关闭录制"));
        themes.bindIcon(cancel, CaptureToolbar::entry(Item::Cancel).glyph, 22, Role::Cancel);
        connect(cancel, &QToolButton::clicked, this, &QWidget::close);
        finish_ = add("recordingFinish", QStringLiteral("结束并保存"));
        themes.bindIcon(finish_, L'\ue616', 22, Role::Confirm);
        connect(finish_, &QToolButton::clicked, this, &RecordingControls::saveRecording);
        new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] { close(); });

        notice_ = new QLabel(this);
        notice_->setObjectName(QStringLiteral("recordingNotice"));
        notice_->setTextFormat(Qt::PlainText);
        notice_->setWordWrap(true);
        notice_->setFixedWidth(bar->sizeHint().width());
        layout->addWidget(notice_);
        notice_->hide();

        refreshIcons();
        connect(&themes_, &ThemeManager::themeChanged, this, &RecordingControls::refreshIcons);
        connect(&controller_, &Controller::changed, this, &RecordingControls::render);
        connect(&screen, &QScreen::geometryChanged, this, [this](const QRect& geometry) {
            if (!QCoreApplication::closingDown()) controller_.displayChanged(geometry);
        });
        connect(&screen, &QObject::destroyed, this, [this] {
            if (!QCoreApplication::closingDown()) controller_.displayChanged({});
        });

        adjustSize();
        screenExcluded_ = excludeCaptureControls(*this);
        borderOverlay_ = CaptureToolbarWidgets::selectionFrameOverlay(region_.toAlignedRect());
        borderOverlay_->show();
        placeInitially(screen.availableGeometry());
        render();
    }

    ~RecordingControls() override
    {
        if (borderOverlay_) borderOverlay_->deleteLater();
        if (annotOverlay_) annotOverlay_->deleteLater();
        if (screen_) disconnect(screen_, nullptr, this, nullptr);
        disconnect(&controller_, nullptr, this, nullptr);
    }

protected:
    void moveEvent(QMoveEvent* event) override
    {
        QWidget::moveEvent(event);
        if (!isVisible()) return;
        if (overlapsSelection() && controller_.state() == State::Capturing) controller_.togglePause();
        else render();
    }

    void closeEvent(QCloseEvent* event) override
    {
        if (!controller_.hasContent()) {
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
    bool overlapsSelection() const
    {
        return !screenExcluded_ && frameGeometry().intersects(region_.toAlignedRect());
    }

    void placeInitially(QRect work)
    {
        const auto region = region_.toAlignedRect();
        constexpr int gap = 12;
        const int left = qBound(work.left(), region.right() + 1 - width(), qMax(work.left(), work.right() + 1 - width()));
        const std::array positions{
            QPoint(left, region.bottom() + 1 + gap),
            QPoint(left, region.top() - gap - height()),
            work.topLeft() + QPoint(gap, gap),
            QPoint(work.right() + 1 - width() - gap, work.bottom() + 1 - height() - gap),
        };
        for (const auto& point : positions) {
            const QRect bounds(point, size());
            if (work.contains(bounds) && !region.intersects(bounds)) {
                move(point);
                return;
            }
        }
        if (!screenExcluded_) {
            for (auto* display : QApplication::screens()) {
                const auto area = display->availableGeometry();
                if (display != screen_ && area.contains(QRect(area.topLeft(), size()))) {
                    move(area.topLeft());
                    return;
                }
            }
        }
        move(work.topLeft() + QPoint(gap, gap));
    }

    RecordingFormat selectedFormat() const
    {
        return RecordingFormat(format_->currentData().toInt());
    }

    void toggleRecording()
    {
        const auto state = controller_.state();
        userPaused_ = state == State::Capturing;
        if (state != State::Idle) {
            controller_.togglePause();
            return;
        }
        attemptedStart_ = true;
        Controller::RecordingOptions options{.format = selectedFormat()};
#ifdef Q_OS_MACOS
        options.systemAudio = systemAudio_->isEnabled() && systemAudio_->isChecked();
        options.microphone = microphone_->isEnabled() && microphone_->isChecked();
#endif
        controller_.start(options);
    }

    void updateAudioOptions()
    {
#ifdef Q_OS_MACOS
        const bool video = selectedFormat() == RecordingFormat::Mp4;
        const bool canChoose = controller_.state() == State::Idle;
        systemAudio_->setEnabled(canChoose && video);
        microphone_->setEnabled(canChoose && video && microphoneCaptureAvailable());
        const auto limitation = !video ? QStringLiteral(" · 仅 MP4 支持音频")
                              : !canChoose ? QStringLiteral(" · 开始录制后锁定") : QString{};
        systemAudio_->setToolTip(systemAudio_->accessibleName() + limitation);
        microphone_->setToolTip(microphone_->accessibleName() + (video && canChoose && !microphone_->isEnabled()
            ? QStringLiteral(" · 当前系统不支持麦克风录制") : limitation));
#endif
    }

    void refreshToggleIcon()
    {
        using Role = ThemeManager::IconRole;
        const bool active = controller_.state() == State::Capturing;
        toggle_->setIcon(snowAirIcon(active ? L'\ue645' : L'\ue646', 22,
                                    themes_.iconColor(active ? Role::Confirm : Role::Toolbar)));
    }

    void refreshIcons()
    {
        refreshToggleIcon();
#ifdef Q_OS_MACOS
        refreshAudioIcons();
#endif
    }

#ifdef Q_OS_MACOS
    void refreshAudioIcons()
    {
        using Role = ThemeManager::IconRole;
        const auto color = [this](const QToolButton& button) {
            return themes_.iconColor(button.isChecked() ? Role::Confirm : Role::Toolbar);
        };
        systemAudio_->setIcon(snowAirIcon(L'\ue644', 22, color(*systemAudio_)));
        microphone_->setIcon(snowAirIcon(microphone_->isChecked() ? L'\ue63b' : L'\ue62a', 22, color(*microphone_)));
    }
#endif

    void refreshDuration()
    {
        const auto seconds = controller_.recordingElapsedMs() / 1000;
        duration_->setText(QStringLiteral("%1:%2:%3")
            .arg(seconds / 3600, 2, 10, u'0').arg(seconds / 60 % 60, 2, 10, u'0').arg(seconds % 60, 2, 10, u'0'));
    }

    void render()
    {
        const auto state = controller_.state();
        const bool idle = state == State::Idle;
        const bool active = state == State::Capturing;
        const bool paused = state == State::Paused;
        const bool overlap = overlapsSelection();
        const auto action = active ? QStringLiteral("暂停录制") : paused ? QStringLiteral("继续录制") : QStringLiteral("开始录制");
        if (toggle_->accessibleName() != action) {
            toggle_->setAccessibleName(action);
            toggle_->setToolTip(action);
            refreshToggleIcon();
        }
        toggle_->setEnabled(active || ((idle || paused) && !overlap));
        toggle_->setChecked(active);
        finish_->setEnabled(state != State::Finished && controller_.hasContent());
        format_->setEnabled(idle);
        updateAudioOptions();
        const auto finishLabel = state == State::ExportFailed ? QStringLiteral("重试或另存为")
                               : state == State::ReadyToExport ? QStringLiteral("保存 %1").arg(controller_.recordingFormatName())
                                                              : QStringLiteral("结束并保存");
        finish_->setAccessibleName(finishLabel);
        finish_->setToolTip(finishLabel);

        const auto status = overlap && (idle || paused)
            ? QStringLiteral("请将录制工具栏移出选区。") : controller_.status();
        duration_->setToolTip(status);
        notice_->setText(status);
        const bool ordinary = active || (idle && !attemptedStart_) || (paused && userPaused_);
        notice_->setVisible(!status.isEmpty() && (overlap || !ordinary));
        refreshDuration();
        if (hideToolbarInRecord_ && !screenExcluded_) {
            if (active && isVisible()) {
                hiddenForRecord_ = true;
                hide();
            } else if (!active && hiddenForRecord_) {
                hiddenForRecord_ = false;
                show();
                raise();
            }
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
        constexpr auto kind = CaptureOutputKind::Recording;
        dialog.selectFile(path_.isEmpty()
            ? CaptureOutput::suggestedPath(kind, CapturePreferences::loadOutput(kind), suffix) : path_);
        if (dialog.exec() != QDialog::Accepted) return;
        path_ = dialog.selectedFiles().first();
        if (controller_.saveRecording(path_)) {
            recordSavedCapture(path_, {}, true, kind);
            close();
        }
    }

    ThemeManager& themes_;
    QPointer<QScreen> screen_;
    const QRectF region_;
    Controller controller_;
    QLabel* duration_;
    QLabel* notice_;
    QToolButton* toggle_;
    QToolButton* finish_;
    QToolButton* annotate_ = nullptr;
    QToolButton* mouseThrough_ = nullptr;
    QPointer<RecordingAnnotationOverlay> annotOverlay_;
    QPointer<QWidget> borderOverlay_;
    FloatingTip* tip_ = nullptr;
    QComboBox* format_;
#ifdef Q_OS_MACOS
    QToolButton* systemAudio_;
    QToolButton* microphone_;
#endif
    QString path_;
    bool screenExcluded_ = false;
    bool hideToolbarInRecord_ = false;
    bool hiddenForRecord_ = false;
    bool attemptedStart_ = false;
    bool userPaused_ = false;
    bool dialogOpen_ = false;
};

} // namespace

QWidget* showRecordingSession(ThemeManager& themes, QRectF region, int framesPerSecond)
{
    if (auto* screen = QApplication::screenAt(region.center().toPoint())) {
        auto* session = new RecordingControls(themes, *screen, region, framesPerSecond);
        session->show();
        return session;
    }
    return nullptr;
}
