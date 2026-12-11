#include "prop_slider.h"

#include "theme/theme_manager.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>

namespace {

ThemeManager::Tokens currentTokens(const QWidget& widget)
{
    if (const auto* manager = ThemeManager::active()) return manager->tokens();
    const bool dark = widget.palette().color(QPalette::Window).lightness() < 128;
    return ThemeManager::tokensFor(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

constexpr qreal kTrackHeight = 4.0;
constexpr qreal kThumbRadius = 7.0;

} // namespace

class PropSlider::Track final : public QWidget
{
public:
    explicit Track(PropSlider& owner) : QWidget(&owner), owner_(owner)
    {
        setFixedSize(kDefaultSliderWidth, kDefaultHeight);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setFocusPolicy(owner_.useToolbarTheme_ ? Qt::NoFocus : Qt::StrongFocus);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto tokens = currentTokens(*this);
        const QColor trackColor = owner_.useToolbarTheme_
            ? tokens.sliderTrack
            : (owner_.showFill_ ? tokens.editorCardLine : tokens.editorCardLine);
        const QColor fillColor = owner_.useToolbarTheme_ ? tokens.sliderFill : tokens.accent;
        const QColor thumbColor = owner_.useToolbarTheme_
            ? tokens.sliderThumb
            : (owner_.showFill_ ? tokens.foreground : tokens.editorSliderThumb);

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (!isEnabled()) painter.setOpacity(0.45);

        const qreal pad = kThumbRadius + 1.0;
        const qreal span = qMax<qreal>(1.0, width() - 2.0 * pad);
        const qreal cy = height() * 0.5;
        const qreal ratio = owner_.maximum_ > owner_.minimum_
            ? qreal(owner_.value_ - owner_.minimum_) / qreal(owner_.maximum_ - owner_.minimum_)
            : 0.0;
        const qreal thumbX = pad + ratio * span;

        painter.setPen(Qt::NoPen);
        painter.setBrush(trackColor);
        painter.drawRoundedRect(QRectF(pad, cy - kTrackHeight * 0.5, span, kTrackHeight),
                                kTrackHeight * 0.5, kTrackHeight * 0.5);

        if (owner_.showFill_ && thumbX > pad) {
            painter.setBrush(fillColor);
            painter.drawRoundedRect(QRectF(pad, cy - kTrackHeight * 0.5, thumbX - pad, kTrackHeight),
                                    kTrackHeight * 0.5, kTrackHeight * 0.5);
        }

        const qreal radius = (hovered_ || dragging_) ? kThumbRadius + 0.5 : kThumbRadius;
        painter.setBrush(thumbColor);
        painter.drawEllipse(QPointF(thumbX, cy), radius, radius);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
        dragging_ = true;
        updateFromX(event->position().x());
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (dragging_) {
            updateFromX(event->position().x());
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && dragging_) {
            dragging_ = false;
            update();
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void enterEvent(QEnterEvent* event) override
    {
        hovered_ = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        hovered_ = false;
        update();
        QWidget::leaveEvent(event);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        const int delta = event->angleDelta().y();
        if (delta == 0) return QWidget::wheelEvent(event);
        const int direction = delta > 0 ? 1 : -1;
        owner_.applyValue(owner_.value_ + direction * owner_.step_, true);
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        switch (event->key()) {
        case Qt::Key_Left:
        case Qt::Key_Down:
            owner_.applyValue(owner_.value_ - owner_.step_, true);
            return;
        case Qt::Key_Right:
        case Qt::Key_Up:
            owner_.applyValue(owner_.value_ + owner_.step_, true);
            return;
        case Qt::Key_PageDown:
            owner_.applyValue(owner_.value_ - owner_.step_ * 5, true);
            return;
        case Qt::Key_PageUp:
            owner_.applyValue(owner_.value_ + owner_.step_ * 5, true);
            return;
        case Qt::Key_Home:
            owner_.applyValue(owner_.minimum_, true);
            return;
        case Qt::Key_End:
            owner_.applyValue(owner_.maximum_, true);
            return;
        default:
            QWidget::keyPressEvent(event);
        }
    }

private:
    void updateFromX(qreal x)
    {
        const qreal pad = kThumbRadius + 1.0;
        const qreal span = qMax<qreal>(1.0, width() - 2.0 * pad);
        const qreal ratio = std::clamp((x - pad) / span, 0.0, 1.0);
        const int raw = owner_.minimum_ + qRound(ratio * (owner_.maximum_ - owner_.minimum_));
        const int snapped = owner_.step_ > 1
            ? owner_.minimum_ + qRound(qreal(raw - owner_.minimum_) / owner_.step_) * owner_.step_
            : raw;
        owner_.applyValue(snapped, true);
    }

    PropSlider& owner_;
    bool hovered_ = false;
    bool dragging_ = false;
};

PropSlider::PropSlider(int minimum, int maximum, int value, QWidget* parent,
                       bool showValue, const QString& suffix)
    : QWidget(parent),
      track_(new Track(*this)),
      suffix_(suffix),
      minimum_(minimum),
      maximum_(qMax(minimum, maximum)),
      value_(qBound(minimum_, value, maximum_))
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kValueGap);
    layout->addWidget(track_);

    if (showValue) {
        valueLabel_ = new QLabel(this);
        valueLabel_->setObjectName(QStringLiteral("propSliderValue"));
        valueLabel_->setAlignment(Qt::AlignCenter);
        valueLabel_->setMinimumWidth(kValueWidth);
        auto font = valueLabel_->font();
        font.setPixelSize(12);
        valueLabel_->setFont(font);
        layout->addWidget(valueLabel_);
        syncValueLabel();
    }

    if (auto* manager = ThemeManager::active()) {
        connect(manager, &ThemeManager::themeChanged, this, [this] {
            track_->update();
            syncValueLabel();
        });
    }
}

void PropSlider::setRange(int minimum, int maximum)
{
    minimum_ = minimum;
    maximum_ = qMax(minimum, maximum);
    setValue(value_);
    track_->update();
}

void PropSlider::setValue(int value)
{
    applyValue(value, false);
}

void PropSlider::setStep(int step)
{
    step_ = qMax(1, step);
}

void PropSlider::setSliderWidth(int width)
{
    track_->setFixedWidth(qMax(32, width));
    updateGeometry();
}

void PropSlider::setUseToolbarTheme(bool useToolbar)
{
    if (useToolbarTheme_ == useToolbar) return;
    useToolbarTheme_ = useToolbar;
    track_->setFocusPolicy(useToolbarTheme_ ? Qt::NoFocus : Qt::StrongFocus);
    track_->update();
    syncValueLabel();
}

void PropSlider::setShowFill(bool showFill)
{
    if (showFill_ == showFill) return;
    showFill_ = showFill;
    track_->update();
}

void PropSlider::syncValueLabel()
{
    if (!valueLabel_) return;
    valueLabel_->setText(QString::number(value_) + suffix_);
    auto pal = valueLabel_->palette();
    const auto tokens = currentTokens(*this);
    pal.setColor(QPalette::WindowText, useToolbarTheme_ ? tokens.toolbarForeground : tokens.foreground);
    valueLabel_->setPalette(pal);
}

void PropSlider::applyValue(int next, bool fromUser)
{
    const int clamped = qBound(minimum_, next, maximum_);
    if (clamped == value_) return;
    value_ = clamped;
    syncValueLabel();
    track_->update();
    if (fromUser) emit sliderMoved(value_);
    emit valueChanged(value_);
}
