#include "quick_translation_page.h"
#include "common/ui_helpers.h"
#include "config/capture_preferences.h"
#include "settings/settings_controls.h"

#include "imaging/export_service.h"
#include "theme/theme_manager.h"
#include "translation_key.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace {

class TranslationInput final : public QPlainTextEdit
{
public:
    explicit TranslationInput(std::function<void()> submit) : submit_(std::move(submit)) {}

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
        if (!composing_ && enter && !event->modifiers().testFlag(Qt::ShiftModifier)) {
            submit_();
            event->accept();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
    }

    void inputMethodEvent(QInputMethodEvent* event) override
    {
        composing_ = !event->preeditString().isEmpty();
        QPlainTextEdit::inputMethodEvent(event);
    }

private:
    std::function<void()> submit_;
    bool composing_ = false;
};

void fitBubble(QLabel& bubble, int pageWidth)
{
    bubble.ensurePolished();
    const auto lines = bubble.text().split(u'\n');
    const auto metrics = bubble.fontMetrics();
    int lineWidth = 0;
    for (const auto& line : lines) lineWidth = qMax(lineWidth, metrics.horizontalAdvance(line));
    const int maximum = qMax(120, (pageWidth - 48) * 3 / 4);
    const int preferred = lineWidth + 36;
    bubble.setWordWrap(preferred > maximum);
    bubble.setFixedWidth(qMin(preferred, maximum));
}

} // namespace

QuickTranslationPage::QuickTranslationPage(ThemeManager& themes, std::function<void()> openSettings,
                                           std::function<void(bool)> onAutoNewSessionChanged, QWidget* parent,
                                           QuickTranslationSession* session)
    : QWidget(parent), themes_(themes), onAutoNewSessionChanged_(std::move(onAutoNewSessionChanged)), session_(session),
      source_(new SettingsComboBox), target_(new SettingsComboBox), swap_(new QPushButton),
      autoNewSession_(new SettingsToggle(themes)), newSession_(new QPushButton(QStringLiteral("新建会话"))),
      scroll_(new QScrollArea), content_(new QStackedWidget), input_(new TranslationInput([this] { submit(); })),
      provider_(new QLabel), inputStatus_(new QLabel), send_(new QPushButton)
{
    setObjectName(QStringLiteral("quickTranslation"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 18, 22, 19);
    layout->setSpacing(14);

    auto* languages = new QHBoxLayout;
    languages->setSpacing(6);
    source_->setObjectName(QStringLiteral("quickSourceLanguage"));
    source_->setAccessibleName(QStringLiteral("源语言"));
    target_->setObjectName(QStringLiteral("quickTargetLanguage"));
    target_->setAccessibleName(QStringLiteral("目标语言"));
    for (auto* box : {source_, target_}) {
        box->setFixedSize(116, 34);
    }
    for (const auto& language : TranslationService::sourceLanguages()) source_->addItem(language.name, language.code);
    swap_->setObjectName(QStringLiteral("quickSwapLanguages"));
    swap_->setToolTip(QStringLiteral("交换语言"));
    swap_->setAccessibleName(swap_->toolTip());
    swap_->setCursor(Qt::PointingHandCursor);
    swap_->setFixedSize(30, 30);
    themes_.bindIcon(swap_, SnowAirIcon::Swap, 18);
    languages->addWidget(source_);
    languages->addWidget(swap_);
    languages->addWidget(target_);
    languages->addStretch();

    auto* autoLabel = new QLabel(QStringLiteral("自动新会话"));
    autoLabel->setObjectName(QStringLiteral("quickAutoNewSessionLabel"));
    autoLabel->setToolTip(QStringLiteral("每次打开快捷翻译时自动清空上次记录并开始新会话"));
    autoLabel->setBuddy(autoNewSession_);
    autoNewSession_->setObjectName(QStringLiteral("quickTranslateNewSession"));
    autoNewSession_->setAccessibleName(QStringLiteral("每次打开自动新建会话"));
    autoNewSession_->setToolTip(autoLabel->toolTip());
    autoNewSession_->setCursor(Qt::PointingHandCursor);
    languages->addWidget(autoLabel);
    languages->addWidget(autoNewSession_);

    newSession_->setObjectName(QStringLiteral("quickNewSession"));
    newSession_->setAccessibleName(QStringLiteral("新建会话"));
    newSession_->setToolTip(QStringLiteral("清空当前记录并开始新会话"));
    newSession_->setCursor(Qt::PointingHandCursor);
    themes_.bindIcon(newSession_, SnowAirIcon::Add, 16, ThemeManager::IconRole::Secondary);
    languages->addWidget(newSession_);

    auto* settings = new QPushButton(QStringLiteral("设置"));
    settings->setObjectName(QStringLiteral("quickTranslationSettings"));
    settings->setAccessibleName(QStringLiteral("翻译服务设置"));
    settings->setCursor(Qt::PointingHandCursor);
    themes_.bindIcon(settings, SnowAirIcon::Function, 16, ThemeManager::IconRole::Secondary);
    languages->addWidget(settings);
    layout->addLayout(languages);

    auto* empty = new QLabel(QStringLiteral("译文会显示在这里"));
    empty->setObjectName(QStringLiteral("quickTranslationEmpty"));
    empty->setAlignment(Qt::AlignCenter);
    content_->addWidget(empty);
    scroll_->setObjectName(QStringLiteral("quickTranslationMessages"));
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setWidget(new QWidget);
    messages_ = new QVBoxLayout(scroll_->widget());
    messages_->setContentsMargins(0, 2, 9, 6);
    messages_->setAlignment(Qt::AlignTop);
    messages_->setSpacing(10);
    content_->addWidget(scroll_);
    layout->addWidget(content_, 1);

    auto* composer = new QFrame;
    composer->setObjectName(QStringLiteral("quickTranslationComposer"));
    auto* inputLayout = new QVBoxLayout(composer);
    inputLayout->setContentsMargins(14, 10, 12, 10);
    inputLayout->setSpacing(6);
    input_->setObjectName(QStringLiteral("quickTranslationInput"));
    input_->setAccessibleName(QStringLiteral("要翻译的文字"));
    input_->setPlaceholderText(QStringLiteral("输入或粘贴要翻译的文字…"));
    input_->setTabChangesFocus(true);
    input_->setFixedHeight(80);
    input_->document()->setDocumentMargin(2);
    inputLayout->addWidget(input_);

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(2, 0, 0, 0);
    provider_->setObjectName(QStringLiteral("quickTranslationProviderLabel"));
    footer->addWidget(provider_);
    inputStatus_->setObjectName(QStringLiteral("quickTranslationInputStatus"));
    inputStatus_->setWordWrap(true);
    inputStatus_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    footer->addWidget(inputStatus_, 1);
    send_->setObjectName(QStringLiteral("quickTranslationSend"));
    send_->setAccessibleName(QStringLiteral("发送翻译"));
    send_->setToolTip(QStringLiteral("发送翻译（回车）"));
    send_->setFixedSize(36, 36);
    send_->setIconSize(QSize(18, 18));
    themes_.bindIcon(send_, SnowAirIcon::Send2, 18, ThemeManager::IconRole::OnAccent);
    footer->addWidget(send_);
    inputLayout->addLayout(footer);
    layout->addWidget(composer);

    connect(settings, &QPushButton::clicked, this, std::move(openSettings));
    connect(newSession_, &QPushButton::clicked, this, &QuickTranslationPage::clearSession);
    connect(autoNewSession_, &QCheckBox::toggled, this, [this](bool enabled) {
        if (onAutoNewSessionChanged_) {
            onAutoNewSessionChanged_(enabled);
            return;
        }
        auto prefs = CapturePreferences::load();
        prefs.quickTranslateNewSession = enabled;
        prefs.save();
    });
    connect(source_, &QComboBox::currentIndexChanged, this, &QuickTranslationPage::saveLanguages);
    connect(target_, &QComboBox::currentIndexChanged, this, &QuickTranslationPage::saveLanguages);
    connect(swap_, &QPushButton::clicked, this, [this] {
        const auto source = source_->currentData().toString();
        const auto target = target_->currentData().toString();
        const QSignalBlocker blockSource(source_);
        const QSignalBlocker blockTarget(target_);
        source_->setCurrentIndex(source_->findData(target));
        const auto next = source == QStringLiteral("auto")
            ? (target == QStringLiteral("zh") ? QStringLiteral("en") : QStringLiteral("zh")) : source;
        target_->setCurrentIndex(target_->findData(next));
        saveLanguages();
    });
    connect(input_, &QPlainTextEdit::textChanged, this, &QuickTranslationPage::updateSend);
    connect(send_, &QPushButton::clicked, this, &QuickTranslationPage::submit);
    restoreSession();
    refreshOptions();
}

void QuickTranslationPage::restoreSession()
{
    if (!session_) return;
    if (!session_->messages.isEmpty()) {
        content_->setCurrentWidget(scroll_);
        for (const auto& message : session_->messages) {
            const auto bubble = appendBubble(message.text, message.original);
            if (!message.original && bubble.copy) bubble.copy->setVisible(message.copyable);
        }
    }
    if (!session_->draft.isEmpty()) {
        const QSignalBlocker blockInput(input_);
        input_->setPlainText(session_->draft);
    }
    if (!session_->messages.isEmpty()) scrollToEnd();
}

void QuickTranslationPage::setInput(const QString& text)
{
    input_->setPlainText(text);
    focusInput();
}

void QuickTranslationPage::focusInput()
{
    input_->setFocus(Qt::OtherFocusReason);
}

bool QuickTranslationPage::hasActiveWork() const
{
    return busy_;
}

void QuickTranslationPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (!busy_ && CapturePreferences::current().quickTranslateNewSession) {
        clearSession();
    }
    refreshOptions();
    focusInput();
}

void QuickTranslationPage::clearSession()
{
    if (busy_) return;
    if (session_) session_->clear();
    UiHelpers::clearLayout(messages_->parentWidget());
    bubbles_.clear();
    content_->setCurrentIndex(0);
    input_->clear();
    updateSend();
    focusInput();
}

void QuickTranslationPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    for (auto* text : bubbles_) fitBubble(*text, width());
}

void QuickTranslationPage::refreshOptions()
{
    const auto settings = TranslationService::loadSettings();
    const QSignalBlocker blockSource(source_);
    const QSignalBlocker blockTarget(target_);
    source_->setCurrentIndex(source_->findData(settings.quickSource));
    target_->clear();
    for (const auto& language : TranslationService::targetLanguages()) {
        target_->addItem(language.name, language.code);
    }
    target_->setCurrentIndex(target_->findData(settings.quickTarget));
    swap_->setEnabled(settings.quickTarget != QStringLiteral("auto") && settings.quickSource != settings.quickTarget);
    provider_->setText(TranslationService::providerName(settings.provider));
    {
        const QSignalBlocker blockToggle(autoNewSession_);
        autoNewSession_->setChecked(CapturePreferences::current().quickTranslateNewSession);
    }
    updateSend();
}

void QuickTranslationPage::saveLanguages()
{
    auto settings = TranslationService::loadSettings();
    settings.quickSource = source_->currentData().toString();
    settings.quickTarget = target_->currentData().toString();
    swap_->setEnabled(settings.quickTarget != QStringLiteral("auto") && settings.quickSource != settings.quickTarget);
    if (!TranslationService::saveSettings(settings)) inputStatus_->setText(QStringLiteral("无法保存语言设置。"));
}

void QuickTranslationPage::submit()
{
    const auto text = input_->toPlainText().trimmed();
    if (busy_ || text.isEmpty()) return;
    auto settings = TranslationService::loadSettings();
    const auto configurationError = TranslationService::configurationError(settings);
    if (!configurationError.isEmpty()) {
        inputStatus_->setText(configurationError);
        return;
    }
    settings.quickSource = source_->currentData().toString();
    settings.quickTarget = target_->currentData().toString();
    busy_ = true;
    content_->setCurrentWidget(scroll_);
    appendBubble(text, true);
    const auto reply = appendBubble(QStringLiteral("翻译中…"), false);
    qsizetype replyIndex = -1;
    if (session_) {
        session_->messages.append({text, true, false});
        replyIndex = session_->messages.size();
        session_->messages.append({QStringLiteral("翻译中…"), false, false});
    }
    input_->clear();
    focusInput();
    scrollToEnd();
    const auto endpoint = settings.activeEndpoint();
    const auto key = endpoint.isEmpty() ? QString{} : loadTranslationKey(endpoint);
    translation_.requestQuick(settings, text, key, [this, reply, text, replyIndex](const QString& translated, const QString& error) {
        const QString finalText = error.isEmpty() ? translated : error;
        reply.text->setText(finalText);
        fitBubble(*reply.text, width());
        reply.copy->setVisible(error.isEmpty());
        if (session_ && replyIndex >= 0 && replyIndex < session_->messages.size()) {
            session_->messages[replyIndex].text = finalText;
            session_->messages[replyIndex].copyable = error.isEmpty();
        }
        if (!error.isEmpty() && input_->toPlainText().isEmpty()) input_->setPlainText(text);
        busy_ = false;
        updateSend();
        scrollToEnd();
    }, [this, reply, replyIndex](const QString& status) {
        reply.text->setText(status);
        fitBubble(*reply.text, width());
        if (session_ && replyIndex >= 0 && replyIndex < session_->messages.size()) {
            session_->messages[replyIndex].text = status;
        }
        scrollToEnd();
    });
}

QuickTranslationPage::Bubble QuickTranslationPage::appendBubble(const QString& message, bool original)
{
    auto* row = new QWidget(scroll_->widget());
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(6);
    auto* text = new QLabel(message, row);
    text->setObjectName(original ? QStringLiteral("quickOriginalBubble") : QStringLiteral("quickTranslationBubble"));
    text->setAccessibleName(original ? QStringLiteral("原文") : QStringLiteral("译文"));
    text->setTextFormat(Qt::PlainText);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fitBubble(*text, width());
    bubbles_.append(text);
    QPushButton* copy = nullptr;
    if (original) line->addStretch();
    line->addWidget(text);
    if (!original) {
        copy = new QPushButton(row);
        copy->setObjectName(QStringLiteral("quickCopyTranslation"));
        copy->setAccessibleName(QStringLiteral("复制译文"));
        copy->setToolTip(copy->accessibleName());
        copy->setFixedSize(28, 28);
        copy->setIconSize(QSize(16, 16));
        themes_.bindIcon(copy, SnowAirIcon::Copy, 16, ThemeManager::IconRole::Secondary);
        connect(copy, &QPushButton::clicked, this, [this, text, copy] {
            ExportService::copyText(text->text());
            copy->setIcon(snowAirIcon(SnowAirIcon::CopyOk, 16, themes_.iconColor(ThemeManager::IconRole::Confirm)));
            QTimer::singleShot(1200, copy, [this, copy] {
                copy->setIcon(snowAirIcon(SnowAirIcon::Copy, 16, themes_.iconColor(ThemeManager::IconRole::Secondary)));
            });
        });
        line->addWidget(copy, 0, Qt::AlignBottom);
        copy->hide();
        line->addStretch();
    }
    messages_->addWidget(row);
    return {text, copy};
}

void QuickTranslationPage::updateSend()
{
    const auto text = input_->toPlainText();
    if (session_) session_->draft = text;
    const auto len = text.size();
    send_->setEnabled(!busy_ && !text.trimmed().isEmpty());
    newSession_->setEnabled(!busy_ && (!bubbles_.isEmpty() || len > 0));
    inputStatus_->setText(len > 0 ? QStringLiteral("%1 / 5000").arg(len)
                                  : QStringLiteral("回车发送 · Shift+回车换行"));
}

void QuickTranslationPage::scrollToEnd()
{
    auto* bar = scroll_->verticalScrollBar();
    QTimer::singleShot(0, bar, [bar] { bar->setValue(bar->maximum()); });
}
