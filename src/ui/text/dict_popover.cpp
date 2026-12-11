#include "dict_popover.h"

#include "imaging/export_service.h"
#include "translation_key.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

DictPopover::DictPopover(QWidget* parent)
    : PopoverBubble(parent, false, Surface::Card)
{
    setObjectName(QStringLiteral("dictPopover"));
    setMaximumWidth(280);

    auto* layout = new QVBoxLayout(contentWidget());
    layout->setContentsMargins(12, 8, 12, 10);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    wordLabel_ = new QLabel(contentWidget());
    wordLabel_->setObjectName(QStringLiteral("dictWord"));
    auto titleFont = wordLabel_->font();
    titleFont.setPixelSize(13);
    titleFont.setWeight(QFont::DemiBold);
    wordLabel_->setFont(titleFont);
    header->addWidget(wordLabel_, 1);

    copyButton_ = new QPushButton(QStringLiteral("复制"), contentWidget());
    copyButton_->setObjectName(QStringLiteral("dictCopy"));
    copyButton_->setFixedHeight(22);
    copyButton_->setEnabled(false);
    connect(copyButton_, &QPushButton::clicked, this, [this] {
        if (!meaning_.isEmpty()) ExportService::copyText(meaning_);
    });
    header->addWidget(copyButton_);
    layout->addLayout(header);

    meaningLabel_ = new QLabel(contentWidget());
    meaningLabel_->setObjectName(QStringLiteral("dictMeaning"));
    meaningLabel_->setWordWrap(true);
    layout->addWidget(meaningLabel_);
    hide();
}

void DictPopover::lookup(const QString& term, const QRect& anchor, const QRect& workArea)
{
    const QString trimmed = term.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > 64 || trimmed.contains(u'\n')) {
        hide();
        return;
    }
    term_ = trimmed;
    meaning_.clear();
    wordLabel_->setText(term_);
    meaningLabel_->setText(QStringLiteral("正在查询释义…"));
    copyButton_->setEnabled(false);
    for (auto* child : contentWidget()->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) child->show();
    placeForAnchor(anchor, workArea, true, kDefaultGap + 2);
    show();
    raise();

    const QString requestTerm = term_;
    const auto settings = TranslationService::loadSettings();
    const auto endpoint = settings.activeEndpoint();
    QPointer<DictPopover> guard(this);
    service_->requestQuick(settings, requestTerm, endpoint.isEmpty() ? QString{} : loadTranslationKey(endpoint),
        [guard, requestTerm, anchor, workArea](const QString& text, const QString& error) {
        if (!guard || guard->term_ != requestTerm || !guard->isVisible()) return;
        const QString cleaned = text.trimmed();
        if (!error.isEmpty() || cleaned.isEmpty()) {
            guard->meaningLabel_->setText(error.isEmpty() ? QStringLiteral("未找到词条释义。") : error);
            guard->copyButton_->setEnabled(false);
        } else {
            guard->meaning_ = cleaned;
            guard->meaningLabel_->setText(guard->meaning_);
            guard->copyButton_->setEnabled(true);
        }
        guard->placeForAnchor(anchor, workArea, true, kDefaultGap + 2);
    });
}
