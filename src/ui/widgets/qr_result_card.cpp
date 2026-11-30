#include "qr_result_card.h"

#include "imaging/export_service.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

QrResultCard::QrResultCard(QWidget* parent)
    : QFrame(parent), selector_(new QComboBox(this)), text_(new QPlainTextEdit(this)),
      open_(new QPushButton(QStringLiteral("打开链接"), this))
{
    setObjectName(QStringLiteral("qrResultCard"));
    setAccessibleName(QStringLiteral("二维码识别结果"));
    selector_->setAccessibleName(QStringLiteral("选择二维码"));
    text_->setObjectName(QStringLiteral("qrResultText"));
    text_->setAccessibleName(QStringLiteral("二维码内容"));
    text_->setReadOnly(true);
    text_->setFixedHeight(72);
    auto* copy = new QPushButton(QStringLiteral("复制内容"), this);
    copy->setObjectName(QStringLiteral("qrCopyContent"));
    open_->setObjectName(QStringLiteral("qrOpenLink"));
    auto* actions = new QHBoxLayout;
    actions->addWidget(copy);
    actions->addWidget(open_);
    actions->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(selector_);
    layout->addWidget(text_);
    layout->addLayout(actions);
    connect(selector_, &QComboBox::currentIndexChanged, this, &QrResultCard::selectResult);
    connect(copy, &QPushButton::clicked, this, [this] {
        ExportService::copyText(results_[selector_->currentIndex()].text);
    });
    connect(open_, &QPushButton::clicked, this, [this] {
        const auto& result = results_[selector_->currentIndex()];
        if (result.isHttpUrl()) QDesktopServices::openUrl(result.httpUrl);
    });
    hide();
}

void QrResultCard::setResults(const QList<QrCodeResult>& results)
{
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
    } else {
        selectResult(0);
    }
}

void QrResultCard::selectResult(int index)
{
    const auto& result = results_[index];
    text_->setPlainText(result.text);
    open_->setVisible(result.isHttpUrl());
}
