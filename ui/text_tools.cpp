#include "text_tools.h"
#include "config/capture_preferences.h"
#include "imaging/export_service.h"
#include "text/ocr_service.h"
#include "text/translation_service.h"

#include <QComboBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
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
            ExportService::copyText(source_->toPlainText());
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
        endpoint_ = new QLineEdit(TranslationService::savedEndpoint());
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
            ExportService::copyText(output_->toPlainText());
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
                const auto engine = QStringLiteral("识别引擎：%1").arg(result.engineName);
                status_->setText(result.text.isEmpty() ? QStringLiteral("没有识别到文字。\n") + engine : engine);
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
        ocr_.setFuture(QtConcurrent::run([image = image_, preference = CapturePreferences::load().ocrEngine] {
            return OcrService(nativeOcrBackend()).recognize(image, preference);
        }));
    }

    void requestTranslation(const QString& target, QPushButton* button)
    {
        const auto error = translation_.request(endpoint_->text(), source_->toPlainText(), target, key_->text(),
            [this, button](const QString& text, const QString& error) {
                button->setEnabled(true);
                if (error.isEmpty()) output_->setPlainText(text);
                status_->setText(error);
            });
        if (!error.isEmpty()) {
            status_->setText(error);
            return;
        }
        button->setEnabled(false);
        status_->setText(QStringLiteral("正在翻译…"));
    }

    QImage image_;
    QPlainTextEdit* source_;
    QPlainTextEdit* output_;
    QLineEdit* endpoint_;
    QLineEdit* key_;
    QLabel* status_;
    QPushButton* retry_ = nullptr;
    QFutureWatcher<TextRecognition> ocr_;
    TranslationService translation_;
};

} // namespace

void showTextTools(QImage image, bool showTranslation)
{
    (new TextToolsWindow(std::move(image), showTranslation))->show();
}
