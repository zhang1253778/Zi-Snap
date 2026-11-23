#include "text_tools.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <utility>

namespace {

class TextToolsWindow final : public QWidget
{
public:
    TextToolsWindow(QImage image, bool translating)
        : image_(std::move(image))
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName(QStringLiteral("textTools"));
        setWindowTitle(translating ? QStringLiteral("Zi-Snap · 翻译") : QStringLiteral("Zi-Snap · OCR 文字识别"));
        auto* layout = new QVBoxLayout(this);
        auto* split = new QSplitter;
        source_ = new QPlainTextEdit;
        source_->setObjectName(QStringLiteral("sourceText"));
        source_->setPlaceholderText(QStringLiteral("识别结果或要翻译的原文"));
        if (!image_.isNull()) {
            auto* picture = new QLabel;
            picture->setAlignment(Qt::AlignCenter);
            picture->setPixmap(QPixmap::fromImage(image_.scaled(440, 380, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
            split->addWidget(picture);
        }
        split->addWidget(source_);
        layout->addWidget(split, 1);
        auto* actions = new QHBoxLayout;
        auto* copy = new QPushButton(QStringLiteral("复制原文"));
        actions->addWidget(copy);
        connect(copy, &QPushButton::clicked, this, [this] {
            QApplication::clipboard()->setText(source_->toPlainText());
        });
        if (!image_.isNull()) {
            retry_ = new QPushButton(QStringLiteral("重新识别"));
            actions->addWidget(retry_);
            connect(retry_, &QPushButton::clicked, this, &TextToolsWindow::recognize);
        }
        actions->addStretch();
        layout->addLayout(actions);
        auto* translation = new QWidget;
        auto* form = new QFormLayout(translation);
        endpoint_ = new QLineEdit(QSettings().value(QStringLiteral("translation/endpoint")).toString());
        endpoint_->setPlaceholderText(QStringLiteral("https://服务地址/translate"));
        key_ = new QLineEdit;
        key_->setEchoMode(QLineEdit::Password);
        key_->setPlaceholderText(QStringLiteral("服务需要时输入"));
        auto* language = new QComboBox;
        for (const auto& pair : {std::pair{"中文", "zh"}, {"英语", "en"}, {"日语", "ja"}, {"韩语", "ko"},
                                 {"法语", "fr"}, {"德语", "de"}, {"西班牙语", "es"}}) {
            language->addItem(QString::fromUtf8(pair.first), QString::fromLatin1(pair.second));
        }
        form->addRow(QStringLiteral("LibreTranslate 接口"), endpoint_);
        form->addRow(QStringLiteral("API 密钥"), key_);
        form->addRow(QStringLiteral("目标语言"), language);
        output_ = new QPlainTextEdit;
        output_->setReadOnly(true);
        output_->setObjectName(QStringLiteral("translatedText"));
        output_->setPlaceholderText(QStringLiteral("翻译结果"));
        form->addRow(output_);
        auto* translate = new QPushButton(QStringLiteral("发送文字并翻译"));
        auto* copyTranslation = new QPushButton(QStringLiteral("复制译文"));
        form->addRow(translate, copyTranslation);
        auto* showTranslate = new QPushButton(QStringLiteral("翻译这段文字"));
        showTranslate->setCheckable(true);
        showTranslate->setChecked(translating);
        actions->addWidget(showTranslate);
        translation->setVisible(translating);
        connect(showTranslate, &QPushButton::toggled, translation, &QWidget::setVisible);
        connect(translate, &QPushButton::clicked, this, [this, translate, language] {
            requestTranslation(language->currentData().toString(), translate);
        });
        connect(copyTranslation, &QPushButton::clicked, this, [this] {
            QApplication::clipboard()->setText(output_->toPlainText());
        });
        layout->addWidget(translation, 1);
        status_ = new QLabel;
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        connect(&ocr_, &QFutureWatcher<TextRecognition>::finished, this, [this] {
            const auto result = ocr_.result();
            retry_->setEnabled(true);
            if (!result.error.isEmpty()) status_->setText(result.error);
            else {
                source_->setPlainText(result.text);
                status_->setText(result.text.isEmpty() ? QStringLiteral("没有识别到文字。") : QString{});
            }
        });
        resize(800, translating ? 690 : 480);
        if (!image_.isNull()) recognize();
    }

private:
    void recognize()
    {
        if (ocr_.isRunning()) return;
        retry_->setEnabled(false);
        status_->setText(QStringLiteral("正在识别文字…"));
        ocr_.setFuture(QtConcurrent::run(recognizeImageText, image_));
    }

    void requestTranslation(const QString& target, QPushButton* button)
    {
        const QUrl url(endpoint_->text().trimmed(), QUrl::StrictMode);
        const bool loopback = url.host() == QStringLiteral("localhost") || url.host() == QStringLiteral("127.0.0.1")
            || url.host() == QStringLiteral("::1");
        if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
            || (url.scheme() != QStringLiteral("https") && !(loopback && url.scheme() == QStringLiteral("http")))) {
            status_->setText(QStringLiteral("请输入 HTTPS 接口地址。本机服务也可以使用 HTTP。"));
            return;
        }
        const auto text = source_->toPlainText().trimmed();
        if (text.isEmpty()) {
            status_->setText(QStringLiteral("请输入或识别要翻译的文字。"));
            return;
        }
        QSettings().setValue(QStringLiteral("translation/endpoint"), url.toString());
        QJsonObject fields{{QStringLiteral("q"), text}, {QStringLiteral("source"), QStringLiteral("auto")},
                           {QStringLiteral("target"), target}, {QStringLiteral("format"), QStringLiteral("text")}};
        if (!key_->text().isEmpty()) fields.insert(QStringLiteral("api_key"), key_->text());
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        request.setTransferTimeout(15000);
        button->setEnabled(false);
        status_->setText(QStringLiteral("正在翻译…"));
        auto* reply = network_.post(request, QJsonDocument(fields).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply, button] {
            button->setEnabled(true);
            const auto payload = QJsonDocument::fromJson(reply->readAll()).object();
            const auto result = payload.value(QStringLiteral("translatedText"));
            if (reply->error() != QNetworkReply::NoError || !result.isString()) {
                status_->setText(QStringLiteral("翻译失败。请检查接口地址、密钥和服务状态。"));
            } else {
                output_->setPlainText(result.toString());
                status_->clear();
            }
            reply->deleteLater();
        });
    }

    QImage image_;
    QPlainTextEdit* source_;
    QPlainTextEdit* output_;
    QLineEdit* endpoint_;
    QLineEdit* key_;
    QLabel* status_;
    QPushButton* retry_ = nullptr;
    QFutureWatcher<TextRecognition> ocr_;
    QNetworkAccessManager network_;
};

} // namespace

void showTextTools(QImage image, bool showTranslation)
{
    (new TextToolsWindow(std::move(image), showTranslation))->show();
}
