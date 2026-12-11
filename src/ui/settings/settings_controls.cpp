#include "settings_controls.h"

#include "common/popover_bubble.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEasingCurve>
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
            label_->setWordWrap(true);
            label_->setMaximumWidth(260);
            auto f = label_->font();
            f.setPixelSize(12);
            label_->setFont(f);
            layout->addWidget(label_);
        }
        const auto tokens = ThemeManager::active()
            ? ThemeManager::active()->tokens()
            : ThemeManager::tokensFor(Qt::ColorScheme::Light);
        auto pal = label_->palette();
        pal.setColor(QPalette::WindowText, tokens.hoverTipFg);
        label_->setPalette(pal);
        label_->setText(text_);
        bubble_->adjustSize();
        const QRect anchor(target_->mapToGlobal(QPoint(0, 0)), target_->size());
        const auto* screen = QApplication::screenAt(anchor.center());
        if (!screen) screen = QApplication::primaryScreen();
        const QRect work = screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
        bubble_->placeForAnchor(anchor, work, false, 4);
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
            : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint), backdrop_(std::move(bg))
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
    card->setObjectName(QStringLiteral("settingsOption"));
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
        body->setObjectName(QStringLiteral("secondary"));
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
        control->setFixedWidth(140);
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

SettingsDateEdit::SettingsDateEdit(QDate date, QWidget* parent) : QDateEdit(date, parent)
{
    setCalendarPopup(true);
    setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    setKeyboardTracking(false);
    setMinimumHeight(32);
    addDownChevron(*this);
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
        connect(manager, &ThemeManager::themeChanged, this, [this] { update(); });
    }
}

void SegmentedTabBar::setTabDropdown(int index, bool enabled)
{
    if (enabled) dropdownTabs_.insert(index);
    else dropdownTabs_.remove(index);
    update();
}

bool SegmentedTabBar::tabHasDropdown(int index) const
{
    return dropdownTabs_.contains(index);
}

void SegmentedTabBar::paintEvent(QPaintEvent*)
{
    const auto tokens = ThemeManager::active()
        ? ThemeManager::active()->tokens()
        : ThemeManager::tokensFor(palette().color(QPalette::Window).lightness() < 128
                                      ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    const QColor trackBg = trackStyle_ == TrackStyle::Canvas ? tokens.surface : tokens.editorTrackBg;
    painter.setBrush(trackBg);
    painter.drawRoundedRect(QRectF(rect()), 10, 10);

    if (hoveredTab_ >= 0 && hoveredTab_ < count() && hoveredTab_ != currentIndex()) {
        painter.setBrush(tokens.hover);
        painter.drawRoundedRect(QRectF(tabRect(hoveredTab_)), 10, 10);
    }

    if (currentIndex() >= 0 && currentIndex() < count()) {
        const QRectF target = pillRect_.isEmpty() ? QRectF(tabRect(currentIndex())) : pillRect_;
        painter.setBrush(tokens.primary);
        painter.drawRoundedRect(target, 10, 10);
    }

    auto textFont = font();
    textFont.setPixelSize(13);
    painter.setFont(textFont);
    const QFontMetrics metrics(textFont);

    for (int i = 0; i < count(); ++i) {
        const QRect r = tabRect(i);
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

void SegmentedTabBar::resizeEvent(QResizeEvent* event)
{
    QTabBar::resizeEvent(event);
    animateToCurrent(slide_->state() != QAbstractAnimation::Running);
}

void SegmentedTabBar::tabLayoutChange()
{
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
    const QRectF target(tabRect(currentIndex()));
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

QPushButton* historyTagButton(const QStringList& tags, int textWidth)
{
    auto* edit = new QPushButton;
    edit->setObjectName(QStringLiteral("historyEditTags"));
    edit->setFixedHeight(22);
    const auto summary = tags.join(QStringLiteral(" · "));
    auto caption = edit->fontMetrics().elidedText(summary, Qt::ElideRight, textWidth);
    edit->setText(tags.isEmpty() ? QStringLiteral("＋ 标签") : caption.replace(u'&', QStringLiteral("&&")));
    edit->setAccessibleName(QStringLiteral("编辑标签"));
    edit->setAccessibleDescription(summary);
    edit->setToolTip(QStringLiteral("添加或删除标签"));
    return edit;
}

void editHistoryTags(QWidget& owner, const QStringList& initial, std::function<bool(const QStringList&)> persist)
{
    auto* dialog = new QDialog(&owner);
    dialog->setObjectName(QStringLiteral("historyTagEditor"));
    dialog->setWindowTitle(QStringLiteral("编辑剪贴板标签"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->resize(360, 280);
    auto* layout = new QVBoxLayout(dialog);
    auto* field = new QHBoxLayout;
    auto* input = new QLineEdit;
    input->setObjectName(QStringLiteral("historyNewTag"));
    input->setPlaceholderText(QStringLiteral("输入新标签"));
    input->setAccessibleName(input->placeholderText());
    field->addWidget(input, 1);
    auto* add = new QPushButton(QStringLiteral("添加"));
    field->addWidget(add);
    layout->addLayout(field);

    auto* tags = new QListWidget;
    tags->setObjectName(QStringLiteral("historyDraftTags"));
    tags->setAccessibleName(QStringLiteral("当前标签"));
    tags->addItems(initial);
    layout->addWidget(tags, 1);
    auto* buttons = new QDialogButtonBox;
    auto* remove = buttons->addButton(QStringLiteral("删除选中标签"), QDialogButtonBox::ActionRole);
    remove->setObjectName(QStringLiteral("historyRemoveTag"));
    auto* cancel = buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    auto* save = buttons->addButton(QStringLiteral("保存"), QDialogButtonBox::AcceptRole);
    save->setObjectName(QStringLiteral("historySaveTags"));
    for (auto* button : {add, remove, cancel, save}) button->setAutoDefault(false);
    remove->setEnabled(false);
    layout->addWidget(buttons);
    auto* error = new QLabel(QStringLiteral("无法保存标签"));
    error->hide();
    layout->addWidget(error);

    const auto addTag = [input, tags] {
        const auto tag = input->text().trimmed();
        if (!tag.isEmpty() && tags->findItems(tag, Qt::MatchFixedString).isEmpty()) tags->addItem(tag);
        input->clear();
        input->setFocus();
    };
    QObject::connect(add, &QPushButton::clicked, dialog, addTag);
    QObject::connect(input, &QLineEdit::returnPressed, dialog, addTag);
    QObject::connect(tags, &QListWidget::currentRowChanged, dialog, [remove](int row) { remove->setEnabled(row >= 0); });
    QObject::connect(remove, &QPushButton::clicked, dialog, [tags] { delete tags->takeItem(tags->currentRow()); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, [dialog, tags, addTag, error, persist = std::move(persist)] {
        addTag();
        QStringList draft;
        for (int row = 0; row < tags->count(); ++row) draft.append(tags->item(row)->text());
        if (persist(draft)) dialog->accept();
        else error->show();
    });
    dialog->open();
    add->setDefault(true);
    input->setFocus();
}
