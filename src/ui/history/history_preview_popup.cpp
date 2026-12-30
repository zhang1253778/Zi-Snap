#include "history_preview_popup.h"

#include "common/ui_helpers.h"
#include "history_entry_card.h"
#include "theme/theme_manager.h"

#include <QAbstractTextDocumentLayout>
#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <QtMath>

#include <utility>

namespace {

constexpr int previewGap = 10;
constexpr int previewMargin = 7;

} // namespace

HistoryPreviewPopup::HistoryPreviewPopup(QWidget* parent)
    : QFrame(parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput)
{
    setObjectName(QStringLiteral("historyPreview"));
    if (auto* themes = ThemeManager::active()) themes->attachScope(*this, ThemeManager::StyleScope::History);
    setAttribute(Qt::WA_ShowWithoutActivating);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(previewMargin, previewMargin, previewMargin, previewMargin);
    image_ = new QLabel(this);
    image_->setObjectName(QStringLiteral("historyPreviewImage"));
    layout->addWidget(image_);
    text_ = new QPlainTextEdit(this);
    text_->setObjectName(QStringLiteral("historyPreviewText"));
    text_->setReadOnly(true);
    text_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_->setFocusPolicy(Qt::NoFocus);
    text_->hide();
    layout->addWidget(text_);

    timer_.setSingleShot(true);
    timer_.setInterval(150);
    connect(&timer_, &QTimer::timeout, this, &HistoryPreviewPopup::load);
}

void HistoryPreviewPopup::schedule(QWidget& anchor, SavedCapture media, std::optional<ClipboardHistoryEntry> clipboard)
{
    if (media.kind == CaptureOutputKind::Recording) return;
    clear();
    hovered_ = &anchor;
    media_ = std::move(media);
    clipboard_ = std::move(clipboard);
    timer_.start();
}

void HistoryPreviewPopup::cancelIfAnchor(const QWidget& anchor)
{
    if (hovered_.data() == &anchor) clear();
}

void HistoryPreviewPopup::clear()
{
    ++request_;
    timer_.stop();
    hovered_.clear();
    clipboard_.reset();
    hide();
    text_->clear();
    image_->clear();
}

void HistoryPreviewPopup::load()
{
    const auto anchor = hovered_;
    if (!anchor) return;
    const auto request = request_;
    const auto area = UiHelpers::screenWorkAreaFor(anchor);
    const QSize limit = QSize(460, 340).boundedTo(area.size() - QSize(32, 32));
    const auto clip = clipboard_;
    const auto showText = [this, clip, area, limit](const QWidget& target) {
        image_->hide();
        const auto content = clip->hasFiles()
            ? clip->files.join(u'\n')
            : (clip->textTruncated ? clip->text + QChar(0x2026) : clip->text);
        text_->setPlainText(content);
        const auto metrics = text_->fontMetrics();
        const auto widestLine = metrics.horizontalAdvance(content.left(130));
        const int width = qMin(limit.width(), qBound(182, widestLine + 28, 410));
        text_->document()->setTextWidth(width - 12);
        const auto lines = text_->document()->documentLayout()->documentSize().height();
        const int height = qBound(48, qCeil(lines + 1) * metrics.lineSpacing() + 14, qMax(48, limit.height()));
        text_->setFixedSize(width, height);
        text_->show();
        place(target, area);
    };
    if (clip && !clip->isImage() && !clip->hasImageFiles()) {
        showText(*anchor);
        return;
    }
    auto* reader = new QFutureWatcher<QImage>(this);
    connect(reader, &QFutureWatcher<QImage>::finished, this, [this, reader, anchor, request, area, clip, showText] {
        const auto image = reader->result();
        reader->deleteLater();
        if (!anchor || request != request_) return;
        if (image.isNull()) {
            if (clip && clip->hasFiles()) showText(*anchor);
            return;
        }
        text_->hide();
        image_->setPixmap(QPixmap::fromImage(image));
        image_->show();
        place(*anchor, area);
    });
    const auto dpr = anchor->devicePixelRatioF();
    reader->setFuture(clip ? QtConcurrent::run(HistoryMedia::readClipboardImage, *clip, limit, dpr, false)
                           : QtConcurrent::run(HistoryMedia::readForDisplay, media_.kind, media_.path, limit, dpr));
}

void HistoryPreviewPopup::place(const QWidget& anchor, const QRect& area)
{
    adjustSize();
    const QRect rect(anchor.mapToGlobal(QPoint()), anchor.size());
    const int right = rect.right() + previewGap;
    const int left = rect.left() - previewGap - width();
    const int x = right + width() <= area.right() ? right : left;
    const int y = rect.center().y() - height() / 2;
    move(qBound(area.left(), x, qMax(area.left(), area.right() - width())),
         qBound(area.top(), y, qMax(area.top(), area.bottom() - height())));
    show();
}

void showClipboardDetailsDialog(QWidget& parent, const ClipboardHistoryEntry& entry)
{
    auto* dialog = new QDialog(&parent);
    dialog->setObjectName(QStringLiteral("clipboardDetails"));
    dialog->setWindowTitle(QStringLiteral("剪贴板 · %1").arg(entry.typeLabel()));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(dialog);
    if (entry.isImage()) {
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto* picture = new QLabel(QStringLiteral("正在加载…"));
        picture->setAlignment(Qt::AlignCenter);
        scroll->setWidget(picture);
        layout->addWidget(scroll);
        auto* reader = new QFutureWatcher<QImage>(dialog);
        QObject::connect(reader, &QFutureWatcher<QImage>::finished, dialog, [reader, picture] {
            const auto image = reader->result();
            if (image.isNull()) picture->setText(QStringLiteral("图片不可用"));
            else picture->setPixmap(QPixmap::fromImage(image));
            reader->deleteLater();
        });
        reader->setFuture(QtConcurrent::run(HistoryMedia::readClipboardImage, entry, QSize(1100, 800), parent.devicePixelRatioF(), false));
    } else {
        auto* text = new QPlainTextEdit(HistoryMedia::clipboardDetails(entry));
        text->setReadOnly(true);
        text->setObjectName(QStringLiteral("clipboardDetailText"));
        layout->addWidget(text);
    }
    dialog->resize(520, 360);
    dialog->open();
}
