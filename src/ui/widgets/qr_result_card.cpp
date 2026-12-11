#include "qr_result_card.h"

#include "imaging/export_service.h"
#include "theme/snowair_icons.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QVBoxLayout>

namespace {
constexpr int bubbleWidth = 280;
constexpr int bubblePadding = 10;
constexpr int bubbleRadius = 10;
constexpr int actionSize = 26;
constexpr int actionSpacing = 4;
constexpr int textMargin = 4;
constexpr int tipSize = 7;
constexpr int anchorGap = 4;
constexpr int linkDragDistance = 4;

bool movedFrom(QPointF start, QPointF current)
{
    const auto delta = current - start;
    return qAbs(delta.x()) > linkDragDistance || qAbs(delta.y()) > linkDragDistance;
}
} // namespace

class QrResultCard::TextView final : public QPlainTextEdit
{
public:
    using QPlainTextEdit::QPlainTextEdit;

    bool containsTextAt(QPointF position) const
    {
        const auto block = cursorForPosition(position.toPoint()).block();
        const auto offset = blockBoundingGeometry(block).topLeft() + contentOffset();
        const auto* layout = block.layout();
        for (int i = 0; i < layout->lineCount(); ++i) {
            if (layout->lineAt(i).naturalTextRect().contains(position - offset)) return true;
        }
        return false;
    }

    void setLinkHovered(bool hovered)
    {
        viewport()->setCursor(hovered ? Qt::PointingHandCursor : Qt::IBeamCursor);
        const auto selections = extraSelections();
        if (!hovered) {
            if (!selections.isEmpty()) setExtraSelections({});
            return;
        }
        const auto color = palette().color(QPalette::Link);
        if (!selections.isEmpty() && selections.front().format.foreground().color() == color) return;

        QTextEdit::ExtraSelection link;
        link.cursor = textCursor();
        link.cursor.select(QTextCursor::Document);
        link.format.setForeground(color);
        setExtraSelections({link});
    }
};

QrResultCard::QrResultCard(QWidget* parent, Presentation presentation)
    : QFrame(parent), presentation_(presentation), selector_(new QComboBox(this)), text_(new TextView(this)),
      copy_(new QPushButton(QStringLiteral("复制内容"), this)),
      open_(new QPushButton(QStringLiteral("打开链接"), this))
{
    setAccessibleName(QStringLiteral("二维码识别结果"));
    selector_->setAccessibleName(QStringLiteral("选择二维码"));
    text_->setObjectName(QStringLiteral("qrResultText"));
    text_->setAccessibleName(QStringLiteral("二维码内容"));
    text_->setReadOnly(true);
    text_->installEventFilter(this);
    copy_->setObjectName(QStringLiteral("qrCopyContent"));
    open_->setObjectName(QStringLiteral("qrOpenLink"));

    if (presentation_ == Presentation::Bubble) {
        setObjectName(QStringLiteral("qrResultBubble"));
        setCursor(Qt::ArrowCursor);
        text_->setContextMenuPolicy(Qt::NoContextMenu);
        selector_->hide();
        text_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        text_->document()->setDocumentMargin(textMargin);
        text_->viewport()->setMouseTracking(true);
        text_->viewport()->installEventFilter(this);
        auto* row = new QHBoxLayout(this);
        row->setSpacing(actionSpacing);
        row->addWidget(text_, 1);
        for (auto* action : {copy_, open_}) {
            action->setAccessibleName(action->text());
            action->setToolTip(action->text());
            action->setText({});
            action->setFixedSize(actionSize, actionSize);
            action->setIconSize(QSize(18, 18));
            action->setCursor(Qt::PointingHandCursor);
            row->addWidget(action, 0, Qt::AlignTop);
        }
        refreshIcons();
    } else {
        setObjectName(QStringLiteral("qrResultCard"));
        text_->setFixedHeight(72);
        auto* actions = new QHBoxLayout;
        actions->addWidget(copy_);
        actions->addWidget(open_);
        actions->addStretch();
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(selector_);
        layout->addWidget(text_);
        layout->addLayout(actions);
    }
    connect(selector_, &QComboBox::currentIndexChanged, this, &QrResultCard::selectResult);
    connect(copy_, &QPushButton::clicked, this, [this] { copyContent(); });
    connect(open_, &QPushButton::clicked, this, &QrResultCard::openLink);
    hide();
}

void QrResultCard::showAt(const QRect& anchor, const QrCodeResult& result)
{
    setResults({result});
    placeAt(anchor);
}

void QrResultCard::showStatusAt(const QRect& anchor, const QString& status)
{
    setResults({});
    text_->setPlainText(status);
    placeAt(anchor);
}

void QrResultCard::placeAt(const QRect& anchor)
{
    const QRect area = parentWidget()->rect().adjusted(anchorGap, anchorGap, -anchorGap, -anchorGap);
    setFixedWidth(qMin(bubbleWidth, area.width()));
    const int actions = int(!copy_->isHidden()) + int(!open_->isHidden());
    const int textWidth = qMax(1, width() - 2 * (bubblePadding + textMargin) - actions * (actionSize + actionSpacing));
    const auto metrics = text_->fontMetrics();
    const int textHeight = metrics.boundingRect(QRect(0, 0, textWidth, 0), Qt::TextWrapAnywhere, text_->toPlainText()).height();
    text_->setFixedHeight(qBound(actionSize, textHeight + 2 * textMargin, 3 * metrics.lineSpacing() + 2 * textMargin));
    layout()->setContentsMargins(bubblePadding, bubblePadding, bubblePadding, bubblePadding + tipSize);
    adjustSize();

    const int center = anchor.x() + anchor.width() / 2;
    const int x = qBound(area.x(), center - width() / 2, area.x() + area.width() - width());
    const int above = anchor.top() - anchorGap - height();
    const int below = anchor.y() + anchor.height() + anchorGap;
    tipBelow_ = above >= area.top();
    tipX_ = qBound(bubbleRadius + tipSize, center - x, width() - bubbleRadius - tipSize);
    if (!tipBelow_) {
        layout()->setContentsMargins(bubblePadding, bubblePadding + tipSize, bubblePadding, bubblePadding);
    }
    move(x, qBound(area.y(), tipBelow_ ? above : below, qMax(area.y(), area.y() + area.height() - height())));
    show();
    raise();
    update();
}

void QrResultCard::refreshIcons()
{
    const auto foreground = palette().color(QPalette::WindowText);
    copy_->setIcon(snowAirIcon(L'\ue647', 18, foreground));
    open_->setIcon(snowAirIcon(L'\ue67e', 18, foreground));
}

void QrResultCard::changeEvent(QEvent* event)
{
    QFrame::changeEvent(event);
    if (presentation_ == Presentation::Bubble && event->type() == QEvent::PaletteChange) refreshIcons();
}

QPainterPath QrResultCard::bubblePath() const
{
    QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (tipBelow_) body.setBottom(body.bottom() - tipSize);
    else body.setTop(body.top() + tipSize);
    const qreal edge = tipBelow_ ? body.bottom() : body.top();
    const qreal tip = edge + (tipBelow_ ? tipSize : -tipSize);
    const qreal inner = edge + (tipBelow_ ? -1 : 1);

    QPainterPath shape;
    shape.addRoundedRect(body, bubbleRadius, bubbleRadius);
    QPainterPath caret;
    caret.moveTo(tipX_ - tipSize, inner);
    caret.lineTo(tipX_, tip);
    caret.lineTo(tipX_ + tipSize, inner);
    caret.closeSubpath();
    return shape.united(caret);
}

void QrResultCard::paintEvent(QPaintEvent* event)
{
    if (presentation_ == Presentation::Inline) {
        QFrame::paintEvent(event);
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    auto fill = palette().color(QPalette::Base);
    fill.setAlpha(236);
    auto border = palette().color(QPalette::WindowText);
    border.setAlpha(48);
    painter.setBrush(fill);
    painter.setPen(QPen(border));
    painter.drawPath(bubblePath());
}

void QrResultCard::mousePressEvent(QMouseEvent* event)
{
    if (presentation_ == Presentation::Bubble && bubblePath().contains(event->position())) event->accept();
    else QFrame::mousePressEvent(event);
}

void QrResultCard::setResults(const QList<QrCodeResult>& results)
{
    linkPress_.reset();
    text_->setLinkHovered(false);
    results_ = results;
    const QSignalBlocker blocker(selector_);
    selector_->clear();
    for (qsizetype index = 0; index < results_.size(); ++index) {
        selector_->addItem(QStringLiteral("二维码 %1").arg(index + 1));
    }
    selector_->setVisible(results_.size() > 1);
    if (results_.isEmpty()) {
        hide();
        text_->clear();
        copy_->hide();
        open_->hide();
    } else {
        copy_->show();
        selectResult(0);
    }
}

bool QrResultCard::copyContent(bool allowSelection) const
{
    if (results_.isEmpty()) return false;
    auto text = results_.at(selector_->currentIndex()).text;
    if (allowSelection && text_->textCursor().hasSelection()) {
        text = text_->textCursor().selectedText();
        text.replace(QChar::ParagraphSeparator, u'\n');
    }
    ExportService::copyText(text);
    return true;
}

void QrResultCard::openLink() const
{
    if (results_.isEmpty()) return;
    const auto& result = results_.at(selector_->currentIndex());
    if (result.isHttpUrl()) QDesktopServices::openUrl(result.httpUrl);
}

void QrResultCard::trackLinkGesture(QEvent* event)
{
    switch (event->type()) {
    case QEvent::Hide:
    case QEvent::Leave:
        linkPress_.reset();
        text_->setLinkHovered(false);
        break;
    case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        linkPress_.reset();
        if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier
            && text_->containsTextAt(mouse->position())) linkPress_ = mouse->position();
        break;
    }
    case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (linkPress_ && movedFrom(*linkPress_, mouse->position())) linkPress_.reset();
        text_->setLinkHovered((!mouse->buttons() || linkPress_) && text_->containsTextAt(mouse->position()));
        break;
    }
    case QEvent::MouseButtonRelease: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) break;
        const bool overText = text_->containsTextAt(mouse->position());
        const bool open = linkPress_ && !movedFrom(*linkPress_, mouse->position())
            && !text_->textCursor().hasSelection() && overText;
        linkPress_.reset();
        text_->setLinkHovered(!mouse->buttons() && overText);
        if (open) openLink();
        break;
    }
    default:
        break;
    }
}

bool QrResultCard::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == text_ && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)
        && static_cast<QKeyEvent*>(event)->matches(QKeySequence::Copy)) {
        if (event->type() == QEvent::KeyPress) copyContent(true);
        event->accept();
        return true;
    }
    if (watched == text_->viewport() && !results_.isEmpty() && !open_->isHidden()) {
        trackLinkGesture(event);
    }
    return QFrame::eventFilter(watched, event);
}

void QrResultCard::selectResult(int index)
{
    const auto& result = results_[index];
    text_->setPlainText(result.text);
    open_->setVisible(result.isHttpUrl());
}
