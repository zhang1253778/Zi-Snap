#include "text/model_manager.h"
#include "text/ocr_service.h"
#include "text/translation_service.h"
#include "text/update_checker.h"
#include "support/core_test_base.h"
#include "support/text_fixtures.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QUrlQuery>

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
        const auto messages = request.value(QStringLiteral("messages")).toArray();
        QVERIFY(messages.at(0).toObject().value(QStringLiteral("content")).toString().contains(settings.prompt));
        const auto input = QJsonDocument::fromJson(messages.at(1).toObject().value(QStringLiteral("content")).toString().toUtf8());
        QCOMPARE(input.object().value(QStringLiteral("segments")).toArray().count(), 2);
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
        const auto status = service.engines().first();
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
};

} // namespace

QTEST_MAIN(CoreTextTests)
#include "text_tests.moc"
