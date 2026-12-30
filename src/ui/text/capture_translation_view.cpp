#include "capture_translation_view.h"
#include "capture_text_helpers.h"

#include "config/capture_preferences.h"
#include "dict_popover.h"
#include "imaging/export_service.h"
#include "settings/settings_controls.h"
#include "theme/theme_manager.h"
#include "translation_key.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextDocument>
#include <QtMath>

#include <algorithm>
#include <utility>

namespace {

class EraserCanvas final : public QWidget
{
public:
    struct Patch {
        QRect rect;
        QColor color;
    };

    explicit EraserCanvas(QWidget* parent = nullptr) : QWidget(parent)
    {
        setAutoFillBackground(false);
    }

    void addPatch(QRect rect, QColor color)
    {
        if (!rect.isEmpty() && color.isValid()) patches_.append({rect, color});
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (patches_.isEmpty()) return;
        QPainter painter(this);
        painter.setPen(Qt::NoPen);
        for (const auto& patch : patches_) {
            painter.fillRect(patch.rect, patch.color);
        }
    }

private:
    QList<Patch> patches_;
};

} // namespace

CaptureTranslationView::CaptureTranslationView(QWidget& overlay, ThemeManager& themes, QRect selection, QImage image,
                                               QRect region, QTransform imageToView, OcrEngine engine,
                                               std::function<void()> openSettings, const TextRecognition* cached)
    : QScrollArea(&overlay), themes_(themes), selection_(selection), image_(std::move(image)), region_(region), imageToView_(imageToView), engine_(engine),
      busyOverlay_(new CaptureTextHelpers::ScanOverlay(themes, selection, &overlay)),
      controls_(new QFrame(&overlay)), spinner_(new CaptureTextHelpers::BusySpinner(themes, controls_)),
      status_(new QLabel(controls_)),
      settings_(new QPushButton(QStringLiteral("前往设置"), controls_)), retry_(new QPushButton(QStringLiteral("重试"), controls_)),
      compare_(new QPushButton(QStringLiteral("对比原图"), controls_)), copy_(new QPushButton(QStringLiteral("复制译文"), controls_)),
      sourceLanguage_(new SettingsComboBox(controls_))
{
    if (cached && cached->error.isEmpty() && !cached->text.trimmed().isEmpty()) recognition_ = *cached;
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
    copyFeedback_ = new CaptureTextHelpers::CopyFeedback(*this, themes_, *copy_);
    auto* row = new QHBoxLayout(controls_);
    row->setContentsMargins(10, 5, 6, 5);
    row->setSpacing(5);
    row->addWidget(spinner_);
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
        copyFeedback_->trigger(QStringLiteral("已复制译文"));
    });
}

CaptureTranslationView::~CaptureTranslationView()
{
    if (dictPopover_) dictPopover_->deleteLater();
    delete busyOverlay_.data();
    delete controls_.data();
}

void CaptureTranslationView::setBusy(bool active)
{
    if (spinner_) {
        if (active) spinner_->start();
        else spinner_->stop();
    }
    if (busyOverlay_) {
        if (active) busyOverlay_->start();
        else busyOverlay_->stop();
    }
}

void CaptureTranslationView::start()
{
    hide();
    delete takeWidget();
    text_.clear();
    if (dictPopover_) dictPopover_->hide();
    if (copyFeedback_) copyFeedback_->reset();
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
        setBusy(false);
        status_->setText(configurationError);
        placeControls();
        return;
    }

    setBusy(true);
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
        service_->translateScreenshot(*recognition_, config, key, progress, completed, image_, region_);
    } else {
        service_->requestScreenshot(image_, region_, nativeOcrBackend(), engine_, config, key, progress, completed,
            [this](const TextRecognition& result) { recognition_ = result; });
    }
}

void CaptureTranslationView::clearSelection()
{
    if (dictPopover_) dictPopover_->hide();
    if (auto* plain = qobject_cast<QPlainTextEdit*>(widget())) {
        auto cursor = plain->textCursor();
        if (cursor.hasSelection()) {
            cursor.clearSelection();
            plain->setTextCursor(cursor);
        }
        return;
    }
    if (auto* content = widget()) {
        for (auto* label : content->findChildren<QLabel*>(QStringLiteral("captureTranslationParagraph"))) {
            if (label->hasSelectedText()) label->setSelection(0, 0);
        }
    }
}

void CaptureTranslationView::dismiss()
{
    service_.reset();
    recognition_.reset();
    image_ = {};
    setBusy(false);
    if (dictPopover_) dictPopover_->hide();
    if (copyFeedback_) copyFeedback_->reset();
    controls_->hide();
    hide();
}

bool CaptureTranslationView::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonRelease && CapturePreferences::current().dictionaryMode) {
        QString selected;
        QWidget* source = qobject_cast<QWidget*>(watched);
        if (auto* plain = qobject_cast<QPlainTextEdit*>(watched)) {
            selected = plain->textCursor().selectedText();
        } else if (auto* plain = qobject_cast<QPlainTextEdit*>(watched->parent()); plain && watched == plain->viewport()) {
            selected = plain->textCursor().selectedText();
        } else if (auto* label = qobject_cast<QLabel*>(watched)) {
            selected = label->selectedText();
        }
        if (source && parentWidget()) {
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
    setBusy(false);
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
        text->viewport()->installEventFilter(this);
        setWidgetResizable(true);
        setWidget(text);
    } else {
        auto* content = new EraserCanvas;
        content->setObjectName(QStringLiteral("captureTranslationText"));
        const int width = qMax(1, selection_.width());
        const QColor pageBg = OcrService::dominantBackground(image_, region_);
        QList<QRect> mapped;
        mapped.reserve(result.paragraphs.size());
        for (const auto& paragraph : result.paragraphs) {
            mapped.append(imageToView_.mapRect(paragraph.bounds).toAlignedRect());
        }
        QList<QRect> placed;
        placed.reserve(result.paragraphs.size());
        int maxBottom = 0;
        for (qsizetype i = 0; i < result.paragraphs.size(); ++i) {
            const auto& paragraph = result.paragraphs.at(i);
            const QRect& target = mapped.at(i);
            const auto lineHeight = qAbs(imageToView_.m22()) * paragraph.lineHeight;
            const auto style = OcrService::analyzeStyle(image_, paragraph, paragraph.bounds.translated(region_.topLeft()), pageBg);
            content->addPatch(target.adjusted(-3, -2, 3, 2), style.background);
            auto* label = new QLabel(content);
            label->setObjectName(QStringLiteral("captureTranslationParagraph"));
            const bool rich = OcrService::hasStyledMarkup(paragraph.text);
            if (rich) {
                label->setTextFormat(Qt::RichText);
                label->setText(OcrService::renderRichHtml(paragraph.text, style));
            } else {
                label->setTextFormat(Qt::PlainText);
                label->setText(paragraph.text);
            }
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
            label->setAutoFillBackground(true);
            CaptureTextHelpers::applyParagraphColors(*label, style);
            label->installEventFilter(this);
            label->setWordWrap(true);
            constexpr int padX = 2;
            label->setContentsMargins(padX, 0, padX, 0);

            const int left = qBound(0, target.left(), width - 1);
            const int baseTop = qMax(0, target.top());
            const int baseWidth = qBound(1, target.width(), width - left);
            const int baseHeight = qMax(1, target.height());

            // Keep same-row right-hand fields from being covered while allowing free space to expand.
            int maxSpan = width - left;
            for (qsizetype j = 0; j < mapped.size(); ++j) {
                if (j == i) continue;
                const QRect& other = mapped.at(j);
                const bool sameRow = other.top() < target.bottom() + 2 && other.bottom() > target.top() - 2;
                if (sameRow && other.left() > target.left()) {
                    maxSpan = qMin(maxSpan, qMax(baseWidth, other.left() - left - 6));
                }
            }

            const QFont baseFont = label->font();
            const auto measureHeight = [&](int px, int spanWidth) {
                label->setFont(CaptureTextHelpers::styledFont(baseFont, style, px));
                return qMax(label->heightForWidth(spanWidth), label->fontMetrics().height());
            };

            const int suggestedFont = qBound(10, qRound(lineHeight * 0.82), 36);
            constexpr int minFontSize = 10;
            int span = qMin(maxSpan, baseWidth + 8);
            int fontSize = suggestedFont;
            int textHeight = measureHeight(fontSize, span);
            if (textHeight > baseHeight + 4 && span < maxSpan) {
                const QString visibleText = rich ? OcrService::stripStyledMarkup(paragraph.text) : paragraph.text;
                const int ideal = label->fontMetrics().horizontalAdvance(visibleText) + padX * 2 + (rich ? 24 : 8);
                span = qBound(span, ideal, maxSpan);
                textHeight = measureHeight(fontSize, span);
            }
            while (textHeight > baseHeight + 4 && fontSize > minFontSize) {
                --fontSize;
                textHeight = measureHeight(fontSize, span);
            }
            const int height = qMax(textHeight, baseHeight);
            const bool singleLine = textHeight <= qRound(label->fontMetrics().height() * 1.35);
            const Qt::Alignment hAlign = CaptureTextHelpers::horizontalAlignment(style.alignment);
            label->setAlignment(hAlign | (singleLine ? Qt::AlignVCenter : Qt::AlignTop));

            // Only push down when colliding with an earlier block in the same horizontal span.
            int top = baseTop;
            bool adjusted = true;
            for (int pass = 0; adjusted && pass <= placed.size(); ++pass) {
                adjusted = false;
                for (const QRect& prev : placed) {
                    const bool xOverlap = prev.left() < left + span && prev.right() >= left;
                    const bool yOverlap = prev.top() < top + height && prev.bottom() >= top;
                    if (xOverlap && yOverlap && prev.top() <= baseTop + 4) {
                        top = prev.bottom() + 2;
                        adjusted = true;
                    }
                }
            }
            const QRect box(left, top, span, height);
            label->setGeometry(box);
            placed.append(box);
            maxBottom = qMax(maxBottom, box.bottom() + 1);
        }
        content->resize(width, qMax(selection_.height(), maxBottom + 4));
        setWidgetResizable(false);
        setWidget(content);
    }
    show();
    raise();
    placeControls();
}

void CaptureTranslationView::placeControls()
{
    controls_->adjustSize();
    auto* host = parentWidget();
    if (!host) return;
    const QRect panel = CaptureTextHelpers::placeSelectionControlsRect(*host, selection_, controls_->size());
    controls_->move(panel.topLeft());
    controls_->show();
    controls_->raise();
}
