#include "text/idle_release_scheduler.h"
#include "text/model_manager.h"
#include "text/ocr_service.h"
#include "text/offline_model_downloader.h"
#include "text/offline_translation.h"
#include "text/ppocr_engine.h"
#include "text/safe_archive.h"
#include "text/translation_service.h"
#include "text/update_checker.h"
#include "support/core_test_base.h"
#include "support/text_fixtures.h"

#include <QDir>
#include <QFile>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QUrlQuery>
#include <QtEndian>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using namespace TestSupport;

class CoreTextTests final : public CoreTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initCoreTestCase(QStringLiteral("ZiSnapCoreTextTests")); }
    void init() { resetCoreTestState(); }


    void migratesUnifiedTranslationProvider()
    {
        using Provider = TranslationService::Provider;
        QSettings old;
        old.setValue(QStringLiteral("translation/endpoint"), QStringLiteral("https://example.com/translate"));
        old.setValue(QStringLiteral("translation/screenshotProvider"), 0);
        old.setValue(QStringLiteral("translation/quickProvider"), 1);
        old.setValue(QStringLiteral("translation/youdaoTarget"), QStringLiteral("ja"));
        old.setValue(QStringLiteral("translation/quickTarget"), QStringLiteral("auto"));
        auto settings = TranslationService::loadSettings();
        QCOMPARE(settings.provider, Provider::Online);
        QCOMPARE(settings.target, QStringLiteral("ja"));
        QCOMPARE(settings.quickTarget, QStringLiteral("auto"));
        QCOMPARE(settings.endpoint, QStringLiteral("https://example.com/translate"));
        QCOMPARE(settings.activeEndpoint(), QString{});

        old.setValue(QStringLiteral("translation/screenshotProvider"), 1);
        old.setValue(QStringLiteral("translation/target"), QStringLiteral("de"));
        settings = TranslationService::loadSettings();
        QCOMPARE(settings.provider, Provider::LibreTranslate);
        QCOMPARE(settings.target, QStringLiteral("de"));
        settings.provider = Provider::OpenAI;
        settings.openAiEndpoint = QStringLiteral("https://example.com/v1/chat/completions");
        settings.model = QStringLiteral("model-id");
        QVERIFY(TranslationService::saveSettings(settings));
        const auto saved = TranslationService::loadSettings();
        QCOMPARE(saved.provider, Provider::OpenAI);
        QCOMPARE(saved.model, settings.model);
        QCOMPARE(saved.endpoint, settings.endpoint);
        QCOMPARE(saved.activeEndpoint(), settings.openAiEndpoint);
    }
    void onlineTranslationUsesGoogleBeforeMyMemory()
    {
        TranslationNetwork network;
        network.responses = {{R"([[["你好","A+B & 100%?"]],null,"en"])"}};
        TranslationService service(network);
        const auto original = QStringLiteral("A+B & 100%? %2B");
        QString output;
        TranslationService::Settings settings;
        settings.quickTarget = QStringLiteral("zh");
        service.requestQuick(settings, original, {}, [&](const QString& text, const QString&) { output = text; });
        QTRY_COMPARE(output, QStringLiteral("你好"));
        QCOMPARE(network.requests.size(), 1);
        const auto url = network.requests.constFirst().url();
        QCOMPARE(url.host(), QStringLiteral("translate.googleapis.com"));
        QCOMPARE(QUrlQuery(url).queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded), original);
        QCOMPARE(QUrlQuery(url).queryItemValue(QStringLiteral("sl")), QStringLiteral("auto"));
    }
    void fallsBackToMyMemoryWithDetectedLanguage()
    {
        TranslationNetwork network;
        network.responses = {{"<html>rate limited</html>", 429}, {R"({"responseStatus":200,"responseData":{"translatedText":"译文"}})"}};
        TranslationService service(network);
        QString output;
        QStringList progress;
        const auto original = QStringLiteral("The screenshot preview shows the selected region. You can drag the window to another screen "
                                             "and then click the button to copy the image to the clipboard.");
        TranslationService::Settings settings;
        settings.quickTarget = QStringLiteral("zh");
        service.requestQuick(settings, original, {}, [&](const QString& text, const QString&) { output = text; },
            [&](const QString& message) { progress.append(message); });
        QTRY_COMPARE(output, QStringLiteral("译文"));
        QCOMPARE(network.requests.size(), 2);
        QCOMPARE(network.requests.last().url().host(), QStringLiteral("api.mymemory.translated.net"));
        QCOMPARE(QUrlQuery(network.requests.last().url()).queryItemValue(QStringLiteral("langpair")), QStringLiteral("en|zh-CN"));
        QVERIFY(progress.last().contains(QStringLiteral("MyMemory")));
    }
    void translatesBothDirectionsAutomatically_data()
    {
        QTest::addColumn<QString>("original");
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("savedTarget");
        QTest::addColumn<QString>("target");
        QTest::addColumn<QString>("translation");
        QTest::newRow("short English to Chinese") << QStringLiteral("OK") << QStringLiteral("en") << QStringLiteral("auto")
            << QStringLiteral("zh") << QStringLiteral("确定");
        QTest::newRow("Chinese OCR to English") << QStringLiteral("保持预览窗口打开。") << QStringLiteral("zh-CN") << QStringLiteral("auto")
            << QStringLiteral("en") << QStringLiteral("Keep the preview window open.");
        QTest::newRow("saved Chinese target reverses Chinese OCR") << QStringLiteral("保持预览窗口打开。")
            << QStringLiteral("zh-CN") << QStringLiteral("zh") << QStringLiteral("en") << QStringLiteral("Keep the preview window open.");
        QTest::newRow("saved English target reverses English OCR") << QStringLiteral("OK") << QStringLiteral("en")
            << QStringLiteral("en") << QStringLiteral("zh") << QStringLiteral("确定");
        QTest::newRow("Chinese tech doc with heavy code identifiers translates to English")
            << QStringLiteral("复用模块：全部收口在 src/core/text/ocr_service.{h,cpp} (SSOT)，抽离了 "
                              "OcrService::{dominantBackground, hasStyledMarkup, stripStyledMarkup, renderRichHtml} "
                              "与 extractVisionSpans()；新增 detectsInlineCodeChipsAndColoredLinksWithoutPollutingLine，"
                              "ctest --test-dir build-local --output-on-failure 全部通过。12 files changed")
            << QStringLiteral("zh-CN") << QStringLiteral("auto") << QStringLiteral("en")
            << QStringLiteral("Reused modules: centralized in src/core/text/ocr_service.{h,cpp}.");
        QTest::newRow("English prose quoting one Chinese word translates to Chinese")
            << QStringLiteral("The Chinese greeting 你好 means hello in everyday English conversation.")
            << QStringLiteral("en") << QStringLiteral("auto") << QStringLiteral("zh")
            << QStringLiteral("中文问候语“你好”在日常英语对话中表示 hello。");
    }
    void translatesBothDirectionsAutomatically()
    {
        QFETCH(QString, original);
        QFETCH(QString, source);
        QFETCH(QString, savedTarget);
        QFETCH(QString, target);
        QFETCH(QString, translation);
        const auto reply = QJsonDocument(QJsonObject{
            {QStringLiteral("responseStatus"), 200},
            {QStringLiteral("responseData"), QJsonObject{{QStringLiteral("translatedText"), translation}}},
        }).toJson();
        TranslationNetwork network;
        network.responses = {{"<html>rate limited</html>", 429}, {reply}};
        TranslationService service(network);
        TranslationService::ScreenshotResult result;
        const QRectF position(15, 20, 180, 25);
        service.translateScreenshot({.text = original, .lines = {{original, position}}}, {.target = savedTarget}, {}, {},
            [&](auto translated) { result = std::move(translated); });
        QTRY_COMPARE(result.text, translation);
        QCOMPARE(result.target, target);
        QCOMPARE(result.paragraphs.constFirst().bounds, position);
        QCOMPARE(network.requests.size(), 2);
        const auto google = QUrlQuery(network.requests.constFirst().url());
        const auto webTarget = target == QStringLiteral("zh") ? QStringLiteral("zh-CN") : target;
        QCOMPARE(google.queryItemValue(QStringLiteral("sl")), source);
        QCOMPARE(google.queryItemValue(QStringLiteral("tl")), webTarget);
        const auto memory = QUrlQuery(network.requests.constLast().url());
        QCOMPARE(memory.queryItemValue(QStringLiteral("langpair")), source + u'|' + webTarget);
    }
    void keepsSameLanguageTextWhenUsingFixedTarget()
    {
        TranslationNetwork network;
        TranslationService service(network);
        TranslationService::Settings settings;
        settings.quickTarget = QStringLiteral("zh");
        settings.quickSource = QStringLiteral("zh");
        const auto original = QStringLiteral("保持预览窗口打开。");
        QString output;
        service.requestQuick(settings, original, {}, [&](const QString& text, const QString&) { output = text; });
        QCOMPARE(output, original);
        QVERIFY(network.requests.isEmpty());
    }
    void splitsMyMemoryRequestsAtUtf8Boundaries()
    {
        TranslationNetwork network;
        const QByteArray ok = R"({"responseStatus":200,"responseData":{"translatedText":"chunk"}})";
        network.responses = {{"<html>blocked</html>"}, {ok}, {ok}};
        TranslationService service(network);
        TranslationService::Settings settings;
        settings.quickSource = QStringLiteral("zh");
        settings.quickTarget = QStringLiteral("en");
        const auto original = QStringLiteral("截图").repeated(125) + QStringLiteral("😀");
        QString output;
        service.requestQuick(settings, original, {}, [&](const QString& text, const QString&) { output = text; });
        QTRY_COMPARE(output, QStringLiteral("chunk chunk"));
        QCOMPARE(network.requests.size(), 3);
        QString rejoined;
        for (const auto& request : network.requests.sliced(1)) {
            const auto query = QUrlQuery(request.url());
            QCOMPARE(query.queryItemValue(QStringLiteral("langpair")), QStringLiteral("zh-CN|en"));
            const auto chunk = query.queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded);
            QVERIFY(chunk.toUtf8().size() <= 500);
            rejoined += chunk;
        }
        QCOMPARE(rejoined, original);
    }
    void cancelsBeforeStartingTranslationFallback()
    {
        TranslationNetwork network;
        network.responses = {{"", 429}};
        auto service = std::make_unique<TranslationService>(network);
        service->requestQuick({}, QStringLiteral("Hello"), {}, [](const QString&, const QString&) {
            QFAIL("Cancelled request delivered a result");
        });
        QCOMPARE(network.requests.size(), 1);
        service.reset();
        QCoreApplication::processEvents();
        QCOMPARE(network.requests.size(), 1);
    }
    void reportsTranslationQuotaAndUnknownSource()
    {
        TranslationNetwork network;
        network.responses = {{"<html>unavailable</html>"}, {"<html>unavailable</html>"}, {R"({"responseStatus":429,"quotaFinished":true})"}};
        TranslationService service(network);
        QString error;
        const auto completed = [&](const QString&, const QString& failure) { error = failure; };
        service.requestQuick({}, QStringLiteral("123"), {}, completed);
        QVERIFY(error.contains(QStringLiteral("原文语言")));
        QVERIFY(network.requests.isEmpty());

        TranslationService::Settings settings;
        settings.quickTarget = QStringLiteral("zh");
        error.clear();
        service.requestQuick(settings, QStringLiteral("123"), {}, completed);
        QTRY_VERIFY(error.contains(QStringLiteral("原文语言")));
        QCOMPARE(network.requests.size(), 1);

        settings.quickSource = QStringLiteral("en");
        error.clear();
        service.requestQuick(settings, QStringLiteral("Hello"), {}, completed);
        QTRY_VERIFY(error.contains(QStringLiteral("额度")));
        QCOMPARE(network.requests.size(), 3);
    }
    void translatesOpenAiParagraphsById_data()
    {
        QTest::addColumn<QString>("content");
        QTest::addColumn<int>("paragraphCount");
        QTest::addColumn<QString>("expected");
        QTest::newRow("reordered") << QStringLiteral(R"({"segments":[{"id":2,"text":"第二段"},{"id":1,"text":"第一段"}]})")
            << 2 << QStringLiteral("第一段\n\n第二段");
        QTest::newRow("string ids with preface") << QStringLiteral("Result:\n{\"segments\":[{\"id\":\"1\",\"text\":\"第一段\"},{\"id\":\"2\",\"text\":\"第二段\"}]}")
            << 2 << QStringLiteral("第一段\n\n第二段");
        QTest::newRow("duplicate ids use plain text") << QStringLiteral(R"({"segments":[{"id":1,"text":"第一段"},{"id":1,"text":"第二段"}]})")
            << 0 << QStringLiteral("第一段\n\n第二段");
        QTest::newRow("missing segment keeps OCR") << QStringLiteral(R"({"segments":[{"id":1,"text":"第一段"}]})") << 0 << QString{};
    }
    void translatesOpenAiParagraphsById()
    {
        QFETCH(QString, content);
        QFETCH(int, paragraphCount);
        QFETCH(QString, expected);
        TranslationNetwork network;
        const QJsonObject choice{{QStringLiteral("message"), QJsonObject{{QStringLiteral("content"), content}}},
                                 {QStringLiteral("finish_reason"), QStringLiteral("stop")}};
        network.responses = {{QJsonDocument(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}}).toJson()}};
        TranslationService service(network);
        TranslationService::Settings settings;
        settings.provider = TranslationService::Provider::OpenAI;
        settings.openAiEndpoint = QStringLiteral("https://example.com/v1/chat/completions");
        settings.model = QStringLiteral("custom-model");
        settings.prompt = QStringLiteral("保留产品名称");
        const TextRecognition original{.text = QStringLiteral("Heading\nSecond part."),
            .lines = {{QStringLiteral("Heading"), QRectF(0, 0, 40, 10)}, {QStringLiteral("Second part."), QRectF(0, 30, 50, 10)}}};
        TranslationService::ScreenshotResult result;
        bool done = false;
        service.translateScreenshot(original, settings, QStringLiteral("secret"), {},
            [&](auto reply) { result = std::move(reply); done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(result.paragraphs.size(), paragraphCount);
        QCOMPARE(result.error.isEmpty(), !expected.isEmpty());
        QCOMPARE(result.text, expected.isEmpty() ? original.text : expected);
        QCOMPARE(network.requests.constFirst().rawHeader("Authorization"), "Bearer secret");
        const auto request = QJsonDocument::fromJson(network.bodies.constFirst()).object();
        QCOMPARE(request.value(QStringLiteral("model")).toString(), settings.model);
        QVERIFY(!request.contains(QStringLiteral("enable_thinking")));
        const auto messages = request.value(QStringLiteral("messages")).toArray();
        QVERIFY(messages.at(0).toObject().value(QStringLiteral("content")).toString().contains(settings.prompt));
        const auto input = QJsonDocument::fromJson(messages.at(1).toObject().value(QStringLiteral("content")).toString().toUtf8());
        QCOMPARE(input.object().value(QStringLiteral("segments")).toArray().count(), 2);
    }
    void resolvesOpenAiBaseUrlsAndReportsServerErrorDetails()
    {
        QCOMPARE(TranslationService::resolveOpenAiEndpoint(QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1")).toString(),
                 QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1/chat/completions"));
        QCOMPARE(TranslationService::resolveOpenAiEndpoint(QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1/")).toString(),
                 QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1/chat/completions"));
        QCOMPARE(TranslationService::resolveOpenAiEndpoint(QStringLiteral("https://api.openai.com")).toString(),
                 QStringLiteral("https://api.openai.com/v1/chat/completions"));
        QCOMPARE(TranslationService::resolveOpenAiEndpoint(QStringLiteral("https://api.openai.com/v1/chat/completions")).toString(),
                 QStringLiteral("https://api.openai.com/v1/chat/completions"));
        QCOMPARE(TranslationService::resolveOpenAiEndpoint(QStringLiteral("https://my.azure.com/openai/deployments/d/chat/completions?api-version=2024-02-01")).toString(),
                 QStringLiteral("https://my.azure.com/openai/deployments/d/chat/completions?api-version=2024-02-01"));

        TranslationNetwork network;
        const QJsonObject choice{{QStringLiteral("message"),
                                  QJsonObject{{QStringLiteral("content"), QStringLiteral("<think>reasoning</think>\n你好")}}},
                                 {QStringLiteral("finish_reason"), QStringLiteral("stop")}};
        network.responses = {
            {QJsonDocument(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}}).toJson()},
            {R"({"error":{"message":"The model `qwen3.8-flash` does not exist"}})", 400},
        };
        TranslationService service(network);
        TranslationService::Settings settings;
        settings.provider = TranslationService::Provider::OpenAI;
        settings.openAiEndpoint = QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1");
        settings.model = QStringLiteral("qwen3.8-flash");
        settings.quickSource = QStringLiteral("en");
        settings.quickTarget = QStringLiteral("zh");

        QString text;
        QString error;
        bool done = false;
        service.requestQuick(settings, QStringLiteral("Hello"), QStringLiteral("sk-test"), [&](const QString& t, const QString& e) {
            text = t;
            error = e;
            done = true;
        });
        QTRY_VERIFY(done);
        QVERIFY(error.isEmpty());
        QCOMPARE(text, QStringLiteral("你好"));
        QCOMPARE(network.requests.constFirst().url().toString(),
                 QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1/chat/completions"));
        const auto sentBody = QJsonDocument::fromJson(network.bodies.constFirst()).object();
        QCOMPARE(sentBody.value(QStringLiteral("enable_thinking")), QJsonValue(false));
        const auto sentMessages = sentBody.value(QStringLiteral("messages")).toArray();
        QVERIFY(!TranslationService::defaultOpenAiPrompt().isEmpty());
        QCOMPARE(settings.prompt, TranslationService::defaultOpenAiPrompt());
        QVERIFY(sentMessages.at(0).toObject().value(QStringLiteral("content")).toString()
            .contains(TranslationService::defaultOpenAiPrompt()));

        settings.prompt.clear();
        QVERIFY(TranslationService::saveSettings(settings));
        QCOMPARE(TranslationService::loadSettings().prompt, TranslationService::defaultOpenAiPrompt());

        done = false;
        service.requestQuick(settings, QStringLiteral("Hello"), QStringLiteral("sk-test"), [&](const QString& t, const QString& e) {
            text = t;
            error = e;
            done = true;
        });
        QTRY_VERIFY(done);
        QVERIFY(text.isEmpty());
        QVERIFY(error.contains(QStringLiteral("HTTP 400")));
        QVERIFY(error.contains(QStringLiteral("does not exist")));
    }
    void appliesOpenAiAdvancedOptionsAndStreamsSse()
    {
        using ThinkingMode = TranslationService::ThinkingMode;
        TranslationService::Settings settings;
        settings.provider = TranslationService::Provider::OpenAI;
        settings.openAiEndpoint = QStringLiteral("https://maas.qianwenaiapi.com/compatible-mode/v1");
        settings.model = QStringLiteral("qwen3.8-flash");
        settings.thinkingMode = ThinkingMode::On;
        settings.temperature = 1.2;
        settings.stream = true;
        settings.quickSource = QStringLiteral("en");
        settings.quickTarget = QStringLiteral("zh");
        QVERIFY(TranslationService::saveSettings(settings));

        const auto loaded = TranslationService::loadSettings();
        QCOMPARE(loaded.thinkingMode, ThinkingMode::On);
        QCOMPARE(loaded.temperature, 1.2);
        QCOMPARE(loaded.stream, true);

        TranslationNetwork network;
        const QByteArray sseQuick =
            "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"thinking...\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"你好\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"，世界！\"},\"finish_reason\":\"stop\"}]}\n\n"
            "data: [DONE]\n\n";
        const QByteArray sseSegments =
            "data: {\"choices\":[{\"delta\":{\"content\":\"{\\\"segments\\\":[{\\\"id\\\":1,\\\"text\\\":\\\"标题\\\"},\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"{\\\"id\\\":2,\\\"text\\\":\\\"正文\\\"}]}\"},\"finish_reason\":\"stop\"}]}\n\n"
            "data: [DONE]\n\n";
        network.responses = {{sseQuick}, {sseSegments}};

        TranslationService service(network);
        QString text;
        QString error;
        QStringList updates;
        bool done = false;
        service.requestQuick(loaded, QStringLiteral("Hello, world!"), QStringLiteral("sk-test"),
            [&](const QString& t, const QString& e) { text = t; error = e; done = true; },
            [&](const QString& status) { updates.append(status); });
        QTRY_VERIFY(done);
        QVERIFY(error.isEmpty());
        QCOMPARE(text, QStringLiteral("你好，世界！"));
        QVERIFY(updates.contains(QStringLiteral("你好")));
        QVERIFY(updates.contains(QStringLiteral("你好，世界！")));
        const auto body1 = QJsonDocument::fromJson(network.bodies.at(0)).object();
        QCOMPARE(body1.value(QStringLiteral("enable_thinking")), QJsonValue(true));
        QCOMPARE(body1.value(QStringLiteral("temperature")).toDouble(), 1.2);
        QCOMPARE(body1.value(QStringLiteral("stream")), QJsonValue(true));
        QCOMPARE(network.requests.at(0).rawHeader("Accept"), "text/event-stream");

        auto screenshotSettings = loaded;
        screenshotSettings.thinkingMode = ThinkingMode::ServerDefault;
        screenshotSettings.temperature = -1.0;
        const TextRecognition original{.text = QStringLiteral("Title\nBody"),
            .lines = {{QStringLiteral("Title"), QRectF(0, 0, 40, 10)}, {QStringLiteral("Body"), QRectF(0, 30, 50, 10)}}};
        TranslationService::ScreenshotResult shotResult;
        done = false;
        service.translateScreenshot(original, screenshotSettings, QStringLiteral("sk-test"), {},
            [&](auto reply) { shotResult = std::move(reply); done = true; });
        QTRY_VERIFY(done);
        QVERIFY(shotResult.error.isEmpty());
        QCOMPARE(shotResult.paragraphs.size(), 2);
        QCOMPARE(shotResult.paragraphs[0].text, QStringLiteral("标题"));
        QCOMPARE(shotResult.paragraphs[1].text, QStringLiteral("正文"));
        const auto body2 = QJsonDocument::fromJson(network.bodies.at(1)).object();
        QVERIFY(!body2.contains(QStringLiteral("enable_thinking")));
        QVERIFY(!body2.contains(QStringLiteral("temperature")));
        QCOMPARE(body2.value(QStringLiteral("stream")), QJsonValue(true));
    }
    void groupsOcrLinesByParagraphGeometry()
    {
        const QList<OcrTextBlock> lines{
            {QStringLiteral("Title"), QRectF(40, 18, 230, 42)},
            {QStringLiteral("First line"), QRectF(42, 83, 235, 22)},
            {QStringLiteral("and its continuation."), QRectF(43, 109, 168, 21)},
            {QStringLiteral("Right column"), QRectF(350, 109, 160, 21)},
            {QStringLiteral("下一"), QRectF(42, 160, 120, 22)},
            {QStringLiteral("段"), QRectF(42, 186, 48, 22)},
        };
        const auto paragraphs = OcrService::paragraphs(lines);
        QCOMPARE(paragraphs.size(), 4);
        QCOMPARE(paragraphs[0].text, QStringLiteral("Title"));
        QCOMPARE(paragraphs[1].text, QStringLiteral("First line and its continuation."));
        QCOMPARE(paragraphs[1].bounds, QRectF(42, 83, 235, 47));
        QCOMPARE(paragraphs[1].lineHeight, 22.0);
        QCOMPARE(paragraphs[2].text, QStringLiteral("Right column"));
        QCOMPARE(paragraphs[3].text, QStringLiteral("下一段"));
        QVERIFY(OcrService::paragraphs({lines.front(), {QStringLiteral("Without position"), {}}}).isEmpty());
    }
    void preservesListItemsAlignmentAndCodeStyleInParagraphs()
    {
        const QList<OcrTextBlock> listLines{
            {QStringLiteral("• First bullet"), QRectF(40, 20, 180, 22)},
            {QStringLiteral("• Second bullet"), QRectF(40, 46, 190, 22)},
            {QStringLiteral("1. Step one"), QRectF(40, 72, 160, 22)},
            {QStringLiteral("2. Step two"), QRectF(40, 98, 160, 22)},
        };
        const auto listParagraphs = OcrService::paragraphs(listLines);
        QCOMPARE(listParagraphs.size(), 4);
        QCOMPARE(listParagraphs[0].text, QStringLiteral("• First bullet"));
        QCOMPARE(listParagraphs[2].text, QStringLiteral("1. Step one"));

        const QList<OcrTextBlock> centeredLines{
            {QStringLiteral("Centered heading line"), QRectF(60, 20, 200, 24)},
            {QStringLiteral("short subtitle"), QRectF(100, 48, 120, 24)},
        };
        const auto centered = OcrService::paragraphs(centeredLines);
        QCOMPARE(centered.size(), 1);
        QCOMPARE(centered.first().alignment, OcrTextAlignment::Center);

        const QList<OcrTextBlock> rightLines{
            {QStringLiteral("Right aligned amount"), QRectF(60, 20, 200, 24)},
            {QStringLiteral("USD 99.00"), QRectF(140, 48, 120, 24)},
        };
        const auto rightAligned = OcrService::paragraphs(rightLines);
        QCOMPARE(rightAligned.size(), 1);
        QCOMPARE(rightAligned.first().alignment, OcrTextAlignment::Right);

        const auto codeBlocks = OcrService::paragraphs({
            {QStringLiteral("cmake --build build-local"), QRectF(20, 20, 220, 20)},
            {QStringLiteral("Normal readable sentence"), QRectF(20, 80, 220, 20)},
            {QStringLiteral("Extraction of common capabilities: Extracted OcrService::analyzeStyle() and helpers."), QRectF(20, 140, 460, 20)},
        });
        QCOMPARE(codeBlocks.size(), 3);
        QVERIFY(codeBlocks[0].monospace);
        QVERIFY(!codeBlocks[1].monospace);
        QVERIFY(!codeBlocks[2].monospace);
    }
    void detectsInlineCodeChipsAndColoredLinksWithoutPollutingLine()
    {
        QImage canvas(640, 120, QImage::Format_RGB32);
        canvas.fill(QColor(255, 255, 255));
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::TextAntialiasing);
        QFont font;
        font.setPixelSize(22);
        painter.setFont(font);

        const QRect span1(20, 36, 95, 34);
        const QRect chipRect(120, 34, 150, 38);
        const QRect span3(276, 36, 110, 34);
        const QRect linkRect(390, 36, 220, 34);

        painter.setPen(QColor(30, 30, 32));
        painter.drawText(span1, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Use core"));
        painter.fillRect(chipRect, QColor(240, 242, 246));
        painter.drawText(chipRect.adjusted(6, 0, -6, 0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("OcrService"));
        painter.drawText(span3, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("and check"));
        painter.setPen(QColor(22, 119, 255));
        painter.drawText(linkRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("CAPABILITY.md"));
        painter.end();

        OcrTextBlock block;
        block.text = QStringLiteral("Use core OcrService and check CAPABILITY.md");
        block.bounds = QRectF(20, 34, 590, 38);
        block.lineHeight = 28;
        block.spans = {
            {QStringLiteral("Use core"), QRectF(span1)},
            {QStringLiteral(" "), {}},
            {QStringLiteral("OcrService"), QRectF(chipRect.adjusted(4, 2, -4, -2))},
            {QStringLiteral(" "), {}},
            {QStringLiteral("and check"), QRectF(span3)},
            {QStringLiteral(" "), {}},
            {QStringLiteral("CAPABILITY.md"), QRectF(linkRect)},
        };

        const QColor pageBg = OcrService::dominantBackground(canvas);
        QCOMPARE(pageBg, QColor(255, 255, 255));
        const auto style = OcrService::analyzeStyle(canvas, block, {}, pageBg);
        QCOMPARE(style.background, QColor(255, 255, 255));
        QVERIFY(style.foreground.red() < 90 && style.foreground.blue() < 110);
        QVERIFY(style.codeBackground.isValid());
        QVERIFY(style.styledMarkup.contains(QStringLiteral("`OcrService`")));
        QVERIFY(style.styledMarkup.contains(QStringLiteral("<c#")));
        QVERIFY(style.styledMarkup.contains(QStringLiteral("CAPABILITY.md</c>")));
        QCOMPARE(OcrService::stripStyledMarkup(style.styledMarkup), block.text);
        const QString html = OcrService::renderRichHtml(style.styledMarkup, style);
        QVERIFY(html.contains(QStringLiteral("<code style=\"background-color:")));
        QVERIFY(html.contains(QStringLiteral("<span style=\"color:#")));
    }
    void analyzesForegroundColorAndFontWeightFromImage()
    {
        QImage canvas(420, 200, QImage::Format_RGB32);
        canvas.fill(QColor(250, 250, 252));
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::TextAntialiasing);

        const QRect blueRect(24, 24, 340, 40);
        QFont regularFont;
        regularFont.setPixelSize(28);
        regularFont.setWeight(QFont::Normal);
        painter.setFont(regularFont);
        painter.setPen(QColor(22, 119, 255));
        painter.drawText(blueRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Link text sample"));

        const QRect redBoldRect(24, 96, 340, 44);
        QFont boldFont;
        boldFont.setPixelSize(28);
        boldFont.setWeight(QFont::ExtraBold);
        painter.setFont(boldFont);
        painter.setPen(QColor(217, 48, 37));
        painter.drawText(redBoldRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("ERROR HEADING"));
        painter.end();

        const auto blueStyle = OcrService::analyzeStyle(canvas, {QStringLiteral("Link text sample"), QRectF(blueRect), 28});
        QCOMPARE(blueStyle.background, QColor(250, 250, 252));
        QVERIFY(blueStyle.foreground.blue() > blueStyle.foreground.red() + 120);
        QVERIFY(!blueStyle.bold);

        const auto redStyle = OcrService::analyzeStyle(canvas, {QStringLiteral("ERROR HEADING"), QRectF(redBoldRect), 28});
        QCOMPARE(redStyle.background, QColor(250, 250, 252));
        QVERIFY(redStyle.foreground.red() > redStyle.foreground.blue() + 120);
        QVERIFY(redStyle.bold);
    }
    void ocrAutomaticallyTriesNativeThenTesseract()
    {
        StubOcrBackend native(OcrEngine::Vision);
        StubOcrBackend tesseract(OcrEngine::Tesseract);
        tesseract.result.text = QStringLiteral("recognized text");
        const OcrService service(&native, tesseract);
        const QImage image(8, 8, QImage::Format_RGB32);

        const auto empty = service.recognize(image, OcrEngine::Automatic);
        QVERIFY(empty.text.isEmpty() && empty.error.isEmpty());
        QCOMPARE(empty.engineName, QStringLiteral("Vision"));
        QCOMPARE(tesseract.attempts, 0);

        native.result.error = QStringLiteral("native error");
        const auto fallback = service.recognize(image, OcrEngine::Automatic);
        QCOMPARE(fallback.text, tesseract.result.text);
        QCOMPARE(fallback.engineName, QStringLiteral("Tesseract"));
        QVERIFY(fallback.error.isEmpty());
        QCOMPARE(tesseract.attempts, 1);

        tesseract.result = {.error = QStringLiteral("tesseract error")};
        const auto failure = service.recognize(image, OcrEngine::Automatic);
        QCOMPARE(failure.error, QStringLiteral("Vision：native error\nTesseract：tesseract error"));
        QVERIFY(failure.engineName.isEmpty());
    }
    void ocrReportsAvailabilityAndRespectsExplicitChoice()
    {
        StubOcrBackend native(OcrEngine::Windows);
        StubOcrBackend tesseract(OcrEngine::Tesseract);
        native.available = false;
        const OcrService service(&native, tesseract);
        const QImage image(8, 8, QImage::Format_RGB32);

        const auto statuses = service.engines();
        QCOMPARE(statuses.size(), 2);
        QCOMPARE(statuses[0].engine, OcrEngine::Windows);
        QVERIFY(!statuses[0].available);
        QCOMPARE(statuses[1].engine, OcrEngine::Tesseract);
        QVERIFY(statuses[1].available);
        QCOMPARE(service.recognize(image, OcrEngine::Automatic).engineName, QStringLiteral("Tesseract"));
        QCOMPARE(native.attempts, 0);
        QVERIFY(!service.recognize(image, OcrEngine::Windows).error.isEmpty());
        QCOMPARE(tesseract.attempts, 1);

        native.available = true;
        native.result.error = QStringLiteral("engine failed");
        QVERIFY(!service.recognize(image, OcrEngine::Windows).error.isEmpty());
        QCOMPARE(native.attempts, 1);
        QCOMPARE(tesseract.attempts, 1);
        QCOMPARE(service.recognize(image, OcrEngine::Tesseract).engineName, QStringLiteral("Tesseract"));
        QCOMPARE(native.attempts, 1);
    }
    void windowsEmptyOcrFallsBackToAvailablePpOcrAndTidiesCjkSpaces()
    {
        QCOMPARE(OcrService::tidyCjkSpaces(QStringLiteral("你 好 世 界")), QStringLiteral("你好世界"));
        QCOMPARE(OcrService::tidyCjkSpaces(QStringLiteral("Hello World 123")), QStringLiteral("Hello World 123"));
        QCOMPARE(OcrService::tidyCjkSpaces(QStringLiteral("中 文 Hello 世 界")), QStringLiteral("中文 Hello 世界"));

        const QImage image(8, 8, QImage::Format_RGB32);
        {
            StubOcrBackend win(OcrEngine::Windows);
            StubOcrBackend ppocr(OcrEngine::PpOcr);
            StubOcrBackend tesseract(OcrEngine::Tesseract);
            ppocr.result.text = QStringLiteral("中文识别成功");
            tesseract.result.text = QStringLiteral("should not run");
            const OcrService service(&win, &ppocr, &tesseract);

            const auto result = service.recognize(image, OcrEngine::Automatic);
            QCOMPARE(result.text, QStringLiteral("中文识别成功"));
            QCOMPARE(result.engineName, OcrService::engineName(OcrEngine::PpOcr));
            QVERIFY(result.error.isEmpty());
            QCOMPARE(win.attempts, 1);
            QCOMPARE(ppocr.attempts, 1);
            QCOMPARE(tesseract.attempts, 0);
        }
        {
            StubOcrBackend win(OcrEngine::Windows);
            StubOcrBackend ppocr(OcrEngine::PpOcr);
            StubOcrBackend tesseract(OcrEngine::Tesseract);
            ppocr.available = false;
            tesseract.result.text = QStringLiteral("should not run");
            const OcrService service(&win, &ppocr, &tesseract);

            const auto result = service.recognize(image, OcrEngine::Automatic);
            QVERIFY(result.text.isEmpty() && result.error.isEmpty());
            QCOMPARE(result.engineName, QStringLiteral("Windows OCR"));
            QCOMPARE(win.attempts, 1);
            QCOMPARE(ppocr.attempts, 0);
            QCOMPARE(tesseract.attempts, 0);
        }
    }
    void probesTesseractLanguageData_data()
    {
        QTest::addColumn<QByteArray>("language");
        QTest::addColumn<QString>("expectedError");
        QTest::newRow("missing tessdata") << QByteArray() << QStringLiteral("tessdata");
        QTest::newRow("orientation model only") << QByteArray("osd") << QStringLiteral("tessdata");
        QTest::newRow("listed model cannot be loaded") << QByteArray("eng") << QStringLiteral("eng.traineddata");
        QTest::newRow("French recognition data") << QByteArray("fra") << QString{};
    }
    void probesTesseractLanguageData()
    {
        QFETCH(QByteArray, language);
        QFETCH(QString, expectedError);
        QTemporaryDir programs;
        QVERIFY(programs.isValid());
#ifdef Q_OS_WIN
        const auto executable = programs.filePath("tesseract.exe");
#else
        const auto executable = programs.filePath("tesseract");
#endif
        QVERIFY(QFile::copy(QStringLiteral(ZISNAP_TEST_OCR_FIXTURE), executable));
        const auto oldPath = qgetenv("PATH");
        const auto oldLanguage = qgetenv("ZISNAP_TEST_OCR_LANGUAGE");
        const auto restoreEnvironment = qScopeGuard([&] {
            qputenv("PATH", oldPath);
            if (oldLanguage.isNull()) qunsetenv("ZISNAP_TEST_OCR_LANGUAGE");
            else qputenv("ZISNAP_TEST_OCR_LANGUAGE", oldLanguage);
        });
        qputenv("PATH", QFile::encodeName(programs.path() + QDir::listSeparator()) + oldPath);
        qputenv("ZISNAP_TEST_OCR_LANGUAGE", language);
        const OcrService service(nullptr);
        const auto engines = service.engines();
        const auto it = std::ranges::find(engines, OcrEngine::Tesseract, &OcrEngineStatus::engine);
        QVERIFY(it != engines.end());
        const auto status = *it;
        QCOMPARE(status.engine, OcrEngine::Tesseract);
        QCOMPARE(status.available, expectedError.isEmpty());
        const auto result = service.recognize(QImage(8, 8, QImage::Format_RGB32), OcrEngine::Tesseract);
        if (expectedError.isEmpty()) {
            QVERIFY(status.reason.isEmpty() && result.error.isEmpty());
            QCOMPARE(result.text, QStringLiteral("texte reconnu"));
            QCOMPARE(result.engineName, QStringLiteral("Tesseract"));
        } else {
            QVERIFY(status.reason.contains(expectedError));
            QVERIFY(result.error.contains(expectedError));
            QVERIFY(result.engineName.isEmpty());
        }
    }
    void managesModelDirectoriesAndDetectsTrainedData()
    {
        const QString dirA = temp_.filePath(QStringLiteral("models-a"));
        const QString dirB = temp_.filePath(QStringLiteral("models-b"));
        QVERIFY(ModelManager::setDirectory(dirA));
        QCOMPARE(ModelManager::directory(), QDir::cleanPath(dirA));

        QFile model(QDir(dirA).filePath(QStringLiteral("custom_lang.traineddata")));
        QVERIFY(model.open(QIODevice::WriteOnly));
        model.write("stub");
        model.close();
        QVERIFY(ModelManager::installedTesseractLanguages().contains(QStringLiteral("custom_lang")));

        QString error;
        QVERIFY2(ModelManager::migrateDirectory(dirB, &error), qPrintable(error));
        QCOMPARE(ModelManager::directory(), QDir::cleanPath(dirB));
        QVERIFY(QFile::exists(QDir(dirB).filePath(QStringLiteral("custom_lang.traineddata"))));
        // Reject migrating into a subdirectory of the current model directory.
        QString cycleError;
        QVERIFY(!ModelManager::migrateDirectory(QDir(dirB).filePath(QStringLiteral("nested/sub")), &cycleError));
        QVERIFY(!cycleError.isEmpty());
        QVERIFY(!ModelManager::components().isEmpty());
    }
    void passesCustomModelDirectoryToTesseract()
    {
        QTemporaryDir programs;
        QVERIFY(programs.isValid());
#ifdef Q_OS_WIN
        const auto executable = programs.filePath("tesseract.exe");
#else
        const auto executable = programs.filePath("tesseract");
#endif
        QVERIFY(QFile::copy(QStringLiteral(ZISNAP_TEST_OCR_FIXTURE), executable));
        const QString customDir = temp_.filePath(QStringLiteral("custom-tessdata"));
        QVERIFY(ModelManager::setDirectory(customDir));
        QFile model(QDir(customDir).filePath(QStringLiteral("fra.traineddata")));
        QVERIFY(model.open(QIODevice::WriteOnly));
        model.write("stub");
        model.close();

        const auto oldPath = qgetenv("PATH");
        const auto oldLanguage = qgetenv("ZISNAP_TEST_OCR_LANGUAGE");
        const auto oldExpected = qgetenv("ZISNAP_TEST_EXPECTED_TESSDATA");
        const auto restoreEnvironment = qScopeGuard([&] {
            qputenv("PATH", oldPath);
            if (oldLanguage.isNull()) qunsetenv("ZISNAP_TEST_OCR_LANGUAGE");
            else qputenv("ZISNAP_TEST_OCR_LANGUAGE", oldLanguage);
            if (oldExpected.isNull()) qunsetenv("ZISNAP_TEST_EXPECTED_TESSDATA");
            else qputenv("ZISNAP_TEST_EXPECTED_TESSDATA", oldExpected);
        });
        qputenv("PATH", QFile::encodeName(programs.path() + QDir::listSeparator()) + oldPath);
        qputenv("ZISNAP_TEST_OCR_LANGUAGE", "fra");
        qputenv("ZISNAP_TEST_EXPECTED_TESSDATA", QFile::encodeName(QDir(customDir).absolutePath()));

        const OcrService service(nullptr);
        const auto result = service.recognize(QImage(8, 8, QImage::Format_RGB32), OcrEngine::Tesseract);
        QVERIFY(result.error.isEmpty());
        QCOMPARE(result.text, QStringLiteral("texte reconnu"));
    }
    void comparesReleaseVersionsAndParsesGitHubPayload()
    {
        QVERIFY(UpdateChecker::isNewerVersion(QStringLiteral("1.0.0"), QStringLiteral("v1.0.1")));
        QVERIFY(UpdateChecker::isNewerVersion(QStringLiteral("1.2.3"), QStringLiteral("2.0.0")));
        QVERIFY(!UpdateChecker::isNewerVersion(QStringLiteral("1.2.3"), QStringLiteral("1.2.3")));
        QVERIFY(!UpdateChecker::isNewerVersion(QStringLiteral("1.2.3"), QStringLiteral("1.1.9")));

        const QByteArray payload = "{\"tag_name\":\"v2.3.4\","
                                   "\"html_url\":\"https://github.com/zhang1253778/Zi-Snap/releases/tag/v2.3.4\","
                                   "\"body\":\"Bug fixes\"}";
        const auto newer = UpdateChecker::parseReleaseJson(payload, QStringLiteral("1.0.0"));
        QVERIFY(newer.error.isEmpty());
        QVERIFY(newer.hasUpdate);
        QCOMPARE(newer.version, QStringLiteral("2.3.4"));

        const auto same = UpdateChecker::parseReleaseJson(payload, QStringLiteral("2.3.4"));
        QVERIFY(same.error.isEmpty());
        QVERIFY(!same.hasUpdate);

        const auto invalid = UpdateChecker::parseReleaseJson("not-json", QStringLiteral("1.0.0"));
        QVERIFY(!invalid.error.isEmpty());

        // Reject untrusted or non-HTTPS release URLs and fall back to the official releases page.
        for (const char* badUrl : {"file:///etc/passwd", "javascript:alert(1)",
                                   "http://github.com/zhang1253778/Zi-Snap/releases",
                                   "https://evil.example.com/zhang1253778/Zi-Snap/releases"}) {
            const QByteArray malicious = QByteArray("{\"tag_name\":\"v9.9.9\",\"html_url\":\"") + badUrl + "\"}";
            const auto parsed = UpdateChecker::parseReleaseJson(malicious, QStringLiteral("1.0.0"));
            QVERIFY(parsed.error.isEmpty());
            QCOMPARE(parsed.url, UpdateChecker::releasesPageUrl().toString());
        }
        QVERIFY(UpdateChecker::isSafeReleaseUrl(QUrl(QStringLiteral("https://github.com/zhang1253778/Zi-Snap/releases/tag/v1.0.0"))));
        QVERIFY(!UpdateChecker::isSafeReleaseUrl(QUrl(QStringLiteral("file:///tmp/x"))));
    }
    void translatesMultipleParagraphsInParallelWhilePreservingOrder()
    {
        TranslationNetwork network;
        network.responses = {
            {R"([[["段落一"]]])"},
            {R"([[["段落二"]]])"},
            {R"([[["段落三"]]])"},
            {R"([[["段落四"]]])"},
        };
        TranslationService service(network);
        TranslationService::Settings settings;
        settings.provider = TranslationService::Provider::Online;
        const TextRecognition ocr{
            .text = QStringLiteral("First paragraph\n\nSecond paragraph\n\nThird paragraph\n\nFourth paragraph"),
            .lines = {
                {QStringLiteral("First paragraph"), QRectF(10, 10, 120, 20)},
                {QStringLiteral("Second paragraph"), QRectF(10, 60, 120, 20)},
                {QStringLiteral("Third paragraph"), QRectF(10, 110, 120, 20)},
                {QStringLiteral("Fourth paragraph"), QRectF(10, 160, 120, 20)},
            },
        };
        TranslationService::ScreenshotResult result;
        bool done = false;
        service.translateScreenshot(ocr, settings, {}, {}, [&](auto reply) {
            result = std::move(reply);
            done = true;
        });
        QTRY_VERIFY(done);
        QVERIFY(result.error.isEmpty());
        QCOMPARE(network.requests.size(), 4);
        QCOMPARE(result.paragraphs.size(), 4);
        QCOMPARE(result.paragraphs[0].text, QStringLiteral("段落一"));
        QCOMPARE(result.paragraphs[1].text, QStringLiteral("段落二"));
        QCOMPARE(result.paragraphs[2].text, QStringLiteral("段落三"));
        QCOMPARE(result.paragraphs[3].text, QStringLiteral("段落四"));
    }

    void validatesPpOcrAndOfflineTranslationManagersAndSettings()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(ModelManager::setDirectory(temp.path()));

        QCOMPARE(PpOcrEngine::variants().size(), 2);
        QCOMPARE(PpOcrEngine::clampVariant(0), PpOcrVariant::Tiny);
        QCOMPARE(PpOcrEngine::clampVariant(1), PpOcrVariant::Small);
        QCOMPARE(OcrService::engineName(OcrEngine::PpOcr), QStringLiteral("PP-OCRv6（离线增强）"));
        const QRegularExpression sha256Re(QStringLiteral("^[0-9a-f]{64}$"));
        if (PpOcrEngine::isPlatformSupported()) {
            QVERIFY(sha256Re.match(PpOcrEngine::runtimeArchiveSha256()).hasMatch());
        }
        QVERIFY(sha256Re.match(PpOcrEngine::modelArchiveSha256(PpOcrVariant::Tiny)).hasMatch());
        QVERIFY(sha256Re.match(PpOcrEngine::modelArchiveSha256(PpOcrVariant::Small)).hasMatch());
        QVERIFY(PpOcrEngine::modelArchiveSha256(PpOcrVariant::Tiny)
                != PpOcrEngine::modelArchiveSha256(PpOcrVariant::Small));
        QVERIFY(!PpOcrEngine::isInstalled(PpOcrVariant::Tiny));
        QVERIFY(!PpOcrEngine::isAnyInstalled());
        QVERIFY(!PpOcrEngine::backend().unavailableReason().isEmpty());

        // Simulate installed runtime + Tiny pack and verify detection, migration, and uninstall.
        QVERIFY(QDir().mkpath(QFileInfo(PpOcrEngine::runtimePath()).absolutePath()));
        QFile runtime(PpOcrEngine::runtimePath());
        QVERIFY(runtime.open(QIODevice::WriteOnly));
        runtime.write(QByteArray(120 * 1024, 'x'));
        runtime.close();
        QVERIFY(PpOcrEngine::isRuntimeInstalled());

        const QString tinyDir = PpOcrEngine::modelDirectory(PpOcrVariant::Tiny);
        QVERIFY(QDir().mkpath(tinyDir));
        for (const auto* name : {"det.lwm", "cls.lwm", "rec.lwm", "ppocr_keys.txt"}) {
            QFile f(QDir(tinyDir).filePath(QString::fromLatin1(name)));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("data");
            f.close();
        }
        QFile marker(QDir(tinyDir).filePath(QStringLiteral("pack.id")));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.write("ppocrv6-tiny-1.2.0");
        marker.close();
        QVERIFY(PpOcrEngine::isModelInstalled(PpOcrVariant::Tiny));
        QVERIFY(PpOcrEngine::isInstalled(PpOcrVariant::Tiny));
        QVERIFY(!PpOcrEngine::isInstalled(PpOcrVariant::Small));

        QTemporaryDir migrated;
        QVERIFY(migrated.isValid());
        QString migrateErr;
        QVERIFY(ModelManager::migrateDirectory(migrated.path(), &migrateErr));
        QVERIFY(PpOcrEngine::isInstalled(PpOcrVariant::Tiny));

        QVERIFY(PpOcrEngine::uninstall(PpOcrVariant::Tiny));
        QVERIFY(!PpOcrEngine::isInstalled(PpOcrVariant::Tiny));
        QVERIFY(!PpOcrEngine::isRuntimeInstalled());

        // Offline translation packs, pair resolution, pinned Mozilla CDN SHA-256 manifest, and provider persistence.
        QCOMPARE(OfflineTranslation::packs().size(), 8);
        for (const auto& pack : OfflineTranslation::packs()) {
            const auto hashes = OfflineTranslation::expectedPackSha256s(pack.id);
            QVERIFY2(hashes.size() >= 6, qPrintable(pack.id));
            for (const auto& h : hashes) {
                QVERIFY2(sha256Re.match(h).hasMatch(), qPrintable(pack.id + u':' + h));
            }
        }
        QCOMPARE(OfflineTranslation::resolvePairIds(QStringLiteral("zh"), QStringLiteral("en")),
                 QStringList{QStringLiteral("zh-en")});
        QCOMPARE(OfflineTranslation::resolvePairIds(QStringLiteral("en"), QStringLiteral("ja")),
                 QStringList{QStringLiteral("en-ja")});
        QCOMPARE(OfflineTranslation::resolvePairIds(QStringLiteral("zh-CN"), QStringLiteral("ja")),
                 (QStringList{QStringLiteral("zh-en"), QStringLiteral("en-ja")}));
        QVERIFY(OfflineTranslation::resolvePairIds(QStringLiteral("en"), QStringLiteral("en")).isEmpty());
        QVERIFY(!OfflineTranslation::isAnyPackInstalled());

        TranslationService::Settings settings;
        settings.provider = TranslationService::Provider::Offline;
        QVERIFY(!TranslationService::configurationError(settings).isEmpty());
        QVERIFY(TranslationService::saveSettings(settings));
        QCOMPARE(TranslationService::loadSettings().provider, TranslationService::Provider::Offline);
    }

    void extractsSafeArchivesAndBlocksTraversalSymlinksAndTampering()
    {
        auto crc32 = [](const QByteArray& data) -> uint32_t {
            uint32_t c = 0xFFFFFFFFu;
            for (unsigned char b : data) {
                c ^= b;
                for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            return ~c;
        };
        auto rawDeflate = [](const QByteArray& data) -> QByteArray {
            const QByteArray z = qCompress(data, 6);
            return z.mid(6, z.size() - 10);
        };
        auto makeGzip = [&](const QByteArray& payload) -> QByteArray {
            QByteArray gz;
            gz.append("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03", 10);
            gz.append(rawDeflate(payload));
            char tail[8]{};
            qToLittleEndian<quint32>(crc32(payload), tail);
            qToLittleEndian<quint32>(quint32(payload.size()), tail + 4);
            gz.append(tail, 8);
            return gz;
        };
        struct ZipItem { QByteArray name; QByteArray data; bool deflate = true; bool symlink = false; };
        auto makeZip = [&](const QList<ZipItem>& items) -> QByteArray {
            QByteArray out;
            QByteArray central;
            for (const auto& item : items) {
                const QByteArray body = item.deflate ? rawDeflate(item.data) : item.data;
                const quint32 offset = quint32(out.size());
                const quint16 method = item.deflate ? 8 : 0;
                const quint32 crc = crc32(item.data);
                QByteArray lh(30, '\0');
                qToLittleEndian<quint32>(0x04034B50u, lh.data());
                qToLittleEndian<quint16>(20, lh.data() + 4);
                qToLittleEndian<quint16>(method, lh.data() + 8);
                qToLittleEndian<quint32>(crc, lh.data() + 14);
                qToLittleEndian<quint32>(quint32(body.size()), lh.data() + 18);
                qToLittleEndian<quint32>(quint32(item.data.size()), lh.data() + 22);
                qToLittleEndian<quint16>(quint16(item.name.size()), lh.data() + 26);
                out.append(lh).append(item.name).append(body);

                QByteArray cd(46, '\0');
                qToLittleEndian<quint32>(0x02014B50u, cd.data());
                qToLittleEndian<quint16>((3u << 8) | 20u, cd.data() + 4); // Unix
                qToLittleEndian<quint16>(20, cd.data() + 6);
                qToLittleEndian<quint16>(method, cd.data() + 10);
                qToLittleEndian<quint32>(crc, cd.data() + 16);
                qToLittleEndian<quint32>(quint32(body.size()), cd.data() + 20);
                qToLittleEndian<quint32>(quint32(item.data.size()), cd.data() + 24);
                qToLittleEndian<quint16>(quint16(item.name.size()), cd.data() + 28);
                const quint32 extAttr = item.symlink ? (0120777u << 16) : (0100644u << 16);
                qToLittleEndian<quint32>(extAttr, cd.data() + 38);
                qToLittleEndian<quint32>(offset, cd.data() + 42);
                central.append(cd).append(item.name);
            }
            const quint32 cdOffset = quint32(out.size());
            out.append(central);
            QByteArray eocd(22, '\0');
            qToLittleEndian<quint32>(0x06054B50u, eocd.data());
            qToLittleEndian<quint16>(quint16(items.size()), eocd.data() + 8);
            qToLittleEndian<quint16>(quint16(items.size()), eocd.data() + 10);
            qToLittleEndian<quint32>(quint32(central.size()), eocd.data() + 12);
            qToLittleEndian<quint32>(cdOffset, eocd.data() + 16);
            out.append(eocd);
            return out;
        };
        auto makeTarEntry = [](const QByteArray& name, const QByteArray& data, char typeFlag = '0') -> QByteArray {
            QByteArray hdr(512, '\0');
            std::memcpy(hdr.data(), name.constData(), size_t(std::min<qsizetype>(name.size(), 99)));
            std::memcpy(hdr.data() + 100, "0000644\0", 8);
            std::memcpy(hdr.data() + 108, "0000000\0", 8);
            std::memcpy(hdr.data() + 116, "0000000\0", 8);
            const QByteArray sz = QByteArray::number(data.size(), 8).rightJustified(11, '0');
            std::memcpy(hdr.data() + 124, sz.constData(), 11);
            std::memcpy(hdr.data() + 136, "00000000000\0", 12);
            std::memset(hdr.data() + 148, ' ', 8);
            hdr[156] = typeFlag;
            std::memcpy(hdr.data() + 257, "ustar\0", 6);
            std::memcpy(hdr.data() + 263, "00", 2);
            unsigned sum = 0;
            for (unsigned char b : hdr) sum += b;
            const QByteArray chk = QByteArray::number(sum, 8).rightJustified(6, '0');
            std::memcpy(hdr.data() + 148, chk.constData(), 6);
            hdr[154] = '\0';
            hdr[155] = ' ';
            QByteArray out = hdr + data;
            if (const int rem = int(data.size() % 512); rem != 0) out.append(512 - rem, '\0');
            return out;
        };

        // 1. GZIP round-trip + size cap enforcement
        const QByteArray sampleData = QByteArray("Zi-Snap offline model payload ").repeated(400);
        const QString gzPath = temp_.filePath(QStringLiteral("sample.bin.gz"));
        {
            QFile f(gzPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeGzip(sampleData));
        }
        const QString gzOut = temp_.filePath(QStringLiteral("sample.bin"));
        QString err;
        QVERIFY2(OfflineModelDownloader::extractGzip(gzPath, gzOut, &err), qPrintable(err));
        {
            QFile f(gzOut);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), sampleData);
        }
        // Bomb/size-limit check
        SafeArchive::ExtractOptions tinyLimit;
        tinyLimit.maxTotalBytes = 128;
        QVERIFY(!SafeArchive::extractGzip(gzPath, temp_.filePath(QStringLiteral("bomb.bin")), tinyLimit, &err));

        // 2. ZIP Deflate + Stored + symlink skip + Zip-Slip rejection + prefix flat extraction
        const QString goodZip = temp_.filePath(QStringLiteral("good.zip"));
        {
            QFile f(goodZip);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeZip({
                {"runtimes/osx-arm64/native/libdemo.dylib", sampleData, true, false},
                {"runtimes/osx-arm64/native/stored.txt", "hello-stored", false, false},
                {"runtimes/osx-arm64/native/link.so", "/etc/passwd", false, true},
            }));
        }
        const QString zipDir = temp_.filePath(QStringLiteral("zip-out"));
        QVERIFY2(OfflineModelDownloader::extractZip(goodZip, zipDir, &err), qPrintable(err));
        QVERIFY(QFileInfo(QDir(zipDir).filePath(QStringLiteral("runtimes/osx-arm64/native/libdemo.dylib"))).isFile());
        QVERIFY(QFileInfo(QDir(zipDir).filePath(QStringLiteral("runtimes/osx-arm64/native/stored.txt"))).isFile());
        QVERIFY(!QFileInfo::exists(QDir(zipDir).filePath(QStringLiteral("runtimes/osx-arm64/native/link.so"))));

        const QString flatDir = temp_.filePath(QStringLiteral("zip-flat"));
        QVERIFY2(OfflineModelDownloader::extractZipPrefixFlat(goodZip, QStringLiteral("runtimes/osx-arm64/native/*"), flatDir, &err),
                 qPrintable(err));
        QVERIFY(QFileInfo(QDir(flatDir).filePath(QStringLiteral("libdemo.dylib"))).isFile());
        QVERIFY(QFileInfo(QDir(flatDir).filePath(QStringLiteral("stored.txt"))).isFile());
        QVERIFY(!QFileInfo::exists(QDir(flatDir).filePath(QStringLiteral("link.so"))));

        const QString evilZip = temp_.filePath(QStringLiteral("evil.zip"));
        {
            QFile f(evilZip);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeZip({{"../escape.txt", "pwned", true, false}}));
        }
        QVERIFY(!OfflineModelDownloader::extractZip(evilZip, temp_.filePath(QStringLiteral("zip-evil-out")), &err));
        QVERIFY(!QFileInfo::exists(temp_.filePath(QStringLiteral("escape.txt"))));

        // 3. TAR.GZ extraction + symlink skip + path traversal rejection + cancellation
        const QString goodTarGz = temp_.filePath(QStringLiteral("good.tar.gz"));
        {
            QByteArray tar;
            tar.append(makeTarEntry("pkg/model.bin", sampleData, '0'));
            tar.append(makeTarEntry("pkg/evil_link", "/etc/passwd", '2'));
            tar.append(1024, '\0');
            QFile f(goodTarGz);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeGzip(tar));
        }
        const QString tarOut = temp_.filePath(QStringLiteral("tar-out"));
        QVERIFY2(OfflineModelDownloader::extractTarGz(goodTarGz, tarOut, &err), qPrintable(err));
        QCOMPARE(QFileInfo(QDir(tarOut).filePath(QStringLiteral("pkg/model.bin"))).size(), sampleData.size());
        QVERIFY(!QFileInfo::exists(QDir(tarOut).filePath(QStringLiteral("pkg/evil_link"))));

        std::atomic<bool> alreadyCancelled{true};
        QVERIFY(!OfflineModelDownloader::extractTarGz(goodTarGz, temp_.filePath(QStringLiteral("tar-cancelled")), &err, &alreadyCancelled));

        const QString evilTarGz = temp_.filePath(QStringLiteral("evil.tar.gz"));
        {
            QByteArray tar = makeTarEntry("../../outside.txt", "bad", '0') + QByteArray(1024, '\0');
            QFile f(evilTarGz);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeGzip(tar));
        }
        QVERIFY(!OfflineModelDownloader::extractTarGz(evilTarGz, temp_.filePath(QStringLiteral("tar-evil-out")), &err));

        // 4. Downloader security policies: HTTPS enforcement, no third-party proxy by default, SHA-256 sidecar & binary verification
        QCOMPARE(OfflineModelDownloader::githubMirrors(QStringLiteral("https://github.com/org/repo/a.zip")).size(), 1);
        QVERIFY(OfflineModelDownloader::githubMirrors(QStringLiteral("https://github.com/org/repo/a.zip"), true).size() > 1);
        std::atomic<bool> notCancelled{false};
        QString dlErr;
        QVERIFY(!OfflineModelDownloader::downloadFile(
            QStringLiteral("http://example.com/file.bin"), temp_.filePath(QStringLiteral("insecure.bin")),
            notCancelled, {}, &dlErr));
        QVERIFY(dlErr.contains(QStringLiteral("HTTPS")));

        const QString binPath = temp_.filePath(QStringLiteral("fake_runtime.bin"));
        {
            QByteArray binary(70 * 1024, '\0');
#if defined(Q_OS_MACOS)
            binary[0] = char(0xCF); binary[1] = char(0xFA); binary[2] = char(0xED); binary[3] = char(0xFE);
#elif defined(Q_OS_WIN)
            binary[0] = 'M'; binary[1] = 'Z';
#else
            binary[0] = 0x7F; binary[1] = 'E'; binary[2] = 'L'; binary[3] = 'F';
#endif
            QFile f(binPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(binary);
        }
        QVERIFY2(OfflineModelDownloader::writeSha256Sidecar(binPath, &err), qPrintable(err));
        QVERIFY2(OfflineModelDownloader::verifyNativeLibraryBinary(binPath, &err), qPrintable(err));
        // Tamper one byte and confirm sidecar verification catches it.
        {
            QFile f(binPath);
            QVERIFY(f.open(QIODevice::ReadWrite));
            QVERIFY(f.seek(100));
            f.write("Z", 1);
        }
        QVERIFY(!OfflineModelDownloader::verifyNativeLibraryBinary(binPath, &err));

        // 5. Stale temp file cleanup removes _pkg / .part / .tmp / .staging while preserving valid files.
        const QString cleanRoot = temp_.filePath(QStringLiteral("model-clean"));
        QVERIFY(ModelManager::setDirectory(cleanRoot));
        QVERIFY(QDir().mkpath(QDir(cleanRoot).filePath(QStringLiteral("ppocr/runtime/_pkg"))));
        const QString stalePart = QDir(cleanRoot).filePath(QStringLiteral("ppocr/model.zip.part"));
        const QString keepFile = QDir(cleanRoot).filePath(QStringLiteral("ppocr/keep.txt"));
        for (const QString& p : {stalePart, keepFile}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
        }
        QVERIFY(ModelManager::cleanupStaleTempFiles() >= 2);
        QVERIFY(!QDir(QDir(cleanRoot).filePath(QStringLiteral("ppocr/runtime/_pkg"))).exists());
        QVERIFY(!QFileInfo::exists(stalePart));
        QVERIFY(QFileInfo::exists(keepFile));

        // 6. TranslationService rejects oversized HTTP responses cleanly.
        TranslationNetwork oversizedNet;
        oversizedNet.responses = {{QByteArray(5 * 1024 * 1024, 'a')}};
        TranslationService service(oversizedNet);
        TranslationService::Settings settings;
        settings.provider = TranslationService::Provider::LibreTranslate;
        settings.endpoint = QStringLiteral("https://translate.example.com/translate");
        settings.quickSource = QStringLiteral("en");
        settings.quickTarget = QStringLiteral("zh");
        QString trError;
        bool trDone = false;
        service.requestQuick(settings, QStringLiteral("hello"), {},
                             [&](const QString&, const QString& e) {
                                 trError = e;
                                 trDone = true;
                             });
        QTRY_VERIFY(trDone);
        QVERIFY(!trError.isEmpty());
    }

    void preparesSystemOcrImagesWithUpscalingBackgroundPaddingAndInverseTransform()
    {
        // Wide capture (>= 1000 px) still upscales 2x within MaxImageDimension and preserves dark border color.
        QImage darkWide(1200, 120, QImage::Format_RGB32);
        darkWide.fill(QColor(0x1E, 0x1E, 0x1E));
        const auto preparedWide = OcrService::prepareImageForSystemOcr(darkWide, 2600);
        QCOMPARE(preparedWide.image.size(), QSize(2440, 280));
        QCOMPARE(preparedWide.image.pixelColor(2, 2), QColor(0x1E, 0x1E, 0x1E));
        const QRectF mappedWide = preparedWide.toOriginal.mapRect(QRectF(20, 20, 2400, 240));
        QCOMPARE(mappedWide.toRect(), QRect(0, 0, 1200, 120));

        // Tiny single-line capture upscales 3x with 20px border padding and exact inverse mapping.
        QImage tinyLine(200, 40, QImage::Format_RGB32);
        tinyLine.fill(Qt::white);
        const auto preparedTiny = OcrService::prepareImageForSystemOcr(tinyLine, 2600);
        QCOMPARE(preparedTiny.image.size(), QSize(640, 160));
        QCOMPARE(preparedTiny.image.pixelColor(0, 0), QColor(Qt::white));
        const QRectF mappedTiny = preparedTiny.toOriginal.mapRect(QRectF(20 + 30, 20 + 15, 300, 60));
        QVERIFY(qFuzzyCompare(mappedTiny.left(), 10.0));
        QVERIFY(qFuzzyCompare(mappedTiny.top(), 5.0));
        QVERIFY(qFuzzyCompare(mappedTiny.width(), 100.0));
        QVERIFY(qFuzzyCompare(mappedTiny.height(), 20.0));
        QCOMPARE(mappedTiny.toRect(), QRect(10, 5, 100, 20));

        // Oversized capture downscales to stay within maxDimension including padding.
        QImage huge(3200, 1600, QImage::Format_RGB32);
        huge.fill(Qt::white);
        const auto preparedHuge = OcrService::prepareImageForSystemOcr(huge, 2600);
        QVERIFY(preparedHuge.image.width() <= 2600);
        QVERIFY(preparedHuge.image.height() <= 2600);
        const QRectF innerRect(20, 20, preparedHuge.image.width() - 40, preparedHuge.image.height() - 40);
        const QRectF mappedHuge = preparedHuge.toOriginal.mapRect(innerRect);
        QCOMPARE(mappedHuge.toRect(), QRect(0, 0, 3200, 1600));
    }

    void schedulesIdleModelUnloadWithoutInterruptingActiveUse()
    {
        QCOMPARE(PpOcrEngine::idleUnloadTimeoutMs(), 90'000);
        QCOMPARE(OfflineTranslation::idleUnloadTimeoutMs(), 120'000);

        std::atomic<int> releases{0};
        IdleReleaseScheduler scheduler(40, [&](quint64 generation) {
            if (scheduler.isIdleAt(generation)) releases.fetch_add(1);
        });

        // While active guard is held, idle unload must never run.
        {
            IdleReleaseScheduler::ActiveGuard guard(scheduler);
            QTest::qWait(80);
            QCOMPARE(releases.load(), 0);
        }
        // Once idle for >40ms, background unload fires once.
        QTRY_COMPARE(releases.load(), 1);

        // Cancelling before timeout suppresses unload.
        {
            IdleReleaseScheduler::ActiveGuard guard(scheduler);
        }
        scheduler.cancel();
        QTest::qWait(80);
        QCOMPARE(releases.load(), 1);

        // Concurrent tasks finishing together must reliably schedule exactly one unload per round.
        for (int round = 0; round < 5; ++round) {
            const int before = releases.load();
            std::atomic<int> ready{0};
            std::atomic<bool> go{false};
            constexpr int kThreads = 10;
            std::vector<std::thread> workers;
            workers.reserve(kThreads);
            for (int t = 0; t < kThreads; ++t) {
                workers.emplace_back([&] {
                    IdleReleaseScheduler::ActiveGuard guard(scheduler);
                    ready.fetch_add(1, std::memory_order_release);
                    while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
                });
            }
            while (ready.load(std::memory_order_acquire) < kThreads) std::this_thread::yield();
            go.store(true, std::memory_order_release);
            for (auto& w : workers) w.join();
            QTRY_COMPARE(releases.load(), before + 1);
        }

        // Re-entering before timeout invalidates the previous idle timer.
        const int beforeRenew = releases.load();
        {
            IdleReleaseScheduler::ActiveGuard first(scheduler);
        }
        QTest::qWait(20);
        {
            IdleReleaseScheduler::ActiveGuard second(scheduler);
            QTest::qWait(40);
            QCOMPARE(releases.load(), beforeRenew);
        }
        QTRY_COMPARE(releases.load(), beforeRenew + 1);

        // Short-lived scheduler destroyed while timer is pending must not invoke callback or crash.
        std::atomic<int> deadReleases{0};
        {
            IdleReleaseScheduler shortLived(25, [&](quint64) { deadReleases.fetch_add(1); });
            IdleReleaseScheduler::ActiveGuard guard(shortLived);
        }
        QTest::qWait(70);
        QCOMPARE(deadReleases.load(), 0);
    }
};

} // namespace

QTEST_MAIN(CoreTextTests)
#include "text_tests.moc"
