#include "capture/long_capture.h"

#include "capture/capture_session_controller.h"
#include "editor/image_workspace.h"
#include "theme/theme_manager.h"
#include "overlay/capture_toolbar_widgets.h"
#include "common/floating_tip.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QFrame>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPixmap>
#include <QScreen>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

#include <utility>

namespace {

constexpr QSize previewSize(260, 124);
constexpr int gap = 12;

class LongCaptureControls final : public QWidget
{
    using Controller = CaptureSessionController;
    using State = Controller::State;

public:
    LongCaptureControls(ThemeManager& themes, QScreen& screen, QRectF region)
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
          themes_(themes), screen_(&screen), region_(region),
          controller_(Controller::Mode::LongCapture, region, screen.geometry(), 6, {
              .capture = [this](QObject& context, auto finished) {
                  captureScreen(*screen_, context, false, std::move(finished));
              },
              .controlsOverlap = [this] { return overlapsSelection(); },
              .scroll = [this] { return scrollPageUnderCursor(); },
          })
    {
        setObjectName(QStringLiteral("longCaptureControls"));
        setWindowTitle(QStringLiteral("Zi-Snap · 滚动长截图"));
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_TranslucentBackground);
#ifdef Q_OS_MACOS
        setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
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
        const auto add = [this, row, bar](const char* name, const QString& label, int width = 32) {
            auto* button = new QToolButton(bar);
            button->setObjectName(QString::fromLatin1(name));
            button->setAccessibleName(label);
            button->setToolTip(label);
            button->setFixedSize(width, 34);
            button->setIconSize(QSize(22, 22));
            tip_->bind(button, [button] { return button->accessibleName(); });
            row->addWidget(button);
            return button;
        };
        grip_ = add("longCaptureGrip", QStringLiteral("拖动工具栏"), 22);
        tip_->unbind(grip_);
        grip_->setToolTip({});
        themes.bindIcon(grip_, SnowAirIcon::DragHandle, 18, Role::Secondary);
        grip_->setCursor(Qt::SizeAllCursor);
        grip_->setFocusPolicy(Qt::NoFocus);
        grip_->installEventFilter(this);

        sampling_ = add("longCaptureSampling", QStringLiteral("开始滚动"));
        sampling_->setCheckable(true);
        connect(sampling_, &QToolButton::clicked, this, [this] {
            if (controller_.state() == State::Idle) controller_.start({});
            else controller_.togglePause();
        });

        automatic_ = add("longCaptureAutomatic", QStringLiteral("自动滚动"));
        automatic_->setCheckable(true);
        automatic_->setIconSize(QSize(20, 20));
        const auto bindToggleIcon = [&themes](QToolButton* btn, wchar_t glyph, int sz) {
            const auto refresh = [&themes, btn, glyph, sz] {
                const auto role = btn->isChecked() ? Role::Active : Role::Toolbar;
                btn->setIcon(snowAirIcon(glyph, sz, themes.iconColor(role)));
            };
            connect(btn, &QToolButton::toggled, btn, [refresh](bool) { refresh(); });
            connect(&themes, &ThemeManager::themeChanged, btn, refresh);
            refresh();
        };
        bindToggleIcon(automatic_, SnowAirIcon::Refresh, 20);
        connect(automatic_, &QToolButton::clicked, &controller_, &Controller::setAutoScroll);

        undo_ = add("longCaptureUndo", QStringLiteral("撤销上一段"));
        themes.bindIcon(undo_, CaptureToolbar::entry(Item::Undo).glyph, 22);
        connect(undo_, &QToolButton::clicked, &controller_, &Controller::undoLongCapture);

        previewToggle_ = add("longCaptureShowPreview", QStringLiteral("拼接预览"));
        previewToggle_->setCheckable(true);
        bindToggleIcon(previewToggle_, CaptureToolbar::entry(Item::Long).glyph, 22);
        row->addWidget(CaptureToolbarWidgets::divider(*bar), 0, Qt::AlignVCenter);

        status_ = new QLabel(bar);
        status_->setObjectName(QStringLiteral("longCaptureStatus"));
        status_->setTextFormat(Qt::PlainText);
        status_->setFixedWidth(105);
        row->addWidget(status_);

        auto* cancel = add("longCaptureCancel", QStringLiteral("取消长截图"));
        themes.bindIcon(cancel, CaptureToolbar::entry(Item::Cancel).glyph, 22, Role::Cancel);
        connect(cancel, &QToolButton::clicked, this, &QWidget::close);

        finish_ = add("longCaptureFinish", QStringLiteral("完成并标注"));
        themes.bindIcon(finish_, SnowAirIcon::Done, 22, Role::Confirm);
        connect(finish_, &QToolButton::clicked, this, [this] {
            auto image = controller_.finishLongCapture();
            if (image.isNull()) return;
            showLongCaptureReview(std::move(image));
            close();
        });
        new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] { close(); });

        preview_ = new QLabel(this);
        preview_->setObjectName(QStringLiteral("longCapturePreview"));
        preview_->setAccessibleName(QStringLiteral("长截图预览"));
        preview_->setAlignment(Qt::AlignCenter);
        preview_->setFixedSize(previewSize);
        layout->addWidget(preview_, 0, Qt::AlignHCenter);
        preview_->hide();
        connect(previewToggle_, &QToolButton::clicked, this, [this](bool visible) {
            preview_->setVisible(visible);
            if (visible) refreshPreview();
            this->layout()->activate();
            if (visible) {
                const auto work = this->screen()->availableGeometry();
                move(x(), qMin(y(), qMax(work.top(), work.bottom() + 1 - height())));
            }
            controlsMoved();
        });
        connect(&controller_, &Controller::previewChanged, this, &LongCaptureControls::refreshPreview);
        connect(&controller_, &Controller::changed, this, &LongCaptureControls::render);
        connect(&themes_, &ThemeManager::themeChanged, this, &LongCaptureControls::refreshSamplingIcon);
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

    ~LongCaptureControls() override
    {
        if (borderOverlay_) borderOverlay_->deleteLater();
        if (screen_) disconnect(screen_, nullptr, this, nullptr);
        disconnect(&controller_, nullptr, this, nullptr);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == grip_ && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove)) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->buttons().testFlag(Qt::LeftButton)) {
                const auto pointer = mouse->globalPosition().toPoint();
                if (event->type() == QEvent::MouseButtonPress) dragOffset_ = pointer - pos();
                else {
                    move(pointer - dragOffset_);
                    controlsMoved();
                }
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

    void closeEvent(QCloseEvent* event) override
    {
        controller_.discard();
        QWidget::closeEvent(event);
    }

private:
    bool overlapsSelection() const
    {
        return !screenExcluded_ && frameGeometry().intersects(region_.toAlignedRect());
    }

    void placeInitially(QRect work)
    {
        const auto region = region_.toAlignedRect();
        const int x = qBound(work.left(), region.right() + 1 - width(), qMax(work.left(), work.right() + 1 - width()));
        const int y = qBound(work.top(), region.top(), qMax(work.top(), work.bottom() + 1 - height()));
        for (const QPoint point : {QPoint(x, region.bottom() + gap + 1), QPoint(x, region.top() - gap - height()),
                                  QPoint(region.right() + gap + 1, y), QPoint(region.left() - gap - width(), y)}) {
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

    void controlsMoved()
    {
        if (overlapsSelection() && controller_.state() == State::Capturing) controller_.togglePause();
        render();
    }

    Controller::ScrollResult scrollPageUnderCursor() const
    {
        using Result = Controller::ScrollResult;
        const auto pointer = QCursor::pos();
        if (!region_.contains(pointer) || frameGeometry().contains(pointer) || QApplication::widgetAt(pointer)) {
            return Result::PointerOutsideTarget;
        }
        return scrollCaptureTarget() ? Result::Scrolled : Result::Unavailable;
    }

    void refreshSamplingIcon()
    {
        const bool active = controller_.state() == State::Capturing;
        const auto role = active ? ThemeManager::IconRole::Active : ThemeManager::IconRole::Toolbar;
        sampling_->setIcon(snowAirIcon(active ? SnowAirIcon::ScrollPause : SnowAirIcon::ScrollStart, 22,
                                       themes_.iconColor(role)));
    }

    void refreshPreview()
    {
        if (!preview_->isHidden()) preview_->setPixmap(QPixmap::fromImage(controller_.preview(previewSize)));
    }

    void render()
    {
        const auto state = controller_.state();
        const bool active = state == State::Capturing;
        const auto label = active ? QStringLiteral("暂停滚动") : state == State::Paused ? QStringLiteral("继续滚动")
                                                                                     : QStringLiteral("开始滚动");
        if (sampling_->toolTip() != label || sampling_->icon().isNull()) {
            sampling_->setToolTip(label);
            sampling_->setAccessibleName(label);
            refreshSamplingIcon();
        }
        const bool canCapture = state == State::Idle || active || state == State::Paused;
        sampling_->setChecked(active);
        sampling_->setEnabled(canCapture && !overlapsSelection());
        automatic_->setChecked(controller_.autoScroll());
        automatic_->setEnabled(canCapture);
        undo_->setEnabled(controller_.canUndo());
        finish_->setEnabled(state != State::Finished && controller_.hasContent());
        previewToggle_->setEnabled(controller_.hasContent());
        const auto message = overlapsSelection() ? QStringLiteral("请把工具栏移出选区。") : controller_.status();
        status_->setToolTip(message);
        status_->setAccessibleName(message);
        status_->setText(status_->fontMetrics().elidedText(message, Qt::ElideRight, status_->width()));
    }

    ThemeManager& themes_;
    QPointer<QScreen> screen_;
    const QRectF region_;
    Controller controller_;
    QToolButton* grip_;
    QToolButton* sampling_;
    QToolButton* automatic_;
    QToolButton* undo_;
    QToolButton* previewToggle_;
    QToolButton* finish_;
    QLabel* preview_;
    QLabel* status_;
    FloatingTip* tip_ = nullptr;
    QPointer<QWidget> borderOverlay_;
    QPoint dragOffset_;
    bool screenExcluded_ = false;
};

}

QWidget* showLongCapture(ThemeManager& themes, QRectF region)
{
    if (auto* screen = QApplication::screenAt(region.center().toPoint())) {
        auto* controls = new LongCaptureControls(themes, *screen, region);
        controls->show();
        return controls;
    }
    return nullptr;
}
