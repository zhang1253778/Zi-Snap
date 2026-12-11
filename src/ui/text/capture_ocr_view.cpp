#include "capture_ocr_view.h"
#include "config/capture_preferences.h"
#include "dict_popover.h"
#include "common/floating_tip.h"

#include "imaging/export_service.h"
#include "text/ocr_service.h"
#include "theme/theme_manager.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QtConcurrentRun>
#include <QtMath>

#include <algorithm>
#include <array>
#include <utility>

namespace {

constexpr int controlsGap = 6;
constexpr int minimumFontSize = 8;

QPalette paragraphPalette(QPalette palette, const QImage& image, QRectF bounds)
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
    palette.setColor(QPalette::Base, color);
    palette.setColor(QPalette::Text, qGray(color.rgb()) >= 145 ? Qt::black : Qt::white);
    return palette;
}

class OriginalPreview final : public QFrame
{
public:
    OriginalPreview(QWidget& overlay, const QImage& image, QRect selection) : QFrame(&overlay), image_(image)
    {
        setObjectName(QStringLiteral("captureOcrOriginal"));
        setAccessibleName(QStringLiteral("对比原图，拖动可移动"));
        setCursor(Qt::SizeAllCursor);
        const auto area = overlay.rect().adjusted(8, 8, -8, -8);
        auto size = selection.size();
        if (size.width() > area.width() || size.height() > area.height()) size.scale(area.size(), Qt::KeepAspectRatio);
        resize(size);
        const int left = selection.left() - controlsGap - width();
        const int right = selection.right() + 1 + controlsGap;
        const int centerY = selection.center().y() - height() / 2;
        if (left >= area.left()) moveWithin({left, centerY}, area);
        else if (right + width() <= area.right() + 1) moveWithin({right, centerY}, area);
        else moveWithin({selection.center().x() - width() / 2, selection.top() - controlsGap - height()}, area);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(rect(), image_);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) dragOffset_ = event->globalPosition().toPoint() - pos();
        else QFrame::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (event->buttons().testFlag(Qt::LeftButton)) {
            moveWithin(event->globalPosition().toPoint() - dragOffset_, parentWidget()->rect());
        }
    }

private:
    void moveWithin(QPoint position, QRect area)
    {
        move(qBound(area.left(), position.x(), area.right() + 1 - width()),
             qBound(area.top(), position.y(), area.bottom() + 1 - height()));
    }

    QImage image_;
    QPoint dragOffset_;
};

}

CaptureOcrView::CaptureOcrView(QWidget& overlay, ThemeManager& themes, QRect selection, QImage original,
                               QTransform imageToView, OcrEngine engine, const TextRecognition* cached,
                               const std::optional<QString>& draft)
    : QWidget(&overlay), themes_(themes), selection_(selection), original_(std::move(original)), imageToView_(imageToView), result_(new QWidget(this)),
      controls_(new QFrame(this)), status_(new QLabel(controls_)), mode_(new QPushButton(controls_)),
      compare_(new QPushButton(controls_)), copy_(new QPushButton(controls_))
{
    setObjectName(QStringLiteral("captureOcrView"));
    setAttribute(Qt::WA_NoMousePropagation);
    setCursor(Qt::ArrowCursor);
    installEventFilter(this);
    result_->installEventFilter(this);
    result_->setObjectName(QStringLiteral("captureOcrText"));
    result_->hide();
    controls_->setObjectName(QStringLiteral("captureOcrControls"));
    status_->setObjectName(QStringLiteral("captureOcrStatus"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->setMaximumWidth(qMin(340, overlay.width() / 2));
    mode_->setObjectName(QStringLiteral("toggleCaptureOcrReflow"));
    mode_->setCheckable(true);
    mode_->setMinimumSize(64, 28);
    compare_->setObjectName(QStringLiteral("compareCaptureOcr"));
    compare_->setCheckable(true);
    compare_->setAccessibleName(QStringLiteral("对比原图"));
    compare_->setToolTip(compare_->accessibleName());
    copy_->setObjectName(QStringLiteral("copyCaptureOcr"));
    copy_->setFocusPolicy(Qt::NoFocus);
    syncCopyAction();
    for (auto* button : {mode_, compare_, copy_}) {
        button->setCursor(Qt::PointingHandCursor);
    }
    for (auto* button : {compare_, copy_}) {
        button->setFixedSize(30, 28);
        button->setIconSize({17, 17});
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
    connect(&themes_, &ThemeManager::themeChanged, this, &CaptureOcrView::refreshCopyIcon);
    refreshCopyIcon();
    auto* row = new QHBoxLayout(controls_);
    row->setContentsMargins(4, 3, 4, 3);
    row->setSpacing(3);
    row->addWidget(status_);
    row->addWidget(mode_);
    row->addWidget(compare_);
    row->addWidget(copy_);
    mode_->hide();
    compare_->hide();
    copy_->hide();
    status_->setText(QStringLiteral("正在识别文字…"));
    placeControls();
    show();
    raise();

    connect(compare_, &QPushButton::toggled, this, &CaptureOcrView::setComparing);
    connect(mode_, &QPushButton::toggled, this, &CaptureOcrView::setReflow);
    connect(copy_, &QPushButton::clicked, this, [this] {
        const bool hadSelection = !selectedText().isEmpty();
        if (copyText()) showCopyFeedback(hadSelection);
    });
    if (cached) {
        showResult(*cached, draft);
        return;
    }
    scanning_.setStartValue(0.0);
    scanning_.setEndValue(1.0);
    scanning_.setDuration(360);
    scanning_.setLoopCount(-1);
    connect(&scanning_, &QVariantAnimation::valueChanged, this, [this] { update(); });
    scanning_.start();
    connect(&recognition_, &QFutureWatcher<TextRecognition>::finished, this, [this] {
        if (!isVisible()) return;
        const auto result = recognition_.result();
        showResult(result);
        emit recognitionReady(result);
    });
    recognition_.setFuture(QtConcurrent::run([image = original_, engine] {
        return OcrService(nativeOcrBackend()).recognize(image, engine);
    }));
}

QTextEdit* CaptureOcrView::makeEditor(const QString& text, const char* name, bool editable)
{
    auto* editor = new QTextEdit(result_);
    editor->setObjectName(QString::fromLatin1(name));
    editor->setReadOnly(!editable);
    editor->setAcceptRichText(false);
    editor->setPlainText(text);
    editor->setFrameShape(QFrame::NoFrame);
    editor->setContextMenuPolicy(Qt::NoContextMenu);
    editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor->installEventFilter(this);
    editor->viewport()->installEventFilter(this);
    connect(editor, &QTextEdit::selectionChanged, this, [this, editor] {
        if (syncingSelection_) return;
        const QScopedValueRollback guard(syncingSelection_, true);
        if (editor != reflow_ && editor->textCursor().hasSelection()) {
            for (auto* other : editors_) {
                if (other == editor || !other->textCursor().hasSelection()) continue;
                auto cursor = other->textCursor();
                cursor.clearSelection();
                other->setTextCursor(cursor);
            }
        }
        syncCopyAction();
    });
    return editor;
}

bool CaptureOcrView::placeParagraphs(const QList<OcrTextBlock>& paragraphs)
{
    if (paragraphs.isEmpty()) return false;
    const QRect bounds = result_->rect();
    for (const auto& paragraph : paragraphs) {
        QRect position = imageToView_.mapRect(paragraph.bounds).toAlignedRect()
                             .adjusted(-2, -1, 2, 1).intersected(bounds);
        if (position.width() <= 0 || position.height() <= 0) continue;
        auto* editor = makeEditor(paragraph.text, "captureOcrParagraph");
        editors_.append(editor);
        editor->setPalette(paragraphPalette(editor->palette(), original_, paragraph.bounds));
        editor->document()->setDocumentMargin(1);
        editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        editor->setGeometry(position);

        auto font = editor->font();
        const int suggested = qBound(minimumFontSize, qRound(qAbs(imageToView_.m22()) * paragraph.lineHeight * 0.78), 44);
        auto* document = editor->document();
        document->setTextWidth(position.width());
        bool fits = false;
        for (int size = suggested; size >= minimumFontSize; --size) {
            font.setPixelSize(size);
            editor->setFont(font);
            if (document->size().height() <= position.height() && document->size().width() <= position.width()) {
                fits = true;
                break;
            }
        }
        if (!fits) {
            font.setPixelSize(minimumFontSize);
            editor->setFont(font);
            const QSizeF docSize = document->size();
            const int needW = qMin(bounds.width(), qMax(position.width(), qCeil(docSize.width()) + 2));
            const int needH = qMin(bounds.height(), qMax(position.height(), qCeil(docSize.height()) + 2));
            const int left = qBound(bounds.left(), position.left(), qMax(bounds.left(), bounds.right() + 1 - needW));
            const int top = qBound(bounds.top(), position.top(), qMax(bounds.top(), bounds.bottom() + 1 - needH));
            position = QRect(left, top, needW, needH).intersected(bounds);
            document->setTextWidth(position.width());
            editor->setGeometry(position);
        }
    }
    return !editors_.isEmpty();
}

void CaptureOcrView::showResult(const TextRecognition& result, const std::optional<QString>& draft)
{
    scanning_.stop();
    update();
    text_ = result.text;
    if (!result.error.isEmpty() || text_.trimmed().isEmpty()) {
        status_->setText(result.error.isEmpty() ? QStringLiteral("未识别到文字。") : result.error);
        placeControls();
        return;
    }
    const bool positioned = placeParagraphs(OcrService::paragraphs(result.lines));
    reflow_ = makeEditor(draft.value_or(text_), "captureOcrPlainText", true);
    reflow_->setAccessibleName(QStringLiteral("可编辑的 OCR 文本"));
    reflow_->document()->setDocumentMargin(9);
    reflow_->setGeometry(result_->rect());
    reflow_->setVisible(!positioned);
    connect(reflow_, &QTextEdit::textChanged, this, &CaptureOcrView::syncCopyAction);
    mode_->setText(QStringLiteral("文本重排"));
    mode_->setVisible(positioned);
    if (positioned && CapturePreferences::load().ocrReflow) mode_->setChecked(true);
    status_->hide();
    compare_->show();
    copy_->show();
    result_->show();
    syncCopyAction();
    placeControls();
    controls_->show();
}

bool CaptureOcrView::showingReflow() const
{
    return reflow_ && !reflow_->isHidden();
}

void CaptureOcrView::setReflow(bool enabled)
{
    mode_->setText(enabled ? QStringLiteral("原位显示") : QStringLiteral("文本重排"));
    dragStart_.reset();
    for (auto* editor : editors_) editor->setVisible(!enabled);
    reflow_->setVisible(enabled);
    placeControls();
    controls_->show();
    if (enabled) reflow_->setFocus(Qt::OtherFocusReason);
    else editors_.first()->setFocus(Qt::OtherFocusReason);
    syncCopyAction();
}

std::optional<QString> CaptureOcrView::draft() const
{
    if (!reflow_) return {};
    const auto edited = reflow_->toPlainText();
    return edited != text_ ? std::optional(edited) : std::nullopt;
}

void CaptureOcrView::placeControls()
{
    controls_->adjustSize();
    const auto area = parentWidget()->rect();
    const auto size = controls_->size();
    const int above = selection_.top() - controlsGap - size.height();
    const int below = selection_.bottom() + 1 + controlsGap;
    const bool inside = status_->isHidden() && !showingReflow()
        && selection_.width() >= 2 * size.width() && selection_.height() >= 2 * size.height();
    const int x = qBound(area.left(), selection_.right() + 1 - size.width() - (inside ? controlsGap : 0),
                         qMax(area.left(), area.width() - size.width()));
    const int top = inside ? selection_.top() + controlsGap : above >= area.top() ? above : below;
    const int y = qBound(area.top(), top, qMax(area.top(), area.height() - size.height()));
    const QRect panel(QPoint(x, y), size);
    const auto bounds = panel.united(selection_);
    setGeometry(bounds);
    result_->setGeometry(selection_.translated(-bounds.topLeft()));
    controls_->move(panel.topLeft() - bounds.topLeft());
    controls_->raise();
}

void CaptureOcrView::setComparing(bool enabled)
{
    if (!enabled) {
        if (auto* preview = preview_.data()) {
            preview->hide();
            preview->deleteLater();
            preview_.clear();
        }
        return;
    }
    preview_ = new OriginalPreview(*parentWidget(), original_, selection_);
    preview_->show();
    preview_->raise();
}

CaptureOcrView::TextPoint CaptureOcrView::textPoint(QPoint global) const
{
    const auto closest = std::ranges::min_element(editors_, {}, [global](const QTextEdit* editor) {
        const auto view = editor->viewport();
        const auto point = view->mapFromGlobal(global);
        return std::pair{qAbs(point.y() - qBound(0, point.y(), view->height())),
                         qAbs(point.x() - qBound(0, point.x(), view->width()))};
    });
    const auto* editor = *closest;
    return {closest - editors_.begin(), editor->cursorForPosition(editor->viewport()->mapFromGlobal(global)).position()};
}

void CaptureOcrView::selectText(TextPoint from, TextPoint to)
{
    if (to < from) std::swap(from, to);
    const QScopedValueRollback guard(syncingSelection_, true);
    for (qsizetype block = 0; block < editors_.size(); ++block) {
        auto* editor = editors_.at(block);
        auto cursor = editor->textCursor();
        if (block >= from.block && block <= to.block) {
            cursor.setPosition(block == from.block ? from.offset : 0);
            cursor.setPosition(block == to.block ? to.offset : editor->document()->characterCount() - 1, QTextCursor::KeepAnchor);
        } else {
            cursor.clearSelection();
        }
        editor->setTextCursor(cursor);
    }
    syncCopyAction();
}

QString CaptureOcrView::selectedText() const
{
    if (showingReflow()) {
        auto selected = reflow_->textCursor().selectedText();
        return selected.replace(QChar::ParagraphSeparator, u'\n');
    }
    QStringList parts;
    for (const auto* editor : editors_) {
        const auto cursor = editor->textCursor();
        if (cursor.hasSelection()) parts.append(cursor.selectedText());
    }
    auto joined = parts.join(u'\n');
    joined.replace(QChar::ParagraphSeparator, u'\n');
    return joined;
}

void CaptureOcrView::syncCopyAction()
{
    const bool selected = showingReflow() ? reflow_->textCursor().hasSelection()
        : std::ranges::any_of(editors_, [](const QTextEdit* editor) { return editor->textCursor().hasSelection(); });
    copy_->setEnabled(showingReflow() ? !reflow_->toPlainText().isEmpty() : !editors_.isEmpty());
    copy_->setAccessibleName(selected ? QStringLiteral("复制选中文字") : QStringLiteral("复制全部文字"));
    copy_->setToolTip(copy_->accessibleName());
    if (selected && CapturePreferences::load().dictionaryMode && parentWidget()) {
        const QString term = selectedText().trimmed();
        if (!term.isEmpty() && term.size() <= 48 && !term.contains(u'\n')) {
            if (!dictPopover_) dictPopover_ = new DictPopover(parentWidget());
            dictPopover_->lookup(term, selection_, parentWidget()->rect());
        } else if (dictPopover_) {
            dictPopover_->hide();
        }
    } else if (dictPopover_) {
        dictPopover_->hide();
    }
}

void CaptureOcrView::refreshCopyIcon()
{
    const wchar_t glyph = copyConfirmed_ ? SnowAirIcon::CopyOk : SnowAirIcon::Copy;
    const auto role = copyConfirmed_ ? ThemeManager::IconRole::Confirm : ThemeManager::IconRole::Toolbar;
    copy_->setIcon(snowAirIcon(glyph, 16, themes_.iconColor(role)));
}

void CaptureOcrView::showCopyFeedback(bool selectionOnly)
{
    copyConfirmed_ = true;
    refreshCopyIcon();
    if (!copyTip_) {
        copyTip_ = new FloatingTip(window());
        copyTip_->setDelayMs(0);
    }
    copyTip_->showAbove(copy_, selectionOnly ? QStringLiteral("已复制选中文字") : QStringLiteral("已复制全部文字"));
    copyResetTimer_->start();
}

bool CaptureOcrView::copyText() const
{
    if (!reflow_) return false;
    const auto selected = selectedText();
    const auto text = selected.isEmpty() ? (showingReflow() ? reflow_->toPlainText() : text_) : selected;
    if (text.isEmpty()) return false;
    ExportService::copyText(text);
    return true;
}

bool CaptureOcrView::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool copy = key->matches(QKeySequence::Copy);
        const bool selectAll = !showingReflow() && editors_.size() > 1 && key->matches(QKeySequence::SelectAll);
        if (watched == reflow_ && event->type() == QEvent::ShortcutOverride
            && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter
                || key->matches(QKeySequence::Undo) || key->matches(QKeySequence::Redo))) {
            event->accept();
            return true;
        }
        if (copy || selectAll) {
            if (event->type() == QEvent::KeyPress) {
                if (copy) {
                    const bool hadSelection = !selectedText().isEmpty();
                    if (copyText()) showCopyFeedback(hadSelection);
                } else {
                    selectText({0, 0}, {editors_.size() - 1, editors_.last()->document()->characterCount() - 1});
                }
            }
            event->accept();
            return true;
        }
    }
    const auto type = event->type();
    if (type == QEvent::MouseButtonPress || type == QEvent::MouseMove
        || type == QEvent::MouseButtonRelease || type == QEvent::MouseButtonDblClick) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (type == QEvent::MouseButtonRelease && mouse->button() == Qt::RightButton) {
            emit dismissRequested();
            return true;
        }
        auto* editor = qobject_cast<QTextEdit*>(watched->parent());
        if (editor && watched == editor->viewport() && editors_.contains(editor)) {
            if (type == QEvent::MouseButtonDblClick && mouse->button() == Qt::LeftButton) {
                dragStart_.reset();
                emit finishRequested();
                return true;
            }
            if (editors_.size() > 1) {
                const auto global = mouse->globalPosition().toPoint();
                if (type == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton) {
                    editor->setFocus(Qt::MouseFocusReason);
                    dragStart_ = textPoint(global);
                    selectText(*dragStart_, *dragStart_);
                    return true;
                }
                if (dragStart_ && (type == QEvent::MouseMove || mouse->button() == Qt::LeftButton)) {
                    selectText(*dragStart_, textPoint(global));
                    if (type == QEvent::MouseButtonRelease) dragStart_.reset();
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void CaptureOcrView::enterEvent(QEnterEvent* event)
{
    controls_->show();
    QWidget::enterEvent(event);
}

void CaptureOcrView::leaveEvent(QEvent* event)
{
    if (status_->isHidden() && !showingReflow()) controls_->hide();
    QWidget::leaveEvent(event);
}

void CaptureOcrView::hideEvent(QHideEvent* event)
{
    setComparing(false);
    if (dictPopover_) dictPopover_->hide();
    if (copyTip_) copyTip_->hideFor();
    if (copyResetTimer_) copyResetTimer_->stop();
    copyConfirmed_ = false;
    scanning_.stop();
    QWidget::hideEvent(event);
}

void CaptureOcrView::paintEvent(QPaintEvent*)
{
    if (scanning_.state() != QAbstractAnimation::Running) return;
    const QRect region = result_->geometry();
    const qreal trail = qMin(100.0, region.height() * 0.45);
    const qreal headY = region.top() + (region.height() + trail) * scanning_.currentValue().toReal();
    const auto accent = themes_.iconColor(ThemeManager::IconRole::Confirm);
    QLinearGradient gradient(0, headY - trail, 0, headY);
    gradient.setColorAt(0.0, QColor(accent.red(), accent.green(), accent.blue(), 0));
    gradient.setColorAt(0.85, QColor(accent.red(), accent.green(), accent.blue(), 34));
    gradient.setColorAt(1.0, QColor(accent.red(), accent.green(), accent.blue(), 90));
    QPainter painter(this);
    painter.setClipRect(region);
    painter.fillRect(QRectF(region.left(), headY - trail, region.width(), trail), gradient);
}
