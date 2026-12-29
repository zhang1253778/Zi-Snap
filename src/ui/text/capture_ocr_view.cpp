#include "capture_ocr_view.h"
#include "capture_text_helpers.h"
#include "common/ui_helpers.h"
#include "config/capture_preferences.h"
#include "dict_popover.h"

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
#include <QSignalBlocker>
#include <QTextDocument>
#include <QTextEdit>
#include <QtConcurrentRun>
#include <QtMath>

#include <algorithm>
#include <utility>

namespace {

constexpr int controlsGap = 8;
constexpr int minimumFontSize = 8;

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
    copyFeedback_ = new CaptureTextHelpers::CopyFeedback(*this, themes_, *copy_);
    connect(&themes_, &ThemeManager::themeChanged, this, &CaptureOcrView::refreshCompareIcon);
    refreshCompareIcon();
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
    const QColor pageBg = OcrService::dominantBackground(original_);
    for (const auto& paragraph : paragraphs) {
        QRect position = imageToView_.mapRect(paragraph.bounds).toAlignedRect()
                             .adjusted(-2, -1, 2, 1).intersected(bounds);
        if (position.width() <= 0 || position.height() <= 0) continue;
        auto* editor = makeEditor(paragraph.text, "captureOcrParagraph");
        editors_.append(editor);
        const auto style = OcrService::analyzeStyle(original_, paragraph, {}, pageBg);
        CaptureTextHelpers::applyParagraphColors(*editor, style);
        if (!style.styledMarkup.isEmpty()) {
            editor->setHtml(OcrService::renderRichHtml(style.styledMarkup, style));
        }
        editor->document()->setDocumentMargin(1);
        editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        editor->setGeometry(position);

        const QFont baseFont = editor->font();
        const int suggested = qBound(minimumFontSize, qRound(qAbs(imageToView_.m22()) * paragraph.lineHeight * 0.78), 44);
        auto* document = editor->document();
        document->setTextWidth(position.width());
        bool fits = false;
        for (int size = suggested; size >= minimumFontSize; --size) {
            editor->setFont(CaptureTextHelpers::styledFont(baseFont, style, size));
            if (document->size().height() <= position.height() && document->size().width() <= position.width()) {
                fits = true;
                break;
            }
        }
        if (!fits) {
            editor->setFont(CaptureTextHelpers::styledFont(baseFont, style, minimumFontSize));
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
    if (positioned && CapturePreferences::current().ocrReflow) mode_->setChecked(true);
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
    if (compare_->isChecked()) compare_->setChecked(false);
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
    auto* host = parentWidget();
    if (!host) return;
    const auto area = host->rect();
    const auto size = controls_->size();
    const int above = selection_.top() - controlsGap - size.height();
    const int below = selection_.bottom() + 1 + controlsGap;
    const bool fitsAbove = above >= area.top();
    const bool fitsBelow = below + size.height() <= area.bottom() + 1;

    // When hosted inside a tight window such as a pinned image, float the OCR controls
    // outside the window so they never cover the recognized text.
    if (!fitsAbove && !fitsBelow) {
        const QRect work = UiHelpers::screenWorkAreaFor(host);
        if (!work.isEmpty() && (area.width() < work.width() || area.height() < work.height())) {
            if (!controls_->isWindow()) {
                controls_->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
                controls_->setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
                controls_->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
            }
            const QRect globalSelection(host->mapToGlobal(selection_.topLeft()), selection_.size());
            const int gx = qBound(work.left(), globalSelection.right() + 1 - size.width(),
                                  qMax(work.left(), work.right() + 1 - size.width()));
            const int gAbove = globalSelection.top() - controlsGap - size.height();
            const int gBelow = globalSelection.bottom() + 1 + controlsGap;
            const int gy = gAbove >= work.top() ? gAbove
                         : gBelow + size.height() <= work.bottom() + 1 ? gBelow
                         : qBound(work.top(), gAbove, qMax(work.top(), work.bottom() + 1 - size.height()));
            setGeometry(selection_);
            result_->setGeometry(rect());
            controls_->move(gx, gy);
            controls_->show();
            controls_->raise();
            return;
        }
    }

    const QRect panel = CaptureTextHelpers::placeSelectionControlsRect(*host, selection_, size, controlsGap);
    const auto bounds = panel.united(selection_);
    setGeometry(bounds);
    result_->setGeometry(selection_.translated(-bounds.topLeft()));
    controls_->move(panel.topLeft() - bounds.topLeft());
    controls_->raise();
}

void CaptureOcrView::setComparing(bool enabled)
{
    if (enabled && dictPopover_) dictPopover_->hide();
    if (status_->isHidden()) result_->setVisible(!enabled);
    const QString label = enabled ? QStringLiteral("返回识别结果") : QStringLiteral("对比原图");
    compare_->setAccessibleName(label);
    compare_->setToolTip(label);
    refreshCompareIcon();
}

void CaptureOcrView::refreshCompareIcon()
{
    const auto role = compare_->isChecked() ? ThemeManager::IconRole::Confirm : ThemeManager::IconRole::Toolbar;
    compare_->setIcon(snowAirIcon(SnowAirIcon::Compare, 16, themes_.iconColor(role)));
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

void CaptureOcrView::clearSelection()
{
    dragStart_.reset();
    const QScopedValueRollback guard(syncingSelection_, true);
    for (auto* editor : editors_) {
        auto cursor = editor->textCursor();
        if (!cursor.hasSelection()) continue;
        cursor.clearSelection();
        editor->setTextCursor(cursor);
    }
    if (reflow_) {
        auto cursor = reflow_->textCursor();
        if (cursor.hasSelection()) {
            cursor.clearSelection();
            reflow_->setTextCursor(cursor);
        }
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
    if (selected && CapturePreferences::current().dictionaryMode && parentWidget()) {
        if (!dictPopover_) dictPopover_ = new DictPopover(parentWidget());
        dictPopover_->lookup(selectedText(), selection_, parentWidget()->rect());
    } else if (dictPopover_) {
        dictPopover_->hide();
    }
}

void CaptureOcrView::showCopyFeedback(bool selectionOnly)
{
    copyFeedback_->trigger(selectionOnly ? QStringLiteral("已复制选中文字") : QStringLiteral("已复制全部文字"));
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
        if (type == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton
            && (watched == this || watched == result_)) {
            clearSelection();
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

void CaptureOcrView::hideEvent(QHideEvent* event)
{
    if (controls_ && controls_->isWindow()) controls_->hide();
    {
        const QSignalBlocker block(compare_);
        compare_->setChecked(false);
    }
    setComparing(false);
    if (dictPopover_) dictPopover_->hide();
    if (copyFeedback_) copyFeedback_->reset();
    scanning_.stop();
    QWidget::hideEvent(event);
}

void CaptureOcrView::paintEvent(QPaintEvent*)
{
    if (scanning_.state() != QAbstractAnimation::Running) return;
    QPainter painter(this);
    CaptureTextHelpers::paintScanBeam(painter, result_->geometry(), scanning_.currentValue().toReal(),
                                      themes_.iconColor(ThemeManager::IconRole::Confirm));
}
