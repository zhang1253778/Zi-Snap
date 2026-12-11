#include "capture_translation_view.h"

#include "config/capture_preferences.h"
#include "dict_popover.h"
#include "common/floating_tip.h"
#include "imaging/export_service.h"
#include "settings/settings_controls.h"
#include "theme/theme_manager.h"
#include "translation_key.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextDocument>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <array>
#include <utility>

namespace {

QPalette sampledParagraphPalette(QPalette palette, const QImage& image, QRectF bounds)
{
    const auto area = bounds.toAlignedRect().intersected(image.rect());
    if (area.isEmpty()) return palette;
    const auto center = area.center();
    std::array points{area.topLeft(), area.topRight(), area.bottomLeft(), area.bottomRight(),
        QPoint(center.x(), area.top()), QPoint(center.x(), area.bottom()),
        QPoint(area.left(), center.y()), QPoint(area.right(), center.y())};
    const auto sample = [&](QPoint point) { return qGray(image.pixel(point)); };
    auto middle = points.begin() + points.size() / 2;
    std::ranges::nth_element(points, middle, {}, sample);
    const auto color = image.pixelColor(*middle);
    palette.setColor(QPalette::Window, color);
    palette.setColor(QPalette::Base, color);
    const QColor fg = qGray(color.rgb()) >= 145 ? Qt::black : Qt::white;
    palette.setColor(QPalette::WindowText, fg);
    palette.setColor(QPalette::Text, fg);
    return palette;
}

} // namespace

CaptureTranslationView::CaptureTranslationView(QWidget& overlay, ThemeManager& themes, QRect selection, QImage image,
                                               QRect region, QTransform imageToView, OcrEngine engine,
                                               std::function<void()> openSettings)
    : QScrollArea(&overlay), themes_(themes), selection_(selection), image_(std::move(image)), region_(region), imageToView_(imageToView), engine_(engine),
      controls_(new QFrame(&overlay)), status_(new QLabel(controls_)),
      settings_(new QPushButton(QStringLiteral("前往设置"), controls_)), retry_(new QPushButton(QStringLiteral("重试"), controls_)),
      compare_(new QPushButton(QStringLiteral("对比原图"), controls_)), copy_(new QPushButton(QStringLiteral("复制译文"), controls_)),
      sourceLanguage_(new SettingsComboBox(controls_))
{
    setObjectName(QStringLiteral("captureTranslationView"));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    setCursor(Qt::ArrowCursor);
    setGeometry(selection_);

    controls_->setObjectName(QStringLiteral("captureTranslationControls"));
    controls_->setCursor(Qt::ArrowCursor);
    status_->setObjectName(QStringLiteral("captureTranslationStatus"));
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    status_->setMaximumWidth(qMin(340, overlay.width() / 2));
    settings_->setObjectName(QStringLiteral("openCaptureTranslationSettings"));
    retry_->setObjectName(QStringLiteral("retryCaptureTranslation"));
    compare_->setObjectName(QStringLiteral("compareCaptureTranslation"));
    copy_->setObjectName(QStringLiteral("copyCaptureTranslation"));
    sourceLanguage_->setObjectName(QStringLiteral("captureTranslationSource"));
    sourceLanguage_->setAccessibleName(QStringLiteral("选择原文语言"));
    sourceLanguage_->addItem(QStringLiteral("选择原文语言"), QStringLiteral("auto"));
    for (const auto& language : TranslationService::sourceLanguages().sliced(1)) {
        sourceLanguage_->addItem(language.name, language.code);
    }
    sourceLanguage_->hide();
    compare_->setCheckable(true);
    for (auto* button : {settings_, retry_, compare_, copy_}) {
        button->setCursor(Qt::PointingHandCursor);
    }
    themes.bindIcon(compare_, SnowAirIcon::Compare, 16);
    copyResetTimer_ = new QTimer(this);
    copyResetTimer_->setSingleShot(true);
    copyResetTimer_->setInterval(1200);
    connect(copyResetTimer_, &QTimer::timeout, this, [this] {
        copyConfirmed_ = false;
        refreshCopyIcon();
        if (copyTip_) copyTip_->hideFor(copy_);
    });
    connect(&themes_, &ThemeManager::themeChanged, this, &CaptureTranslationView::refreshCopyIcon);
    refreshCopyIcon();
    auto* row = new QHBoxLayout(controls_);
    row->setContentsMargins(10, 5, 6, 5);
    row->setSpacing(5);
    row->addWidget(status_);
    row->addWidget(sourceLanguage_);
    for (auto* button : {settings_, retry_, compare_, copy_}) row->addWidget(button);
    settings_->setEnabled(bool(openSettings));
    if (openSettings) connect(settings_, &QPushButton::clicked, this, std::move(openSettings));
    connect(retry_, &QPushButton::clicked, this, &CaptureTranslationView::start);
    connect(sourceLanguage_, &QComboBox::activated, this, [this](int index) {
        if (index > 0) start();
    });
    connect(compare_, &QPushButton::toggled, this, [this](bool original) {
        if (original && dictPopover_) dictPopover_->hide();
        setVisible(!original);
        compare_->setText(original ? QStringLiteral("返回结果") : QStringLiteral("对比原图"));
        placeControls();
    });
    connect(copy_, &QPushButton::clicked, this, [this] {
        if (text_.isEmpty()) return;
        ExportService::copyText(text_);
        copyConfirmed_ = true;
        refreshCopyIcon();
        if (!copyTip_) {
            copyTip_ = new FloatingTip(window());
            copyTip_->setDelayMs(0);
        }
        copyTip_->showAbove(copy_, QStringLiteral("已复制译文"));
        copyResetTimer_->start();
    });
}

void CaptureTranslationView::refreshCopyIcon()
{
    const wchar_t glyph = copyConfirmed_ ? SnowAirIcon::CopyOk : SnowAirIcon::Copy;
    const auto role = copyConfirmed_ ? ThemeManager::IconRole::Confirm : ThemeManager::IconRole::Toolbar;
    copy_->setIcon(snowAirIcon(glyph, 16, themes_.iconColor(role)));
}

CaptureTranslationView::~CaptureTranslationView()
{
    if (dictPopover_) dictPopover_->deleteLater();
    if (copyTip_) copyTip_->deleteLater();
    delete controls_.data();
}

void CaptureTranslationView::start()
{
    hide();
    delete takeWidget();
    text_.clear();
    if (dictPopover_) dictPopover_->hide();
    if (copyTip_) copyTip_->hideFor();
    copyResetTimer_->stop();
    copyConfirmed_ = false;
    refreshCopyIcon();
    const QSignalBlocker compareSignal(compare_);
    compare_->setChecked(false);
    compare_->setText(QStringLiteral("对比原图"));
    retry_->hide();
    compare_->hide();
    copy_->hide();
    sourceLanguage_->hide();
    service_.reset();
    auto config = TranslationService::loadSettings();
    if (sourceLanguage_->currentIndex() > 0) config.screenshotSource = sourceLanguage_->currentData().toString();
    const auto configurationError = TranslationService::configurationError(config);
    settings_->setVisible(!configurationError.isEmpty() && settings_->isEnabled());
    if (!configurationError.isEmpty()) {
        status_->setText(configurationError);
        placeControls();
        return;
    }

    status_->setText(QStringLiteral("正在识别文字…"));
    placeControls();
    const auto endpoint = config.activeEndpoint();
    const auto key = endpoint.isEmpty() ? QString{} : loadTranslationKey(endpoint);
    service_ = std::make_unique<TranslationService>();
    const auto progress = [this](const QString& message) {
        status_->setText(message);
        placeControls();
    };
    const auto completed = [this](TranslationService::ScreenshotResult result) { showResult(std::move(result)); };
    if (recognition_) {
        service_->translateScreenshot(*recognition_, config, key, progress, completed);
    } else {
        service_->requestScreenshot(image_, region_, nativeOcrBackend(), engine_, config, key, progress, completed,
            [this](const TextRecognition& result) { recognition_ = result; });
    }
}

void CaptureTranslationView::dismiss()
{
    service_.reset();
    if (dictPopover_) dictPopover_->hide();
    if (copyTip_) copyTip_->hideFor();
    if (copyResetTimer_) copyResetTimer_->stop();
    copyConfirmed_ = false;
    refreshCopyIcon();
    controls_->hide();
    hide();
}

bool CaptureTranslationView::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonRelease && CapturePreferences::load().dictionaryMode) {
        QString selected;
        QWidget* source = qobject_cast<QWidget*>(watched);
        if (auto* plain = qobject_cast<QPlainTextEdit*>(watched)) {
            selected = plain->textCursor().selectedText();
        } else if (auto* label = qobject_cast<QLabel*>(watched)) {
            selected = label->selectedText();
        }
        selected = selected.trimmed();
        if (!selected.isEmpty() && selected.size() <= 64 && !selected.contains(u'\n') && source && parentWidget()) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            const QPoint posInOverlay = parentWidget()->mapFromGlobal(source->mapToGlobal(mouse->pos()));
            if (!dictPopover_) dictPopover_ = new DictPopover(parentWidget());
            dictPopover_->lookup(selected, QRect(posInOverlay - QPoint(24, 12), QSize(48, 24)), parentWidget()->rect());
        } else if (dictPopover_) {
            dictPopover_->hide();
        }
    }
    return QScrollArea::eventFilter(watched, event);
}

void CaptureTranslationView::showResult(TranslationService::ScreenshotResult result)
{
    text_ = std::move(result.text);
    const bool translated = result.error.isEmpty();
    const auto& languages = TranslationService::targetLanguages();
    const auto target = std::ranges::find(languages, result.target, &TranslationService::TargetLanguage::code);
    status_->setText(translated && target != languages.end() ? QStringLiteral("译为%1").arg(target->name) : result.error);
    settings_->setVisible(!translated && settings_->isEnabled());
    retry_->setVisible(!translated);
    sourceLanguage_->setVisible(result.needsSource);
    compare_->setVisible(translated && !text_.isEmpty());
    copy_->setVisible(!text_.isEmpty());
    copy_->setText(translated ? QStringLiteral("复制译文") : QStringLiteral("复制原文"));
    if (!translated || text_.isEmpty()) {
        hide();
        placeControls();
        return;
    }

    if (result.paragraphs.isEmpty()) {
        auto* text = new QPlainTextEdit(text_);
        text->setObjectName(QStringLiteral("captureTranslationPlainText"));
        text->setReadOnly(true);
        text->document()->setDocumentMargin(10);
        text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        text->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        text->installEventFilter(this);
        setWidgetResizable(true);
        setWidget(text);
    } else {
        auto* content = new QWidget;
        content->setObjectName(QStringLiteral("captureTranslationText"));
        content->setAutoFillBackground(false);
        const int width = qMax(1, selection_.width());
        int bottom = 0;
        for (const auto& paragraph : result.paragraphs) {
            const auto bounds = imageToView_.mapRect(paragraph.bounds);
            const auto lineHeight = qAbs(imageToView_.m22()) * paragraph.lineHeight;
            auto* label = new QLabel(paragraph.text, content);
            label->setObjectName(QStringLiteral("captureTranslationParagraph"));
            label->setTextFormat(Qt::PlainText);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
            label->setAutoFillBackground(true);
            label->setPalette(sampledParagraphPalette(label->palette(), image_,
                                                      paragraph.bounds.translated(region_.topLeft())));
            label->installEventFilter(this);
            label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            label->setWordWrap(true);
            auto font = label->font();
            font.setPixelSize(qBound(11, qRound(lineHeight * 1.1), 38));
            label->setFont(font);

            const int left = qBound(0, qRound(bounds.left()), width - 1);
            const int top = qMax(qRound(bounds.top()), bottom);
            const int span = qMin(width - left, qMax(72, qCeil(bounds.width()) + 20));
            const int height = qMax(label->heightForWidth(span), label->fontMetrics().height());
            label->setGeometry(left, top, span, height);
            bottom = top + height + 3;
        }
        content->resize(width, qMax(selection_.height(), bottom + 4));
        setWidgetResizable(false);
        setWidget(content);
    }
    show();
    raise();
    placeControls();
}

void CaptureTranslationView::placeControls()
{
    constexpr int gap = 6;
    controls_->adjustSize();
    const auto area = parentWidget()->rect();
    const auto size = controls_->size();
    const int lastTop = qMax(0, area.height() - size.height());
    const int below = selection_.y() + selection_.height() + gap;
    const int above = selection_.y() - size.height() - gap;
    const int x = qBound(0, selection_.right() + 1 - size.width(), qMax(0, area.width() - size.width()));
    controls_->move(x, qBound(0, below <= lastTop ? below : above, lastTop));
    controls_->show();
    controls_->raise();
}
