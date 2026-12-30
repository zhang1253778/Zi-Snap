#include "settings_controls.h"

#include "common/popover_bubble.h"
#include "common/ui_helpers.h"
#include "theme/theme_manager.h"

#include <QAbstractButton>
#include <QApplication>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEasingCurve>
#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <utility>

namespace {

class Chevron final : public QWidget
{
public:
    Chevron(bool up, QWidget* parent) : QWidget(parent), up_(up)
    {
        setFixedSize(14, 14);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);
        const QColor color = ThemeManager::active()
            ? ThemeManager::active()->tokens().secondary
            : palette().color(QPalette::PlaceholderText);
        painter.setPen(color);
        painter.setFont(snowAirIconFont(13));
        if (up_) {
            painter.translate(width() * 0.5, height() * 0.5);
            painter.scale(1.0, -1.0);
            painter.drawText(QRectF(-width() * 0.5, -height() * 0.5, width(), height()),
                             Qt::AlignCenter, QString(QChar(SnowAirIcon::Dropdown)));
        } else {
            painter.drawText(rect(), Qt::AlignCenter, QString(QChar(SnowAirIcon::Dropdown)));
        }
    }

private:
    bool up_;
};

class HoverTipFilter final : public QObject
{
public:
    HoverTipFilter(QWidget* target, QString text) : QObject(target), target_(target), text_(std::move(text))
    {
        target->installEventFilter(this);
    }

    ~HoverTipFilter() override
    {
        if (bubble_) bubble_->deleteLater();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != target_) return false;
        switch (event->type()) {
        case QEvent::Enter:
            showTip();
            break;
        case QEvent::Leave:
        case QEvent::Hide:
        case QEvent::MouseButtonPress:
            if (bubble_) bubble_->hide();
            break;
        default:
            break;
        }
        return false;
    }

private:
    void showTip()
    {
        if (!target_ || text_.isEmpty()) return;
        if (!bubble_) {
            bubble_ = new PopoverBubble(target_->window(), true, PopoverBubble::Surface::InvertedTip);
            bubble_->setBorderless(true);
            bubble_->setAttribute(Qt::WA_TransparentForMouseEvents);
            auto* layout = new QVBoxLayout(bubble_->contentWidget());
            layout->setContentsMargins(12, 8, 12, 8);
            label_ = new QLabel(bubble_->contentWidget());
            label_->setObjectName(QStringLiteral("settingHelpText"));
            label_->setWordWrap(true);
            label_->setMaximumWidth(260);
            layout->addWidget(label_);
        }
        label_->setText(text_);
        bubble_->adjustSize();
        const QRect anchor(target_->mapToGlobal(QPoint(0, 0)), target_->size());
        bubble_->placeForAnchor(anchor, UiHelpers::screenWorkAreaFor(anchor.center()), false, 4);
        bubble_->show();
        bubble_->raise();
    }

    QPointer<QWidget> target_;
    QString text_;
    QPointer<PopoverBubble> bubble_;
    QLabel* label_ = nullptr;
};

QPixmap blurredSnapshot(QWidget& host)
{
    const QPixmap src = host.grab();
    if (src.isNull()) return {};
    QGraphicsScene scene;
    auto* item = new QGraphicsPixmapItem(src);
    auto* blur = new QGraphicsBlurEffect;
    blur->setBlurRadius(14.0);
    item->setGraphicsEffect(blur);
    scene.addItem(item);
    QPixmap out(src.size());
    out.setDevicePixelRatio(src.devicePixelRatio());
    out.fill(Qt::transparent);
    QPainter p(&out);
    scene.render(&p, QRectF(QPointF(0, 0), QSizeF(host.size())),
                 QRectF(QPointF(0, 0), QSizeF(src.size())));
    p.fillRect(QRectF(QPointF(0, 0), QSizeF(host.size())), QColor(0, 0, 0, 0x59));
    return out;
}

void addDownChevron(QWidget& field)
{
    auto* decoration = new QHBoxLayout(&field);
    decoration->setContentsMargins(0, 0, 9, 0);
    decoration->addStretch();
    decoration->addWidget(new Chevron(false, &field));
}

} // namespace

void bindHoverTip(QWidget* target, const QString& text)
{
    if (!target || text.isEmpty()) return;
    new HoverTipFilter(target, text);
}

bool showConfirmDialog(QWidget& owner, const QString& title, const QString& message,
                       const QString& confirmText, const QString& cancelText, bool destructive)
{
    QWidget* host = owner.window() ? owner.window() : &owner;
    const QPixmap backdrop = blurredSnapshot(*host);

    class BackdropDialog final : public QDialog
    {
    public:
        explicit BackdropDialog(QWidget* parent, QPixmap bg)
            : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint
                                  | (parent && parent->windowFlags().testFlag(Qt::WindowStaysOnTopHint)
                                         ? Qt::WindowStaysOnTopHint : Qt::WindowFlags{})),
              backdrop_(std::move(bg))
        {
            setAttribute(Qt::WA_TranslucentBackground);
            setModal(true);
        }

    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter p(this);
            if (!backdrop_.isNull()) {
                p.drawPixmap(rect(), backdrop_);
            } else {
                p.fillRect(rect(), QColor(0, 0, 0, 0x59));
            }
        }

    private:
        QPixmap backdrop_;
    };

    BackdropDialog dialog(host, backdrop);
    dialog.setGeometry(host->geometry());

    auto* outer = new QVBoxLayout(&dialog);
    outer->setAlignment(Qt::AlignCenter);

    auto* card = new QFrame(&dialog);
    card->setObjectName(QStringLiteral("confirmDialogCard"));
    card->setFixedWidth(320);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(12);

    auto* titleLabel = new QLabel(title, card);
    auto tf = titleLabel->font();
    tf.setPixelSize(15);
    titleLabel->setFont(tf);
    layout->addWidget(titleLabel);

    if (!message.isEmpty()) {
        auto* body = new QLabel(message, card);
        body->setObjectName(QStringLiteral("confirmDialogBody"));
        body->setWordWrap(true);
        layout->addWidget(body);
    }

    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    actions->addStretch();
    auto* cancel = new QPushButton(cancelText, card);
    cancel->setProperty("buttonVariant", QStringLiteral("outline"));
    cancel->setMinimumWidth(80);
    auto* confirm = new QPushButton(confirmText, card);
    confirm->setProperty("buttonVariant", destructive ? QStringLiteral("destructive") : QStringLiteral("primary"));
    confirm->setMinimumWidth(80);
    actions->addWidget(cancel);
    actions->addWidget(confirm);
    layout->addLayout(actions);

    outer->addWidget(card);
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
    return dialog.exec() == QDialog::Accepted;
}

QFrame* settingsOption(const QString& name, QWidget* control, const QString& help)
{
    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("settingsOption"));
    auto* row = new QHBoxLayout(card);
    const bool isToggle = qobject_cast<QCheckBox*>(control) != nullptr;
    row->setContentsMargins(16, 6, isToggle ? 10 : 6, 6);
    row->setSpacing(6);
    auto* title = new QLabel(name);
    title->setWordWrap(true);
    title->setBuddy(control);
    row->addWidget(title, 1);
    if (!help.isEmpty()) {
        auto* tip = new QPushButton;
        tip->setObjectName(QStringLiteral("settingHelp"));
        tip->setFont(snowAirIconFont(16));
        tip->setText(QString(QChar(SnowAirIcon::Problem)));
        tip->setAccessibleName(name + QStringLiteral("说明"));
        tip->setFixedSize(20, 20);
        tip->setCursor(Qt::PointingHandCursor);
        tip->setFocusPolicy(Qt::NoFocus);
        bindHoverTip(tip, help);
        row->addWidget(tip);
    }
    control->setAccessibleName(name);
    if (!isToggle) {
        if (auto* combo = qobject_cast<SettingsComboBox*>(control)) {
            combo->setOptionWidthBounds(140, 176);
        } else {
            control->setFixedWidth(140);
        }
        control->setMinimumHeight(32);
    }
    row->addWidget(control);
    card->setMinimumHeight(44);
    return card;
}

SettingsColorButton::SettingsColorButton(const QString& title, QWidget* parent, bool alpha) : QPushButton(parent)
{
    setAccessibleName(title);
    connect(this, &QPushButton::clicked, this, [this, title, alpha] {
        const auto selected = QColorDialog::getColor(color_, this, title,
            alpha ? QColorDialog::ShowAlphaChannel : QColorDialog::ColorDialogOptions{});
        if (!selected.isValid() || selected == color_) return;
        setColor(selected);
        emit colorChanged(selected);
    });
}

void SettingsColorButton::setColor(QColor color)
{
    color_ = color;
    setIcon(colorSwatch(color, palette().color(QPalette::Mid)));
    setText(color.alpha() == 0 ? QStringLiteral("透明") : color.name().toUpper());
}

QIcon colorSwatch(QColor color, QColor outline)
{
    const qreal dpr = snowAirIconDpr();
    QPixmap swatch(qRound(18 * dpr), qRound(18 * dpr));
    swatch.setDevicePixelRatio(dpr);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(outline, 1.0));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(1.5, 1.5, 15.0, 15.0), 2.5, 2.5);
    if (!color.alpha()) {
        painter.setPen(QPen(QColor("#ff383c"), 1.3));
        painter.drawLine(QPointF(3.5, 14.5), QPointF(14.5, 3.5));
    }
    painter.end();
    return QIcon(swatch);
}

SettingsComboBox::SettingsComboBox(QWidget* parent) : QComboBox(parent), popup_(new QMenu(this))
{
    setProperty("settingsCombo", true);
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumHeight(32);
    connect(this, &QComboBox::currentTextChanged, this, &QWidget::setToolTip);
    popup_->setObjectName(QStringLiteral("settingsComboPopup"));
    connect(popup_, &QMenu::aboutToHide, this, [this] { QComboBox::hidePopup(); });
    addDownChevron(*this);
}

void SettingsComboBox::setOptionWidthBounds(int minWidth, int maxWidth)
{
    optionMinWidth_ = qMax(0, minWidth);
    optionMaxWidth_ = qMax(optionMinWidth_, maxWidth);
    setMinimumWidth(optionMinWidth_);
    setMaximumWidth(optionMaxWidth_);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    updateGeometry();
}

int SettingsComboBox::contentWidthHint() const
{
    const QFontMetrics fm(font());
    int maxText = 0;
    for (int i = 0; i < count(); ++i) {
        maxText = qMax(maxText, fm.horizontalAdvance(itemText(i)));
    }
    // 10px left padding + 28px right chevron zone + 6px border/breathing room
    return maxText + 44;
}

QSize SettingsComboBox::sizeHint() const
{
    QSize base = QComboBox::sizeHint();
    const int h = qMax(32, base.height());
    if (optionMaxWidth_ > 0) {
        return QSize(qBound(optionMinWidth_, contentWidthHint(), optionMaxWidth_), h);
    }
    return QSize(base.width(), h);
}

QSize SettingsComboBox::minimumSizeHint() const
{
    QSize base = QComboBox::minimumSizeHint();
    const int h = qMax(32, base.height());
    if (optionMinWidth_ > 0) {
        return QSize(optionMinWidth_, h);
    }
    return QSize(base.width(), h);
}

void SettingsComboBox::syncToolTip()
{
    const QString text = currentText();
    if (toolTip() != text) setToolTip(text);
}

bool SettingsComboBox::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip) {
        syncToolTip();
    }
    return QComboBox::event(event);
}

void SettingsComboBox::showEvent(QShowEvent* event)
{
    syncToolTip();
    QComboBox::showEvent(event);
}

void SettingsComboBox::paintEvent(QPaintEvent*)
{
    syncToolTip();
    QStylePainter painter(this);
    painter.setPen(palette().color(QPalette::Text));

    QStyleOptionComboBox opt;
    initStyleOption(&opt);
    painter.drawComplexControl(QStyle::CC_ComboBox, opt);

    const QRect editRect = style()->subControlRect(QStyle::CC_ComboBox, &opt, QStyle::SC_ComboBoxEditField, this);
    const int availW = qMax(0, editRect.width());
    opt.currentText = opt.fontMetrics.elidedText(opt.currentText, Qt::ElideRight, availW);
    painter.drawControl(QStyle::CE_ComboBoxLabel, opt);
}

SettingsDateEdit::SettingsDateEdit(QDate date, QWidget* parent) : QDateEdit(date, parent)
{
    setCalendarPopup(true);
    setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    setKeyboardTracking(false);
    setMinimumHeight(32);
    addDownChevron(*this);
}

class SettingsSpinBox::StepButton final : public QAbstractButton
{
public:
    StepButton(bool increment, QWidget* parent) : QAbstractButton(parent), increment_(increment)
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAutoRepeat(true);
        setAutoRepeatDelay(350);
        setAutoRepeatInterval(60);
        setMouseTracking(true);
        setAccessibleName(increment ? QStringLiteral("增加") : QStringLiteral("减少"));
        if (auto* manager = ThemeManager::active()) {
            connect(manager, &ThemeManager::themeChanged, this, [this] { update(); });
        }
    }

protected:
    void enterEvent(QEnterEvent* event) override
    {
        hovered_ = true;
        update();
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        hovered_ = false;
        update();
        QAbstractButton::leaveEvent(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        const auto tokens = ThemeManager::resolvedTokens(*this);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (isEnabled() && (hovered_ || isDown())) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(isDown() ? tokens.hover : tokens.outlineHover);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        }
        QColor stroke = isEnabled() ? (hovered_ ? tokens.foreground : tokens.secondary) : tokens.faint;
        if (!isEnabled()) stroke.setAlpha(120);
        painter.setPen(QPen(stroke, 1.5, Qt::SolidLine, Qt::RoundCap));
        const QPointF c = QRectF(rect()).center();
        constexpr qreal half = 4.0;
        painter.drawLine(QPointF(c.x() - half, c.y()), QPointF(c.x() + half, c.y()));
        if (increment_) {
            painter.drawLine(QPointF(c.x(), c.y() - half), QPointF(c.x(), c.y() + half));
        }
    }

private:
    bool increment_;
    bool hovered_ = false;
};

SettingsSpinBox::SettingsSpinBox(QWidget* parent)
    : QSpinBox(parent), minus_(new StepButton(false, this)), plus_(new StepButton(true, this))
{
    setButtonSymbols(QAbstractSpinBox::NoButtons);
    setAlignment(Qt::AlignCenter);
    setMinimumHeight(32);
    if (auto* edit = lineEdit()) {
        edit->setFrame(false);
        edit->setAlignment(Qt::AlignCenter);
        edit->setTextMargins(0, 0, 0, 0);
    }
    connect(minus_, &QAbstractButton::clicked, this, &QSpinBox::stepDown);
    connect(plus_, &QAbstractButton::clicked, this, &QSpinBox::stepUp);
    connect(this, &QSpinBox::valueChanged, this, [this](int) { syncButtons(); });
    syncButtons();
}

void SettingsSpinBox::layoutChildren()
{
    const int inset = 3;
    const int side = qMax(20, height() - inset * 2);
    minus_->setGeometry(inset, inset, side, side);
    plus_->setGeometry(width() - inset - side, inset, side, side);
    if (auto* edit = lineEdit()) {
        const int left = inset + side + 2;
        const int right = width() - inset - side - 2;
        edit->setGeometry(left, 2, qMax(10, right - left), qMax(16, height() - 4));
    }
}

void SettingsSpinBox::resizeEvent(QResizeEvent* event)
{
    QSpinBox::resizeEvent(event);
    layoutChildren();
}

void SettingsSpinBox::showEvent(QShowEvent* event)
{
    QSpinBox::showEvent(event);
    layoutChildren();
    syncButtons();
}

void SettingsSpinBox::changeEvent(QEvent* event)
{
    QSpinBox::changeEvent(event);
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange
        || event->type() == QEvent::LayoutDirectionChange) {
        layoutChildren();
    }
    if (event->type() == QEvent::EnabledChange) syncButtons();
}

void SettingsSpinBox::syncButtons()
{
    minus_->setEnabled(isEnabled() && value() > minimum());
    plus_->setEnabled(isEnabled() && value() < maximum());
    minus_->update();
    plus_->update();
}

void SettingsComboBox::showPopup()
{
    if (popup_->isVisible() || count() == 0) return;
    popup_->clear();

    auto* current = new QPushButton;
    current->setObjectName(QStringLiteral("settingsComboPopupCurrent"));
    current->setAccessibleName(currentText());
    current->setFocusPolicy(Qt::NoFocus);
    current->setFixedSize(width() - 4, height() - 2);
    auto* header = new QHBoxLayout(current);
    header->setContentsMargins(10, 0, 8, 0);
    auto* value = new QLabel(QFontMetrics(font()).elidedText(currentText(), Qt::ElideRight, width() - 36), current);
    value->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->addWidget(value, 1);
    header->addWidget(new Chevron(true, current));
    auto* headerAction = new QWidgetAction(popup_);
    headerAction->setDefaultWidget(current);
    popup_->addAction(headerAction);
    connect(current, &QPushButton::clicked, popup_, &QMenu::hide);

    for (int index = 0; index < count(); ++index) {
        if (index == currentIndex()) continue;
        auto* option = popup_->addAction(itemText(index));
        connect(option, &QAction::triggered, this, [this, index] {
            setCurrentIndex(index);
            emit activated(index);
            emit textActivated(itemText(index));
        });
    }
    popup_->setFixedWidth(width());
    popup_->popup(mapToGlobal(rect().topLeft()));
}

void SettingsComboBox::hidePopup()
{
    if (popup_->isVisible()) popup_->hide();
    else QComboBox::hidePopup();
}

SettingsToggle::SettingsToggle(ThemeManager& themes, QWidget* parent) : QCheckBox(parent), themes_(themes)
{
    setFixedSize(44, 24);
    setCursor(Qt::PointingHandCursor);
    connect(&themes_, &ThemeManager::themeChanged, this, [this] { update(); });
}

bool SettingsToggle::hitButton(const QPoint& position) const
{
    return rect().contains(position);
}

void SettingsToggle::focusInEvent(QFocusEvent* event)
{
    keyboardFocus_ = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason;
    QCheckBox::focusInEvent(event);
    update();
}

void SettingsToggle::focusOutEvent(QFocusEvent* event)
{
    keyboardFocus_ = false;
    QCheckBox::focusOutEvent(event);
    update();
}

void SettingsToggle::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(isEnabled() ? 1.0 : 0.45);
    painter.setPen(Qt::NoPen);
    painter.setBrush(themes_.settingToggleTrack(isChecked()));
    painter.drawRoundedRect(QRectF(rect()), 12, 12);
    painter.setBrush(Qt::white);
    painter.drawEllipse(QRectF(isChecked() ? 22 : 2, 2, 20, 20));
    if (hasFocus() && keyboardFocus_) {
        auto ring = palette().color(QPalette::WindowText);
        ring.setAlpha(135);
        painter.setPen(QPen(ring));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 11, 11);
    }
}

SegmentedTabBar::SegmentedTabBar(TrackStyle trackStyle, QWidget* parent)
    : QTabBar(parent), trackStyle_(trackStyle), slide_(new QVariantAnimation(this))
{
    setProperty("segmentedTabs", true);
    setDrawBase(false);
    setExpanding(true);
    setElideMode(Qt::ElideNone);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    syncHeightConstraint();

    slide_->setDuration(160);
    slide_->setEasingCurve(QEasingCurve::OutCubic);
    connect(slide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        pillRect_ = value.toRectF();
        update();
    });
    connect(this, &QTabBar::currentChanged, this, [this](int) {
        animateToCurrent(!isVisible() || pillRect_.isEmpty());
    });
    if (auto* manager = ThemeManager::active()) {
        connect(manager, &ThemeManager::themeChanged, this, [this] {
            syncHeightConstraint();
            animateToCurrent(slide_->state() != QAbstractAnimation::Running);
            update();
        });
    }
}

QFont SegmentedTabBar::tabFont() const
{
    auto f = font();
    f.setPixelSize(13);
    return f;
}

int SegmentedTabBar::preferredHeight() const
{
    return qMax(32, QFontMetrics(tabFont()).height() + 14);
}

void SegmentedTabBar::syncHeightConstraint()
{
    const int h = preferredHeight();
    if (minimumHeight() != h) {
        setMinimumHeight(h);
        updateGeometry();
    }
}

QSize SegmentedTabBar::tabSizeHint(int index) const
{
    const QFontMetrics metrics(tabFont());
    const int textW = metrics.horizontalAdvance(tabText(index));
    const int extra = dropdownTabs_.contains(index) ? 16 : 0;
    return QSize(textW + 24 + extra, preferredHeight());
}

QSize SegmentedTabBar::sizeHint() const
{
    int totalW = 0;
    for (int i = 0; i < count(); ++i) {
        totalW += tabSizeHint(i).width();
    }
    return QSize(qMax(totalW, QTabBar::sizeHint().width()), preferredHeight());
}

QSize SegmentedTabBar::minimumSizeHint() const
{
    return sizeHint();
}

QRectF SegmentedTabBar::tabPillRect(int index) const
{
    if (index < 0 || index >= count()) return {};
    const QRect r = tabRect(index);
    if (r.isEmpty()) return {};
    const int h = height() > 0 ? height() : preferredHeight();
    return QRectF(r.left(), 0.0, r.width(), h);
}

void SegmentedTabBar::setTabDropdown(int index, bool enabled)
{
    if (enabled) dropdownTabs_.insert(index);
    else dropdownTabs_.remove(index);
    updateGeometry();
    update();
}

void SegmentedTabBar::paintEvent(QPaintEvent*)
{
    const auto tokens = ThemeManager::resolvedTokens(*this);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    const QColor trackBg = trackStyle_ == TrackStyle::Canvas ? tokens.surface : tokens.editorTrackBg;
    painter.setBrush(trackBg);
    painter.drawRoundedRect(QRectF(rect()), 10, 10);

    if (hoveredTab_ >= 0 && hoveredTab_ < count() && hoveredTab_ != currentIndex()) {
        painter.setBrush(tokens.hover);
        painter.drawRoundedRect(tabPillRect(hoveredTab_), 10, 10);
    }

    if (currentIndex() >= 0 && currentIndex() < count()) {
        const QRectF target = pillRect_.isEmpty() ? tabPillRect(currentIndex()) : pillRect_;
        painter.setBrush(tokens.primary);
        painter.drawRoundedRect(target, 10, 10);
    }

    const QFont textFont = tabFont();
    painter.setFont(textFont);
    const QFontMetrics metrics(textFont);

    for (int i = 0; i < count(); ++i) {
        const QRect r = tabPillRect(i).toAlignedRect();
        const bool active = i == currentIndex();
        const bool hovered = i == hoveredTab_;
        const QColor fg = active ? tokens.primaryForeground
                                 : (hovered ? tokens.foreground : tokens.secondary);
        painter.setPen(fg);

        const QString text = tabText(i);
        if (dropdownTabs_.contains(i)) {
            const int textW = metrics.horizontalAdvance(text);
            const int gap = 4;
            const int chevronW = 12;
            const int totalW = textW + gap + chevronW;
            const int startX = r.left() + (r.width() - totalW) / 2;
            painter.drawText(QRect(startX, r.top(), textW, r.height()),
                             Qt::AlignVCenter | Qt::AlignLeft, text);
            painter.save();
            painter.setFont(snowAirIconFont(13));
            painter.drawText(QRect(startX + textW + gap, r.top(), chevronW, r.height()),
                             Qt::AlignCenter, QString(QChar(SnowAirIcon::Dropdown)));
            painter.restore();
        } else {
            painter.drawText(r, Qt::AlignCenter, text);
        }
    }
}

void SegmentedTabBar::mouseMoveEvent(QMouseEvent* event)
{
    const int tab = tabAt(event->position().toPoint());
    if (tab != hoveredTab_) {
        hoveredTab_ = tab;
        update();
    }
    QTabBar::mouseMoveEvent(event);
}

void SegmentedTabBar::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const int tab = tabAt(event->position().toPoint());
        if (tab >= 0 && tab == currentIndex() && dropdownTabs_.contains(tab)) {
            emit dropdownRequested(tab);
            event->accept();
            return;
        }
    }
    QTabBar::mousePressEvent(event);
}

void SegmentedTabBar::leaveEvent(QEvent* event)
{
    if (hoveredTab_ != -1) {
        hoveredTab_ = -1;
        update();
    }
    QTabBar::leaveEvent(event);
}

void SegmentedTabBar::showEvent(QShowEvent* event)
{
    syncHeightConstraint();
    QTabBar::showEvent(event);
    animateToCurrent(slide_->state() != QAbstractAnimation::Running);
}

void SegmentedTabBar::changeEvent(QEvent* event)
{
    QTabBar::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange
        || event->type() == QEvent::Polish) {
        syncHeightConstraint();
        animateToCurrent(slide_->state() != QAbstractAnimation::Running);
    }
}

void SegmentedTabBar::resizeEvent(QResizeEvent* event)
{
    QTabBar::resizeEvent(event);
    animateToCurrent(slide_->state() != QAbstractAnimation::Running);
}

void SegmentedTabBar::tabLayoutChange()
{
    syncHeightConstraint();
    QTabBar::tabLayoutChange();
    animateToCurrent(slide_->state() != QAbstractAnimation::Running);
}

void SegmentedTabBar::animateToCurrent(bool immediate)
{
    if (currentIndex() < 0 || currentIndex() >= count()) {
        pillRect_ = {};
        update();
        return;
    }
    const QRectF target = tabPillRect(currentIndex());
    if (target.isEmpty()) return;
    if (immediate || pillRect_.isEmpty()) {
        slide_->stop();
        pillRect_ = target;
        update();
        return;
    }
    if (slide_->state() == QAbstractAnimation::Running) {
        slide_->stop();
    }
    slide_->setStartValue(pillRect_);
    slide_->setEndValue(target);
    slide_->start();
}
