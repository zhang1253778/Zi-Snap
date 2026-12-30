#include "support/ui_test_harness.h"
#include "support/qr_fixtures.h"
#include "capture/capture_media.h"
#include "../../src/internal/recording_backends.h"
#include "capture_recording.h"
#include "capture/capture_session.h"
#include "clipboard_monitor.h"
#include "config/capture_history.h"
#include "config/clipboard_history.h"
#include "editor/image_workspace.h"
#include "capture/long_capture.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "platform/ocr_backend.h"
#include "overlay/region_overlay.h"
#include "platform/screen_capture.h"
#include "settings/settings_window.h"
#include "text/quick_translation_session.h"
#include "text/text_tools.h"
#include "theme/theme_manager.h"
#include "text/translation_service.h"
#include "translation_key.h"
#include "vision/qrcode_service.h"
#include "text/dict_popover.h"
#include "common/floating_tip.h"
#include "common/popover_bubble.h"
#include "common/popup_menu.h"
#include "common/prop_slider.h"
#include "common/prop_slider.h"
#include "common/qr_result_card.h"
#include "settings/settings_controls.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDir>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHash>
#include <QImageReader>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyleHints>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QWheelEvent>
#include <QtEndian>

#include <algorithm>
#include <memory>
#include <utility>

namespace {

class OverlayTextTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

    void quickTranslationOpensInlineAndSendsOnEnter()
    {
        using Provider = TranslationService::Provider;
        const auto result = QStringLiteral("こんにちは！");
        TranslationFixture server(result);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        for (auto* item : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (item->text() == QStringLiteral("快捷翻译")) QTest::mouseClick(item, Qt::LeftButton);
        }
        auto* page = window.findChild<QWidget*>(QStringLiteral("quickTranslation"));
        QVERIFY(page && page->isVisible());
        auto* input = page->findChild<QPlainTextEdit*>(QStringLiteral("quickTranslationInput"));
        auto* source = page->findChild<QComboBox*>(QStringLiteral("quickSourceLanguage"));
        auto* target = page->findChild<QComboBox*>(QStringLiteral("quickTargetLanguage"));
        auto* serviceSettings = page->findChild<QPushButton*>(QStringLiteral("quickTranslationSettings"));
        QVERIFY(input && source && target && serviceSettings);
        QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget*>(input));
        QCOMPARE(source->currentData().toString(), QStringLiteral("auto"));
        QCOMPARE(target->currentData().toString(), QStringLiteral("auto"));

        serviceSettings->click();
        QVERIFY(!page->isVisible());
        auto* provider = window.findChild<QComboBox*>(QStringLiteral("translationProvider"));
        auto* endpoint = window.findChild<QLineEdit*>(QStringLiteral("translationEndpoint"));
        auto* apiKey = window.findChild<QLineEdit*>(QStringLiteral("translationApiKey"));
        auto* save = window.findChild<QPushButton*>(QStringLiteral("saveTranslationSettings"));
        QVERIFY(provider && provider->isVisible() && endpoint && apiKey && save);
        QVERIFY(!endpoint->isVisible() && !apiKey->isVisible());
        provider->setCurrentIndex(provider->findData(int(Provider::LibreTranslate)));
        QVERIFY(endpoint->isVisible() && apiKey->isVisible());
        endpoint->setText(server.endpoint());
        save->click();
        QCOMPARE(TranslationService::loadSettings().provider, Provider::LibreTranslate);

        window.selectTranslationPage();
        QVERIFY(page->isVisible());
        source->setCurrentIndex(source->findData(QStringLiteral("ja")));
        target->setCurrentIndex(target->findData(QStringLiteral("en")));
        auto* swap = page->findChild<QPushButton*>(QStringLiteral("quickSwapLanguages"));
        QVERIFY(swap && swap->isEnabled());
        swap->click();
        QCOMPARE(source->currentData().toString(), QStringLiteral("en"));
        QCOMPARE(target->currentData().toString(), QStringLiteral("ja"));

        input->setPlainText(QStringLiteral("Hello!"));
        QInputMethodEvent composition(QStringLiteral("ni"), {});
        QApplication::sendEvent(input, &composition);
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(!page->findChild<QLabel*>(QStringLiteral("quickOriginalBubble")));
        QInputMethodEvent committed;
        QApplication::sendEvent(input, &committed);
        input->setPlainText(QStringLiteral("Hello!"));
        input->moveCursor(QTextCursor::End);
        QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
        input->insertPlainText(QStringLiteral("Good morning."));
        const auto original = QStringLiteral("Hello!\nGood morning.");
        QCOMPARE(input->toPlainText(), original);
        QTest::keyClick(input, Qt::Key_Return);
        auto* outgoing = page->findChild<QLabel*>(QStringLiteral("quickOriginalBubble"));
        auto* incoming = page->findChild<QLabel*>(QStringLiteral("quickTranslationBubble"));
        QVERIFY(outgoing && incoming);
        QCOMPARE(outgoing->text(), original);
        QTRY_COMPARE(incoming->text(), result);
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(server.requests.first().value(QStringLiteral("source")).toString(), QStringLiteral("en"));
        QCOMPARE(server.requests.first().value(QStringLiteral("target")).toString(), QStringLiteral("ja"));
        QCOMPARE(server.requests.first().value(QStringLiteral("q")).toString(), original);
        QVERIFY(input->toPlainText().isEmpty());
        auto* copy = page->findChild<QPushButton*>(QStringLiteral("quickCopyTranslation"));
        QVERIFY(copy && copy->isVisible());
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), result);

        // Quick translation header hosts both manual new-session button and auto-new-session toggle;
        // dictionary mode toggle is removed from settings.
        QVERIFY(!window.findChild<QCheckBox*>(QStringLiteral("dictionaryMode")));
        auto* newSession = page->findChild<QPushButton*>(QStringLiteral("quickNewSession"));
        auto* autoNew = page->findChild<QCheckBox*>(QStringLiteral("quickTranslateNewSession"));
        QVERIFY(newSession && newSession->isEnabled() && autoNew && !autoNew->isChecked());
        newSession->click();
        QVERIFY(!page->findChild<QLabel*>(QStringLiteral("quickOriginalBubble")));
        QVERIFY(!newSession->isEnabled());
        autoNew->click();
        QVERIFY(autoNew->isChecked());
        QVERIFY(CapturePreferences::load().quickTranslateNewSession);
    }

    void testsAndSavesTheOpenAiConfiguration()
    {
        const QJsonObject message{{QStringLiteral("content"), QStringLiteral("你好，世界！")}};
        const QJsonObject choice{{QStringLiteral("message"), message}};
        TranslationFixture server(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}}, false,
                                  TranslationFixture::Format::OpenAI);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectTranslationSettings();
        auto* provider = window.findChild<QComboBox*>(QStringLiteral("translationProvider"));
        auto* endpoint = window.findChild<QLineEdit*>(QStringLiteral("openAiTranslationEndpoint"));
        auto* model = window.findChild<QLineEdit*>(QStringLiteral("openAiTranslationModel"));
        auto* key = window.findChild<QLineEdit*>(QStringLiteral("openAiTranslationApiKey"));
        auto* prompt = window.findChild<QPlainTextEdit*>(QStringLiteral("openAiTranslationPrompt"));
        auto* test = window.findChild<QPushButton*>(QStringLiteral("testOpenAiTranslation"));
        auto* save = window.findChild<QPushButton*>(QStringLiteral("saveTranslationSettings"));
        QVERIFY(provider && endpoint && model && key && prompt && test && save);
        QVERIFY(test->minimumHeight() >= 32 && save->minimumHeight() >= 32);
        QCOMPARE(save->property("buttonVariant").toString(), QStringLiteral("primary"));
        provider->setCurrentIndex(provider->findData(int(TranslationService::Provider::OpenAI)));
        QVERIFY(test->isVisible() && prompt->isVisible());
        const auto url = server.endpoint().replace(QStringLiteral("/translate"), QStringLiteral("/v1/chat/completions"));
        endpoint->setText(url);
        model->setText(QStringLiteral("local-model"));
        key->setText(QStringLiteral("fixture-secret"));
        key->setModified(true);
        prompt->setPlainText(QStringLiteral("保留专有名词"));
        test->click();
        QTRY_COMPARE(server.requests.size(), 1);
        QTRY_VERIFY(test->isEnabled());
        QCOMPARE(server.requests.first().value(QStringLiteral("model")).toString(), model->text());
        QVERIFY(server.headers.first().startsWith("POST /v1/chat/completions "));
        QVERIFY(server.headers.first().toLower().contains("authorization: bearer fixture-secret"));
        const auto messages = server.requests.first().value(QStringLiteral("messages")).toArray();
        QVERIFY(messages.at(0).toObject().value(QStringLiteral("content")).toString().contains(prompt->toPlainText()));
        QCOMPARE(messages.at(1).toObject().value(QStringLiteral("content")).toString(), QStringLiteral("Hello, world!"));
        save->click();
        const auto saved = TranslationService::loadSettings();
        QCOMPARE(saved.activeEndpoint(), url);
        QCOMPARE(saved.model, model->text());
        QCOMPARE(saved.prompt, prompt->toPlainText());
        QCOMPARE(loadTranslationKey(url), QStringLiteral("fixture-secret"));
        const QSettings preferences;
        for (const auto& entry : preferences.allKeys()) {
            QVERIFY(!preferences.value(entry).toString().contains(QStringLiteral("fixture-secret")));
        }

        auto* advToggle = window.findChild<QPushButton*>(QStringLiteral("openAiAdvancedToggle"));
        auto* advPanel = window.findChild<QWidget*>(QStringLiteral("openAiAdvancedOptions"));
        auto* advSummary = window.findChild<QLabel*>(QStringLiteral("openAiAdvancedSummary"));
        auto* thinking = window.findChild<QComboBox*>(QStringLiteral("openAiThinkingMode"));
        auto* tempSlider = window.findChild<PropSlider*>(QStringLiteral("openAiTemperature"));
        auto* streamBox = window.findChild<QCheckBox*>(QStringLiteral("openAiStreamEnabled"));
        QVERIFY(advToggle && advPanel && advSummary && thinking && tempSlider && streamBox);
        QVERIFY(!advPanel->isVisible());
        QVERIFY(advSummary->text().contains(QStringLiteral("0.3")));
        advToggle->click();
        QVERIFY(advPanel->isVisible());
        thinking->setCurrentIndex(thinking->findData(int(TranslationService::ThinkingMode::On)));
        tempSlider->setValue(8);
        streamBox->setChecked(true);
        QVERIFY(advSummary->text().contains(QStringLiteral("0.8")));
        QVERIFY(advSummary->text().contains(QStringLiteral("开")));
        save->click();
        const auto savedAdv = TranslationService::loadSettings();
        QCOMPARE(savedAdv.thinkingMode, TranslationService::ThinkingMode::On);
        QCOMPARE(savedAdv.temperature, 0.8);
        QCOMPARE(savedAdv.stream, true);
    }

    void showsTheActualTargetForAutomaticScreenshotTranslation_data()
    {
        QTest::addColumn<QString>("savedTarget");
        QTest::newRow("automatic target") << QStringLiteral("auto");
        QTest::newRow("saved Chinese target") << QStringLiteral("zh");
    }

    void showsTheActualTargetForAutomaticScreenshotTranslation()
    {
        QFETCH(QString, savedTarget);
        TranslationFixture server(QStringLiteral("Keep the preview window open."));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QVERIFY(TranslationService::saveSettings({.endpoint = server.endpoint(), .target = savedTarget,
            .provider = TranslationService::Provider::LibreTranslate}));
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult = {.text = QStringLiteral("保持预览窗口打开。")};
        }
        startCapture({}, {}, 2);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) { QFAIL("Translation left the capture overlay"); });
        overlay_->selectRegion(QRect(70, 55, 280, 200));
        clickTool(QStringLiteral("截图翻译"));
        auto* status = overlay_->findChild<QLabel*>(QStringLiteral("captureTranslationStatus"));
        QVERIFY(status);
        QTRY_COMPARE(status->text(), QStringLiteral("译为英语"));
        auto* controls = overlay_->findChild<QFrame*>(QStringLiteral("captureTranslationControls"));
        QVERIFY(controls && controls->isVisible());
        QVERIFY2(controls->geometry().bottom() < 55, "Translation controls must sit above and outside the selection");
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(server.requests.first().value(QStringLiteral("target")).toString(), QStringLiteral("en"));
        QVERIFY(server.requests.first().value(QStringLiteral("source")).toString().startsWith(QStringLiteral("zh")));
    }

    void translatesScreenshotInTheSelection_data()
    {
        QTest::addColumn<bool>("positioned");
        QTest::addColumn<bool>("malformed");
        QTest::addColumn<bool>("dark");
        QTest::newRow("paragraphs") << true << false << false;
        QTest::newRow("scrollable text") << false << false << false;
        QTest::newRow("malformed response keeps OCR in light mode") << true << true << false;
        QTest::newRow("malformed response keeps OCR in dark mode") << true << true << true;
    }

    void translatesScreenshotInTheSelection()
    {
        QFETCH(bool, positioned);
        QFETCH(bool, malformed);
        QFETCH(bool, dark);
        const auto restoreTheme = qScopeGuard([this] { themes_.setPreference(Qt::ColorScheme::Light); });
        themes_.setPreference(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        const auto original = QStringLiteral("Heading\nFirst line\nsecond line");
        const auto scrollable = QStringLiteral("这是一段可以滚动的译文。\n").repeated(55);
        const QJsonArray translations{QStringLiteral("标题"), QStringLiteral("第一行和第二行")};
        TranslationFixture server(positioned ? QJsonValue(malformed ? QJsonArray{QStringLiteral("标题")} : translations)
                                             : QJsonValue(scrollable));
        QVERIFY(server.listen(QHostAddress::LocalHost));

        SettingsWindow settings(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        settings.selectTranslationSettings();
        using Provider = TranslationService::Provider;
        auto* provider = settings.findChild<QComboBox*>(QStringLiteral("translationProvider"));
        auto* endpoint = settings.findChild<QLineEdit*>(QStringLiteral("translationEndpoint"));
        auto* apiKey = settings.findChild<QLineEdit*>(QStringLiteral("translationApiKey"));
        auto* target = settings.findChild<QComboBox*>(QStringLiteral("translationDefaultLanguage"));
        auto* save = settings.findChild<QPushButton*>(QStringLiteral("saveTranslationSettings"));
        QVERIFY(provider && endpoint && apiKey && target && save);
        QCOMPARE(provider->currentData().toInt(), int(Provider::Online));
        provider->setCurrentIndex(provider->findData(int(Provider::LibreTranslate)));
        endpoint->setText(server.endpoint());
        apiKey->setText(QStringLiteral("fixture-key"));
        apiKey->setModified(true);
        QCOMPARE(apiKey->echoMode(), QLineEdit::Password);
        target->setCurrentIndex(target->findData(QStringLiteral("ja")));
        save->click();
        QCOMPARE(TranslationService::loadSettings().endpoint, server.endpoint());
        QCOMPARE(TranslationService::loadSettings().target, QStringLiteral("ja"));
        QCOMPARE(TranslationService::loadSettings().provider, Provider::LibreTranslate);

        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = original;
            if (positioned) recognitionResult.lines = {{QStringLiteral("Heading"), QRectF(40, 40, 230, 42)},
                {QStringLiteral("First line"), QRectF(40, 120, 250, 28)},
                {QStringLiteral("second line"), QRectF(40, 153, 200, 28)}};
        }
        CapturePreferences preferences;
        preferences.screenshotCornerRadius = 18;
        const QRect region(70, 55, 280, 200);
        QImage screenshot(QApplication::primaryScreen()->size() * 2, QImage::Format_RGB32);
        screenshot.setDevicePixelRatio(2);
        screenshot.fill(Qt::white);
        QPainter painter(&screenshot);
        painter.setPen(Qt::black);
        painter.drawText(region.adjusted(24, 24, -24, -24), original);
        painter.end();
        showOverlay(screenshot, preferences);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) { QFAIL("Translation left the capture overlay"); });
        overlay_->selectRegion(region);
        const auto interior = region.adjusted(15, 15, -15, -15);
        const auto originalPixels = overlay_->grab(interior).toImage();
        clickTool(QStringLiteral("截图翻译"));
        auto* layer = overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView"));
        QVERIFY(layer);
        auto* copy = overlay_->findChild<QPushButton*>(QStringLiteral("copyCaptureTranslation"));
        auto* compare = overlay_->findChild<QPushButton*>(QStringLiteral("compareCaptureTranslation"));
        QVERIFY(copy && compare);
        QTRY_VERIFY(copy->isVisible());
        QCOMPARE(layer->isVisible(), !malformed);
        QCOMPARE(layer->geometry(), region.adjusted(3, 3, -3, -3));
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(server.requests.first().value(QStringLiteral("target")).toString(), QStringLiteral("ja"));
        QCOMPARE(server.requests.first().value(QStringLiteral("api_key")).toString(), QStringLiteral("fixture-key"));
        const QJsonArray input{QStringLiteral("Heading"), QStringLiteral("First line second line")};
        QCOMPARE(server.requests.first().value(QStringLiteral("q")), positioned ? QJsonValue(input) : QJsonValue(original));
        {
            const QMutexLocker lock(&ocrMutex);
            QCOMPARE(recognizedImage.size(), region.size() * 2);
            QCOMPARE(recognizedImage.pixelColor(0, 0).alpha(), 255);
        }

        const bool layoutPreserved = positioned && !malformed;
        if (layoutPreserved) {
            const auto paragraphs = layer->findChildren<QLabel*>(QStringLiteral("captureTranslationParagraph"));
            QCOMPARE(paragraphs.size(), 2);
            QCOMPARE(paragraphs[0]->text(), translations[0].toString());
            QCOMPARE(paragraphs[1]->text(), translations[1].toString());
            QCOMPARE(paragraphs[0]->pos(), QPoint(17, 17));
            QCOMPARE(paragraphs[1]->pos(), QPoint(17, 57));
        } else if (malformed) {
            QVERIFY(!layer->widget());
            QVERIFY(!compare->isVisible());
            QCOMPARE(overlay_->grab(interior).toImage(), originalPixels);
            QCOMPARE(copy->text(), QStringLiteral("复制原文"));
            auto* retry = overlay_->findChild<QPushButton*>(QStringLiteral("retryCaptureTranslation"));
            QVERIFY(retry && retry->isVisible());
            {
                const QMutexLocker lock(&ocrMutex);
                recognizedImage = {};
            }
            retry->click();
            QTRY_COMPARE(server.requests.size(), 2);
            QTRY_VERIFY(copy->isVisible());
            QVERIFY(!layer->isVisible());
            {
                const QMutexLocker lock(&ocrMutex);
                QVERIFY(recognizedImage.isNull());
            }
        } else {
            auto* text = layer->findChild<QPlainTextEdit*>(QStringLiteral("captureTranslationPlainText"));
            QVERIFY(text);
            QCOMPARE(text->toPlainText(), scrollable);
            QTRY_VERIFY(text->verticalScrollBar()->maximum() > 0);
        }

        if (!malformed) {
            compare->click();
            QVERIFY(!layer->isVisible() && overlay_->isVisible());
            compare->click();
            QVERIFY(layer->isVisible());
        }
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        copy->click();
        const auto expected = layoutPreserved ? QStringLiteral("标题\n\n第一行和第二行") : malformed ? original : scrollable;
        QCOMPARE(QApplication::clipboard()->text(), expected);

        QTest::keyClick(copy, Qt::Key_Escape);
        QVERIFY(overlay_ && overlay_->isVisible());
        QTRY_VERIFY(!overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView")));
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QApplication::clipboard()->image().size(), region.size() * 2);
    }

    void alignsMultiColumnScreenshotTranslationsAndShowsBusyAnimation()
    {
        const QJsonArray translations{QStringLiteral("Auto-snap windows"), QStringLiteral("Detect UI controls"),
                                      QStringLiteral("Capture action"), QStringLiteral("Cancel confirm")};
        TranslationFixture server{QJsonValue(translations)};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QVERIFY(TranslationService::saveSettings({.endpoint = server.endpoint(), .target = QStringLiteral("en"),
            .provider = TranslationService::Provider::LibreTranslate}));
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = QStringLiteral("自动框选窗口\n识别窗口控件\n截图完成执行\n取消截图确认");
            recognitionResult.lines = {
                {QStringLiteral("自动框选窗口"), QRectF(40, 40, 140, 32)},
                {QStringLiteral("识别窗口控件"), QRectF(300, 40, 140, 32)},
                {QStringLiteral("截图完成执行"), QRectF(40, 120, 140, 32)},
                {QStringLiteral("取消截图确认"), QRectF(300, 120, 140, 32)},
            };
        }
        const QRect region(60, 50, 320, 160);
        QImage screenshot(QApplication::primaryScreen()->size() * 2, QImage::Format_RGB32);
        screenshot.setDevicePixelRatio(2);
        screenshot.fill(Qt::white);
        showOverlay(screenshot);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {});
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("截图翻译"));
        auto* layer = overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView"));
        auto* scanOverlay = overlay_->findChild<QWidget*>(QStringLiteral("captureScanOverlay"));
        auto* spinner = overlay_->findChild<QWidget*>(QStringLiteral("captureBusySpinner"));
        auto* copy = overlay_->findChild<QPushButton*>(QStringLiteral("copyCaptureTranslation"));
        QVERIFY(layer && scanOverlay && spinner && copy);
        QTRY_VERIFY(copy->isVisible());
        QVERIFY(!scanOverlay->isVisible());
        QVERIFY(!spinner->isVisible());
        const auto paragraphs = layer->findChildren<QLabel*>(QStringLiteral("captureTranslationParagraph"));
        QCOMPARE(paragraphs.size(), 4);
        QCOMPARE(paragraphs[0]->pos().y(), paragraphs[1]->pos().y());
        QVERIFY(paragraphs[0]->geometry().right() < paragraphs[1]->geometry().left());
        QCOMPARE(paragraphs[2]->pos().y(), paragraphs[3]->pos().y());
        QVERIFY(paragraphs[2]->geometry().right() < paragraphs[3]->geometry().left());
    }

    void recognizesScreenshotInTheSelection_data()
    {
        QTest::addColumn<bool>("positioned");
        QTest::newRow("with paragraph positions") << true;
        QTest::newRow("scrollable fallback") << false;
    }

    void recognizesScreenshotInTheSelection()
    {
        QFETCH(bool, positioned);
        const QString first = QStringLiteral("Save this document");
        const QString second = QStringLiteral("第二段文字");
        const QString full = positioned ? first + u'\n' + second : (first + u'\n').repeated(55);
        {
            const QMutexLocker lock(&ocrMutex);
            recognizedImage = {};
            recognitionResult.text = full;
            if (positioned) {
                recognitionResult.lines = {{first, QRectF(40, 40, 350, 46)},
                                           {second, QRectF(40, 140, 250, 42)}};
            }
        }
        const QRect region(70, 55, 290, 200);
        CapturePreferences preferences;
        preferences.screenshotCornerRadius = 18;
        auto& screen = *QApplication::primaryScreen();
        QImage original(screen.size() * 2, QImage::Format_RGB32);
        original.fill(QColor("#f6eee5"));
        original.setDevicePixelRatio(2);
        showOverlay(original, preferences);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) { QFAIL("OCR left the capture overlay"); });
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("矩形"));
        QTest::mousePress(overlay_, Qt::LeftButton, {}, region.topLeft() + QPoint(30, 32));
        QTest::mouseMove(overlay_, region.topLeft() + QPoint(110, 58));
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, region.topLeft() + QPoint(110, 58));
        QVERIFY(toolButton(QStringLiteral("撤销"))->isEnabled());
        clickTool(QStringLiteral("OCR 文字识别"));
        QVERIFY(!windowNamed(QStringLiteral("textTools")));
        auto* view = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(view);
        auto* layer = view->findChild<QWidget*>(QStringLiteral("captureOcrText"));
        QTRY_VERIFY(layer && layer->isVisible());
        QCOMPARE(layer->mapTo(overlay_, QPoint()), region.topLeft() + QPoint(3, 3));
        QCOMPARE(layer->size(), region.adjusted(3, 3, -3, -3).size());
        {
            const QMutexLocker lock(&ocrMutex);
            QCOMPARE(recognizedImage, original.copy(QRect(region.topLeft() * 2, region.size() * 2)));
        }
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);

        QTextEdit* editor;
        if (positioned) {
            const auto blocks = layer->findChildren<QTextEdit*>(QStringLiteral("captureOcrParagraph"));
            QCOMPARE(blocks.size(), 2);
            editor = blocks.first();
            QCOMPARE(blocks.last()->toPlainText(), second);
            QCOMPARE(editor->toPlainText(), first);
            QCOMPARE(editor->pos(), QPoint(15, 16));
        } else {
            editor = layer->findChild<QTextEdit*>(QStringLiteral("captureOcrPlainText"));
            QVERIFY(editor);
            QVERIFY(!editor->isReadOnly());
            QCOMPARE(editor->toPlainText(), full);
            QTRY_VERIFY(editor->verticalScrollBar()->maximum() > 0);
        }

        auto* compare = view->findChild<QPushButton*>(QStringLiteral("compareCaptureOcr"));
        auto* copy = view->findChild<QPushButton*>(QStringLiteral("copyCaptureOcr"));
        QVERIFY(compare && copy);
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), full);
        auto cursor = editor->textCursor();
        cursor.setPosition(0);
        cursor.setPosition(4, QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Save"));
        editor->setFocus();
        QApplication::clipboard()->setText(clipboardText);
        const auto copyShortcut = QKeySequence(QKeySequence::Copy)[0];
        QTest::keyClick(editor, copyShortcut.key(), copyShortcut.keyboardModifiers());
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Save"));
        if (positioned) {
            const auto blocks = layer->findChildren<QTextEdit*>(QStringLiteral("captureOcrParagraph"));
            const auto character = [](QTextEdit& box, int offset) {
                QTextCursor cursor(box.document());
                cursor.setPosition(offset);
                return box.cursorRect(cursor).center();
            };
            auto* viewport = editor->viewport();
            const auto anchor = character(*editor, 5);
            const auto target = viewport->mapFromGlobal(blocks.last()->viewport()->mapToGlobal(character(*blocks.last(), 3)));
            drag(viewport, anchor, target);
            QTest::keyClick(editor, copyShortcut.key(), copyShortcut.keyboardModifiers());
            QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("this document\n第二段"));
            const auto selectAll = QKeySequence(QKeySequence::SelectAll)[0];
            QTest::keyClick(editor, selectAll.key(), selectAll.keyboardModifiers());
            copy->click();
            QCOMPARE(QApplication::clipboard()->text(), full);
            QCOMPARE(editor->palette().color(QPalette::Base), original.pixelColor(0, 0));
        }
        compare->click();
        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrOriginal")));
        QVERIFY(compare->isChecked() && !layer->isVisible());
        QVERIFY(view->findChild<QFrame*>(QStringLiteral("captureOcrControls"))->isVisible());
        compare->click();
        QVERIFY(!compare->isChecked() && layer->isVisible());

        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_Escape);
        QVERIFY(overlay_ && overlay_->isVisible());
        QTRY_VERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView")));
        QVERIFY(toolButton(QStringLiteral("撤销"))->isEnabled());
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
        QVERIFY(savedCaptures().isEmpty());

        {
            const QMutexLocker lock(&ocrMutex);
            recognizedImage = {};
            recognitionResult = {.text = QStringLiteral("A different result")};
        }
        QTest::keyClick(overlay_, Qt::Key_W);
        auto* reopened = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(reopened && reopened->findChild<QWidget*>(QStringLiteral("captureOcrText"))->isVisible());
        reopened->findChild<QPushButton*>(QStringLiteral("copyCaptureOcr"))->click();
        QCOMPARE(QApplication::clipboard()->text(), full);
        {
            const QMutexLocker lock(&ocrMutex);
            QVERIFY(recognizedImage.isNull());
        }
        clickTool(QStringLiteral("OCR 文字识别"));
        QTRY_VERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView")));
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QApplication::clipboard()->image().size(), region.size() * 2);
    }

    void keepsFloatingOcrParagraphsWhenASingleBoxIsTight()
    {
        const QString normal = QStringLiteral("设置中心与外观");
        const QString tight = QStringLiteral("4つo/");
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = normal + u'\n' + tight;
            // Second box is intentionally narrower/shorter than minimum 8px text so it cannot fit strictly inside.
            recognitionResult.lines = {{normal, QRectF(20, 20, 180, 28)},
                                       {tight, QRectF(20, 110, 14, 7)}};
        }
        startCapture();
        overlay_->selectRegion(QRectF(60, 60, 280, 180));
        QTRY_VERIFY(overlay_->isActiveWindow());
        QTest::keyClick(overlay_, Qt::Key_W);
        auto* view = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(view);
        auto* mode = view->findChild<QPushButton*>(QStringLiteral("toggleCaptureOcrReflow"));
        QTRY_VERIFY(mode && mode->isVisible());
        const auto blocks = view->findChildren<QTextEdit*>(QStringLiteral("captureOcrParagraph"));
        QCOMPARE(blocks.size(), 2);
        auto* plain = view->findChild<QTextEdit*>(QStringLiteral("captureOcrPlainText"));
        QVERIFY(plain && plain->isHidden());
        QVERIFY(blocks.first()->isVisible() && blocks.last()->isVisible());
    }

    void switchesToEditableOcrAndPreservesTheDraftWhenClosingTheLayer()
    {
        const auto originalText = QStringLiteral("First result\nSecond result");
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = originalText;
            recognitionResult.lines = {{QStringLiteral("First result"), QRectF(30, 45, 180, 27)},
                                       {QStringLiteral("Second result"), QRectF(30, 112, 185, 27)}};
        }
        const QRectF selection(80, 75, 310, 225);
        startCapture();
        overlay_->selectRegion(selection);
        QTRY_VERIFY(overlay_->isActiveWindow());
        QTest::keyClick(overlay_, Qt::Key_W);
        auto* view = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(view);
        auto* mode = view->findChild<QPushButton*>(QStringLiteral("toggleCaptureOcrReflow"));
        auto* copy = view->findChild<QPushButton*>(QStringLiteral("copyCaptureOcr"));
        QTRY_VERIFY(mode && mode->isVisible());
        auto* ocrControls = view->findChild<QFrame*>(QStringLiteral("captureOcrControls"));
        QVERIFY(ocrControls && ocrControls->isVisible());
        const QRect controlsInOverlay(ocrControls->mapTo(overlay_, QPoint(0, 0)), ocrControls->size());
        QVERIFY2(controlsInOverlay.bottom() < selection.top(),
                 "OCR controls must sit above and outside the screenshot selection");
        QVERIFY(!controlsInOverlay.intersects(selection.toAlignedRect()));
        auto* editor = view->findChild<QTextEdit*>(QStringLiteral("captureOcrPlainText"));
        auto* paragraph = view->findChild<QTextEdit*>(QStringLiteral("captureOcrParagraph"));
        QVERIFY(editor && editor->isHidden() && paragraph && paragraph->isVisible());
        mode->click();
        QVERIFY(editor->isVisible() && !editor->isReadOnly() && !paragraph->isVisible());
        QCOMPARE(editor->toPlainText(), originalText);

        editor->selectAll();
        QTest::keyClicks(editor, QStringLiteral("quick review"));
        QTest::keyClick(editor, Qt::Key_Return);
        QTest::keyClicks(editor, QStringLiteral("second line"));
        const auto draft = QStringLiteral("quick review\nsecond line");
        QCOMPARE(editor->toPlainText(), draft);
        editor->insertPlainText(QStringLiteral("!"));
        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        QTest::keyClick(editor, undo.key(), undo.keyboardModifiers());
        // Qt groups adjacent typing and insertion, so check undo relative to what redo restores.
        QVERIFY(editor->toPlainText() != draft + u'!');
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(editor, redo.key(), redo.keyboardModifiers());
        QCOMPARE(editor->toPlainText(), draft + u'!');
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), draft + u'!');
        auto cursor = editor->textCursor();
        cursor.setPosition(0);
        cursor.setPosition(5, QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        const auto copyKey = QKeySequence(QKeySequence::Copy)[0];
        QTest::keyClick(editor, copyKey.key(), copyKey.keyboardModifiers());
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("quick"));

        mode->click();
        QVERIFY(paragraph->isVisible() && editor->isHidden());
        QCOMPARE(paragraph->toPlainText(), QStringLiteral("First result"));
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), originalText);
        mode->click();
        QCOMPARE(editor->toPlainText(), draft + u'!');
        auto* compareBtn = view->findChild<QPushButton*>(QStringLiteral("compareCaptureOcr"));
        auto* textLayer = view->findChild<QWidget*>(QStringLiteral("captureOcrText"));
        compareBtn->click();
        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrOriginal")));
        QVERIFY(compareBtn->isChecked() && !textLayer->isVisible() && !editor->isVisible());
        compareBtn->click();
        QVERIFY(!compareBtn->isChecked() && textLayer->isVisible() && editor->isVisible());
        QCOMPARE(editor->toPlainText(), draft + u'!');
        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_VERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView")));
        QVERIFY(overlay_->isVisible());
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
        QTest::keyClick(overlay_, Qt::Key_W);
        auto* reopened = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(reopened);
        reopened->findChild<QPushButton*>(QStringLiteral("toggleCaptureOcrReflow"))->click();
        QCOMPARE(reopened->findChild<QTextEdit*>(QStringLiteral("captureOcrPlainText"))->toPlainText(), draft + u'!');
    }

    void dismissesScreenshotOcrWhileWaiting()
    {
        auto gate = std::make_shared<QSemaphore>();
        {
            const QMutexLocker lock(&ocrMutex);
            recognizedImage = {};
            recognitionGate = gate;
        }
        const auto release = qScopeGuard([&] {
            {
                const QMutexLocker lock(&ocrMutex);
                recognitionGate.reset();
            }
            gate->release();
            QThreadPool::globalInstance()->waitForDone(5000);
        });
        startCapture();
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {});
        overlay_->selectRegion(QRect(50, 50, 150, 115));
        clickTool(QStringLiteral("OCR 文字识别"));
        const auto started = [] {
            const QMutexLocker lock(&ocrMutex);
            return !recognizedImage.isNull();
        };
        QTRY_VERIFY(started());
        overlay_->activateWindow();
        overlay_->setFocus();
        QTRY_VERIFY(overlay_->isActiveWindow());
        const QPointer<QWidget> pending = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(pending && pending->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(!pending || !pending->isVisible());
        QVERIFY(overlay_->isVisible());
        overlay_->close();
        QTRY_VERIFY(overlay_.isNull());
    }

    void dismissesScreenshotTranslationWhileWaiting()
    {
        TranslationFixture server({}, true);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        constexpr auto custom = TranslationService::Provider::LibreTranslate;
        QVERIFY(TranslationService::saveSettings({.provider = custom}));
        startCapture();
        bool opensSettings = false;
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {}, [&] { opensSettings = true; });
        overlay_->selectRegion(QRectF(70, 55, 280, 200));
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("截图翻译"));
        auto* open = overlay_->findChild<QPushButton*>(QStringLiteral("openCaptureTranslationSettings"));
        QVERIFY(open && open->isVisible());
        open->click();
        QVERIFY(opensSettings);
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QTRY_VERIFY(!overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView")));
        QVERIFY(TranslationService::saveSettings({.endpoint = server.endpoint(), .provider = custom}));

        clickTool(QStringLiteral("截图翻译"));
        QTRY_COMPARE(server.requests.size(), 1);
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QTRY_VERIFY(!overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView")));
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        QVERIFY(toolButton(QStringLiteral("截图翻译"))->isVisible());
    }

    void pluginsAboutAndDictionaryPopoverWorkCleanly()
    {
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        QVERIFY(window.findChildren<QLabel*>(QStringLiteral("settingUnavailable")).isEmpty());

        const auto navItems = window.findChildren<QPushButton*>(QStringLiteral("navigationItem"));
        QCOMPARE(navItems.size(), 7);
        for (auto* button : navItems) {
            QVERIFY(button->text() != QStringLiteral("插件集成"));
        }

        window.selectTranslationSettings();
        auto* chooseDir = window.findChild<QPushButton*>(QStringLiteral("choosePluginDirectory"));
        auto* openDir = window.findChild<QPushButton*>(QStringLiteral("openPluginDirectory"));
        auto* dirLabel = window.findChild<QLabel*>(QStringLiteral("pluginDirectoryLabel"));
        auto* ocrEngine = window.findChild<QComboBox*>(QStringLiteral("ocrEngine"));
        auto* ppVariant = window.findChild<QComboBox*>(QStringLiteral("ppOcrVariant"));
        auto* ppAction = window.findChild<QPushButton*>(QStringLiteral("ppOcrActionButton"));
        auto* packCombo = window.findChild<QComboBox*>(QStringLiteral("offlineTranslationPack"));
        auto* packAction = window.findChild<QPushButton*>(QStringLiteral("offlineTranslationActionButton"));
        QVERIFY(chooseDir && chooseDir->isVisible());
        QVERIFY(openDir && openDir->isVisible());
        QVERIFY(dirLabel && dirLabel->isVisible());
        QVERIFY(ocrEngine && ppVariant && ppAction);
        QTRY_VERIFY(ocrEngine->isEnabled());
        QVERIFY(!ppVariant->isVisible() && !ppAction->isVisible());
        ocrEngine->setCurrentIndex(ocrEngine->findData(int(OcrEngine::PpOcr)));
        QVERIFY(ppVariant->isVisible() && ppVariant->count() == 2);
        QVERIFY(ppAction->isVisible());
        QVERIFY(packCombo && packCombo->isVisible() && packCombo->count() == 8);
        QVERIFY(packAction && packAction->isVisible());

        for (auto* button : navItems) {
            if (button->text() == QStringLiteral("关于")) button->click();
        }
        auto* aboutTitle = window.findChild<QLabel*>(QStringLiteral("aboutBrandTitle"));
        auto* aboutCheck = window.findChild<QPushButton*>(QStringLiteral("aboutCheckUpdate"));
        auto* aboutStatus = window.findChild<QLabel*>(QStringLiteral("aboutUpdateStatus"));
        auto* aboutVersion = window.findChild<QLabel*>(QStringLiteral("aboutVersionBadge"));
        auto* aboutDataDir = window.findChild<QPushButton*>(QStringLiteral("aboutOpenConfigDir"));
        auto* aboutUpstream = window.findChild<QPushButton*>(QStringLiteral("aboutUpstreamRepo"));
        QVERIFY(aboutTitle);
        QVERIFY(aboutTitle->font().pixelSize() >= 32);
        QVERIFY(aboutCheck);
        QVERIFY(aboutStatus);
        QVERIFY(aboutVersion);
        QVERIFY(aboutDataDir);
        QCOMPARE(aboutDataDir->text(), QStringLiteral("打开数据目录"));
        QVERIFY(aboutUpstream && !aboutUpstream->icon().isNull());
        const auto versionLabels = window.findChildren<QLabel*>(QStringLiteral("version"));
        QVERIFY(std::any_of(versionLabels.begin(), versionLabels.end(), [](const QLabel* l) {
            return l->text() == QStringLiteral("v%1").arg(QApplication::applicationVersion());
        }));

        QWidget host;
        host.resize(400, 300);
        host.show();
        DictPopover dict(&host);
        dict.lookup(QStringLiteral("hello"), QRect(100, 100, 60, 24), host.rect());
        QVERIFY(dict.isVisible());
        QCOMPARE(dict.currentTerm(), QStringLiteral("hello"));
        dict.lookup(QString(), QRect(100, 100, 60, 24), host.rect());
        QVERIFY(!dict.isVisible());
    }

    void rendersLightTextOnDarkScreenshotTranslationsUnderLightTheme()
    {
        themes_.setPreference(Qt::ColorScheme::Light);
        const QJsonArray translations{QStringLiteral("Dark Background Translation")};
        TranslationFixture server{QJsonValue(translations)};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QVERIFY(TranslationService::saveSettings({.endpoint = server.endpoint(), .target = QStringLiteral("en"),
            .provider = TranslationService::Provider::LibreTranslate}));
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = QStringLiteral("黑底白字翻译测试");
            recognitionResult.lines = {{QStringLiteral("黑底白字翻译测试"), QRectF(40, 40, 260, 44)}};
        }
        const QRect region(60, 50, 260, 120);
        QImage screenshot(QApplication::primaryScreen()->size() * 2, QImage::Format_RGB32);
        screenshot.setDevicePixelRatio(2);
        screenshot.fill(QColor(0x12, 0x12, 0x12));
        {
            QPainter p(&screenshot);
            p.setPen(Qt::white);
            QFont f;
            f.setPixelSize(24);
            p.setFont(f);
            p.drawText(QRect(region.left() * 2 + 40, region.top() * 2 + 40, 260, 44),
                       Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("HELLO WORLD"));
        }
        showOverlay(screenshot);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {});
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("截图翻译"));

        auto* layer = overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView"));
        auto* copy = overlay_->findChild<QPushButton*>(QStringLiteral("copyCaptureTranslation"));
        QVERIFY(layer && copy);
        QTRY_VERIFY(copy->isVisible());
        const auto paragraphs = layer->findChildren<QLabel*>(QStringLiteral("captureTranslationParagraph"));
        QCOMPARE(paragraphs.size(), 1);
        const QImage rendered = paragraphs.first()->grab().toImage().convertToFormat(QImage::Format_RGB32);
        int brightPixels = 0;
        for (int y = 0; y < rendered.height(); ++y) {
            for (int x = 0; x < rendered.width(); ++x) {
                if (qGray(rendered.pixel(x, y)) >= 180) ++brightPixels;
            }
        }
        QVERIFY2(brightPixels > 20, "Dark-background translation label must render bright/white text even in Light theme");
    }

    void clickingOutsideOcrClearsSelectionWithoutRestartingCapture()
    {
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = QStringLiteral("Keep OCR active");
            recognitionResult.lines = {{QStringLiteral("Keep OCR active"), QRectF(40, 40, 220, 44)}};
        }
        const QRect region(60, 50, 260, 140);
        QImage screenshot(QApplication::primaryScreen()->size() * 2, QImage::Format_RGB32);
        screenshot.setDevicePixelRatio(2);
        screenshot.fill(Qt::white);
        showOverlay(screenshot);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {});
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("OCR 文字识别"));

        auto* view = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView"));
        QVERIFY(view);
        QTRY_VERIFY(!view->findChildren<QTextEdit*>(QStringLiteral("captureOcrParagraph")).isEmpty());
        auto* editor = view->findChildren<QTextEdit*>(QStringLiteral("captureOcrParagraph")).first();
        editor->selectAll();
        QVERIFY(editor->textCursor().hasSelection());

        const QPoint outside(12, 12);
        QTest::mouseMove(overlay_, outside);
        QCOMPARE(overlay_->cursor().shape(), Qt::ArrowCursor);

        QTest::mousePress(overlay_, Qt::LeftButton, {}, outside);
        QTest::mouseMove(overlay_, QPoint(38, 36));
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, QPoint(38, 36));
        QCoreApplication::processEvents();

        QVERIFY2(overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView")) == view && view->isVisible(),
                 "Left-clicking outside must not dismiss OCR or restart capture");
        QVERIFY2(!editor->textCursor().hasSelection(), "Left-clicking outside OCR must clear text selection");

        QTest::mouseClick(overlay_, Qt::RightButton, {}, outside);
        QTRY_VERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView")));
        QVERIFY(overlay_->findChild<QWidget*>(QStringLiteral("captureToolbar"))->isVisible());
    }

    void clickingOutsideTranslationClearsSelectionWithoutRestartingCapture()
    {
        const QJsonArray translations{QStringLiteral("Keep translation active")};
        TranslationFixture server{QJsonValue(translations)};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QVERIFY(TranslationService::saveSettings({.endpoint = server.endpoint(), .target = QStringLiteral("en"),
            .provider = TranslationService::Provider::LibreTranslate}));
        {
            const QMutexLocker lock(&ocrMutex);
            recognitionResult.text = QStringLiteral("保持翻译层开启");
            recognitionResult.lines = {{QStringLiteral("保持翻译层开启"), QRectF(40, 40, 220, 44)}};
        }
        const QRect region(60, 50, 260, 140);
        QImage screenshot(QApplication::primaryScreen()->size() * 2, QImage::Format_RGB32);
        screenshot.setDevicePixelRatio(2);
        screenshot.fill(Qt::white);
        showOverlay(screenshot);
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {});
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("截图翻译"));

        auto* layer = overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView"));
        auto* copy = overlay_->findChild<QPushButton*>(QStringLiteral("copyCaptureTranslation"));
        QVERIFY(layer && copy);
        QTRY_VERIFY(copy->isVisible());
        const auto paragraphs = layer->findChildren<QLabel*>(QStringLiteral("captureTranslationParagraph"));
        QCOMPARE(paragraphs.size(), 1);
        paragraphs.first()->setSelection(0, 4);
        QVERIFY(paragraphs.first()->hasSelectedText());

        const QPoint outside(12, 12);
        QTest::mouseMove(overlay_, outside);
        QCOMPARE(overlay_->cursor().shape(), Qt::ArrowCursor);

        QTest::mousePress(overlay_, Qt::LeftButton, {}, outside);
        QTest::mouseMove(overlay_, QPoint(38, 36));
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, QPoint(38, 36));
        QCoreApplication::processEvents();

        QVERIFY2(overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView")) == layer && layer->isVisible(),
                 "Left-clicking outside must not dismiss translation or restart capture");
        QVERIFY2(!paragraphs.first()->hasSelectedText(), "Left-clicking outside translation must clear text selection");

        QTest::mouseClick(overlay_, Qt::RightButton, {}, outside);
        QTRY_VERIFY(!overlay_->findChild<QScrollArea*>(QStringLiteral("captureTranslationView")));
        QVERIFY(overlay_->findChild<QWidget*>(QStringLiteral("captureToolbar"))->isVisible());
    }

    void quickTranslationPreservesSessionAcrossSettingsRecreationAndRespectsAutoNewSession()
    {
        using Provider = TranslationService::Provider;
        const auto result = QStringLiteral("你好，世界！");
        TranslationFixture server(result);
        QVERIFY(server.listen(QHostAddress::LocalHost));

        TranslationService::Settings settings;
        settings.provider = Provider::LibreTranslate;
        settings.endpoint = server.endpoint();
        settings.quickSource = QStringLiteral("en");
        settings.quickTarget = QStringLiteral("zh");
        QVERIFY(TranslationService::saveSettings(settings));

        QuickTranslationSession session;
        {
            SettingsWindow first(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
                return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
            }, [](ActionId) {}, [](bool) {}, &session);
            first.show();
            first.selectTranslationPage();
            auto* input = first.findChild<QPlainTextEdit*>(QStringLiteral("quickTranslationInput"));
            QVERIFY(input);
            input->setPlainText(QStringLiteral("Hello world"));
            QTest::keyClick(input, Qt::Key_Return);
            auto* incoming = first.findChild<QLabel*>(QStringLiteral("quickTranslationBubble"));
            QVERIFY(incoming);
            QTRY_COMPARE(incoming->text(), result);
            input->setPlainText(QStringLiteral("follow up draft"));
            QVERIFY(!first.hasActiveTasks());
        }

        // Default quickTranslateNewSession=false restores both completed bubbles and unsent draft.
        QCOMPARE(session.messages.size(), 2);
        QCOMPARE(session.draft, QStringLiteral("follow up draft"));
        {
            SettingsWindow second(themes_, clipboardHistory_, CapturePreferences::load(), [](const CapturePreferences& next, SettingsWindow::Change) {
                return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
            }, [](ActionId) {}, [](bool) {}, &session);
            second.show();
            second.selectTranslationPage();
            auto* outgoing = second.findChild<QLabel*>(QStringLiteral("quickOriginalBubble"));
            auto* incoming = second.findChild<QLabel*>(QStringLiteral("quickTranslationBubble"));
            auto* copy = second.findChild<QPushButton*>(QStringLiteral("quickCopyTranslation"));
            auto* input = second.findChild<QPlainTextEdit*>(QStringLiteral("quickTranslationInput"));
            QVERIFY(outgoing && incoming && copy && input);
            QCOMPARE(outgoing->text(), QStringLiteral("Hello world"));
            QCOMPARE(incoming->text(), result);
            QVERIFY(copy->isVisible());
            QCOMPARE(input->toPlainText(), QStringLiteral("follow up draft"));

            // Enabling quickTranslateNewSession clears restored session on next reopen.
            auto* autoNew = second.findChild<QCheckBox*>(QStringLiteral("quickTranslateNewSession"));
            QVERIFY(autoNew);
            autoNew->click();
            QVERIFY(CapturePreferences::load().quickTranslateNewSession);
        }

        {
            SettingsWindow third(themes_, clipboardHistory_, CapturePreferences::load(), [](const CapturePreferences& next, SettingsWindow::Change) {
                return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
            }, [](ActionId) {}, [](bool) {}, &session);
            third.show();
            third.selectTranslationPage();
            QVERIFY(!third.findChild<QLabel*>(QStringLiteral("quickOriginalBubble")));
            QVERIFY(third.findChild<QPlainTextEdit*>(QStringLiteral("quickTranslationInput"))->toPlainText().isEmpty());
            QVERIFY(session.isEmpty());
        }
    }
};

} // namespace

ZISNAP_UI_TEST_MAIN(OverlayTextTests, "ZiSnapOverlayTextTests")
#include "overlay_text_tests.moc"
