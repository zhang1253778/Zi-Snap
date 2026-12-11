#include "annotation/annotation_document.h"
#include "capture/capture_selection.h"
#include "capture/capture_session_controller.h"
#include "../src/internal/recording_backends.h"
#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "config/clipboard_history.h"
#include "imaging/collage_document.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_edit_document.h"
#include "imaging/image_io.h"
#include "text/model_manager.h"
#include "text/ocr_service.h"
#include "text/translation_service.h"
#include "text/update_checker.h"
#include "vision/qrcode_service.h"
#include "qr_fixtures.h"

#include <QBuffer>
#include <QClipboard>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrlQuery>

#include <utility>

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

namespace {

const auto clipboardText = QStringLiteral("Clipboard before export");

class StubOcrBackend final : public OcrBackend
{
public:
    explicit StubOcrBackend(OcrEngine engine) : engine_(engine) {}
    OcrEngine engine() const override { return engine_; }
    QString unavailableReason() const override { return available ? QString{} : QStringLiteral("unavailable"); }
    TextRecognition recognize(const QImage&) const override
    {
        if (!available) return {.error = unavailableReason()};
        ++attempts;
        return result;
    }

    bool available = true;
    TextRecognition result;
    mutable int attempts = 0;

private:
    OcrEngine engine_;
};

class TranslationReply final : public QNetworkReply
{
public:
    TranslationReply(const QByteArray& data, int status, QObject* parent) : QNetworkReply(parent)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (status >= 400) setError(QNetworkReply::UnknownContentError, QStringLiteral("fixture HTTP error"));
        buffer_.setData(data);
        buffer_.open(ReadOnly);
        open(ReadOnly);
        QTimer::singleShot(0, this, [this] {
            setFinished(true);
            emit readyRead();
            emit finished();
        });
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return buffer_.bytesAvailable() + QNetworkReply::bytesAvailable(); }

private:
    qint64 readData(char* data, qint64 size) override { return buffer_.read(data, size); }
    QBuffer buffer_;
};

class TranslationNetwork final : public QNetworkAccessManager
{
public:
    struct Response { QByteArray data; int status = 200; };
    QList<Response> responses;
    QList<QNetworkRequest> requests;
    QList<QByteArray> bodies;

private:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& outgoing, QIODevice* data) override
    {
        requests.append(outgoing);
        bodies.append(data ? data->readAll() : QByteArray{});
        auto reply = responses.takeFirst();
        return new TranslationReply(reply.data, reply.status, this);
    }
};

struct RecordingProbe
{
    QList<QImage> frames;
    QList<qint64> timestamps;
    QList<qint64> audioSegments;
    QStringList saveAttempts;
    std::function<void(bool)> audioReady;
    bool audioStarting = false;
    int destroyed = 0;
};

class StubRecording final : public VideoRecording
{
public:
    explicit StubRecording(RecordingProbe& probe) : probe_(probe) {}
    ~StubRecording() override { ++probe_.destroyed; }

    bool add(const QImage& frame, qint64 timestamp) override
    {
        probe_.frames.append(frame);
        probe_.timestamps.append(timestamp);
        return true;
    }

    bool save(const QString& path) override
    {
        probe_.saveAttempts.append(path);
        return path == QStringLiteral("retry.mp4");
    }

    int frames() const override { return int(probe_.frames.size()); }
    QString formatName() const override { return QStringLiteral("MP4"); }
    QString suffix() const override { return QStringLiteral("mp4"); }
    QStringList missingAudioTracks() const override { return {QStringLiteral("麦克风")}; }

    void startAudio(QObject&, std::function<void(bool)> completed) override
    {
        probe_.audioStarting = true;
        probe_.audioReady = std::move(completed);
    }

    void beginAudioSegment(qint64 timestamp) override { probe_.audioSegments.append(timestamp); }
    void stopAudio() override { probe_.audioStarting = false; }

private:
    RecordingProbe& probe_;
};

class CoreTests : public QObject
{
    Q_OBJECT

private slots:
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

    void initTestCase()
    {
        QVERIFY(temp_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("ZiSnapCoreTests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp_.path());
    }

    void init()
    {
        QSettings().clear();
        QGuiApplication::clipboard()->setText(clipboardText);
    }

    void persistsSettingsAppearanceAndBehavior()
    {
        QVERIFY(!CapturePreferences::load().clipboardHistoryEnabled);
        CapturePreferences preferences;
        preferences.finishAction = CapturePreferences::FinishAction::SaveCopyFile;
        preferences.pinWheel = CapturePreferences::PinWheel::Opacity;
        preferences.pinCloseOnDoubleClick = true;
        preferences.pinAutoFit = false;
        preferences.pinBorder = false;
        preferences.pinBorderColor = QColor("#aabbcc");
        preferences.pinBorderWidth = 5;
        preferences.pinBorderRadius = 18;
        preferences.recordingFormat = RecordingFormat::Gif;
        preferences.recordSystemAudio = true;
        preferences.recordMicrophone = true;
        preferences.ocrReflow = true;
        preferences.quickTranslateNewSession = true;
        preferences.clipboardHistoryEnabled = true;
        preferences.historyHoverPreview = false;
        preferences.featureTips = false;
        preferences.toolbarAppearance = {2, CaptureToolbar::Theme::Custom, QColor("#123456"), QColor("#eeeeee"), QColor("#ff8800")};
        QVERIFY(preferences.save());
        QVERIFY(CapturePreferences::load() == preferences);
        preferences.reset(CapturePreferences::Section::Basic);
        QCOMPARE(preferences.finishAction, CapturePreferences::FinishAction::CopyImage);
        QCOMPARE(preferences.pinWheel, CapturePreferences::PinWheel::Zoom);
        QVERIFY(preferences.atDefaults(CapturePreferences::Section::Basic));
        QVERIFY(!preferences.atDefaults(CapturePreferences::Section::Appearance));
        QVERIFY(!preferences.atDefaults(CapturePreferences::Section::Recording));
        QCOMPARE(preferences.toolbarAppearance.theme, CaptureToolbar::Theme::Custom);
        preferences.reset(CapturePreferences::Section::Toolbar);
        QVERIFY(preferences.atDefaults(CapturePreferences::Section::Toolbar));
        QCOMPARE(preferences.pinBorderColor, QColor("#aabbcc"));
        QVERIFY(preferences.save());
        QVERIFY(CapturePreferences::load() == preferences);
    }

    void remembersScreenshotShadowSeparatelyFromOtherCaptureSettings()
    {
        using Shadow = CapturePreferences::ScreenshotShadow;
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), (Shadow{false, QColor(0, 0, 0, 64)}));
        const Shadow enabled{true, QColor(22, 119, 255, 43)};
        CapturePreferences::saveScreenshotShadow(enabled);
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), enabled);
        auto preferences = CapturePreferences::load();
        preferences.screenshotCornerRadius = 12;
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), enabled);

        const Shadow disabled{false, enabled.color};
        CapturePreferences::saveScreenshotShadow(disabled);
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), disabled);
        QCOMPARE(CapturePreferences::load().screenshotCornerRadius, 12);
    }

    void finishesCapturesWithTheConfiguredClipboardPayload_data()
    {
        QTest::addColumn<int>("action");
        QTest::newRow("copy image") << 0;
        QTest::newRow("save and copy image") << 1;
        QTest::newRow("save and copy file") << 2;
    }

    void finishesCapturesWithTheConfiguredClipboardPayload()
    {
        QFETCH(int, action);
        QTemporaryDir directory;
        CapturePreferences preferences;
        preferences.finishAction = CapturePreferences::FinishAction(action);
        preferences.output(CaptureOutputKind::Screenshot) = {directory.path(), QStringLiteral("result"), -1};
        QImage image(40, 30, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(ExportService::finishCapture(image, preferences, {.cornerRadius = 6}));
        const auto* clipboard = QGuiApplication::clipboard()->mimeData();
        if (action == 0) {
            QVERIFY(QDir(directory.path()).entryList(QDir::Files).isEmpty());
            QVERIFY(savedCaptures().isEmpty());
        } else {
            const auto path = directory.filePath(QStringLiteral("result.png"));
            QVERIFY(QFileInfo::exists(path));
            QCOMPARE(savedCaptures().first().path, path);
            QCOMPARE(ImageIO::read(path).pixelColor(0, 0).alpha(), 0);
            if (action == 2) QCOMPARE(clipboard->urls(), QList<QUrl>{QUrl::fromLocalFile(path)});
        }
        if (action != 2) {
            QCOMPARE(QGuiApplication::clipboard()->image().size(), image.size());
            QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(0, 0).alpha(), 0);
        }
    }

    void persistsOrderedCaptureToolbarAndKeepsRequiredTools()
    {
        using CaptureToolbar::Item;
        const auto defaults = CaptureToolbar::defaults();
        QCOMPARE(CaptureToolbar::subTools(Item::Arrow), (CaptureToolbar::Layout{Item::Arrow, Item::Line}));
        QCOMPARE(CaptureToolbar::subTools(Item::Mosaic), (CaptureToolbar::Layout{Item::Mosaic, Item::Watermark}));
        QVERIFY(!defaults.contains(Item::Watermark) && !defaults.contains(Item::Line));
        auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.captureToolbar, defaults);
        const auto hidden = CaptureToolbar::moved(defaults, Item::Pen, -1);
        QVERIFY(!hidden.contains(Item::Pen));
        QCOMPARE(CaptureToolbar::moved(hidden, Item::Copy, -1), hidden);
        const auto reordered = CaptureToolbar::moved(hidden, Item::Ocr, 0);
        QCOMPARE(reordered.first(), Item::Ocr);
        preferences.captureToolbar = CaptureToolbar::moved(reordered, Item::Pen, 2);
        QCOMPARE(preferences.captureToolbar.at(2), Item::Pen);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().captureToolbar, preferences.captureToolbar);

        const CaptureToolbar::Layout decoded{Item::Pin, Item::Copy, Item::Cancel};
        QCOMPARE(CaptureToolbar::decode({QStringLiteral("pin"), QStringLiteral("missing"),
                                         QStringLiteral("copy"), QStringLiteral("pin")}), decoded);
        QCOMPARE(CaptureToolbar::decode({QStringLiteral("patina"), QStringLiteral("watermark"),
                                         QStringLiteral("highlight"), QStringLiteral("line")}),
                 (CaptureToolbar::Layout{Item::Mosaic, Item::Arrow, Item::Cancel, Item::Copy}));
        QCOMPARE(CaptureToolbar::decode({QStringLiteral("highlight"), QStringLiteral("pin"), QStringLiteral("copy")}),
                 decoded);
        QSettings().setValue(QStringLiteral("appearance/captureToolbar"),
                             QStringList{QStringLiteral("highlight"), QStringLiteral("pin"), QStringLiteral("arrow"),
                                         QStringLiteral("line"), QStringLiteral("mosaic"), QStringLiteral("watermark"),
                                         QStringLiteral("copy")});
        const auto migrated = CapturePreferences::load().captureToolbar;
        QCOMPARE(migrated, (CaptureToolbar::Layout{Item::Pin, Item::Arrow, Item::Mosaic, Item::Copy, Item::Cancel}));
        preferences.captureToolbar = CaptureToolbar::moved(migrated, Item::Mosaic, -1);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().captureToolbar, preferences.captureToolbar);
        preferences.captureToolbar = defaults;
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().captureToolbar, defaults);
    }

    void removesLegacyHighlightFromSavedToolbarLayouts()
    {
        const auto screenshotKey = QStringLiteral("appearance/captureToolbar");
        const auto demoKey = QStringLiteral("appearance/toolbarLayout_2");
        const auto pinKey = QStringLiteral("appearance/toolbarLayout_3");
        const auto sizeKey = QStringLiteral("appearance/toolbarSize");
        const auto highlight = QStringLiteral("highlight");
        const QStringList screenshot{QStringLiteral("pin"), QStringLiteral("watermark"),
                                     QStringLiteral("unknown-tool"), QStringLiteral("copy")};
        const QStringList pin{QStringLiteral("pen"), QStringLiteral("divider"), QStringLiteral("copy")};
        QSettings settings;
        auto oldScreenshot = screenshot;
        oldScreenshot.prepend(highlight);
        oldScreenshot.insert(2, highlight);
        settings.setValue(screenshotKey, oldScreenshot);
        settings.setValue(demoKey, QStringList{highlight});
        settings.setValue(pinKey, pin);
        settings.setValue(sizeKey, 2);
        settings.sync();

        const auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.captureToolbar, CaptureToolbar::decode(screenshot));
        QCOMPARE(preferences.toolbarLayout(CaptureToolbar::Kind::Demo), CaptureToolbar::decode({}));
        QCOMPARE(preferences.toolbarLayout(CaptureToolbar::Kind::Pin), CaptureToolbar::decode(pin));
        QCOMPARE(preferences.toolbarAppearance.size, 2);

        QFile file(settings.fileName());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("highlight"));
        QCOMPARE(settings.allKeys(), (QStringList{screenshotKey, demoKey, pinKey, sizeKey}));
        QCOMPARE(settings.value(screenshotKey).toStringList(), screenshot);
        QCOMPARE(settings.value(demoKey).toStringList(), QStringList{});
        QCOMPARE(settings.value(pinKey).toStringList(), pin);
        QCOMPARE(settings.value(sizeKey).toInt(), 2);
    }

    void laysOutAndComposesCollageLayers()
    {
        CollageDocument document;
        auto properties = document.properties();
        properties.size = QSize(220, 100);
        properties.margin = 8;
        properties.gap = 12;
        properties.background = Qt::transparent;
        document.setProperties(properties);
        document.setLayout(CollageDocument::Layout::Horizontal);
        QImage red(32, 32, QImage::Format_RGB32);
        red.fill(Qt::red);
        QImage blue(32, 32, QImage::Format_RGB32);
        blue.fill(Qt::blue);
        const auto first = document.add({{QStringLiteral("red.png"), red}, {QStringLiteral("blue.png"), blue}});
        const auto second = document.layers().last().id;
        QCOMPARE(document.layer(first).bounds, QRectF(14, 8, 84, 84));
        QCOMPARE(document.layer(second).bounds, QRectF(122, 8, 84, 84));
        const auto arranged = document.render();
        QCOMPARE(arranged.size(), properties.size);
        QCOMPARE(arranged.pixelColor(56, 50), QColor(Qt::red));
        QCOMPARE(arranged.pixelColor(164, 50), QColor(Qt::blue));
        QCOMPARE(arranged.pixelColor(110, 50).alpha(), 0);

        document.reorder({second, first});
        QCOMPARE(document.render().pixelColor(56, 50), QColor(Qt::blue));
        document.setLayerBounds(first, QRectF(14, 8, 84, 84));
        QCOMPARE(document.layout(), CollageDocument::Layout::Free);
        QCOMPARE(document.layerAt(QPointF(56, 50)), std::optional(second));
        document.reorder({first, second});
        QCOMPARE(document.layerAt(QPointF(56, 50)), std::optional(first));
        QCOMPARE(document.render().pixelColor(56, 50), QColor(Qt::red));
        document.remove({second});
        document.setLayerBounds(first, QRectF(-20, -10, 60, 60));
        QCOMPARE(document.layer(first).bounds, QRectF(0, 0, 60, 60));
        properties.radius = 14;
        document.setProperties(properties);
        const auto rounded = document.render();
        QCOMPARE(rounded.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(rounded.pixelColor(30, 30), QColor(Qt::red));
    }

    void arrangesOnlyMarqueeLayersAndReplacesInPlace()
    {
        using Layout = CollageDocument::Layout;
        CollageDocument document;
        auto properties = document.properties();
        properties.size = QSize(400, 300);
        document.setProperties(properties);
        QImage red(50, 50, QImage::Format_RGB32);
        red.fill(Qt::red);
        document.add({{QStringLiteral("a"), red}, {QStringLiteral("b"), red}, {QStringLiteral("c"), red}});
        const auto a = document.layers()[0].id;
        const auto b = document.layers()[1].id;
        const auto c = document.layers()[2].id;
        document.setLayerBounds(a, QRectF(12, 12, 50, 50));
        document.setLayerBounds(b, QRectF(82, 64, 50, 50));
        const auto other = QRectF(260, 180, 50, 50);
        document.setLayerBounds(c, other);

        const auto selection = document.layersIn(QRectF(0, 0, 150, 125));
        QCOMPARE(selection, (QSet<quint64>{a, b}));
        const auto original = document.layers();
        document.setLayout(Layout::Horizontal, selection);
        QCOMPARE(document.layer(c).bounds, other);
        QCOMPARE(document.layer(a).bounds.center().y(), document.layer(b).bounds.center().y());
        const auto slot = document.layer(a).bounds;
        QVERIFY(document.undo());
        QCOMPARE(document.layers(), original);
        QVERIFY(document.redo());
        QCOMPARE(document.layer(a).bounds, slot);

        QImage green(120, 40, QImage::Format_RGB32);
        green.fill(Qt::green);
        QVERIFY(document.replace(a, {QStringLiteral("replacement"), green}));
        QCOMPARE(document.layer(a).bounds, slot);
        QCOMPARE(document.layers().size(), 3);
        QCOMPARE(document.render().pixelColor(slot.center().toPoint()), QColor(Qt::green));
        QVERIFY(document.undo());
        QCOMPARE(document.layer(a).asset.image, red);
        QCOMPARE(document.layer(a).bounds, slot);
        QVERIFY(document.redo());
        QCOMPARE(document.layer(a).asset.image, green);
    }

    void growsEachUnlockedAxisAndUndoesAnEntireMove()
    {
        CollageDocument document;
        auto properties = document.properties();
        properties.margin = 10;
        properties.gap = 6;
        document.setProperties(properties);
        document.setLayout(CollageDocument::Layout::Horizontal);
        QImage image(80, 40, QImage::Format_RGB32);
        image.fill(Qt::red);
        document.add({{QStringLiteral("a"), image}, {QStringLiteral("b"), image}});
        QCOMPARE(document.render().size(), QSize(186, 60));
        properties.size.setWidth(200);
        document.setProperties(properties);
        QCOMPARE(document.canvasRect().width(), 200);
        document.setLayout(CollageDocument::Layout::Free);
        const auto board = document.canvasRect();
        const auto id = document.layers().first().id;
        const auto original = document.layers();
        document.beginMove();
        document.previewMove({id}, QPointF(-500, 100));
        document.previewMove({id}, QPointF(-500, -150));
        document.finishMove();
        QCOMPARE(document.layer(id).bounds.topLeft(), QPointF(0, original.first().bounds.top() - 150));
        QCOMPARE(document.canvasRect().width(), 200);
        QVERIFY(document.canvasRect().top() < board.top());
        QVERIFY(document.canvasRect().height() > board.height());
        QCOMPARE(document.render().pixelColor((document.layer(id).bounds.center() - document.canvasRect().topLeft()).toPoint()),
                 QColor(Qt::red));
        const auto moved = document.canvasRect();
        QVERIFY(document.undo());
        QCOMPARE(document.layers(), original);
        QCOMPARE(document.canvasRect(), board);
        QVERIFY(document.redo());
        QCOMPARE(document.canvasRect(), moved);
        QVERIFY(document.undo());
        properties.background = Qt::blue;
        document.setProperties(properties);
        QVERIFY(!document.canRedo());
    }

    void annotationDocumentRendersToolsAtNativeResolution()
    {
        QImage base(320, 240, QImage::Format_RGB32);
        base.fill(Qt::white);
        base.setDevicePixelRatio(2);
        const QRectF bounds(QPointF(), base.deviceIndependentSize());
        AnnotationDocument document;
        document.setGeometry(bounds, bounds);
        document.style().color = Qt::red;
        const auto draw = [&](AnnotationTool tool, QPointF start, QPointF end) {
            document.begin(tool, start);
            document.move(end);
            document.end(end, base);
        };

        document.style().filled = true;
        draw(AnnotationTool::Rectangle, {10, 10}, {30, 30});
        draw(AnnotationTool::Arrow, {45, 20}, {85, 20});
        draw(AnnotationTool::Pen, {95, 20}, {135, 20});
        document.begin(AnnotationTool::Text, {12, 64});
        const auto beforeText = document.render(base);
        document.finishText(QStringLiteral("Test"));
        const auto afterText = document.render(base);
        QVERIFY(afterText != beforeText);
        draw(AnnotationTool::Number, {105, 78}, {105, 78});
        draw(AnnotationTool::Number, {135, 78}, {135, 78});
        QCOMPARE(document.annotations()[4].number, 1);
        QCOMPARE(document.annotations()[5].number, 2);
        QVERIFY(document.undo());
        draw(AnnotationTool::Number, {135, 78}, {135, 78});
        QCOMPARE(document.annotations().last().number, 2);
        document.style().letters = true;
        draw(AnnotationTool::Number, {72, 78}, {72, 78});
        QCOMPARE(document.annotations().last().number, 1);

        const auto rendered = document.render(base);
        QCOMPARE(rendered.size(), base.size());
        QCOMPARE(rendered.devicePixelRatio(), 2.0);
        QCOMPARE(rendered.pixelColor(40, 40), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(108, 40), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(220, 40), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(188, 156), QColor(Qt::red));
        QCOMPARE(base.pixelColor(40, 40), QColor(Qt::white));

        document.clear();
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        document.size(AnnotationTool::Mosaic) = 10;
        draw(AnnotationTool::Mosaic, {20, 20}, {60, 60});
        const auto mosaic = document.render(base);
        QCOMPARE(mosaic.pixelColor(61, 61), mosaic.pixelColor(62, 61));
        QVERIFY(mosaic.pixelColor(61, 61) != base.pixelColor(61, 61));
        QCOMPARE(mosaic.pixelColor(5, 5), base.pixelColor(5, 5));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), base);
    }

    void paintsMosaicAlongTheBrushPath()
    {
        QImage base(160, 120, QImage::Format_RGB32);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.size(AnnotationTool::Mosaic) = mosaicBrushWidths.front();
        document.begin(AnnotationTool::Mosaic, {24, 24});
        document.move({104, 24});
        document.end({104, 88}, base);
        QVERIFY(!document.annotations().front().hasBoxHandles());
        const auto stroke = document.render(base);
        QVERIFY(stroke.pixelColor(50, 24) != base.pixelColor(50, 24));
        QVERIFY(stroke.pixelColor(104, 60) != base.pixelColor(104, 60));
        QCOMPARE(stroke.pixelColor(50, 60), base.pixelColor(50, 60));
        QCOMPARE(stroke.pixelColor(50, 31), base.pixelColor(50, 31));

        document.size(AnnotationTool::Mosaic) = mosaicBrushWidths.back();
        document.begin(AnnotationTool::Mosaic, {52, 72});
        document.end({52, 72}, base);
        const auto dab = document.render(base);
        QVERIFY(dab.pixelColor(64, 72) != base.pixelColor(64, 72));
        QCOMPARE(dab.pixelColor(72, 72), base.pixelColor(72, 72));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), stroke);
        QVERIFY(document.redo());
        QCOMPARE(document.render(base), dab);
    }

    void annotationDocumentUndoesAnEntireEraseGesture()
    {
        QImage base(170, 100, QImage::Format_RGB32);
        base.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.size(AnnotationTool::Pen) = 6;
        for (int y : {30, 60}) {
            document.begin(AnnotationTool::Pen, {20, qreal(y)});
            document.end({130, qreal(y)}, base);
        }
        const auto both = document.render(base);
        document.size(AnnotationTool::Eraser) = 4;
        document.begin(AnnotationTool::Eraser, {75, 40});
        document.end({75, 50}, base);
        QCOMPARE(document.render(base), both);
        document.size(AnnotationTool::Eraser) = 24;
        document.begin(AnnotationTool::Eraser, {75, 40});
        document.end({75, 50}, base);
        QCOMPARE(document.render(base), base);
        QCOMPARE(document.size(AnnotationTool::Rectangle), 6);
        QCOMPARE(document.size(AnnotationTool::Eraser), 24);
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), both);
        QVERIFY(document.redo());
        QCOMPARE(document.render(base), base);
        QVERIFY(document.undo());
        QVERIFY(document.undo());
        QCOMPARE(document.annotations().size(), 1);
        QVERIFY(document.undo());
        QVERIFY(!document.canUndo());
        QCOMPARE(document.render(base), base);
    }

    void keepsSelectionAspectWhileClampingEdgesAndCorners()
    {
        const QRectF screen(0, 0, 250, 200);
        const QRectF region(60, 50, 100, 50);
        QCOMPARE(CaptureSelection::adjust(region, screen, {-80, 180}), QRectF(0, 150, 100, 50));
        QCOMPARE(CaptureSelection::edgesAt(region, {58, 47}, 5), Qt::TopEdge | Qt::LeftEdge);
        QCOMPARE(CaptureSelection::adjust(region, screen, {30, 0}, Qt::RightEdge, true), QRectF(60, 42.5, 130, 65));
        QCOMPARE(CaptureSelection::adjust(region, screen, {150, 150}, Qt::RightEdge | Qt::BottomEdge, true),
                 QRectF(60, 50, 190, 95));
        QCOMPARE(CaptureSelection::adjust(region, screen, {100, 100}, Qt::LeftEdge | Qt::TopEdge, true),
                 QRectF(154, 97, 6, 3));
    }

    void choosesWheelAxisOnlyOutsideTheFourSides()
    {
        const QRectF region(60, 50, 100, 50);
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 30}), QPointF(0, 1));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 130}), QPointF(0, -1));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {50, 60}), QPointF(1, 0));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {180, 60}), QPointF(-1, 0));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {30, 30}), QPointF());
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 50}), QPointF());
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 60}), QPointF());
    }

    void editsTopmostAnnotationAndReplaysChangesWithoutEditingHandles()
    {
        QImage base(240, 200, QImage::Format_RGB32);
        base.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.style().color = Qt::red;
        document.style().filled = true;
        document.begin(AnnotationTool::Rectangle, {10, 10});
        document.end({55, 45}, base);
        document.style().color = Qt::blue;
        document.begin(AnnotationTool::Rectangle, {25, 25});
        document.end({65, 65}, base);
        const auto original = document.render(base);
        const auto hit = document.hitTest({35, 35});
        QVERIFY(hit);
        QCOMPARE(*hit, qsizetype(1));
        document.beginEdit(*hit);
        document.moveEdit({90, 30}, base);
        document.moveEdit({85, 25}, base);
        document.finishEdit();
        QCOMPARE(document.render(base).pixelColor(35, 35), QColor(Qt::red));
        const auto moved = document.render(base);
        QCOMPARE(moved.pixelColor(120, 60), QColor(Qt::blue));
        document.beginEdit(*hit);
        document.moveEdit({20, 20}, base, Qt::RightEdge | Qt::BottomEdge);
        document.finishEdit();
        QCOMPARE(document.bounds(*hit), QRectF(110, 50, 60, 60));
        document.remove(*hit);
        QCOMPARE(document.render(base).pixelColor(120, 60), QColor(Qt::white));
        QVERIFY(document.undo());
        QCOMPARE(document.bounds(*hit), QRectF(110, 50, 60, 60));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), moved);
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(base), moved);
        document.beginEdit(*hit);
        document.moveEdit({10, 10}, base);
        document.finishEdit(false);
        QCOMPARE(document.render(base), moved);
        QVERIFY(document.canRedo());
        document.beginEdit(*hit);
        document.moveEdit({10, 10}, base);
        document.finishEdit();
        QVERIFY(!document.canRedo());
    }

    void resamplesMosaicFromTheNewRegionWhenMoved()
    {
        QImage base(100, 80, QImage::Format_RGB32);
        base.fill(Qt::red);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 50; x < base.width(); ++x) base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.begin(AnnotationTool::Mosaic, {10, 10});
        document.end({40, 40}, base);
        const auto original = document.annotations().front().mosaic;
        document.beginEdit(0);
        document.moveEdit({50, 0}, base);
        document.finishEdit();
        const auto edited = document.render(base);
        QCOMPARE(edited.pixelColor(70, 15), edited.pixelColor(71, 15));
        QVERIFY(edited.pixelColor(70, 15) != QColor(Qt::red));
        QVERIFY(document.undo());
        QCOMPARE(document.annotations().front().mosaic, original);
    }

    void groupsAndRotatesMultipleMarksInSingleUndoSteps()
    {
        QImage image(420, 360, QImage::Format_RGB32);
        image.setDevicePixelRatio(2);
        image.fill(Qt::white);
        const QRectF region(QPointF{}, image.deviceIndependentSize());
        AnnotationDocument document;
        document.setGeometry(region, region);
        document.style().filled = true;
        document.style().color = Qt::red;
        document.begin(AnnotationTool::Rectangle, {20, 40});
        document.end({50, 60}, image);
        document.style().color = Qt::blue;
        document.begin(AnnotationTool::Pen, {120, 50});
        document.end({150, 50}, image);
        document.style().color = Qt::green;
        document.begin(AnnotationTool::Rectangle, {160, 100});
        document.end({180, 130}, image);
        const auto initial = document.render(image);
        const auto selected = document.hitTest(QRectF(14, 35, 141, 36));
        QCOMPARE(selected, (QList<qsizetype>{0, 1}));
        QVERIFY(document.setGrouped(selected, true));
        QCOMPARE(document.expandGroups({1}), selected);
        QCOMPARE(document.render(image), initial);

        const QPointF pivot(85, 70);
        QTransform turn;
        turn.translate(pivot.x(), pivot.y()).rotate(90).translate(-pivot.x(), -pivot.y());
        document.beginEdit(selected);
        document.transformEdit(QTransform().translate(12, 21), image);
        document.transformEdit(turn, image);
        document.finishEdit();
        const auto rotated = document.render(image);
        const auto colorAt = [&](QPointF point) { return rotated.pixelColor((point * 2).toPoint()); };
        QCOMPARE(colorAt({35, 50}), QColor(Qt::white));
        QCOMPARE(colorAt(turn.map(QPointF(35, 50))), QColor(Qt::red));
        QCOMPARE(colorAt(turn.map(QPointF(135, 50))), QColor(Qt::blue));
        QCOMPARE(colorAt({170, 110}), QColor(Qt::green));
        QCOMPARE(rotated.devicePixelRatio(), 2.0);
        const auto hit = document.hitTest(turn.map(QPointF(135, 50)));
        QVERIFY(hit);
        QCOMPARE(document.expandGroups({*hit}), selected);

        QVERIFY(document.undo());
        QCOMPARE(document.render(image), initial);
        QVERIFY(document.isGroup(selected));
        QVERIFY(document.undo());
        QVERIFY(!document.isGroup(selected));
        QVERIFY(document.redo());
        QVERIFY(document.isGroup(selected));
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), rotated);
        QVERIFY(document.setGrouped({1}, false));
        QCOMPARE(document.expandGroups({1}), QList<qsizetype>{1});
        QVERIFY(document.undo());
        QCOMPARE(document.expandGroups({1}), selected);
        document.remove(document.expandGroups({1}));
        QVERIFY(!document.hitTest(turn.map(QPointF(35, 50))));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), rotated);
    }

    void editsAndReplaysOneWatermarkWithinTheSelection()
    {
        QImage image(360, 240, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), QRectF(20, 20, 300, 190));
        QVERIFY(document.setWatermark(QStringLiteral("CONFIDENTIAL"), Qt::black, 22, 45));
        QCOMPARE(document.watermark()->watermarkOpacity, 20);
        const auto original = document.render(image);
        QVERIFY(original != image);
        QCOMPARE(original.pixelColor(10, 100), QColor(Qt::white));
        QVERIFY(!document.hitTest(QPointF(110, 80)));
        QVERIFY(document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0));
        QCOMPARE(document.annotations().size(), 1);
        const auto edited = document.render(image);
        QVERIFY(edited != original);
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), edited);

        QVERIFY(document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0, 0));
        QCOMPARE(document.annotations().size(), 1);
        QCOMPARE(document.render(image), image);
        QVERIFY(!document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0, 0));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), edited);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), image);
        QVERIFY(document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0, 100));
        const auto opaque = document.render(image);
        QVERIFY(opaque != edited && opaque != image);
        QCOMPARE(opaque.pixelColor(10, 100), QColor(Qt::white));

        QVERIFY(document.setWatermark({}, Qt::blue, 28, 0));
        QCOMPARE(document.render(image), image);
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), opaque);
    }

    void attachesConnectorsToShapesAndRestoresTheirLinksInUndo()
    {
        QImage image(240, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.begin(AnnotationTool::Rectangle, {20, 30});
        document.end({60, 70}, image);
        document.style().shape = AnnotationShape::Ellipse;
        document.begin(AnnotationTool::Rectangle, {120, 30});
        document.end({170, 70}, image);
        QVERIFY(!document.linkAnchorAt({40, 50}));
        QCOMPARE(*document.linkAnchorAt({60, 50}), QPointF(60, 50));
        document.begin(AnnotationTool::Line, {60, 50});
        document.end({145, 50}, image);
        const auto line = document.resolvedAnnotation(2);
        QCOMPARE(line.start, QPointF(60, 50));
        QCOMPARE(line.end, QPointF(120, 50));
        QVERIFY(line.startAnchor && line.endAnchor);
        QCOMPARE(*document.linkDeleteHandleAt({90, 50}), qsizetype(2));

        document.beginEdit(1);
        QTransform turn;
        turn.translate(145, 50).rotate(25).translate(-145, -50).translate(20, 50);
        document.transformEdit(turn, image);
        document.finishEdit();
        const auto moved = document.resolvedAnnotation(2);
        QVERIFY(moved.start.y() > line.start.y());
        QVERIFY(moved.end.y() > line.end.y());
        QVERIFY(document.undo());
        QCOMPARE(document.resolvedAnnotation(2).end, line.end);
        QVERIFY(document.redo());
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);

        document.remove(1);
        QVERIFY(!document.annotations().at(2).endAnchor);
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);
        QVERIFY(document.undo());
        QVERIFY(document.annotations().at(2).endAnchor);
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);
        QVERIFY(document.redo());
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);
        QVERIFY(document.undo());

        document.beginEdit(2);
        document.moveEdit({0, -30}, image, {}, false);
        document.finishEdit();
        QVERIFY(document.annotations().at(2).startAnchor->direction);
        QVERIFY(document.undo());
        QVERIFY(!document.annotations().at(2).startAnchor->direction);
    }

    void selectsTextAtItsFrameWhileKeepingTheContentHitArea()
    {
        AnnotationDocument document;
        const QRectF imageBounds(0, 0, 300, 180);
        document.setGeometry(imageBounds, imageBounds);
        document.begin(AnnotationTool::Text, {40, 40});
        document.finishText(QStringLiteral("Text frame"));

        const auto toView = QTransform::fromScale(1.5, 1.5);
        const auto toDocument = toView.inverted();
        const auto frame = document.selectionFrame(0, toView);
        const auto pick = [&](QPointF point) { return document.hitTestForSelection(toDocument.map(point), toView); };
        for (const auto point : {frame.topLeft(), frame.topRight(), frame.bottomLeft(), frame.bottomRight(),
                 QPointF(frame.center().x(), frame.top()), QPointF(frame.center().x(), frame.bottom()),
                 QPointF(frame.left(), frame.center().y()), QPointF(frame.right(), frame.center().y())}) {
            QCOMPARE(pick(point), std::optional<qsizetype>(0));
        }
        QVERIFY(!pick(frame.center()));
        QVERIFY(!pick(QPointF(frame.center().x(), frame.top() + 4)));
        QVERIFY(!pick(QPointF(frame.center().x(), frame.top() - 4)));
        const auto center = toDocument.map(frame.center());
        QCOMPARE(document.hitTest(center), std::optional<qsizetype>(0));
        QCOMPARE(document.hitTest(QRectF(center - QPointF(1, 1), QSizeF(2, 2))), QList<qsizetype>{0});
    }

    void recolorsTextDraftAndAnnotationWithoutChangingDrawingDefaults()
    {
        QImage image(240, 120, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.style().color = Qt::red;
        document.begin(AnnotationTool::Text, {15, 20});
        QCOMPARE(document.textDraftColor(), std::optional(QColor(Qt::red)));
        document.setTextDraftColor(Qt::green);
        QCOMPARE(document.textDraftColor(), std::optional(QColor(Qt::green)));
        document.finishText(QStringLiteral("Recolor"));
        QVERIFY(!document.textDraftColor());
        QCOMPARE(document.annotations().first().color, QColor(Qt::green));
        const auto original = document.render(image);

        QVERIFY(document.setAnnotationColor(0, Qt::blue));
        const auto recolored = document.render(image);
        QVERIFY(recolored != original);
        QVERIFY(!document.setAnnotationColor(0, Qt::blue));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), recolored);

        document.begin(AnnotationTool::Text, {15, 70});
        QCOMPARE(document.textDraftColor(), std::optional(QColor(Qt::red)));
        document.finishText(QStringLiteral("Next mark"));
        QCOMPARE(document.annotations().last().color, QColor(Qt::red));
    }

    void recolorsOneTextStrokeWithoutChangingTheNextText()
    {
        QImage image(240, 130, QImage::Format_RGB32);
        image.fill(Qt::black);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        QCOMPARE(document.textStroke(std::nullopt).color, QColor(Qt::white));
        const TextStrokeStyle defaults{.enabled = true, .color = Qt::white, .width = 3};
        QVERIFY(document.setTextStroke(std::nullopt, defaults));
        document.begin(AnnotationTool::Text, {25, 25});
        document.finishText(QStringLiteral("First mark"));
        const auto whiteStroke = document.render(image);

        const TextStrokeStyle blue{.enabled = true, .color = Qt::blue, .width = 3};
        QVERIFY(document.setTextStroke(0, blue));
        const auto blueStroke = document.render(image);
        QVERIFY(blueStroke != whiteStroke);
        QVERIFY(!document.setTextStroke(0, blue));
        QCOMPARE(document.textStroke(std::nullopt), defaults);
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), whiteStroke);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), blueStroke);

        document.begin(AnnotationTool::Text, {25, 75});
        document.finishText(QStringLiteral("Second mark"));
        QCOMPARE(document.textStroke(0), blue);
        QCOMPARE(document.textStroke(1), defaults);
        QCOMPARE(document.annotations().first().color, defaultAnnotationColor);
    }

    void changesArrowWidthWithoutChangingItsLinksOrDrawingDefaults()
    {
        QImage image(240, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.begin(AnnotationTool::Rectangle, {20, 30});
        document.end({60, 70}, image);
        document.style().arrowForm = ArrowForm::Big;
        document.begin(AnnotationTool::Arrow, {60, 50});
        document.end({180, 50}, image);
        const auto arrow = document.resolvedAnnotation(1);
        const auto original = document.render(image);
        QVERIFY(arrow.startAnchor);

        QVERIFY(document.setAnnotationSize(1, 18));
        const auto updated = document.resolvedAnnotation(1);
        const auto resized = document.render(image);
        QVERIFY(resized != original);
        QCOMPARE(updated.size, 18);
        QCOMPARE(updated.arrowForm, ArrowForm::Big);
        QCOMPARE(updated.startAnchor, arrow.startAnchor);
        QCOMPARE(updated.start, arrow.start);
        QCOMPARE(updated.end, arrow.end);
        QCOMPARE(document.size(AnnotationTool::Arrow), 4);
        QVERIFY(!document.setAnnotationSize(1, 18));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), resized);
    }

    void resamplesRotatedMosaicsFromTheirDestination()
    {
        QImage image(200, 160, QImage::Format_RGB32);
        image.fill(Qt::red);
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 100; x < image.width(); ++x) image.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.begin(AnnotationTool::Mosaic, {16, 25});
        document.end({46, 55}, image);
        const auto original = document.render(image);
        QCOMPARE(document.annotations().first().mosaic.pixelColor(0, 0), QColor(Qt::red));

        QTransform turn;
        turn.translate(95, 50).rotate(180).translate(-95, -50);
        document.beginEdit(0);
        document.transformEdit(turn, image);
        document.finishEdit();
        const auto rotated = document.render(image);
        const auto average = rotated.pixelColor(160, 58);
        QVERIFY(average.red() > 10 && average.red() < 245);
        QCOMPARE(average.red(), average.green());
        QCOMPARE(average, rotated.pixelColor(161, 58));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), rotated);
    }

    void decodesMultipleQrCodesFromPaddedGrayscaleRows()
    {
        QImage image(513, 330, QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(16, 24), QrFixtures::web);
        QrFixtures::draw(image, QPoint(280, 26), QrFixtures::chinese);
        QrFixtures::draw(image, QPoint(20, 190), QrFixtures::fileUrl);
        QrFixtures::draw(image, QPoint(280, 190), QrFixtures::credentialsUrl);
        const auto gray = image.convertToFormat(QImage::Format_Grayscale8);
        QVERIFY(gray.bytesPerLine() > gray.width());

        QHash<QString, QUrl> urls;
        const auto results = QrCodeService::decode(gray);
        QCOMPARE(results.size(), 4);
        for (const auto& result : results) {
            QCOMPARE(result.corners.size(), 4);
            QVERIFY(!result.bounds.isEmpty());
            QCOMPARE(result.isHttpUrl(), result.text == QrFixtures::webText);
            urls.insert(result.text, result.httpUrl);
        }
        QCOMPARE(urls[QrFixtures::webText], QUrl(QrFixtures::webText));
        QVERIFY(urls.contains(QrFixtures::chineseText));
        QVERIFY(urls.contains(QrFixtures::fileUrlText));
        QVERIFY(urls.contains(QrFixtures::credentialsUrlText));
    }

    void mapsQrCornersToOriginalPixels_data()
    {
        QTest::addColumn<int>("width");
        QTest::newRow("2x DPR") << 640;
        QTest::newRow("2x DPR with large scan downsampled") << 5300;
    }

    void mapsQrCornersToOriginalPixels()
    {
        QFETCH(int, width);
        QImage image(width, 600, QImage::Format_RGB32);
        image.fill(Qt::white);
        const QPoint origin(320, 165);
        constexpr int cell = 8;
        QrFixtures::draw(image, origin, QrFixtures::web, cell);
        image.setDevicePixelRatio(2);
        const QRect region(101, 59, width - 150, 512);
        const auto results = QrCodeService::decode(image, region);
        QCOMPARE(results.size(), 1);
        const auto& result = results.front();
        QCOMPARE(result.text, QrFixtures::webText);
        const QPointF topLeft = origin + QPoint(cell, cell);
        const QPointF bottomRight = origin + QPoint(26 * cell, 26 * cell);
        QVERIFY(QLineF(result.corners.front(), topLeft).length() < 5);
        QVERIFY(QLineF(result.corners[2], bottomRight).length() < 5);
        QCOMPARE(result.bounds, result.corners.boundingRect());
        QVERIFY(QrCodeService::decode(image, QRect(15, 16, 120, 130)).isEmpty());
    }

    void ignoresEmptyAndDamagedQrImages()
    {
        QVERIFY(QrCodeService::decode({}).isEmpty());
        QImage image(180, 180, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(QrCodeService::decode(image).isEmpty());
        QrFixtures::draw(image, QPoint(20, 20), QrFixtures::web);
        {
            QPainter painter(&image);
            painter.fillRect(QRect(20, 20, 110, 39), Qt::white);
        }
        QVERIFY(QrCodeService::decode(image).isEmpty());
    }

    void findsSmallQrCodesInLongImagesWithoutRepeatingBandHits()
    {
        QImage image(460, 11500, QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(45, 3260), QrFixtures::web, 3);
        QrFixtures::draw(image, QPoint(45, 10800), QrFixtures::web, 3);

        const auto results = QrCodeService::decode(image);
        QCOMPARE(results.size(), 2);
        for (const auto& result : results) QCOMPARE(result.text, QrFixtures::webText);
        QCOMPARE(qRound(results[0].bounds.top()), 3263);
        QCOMPARE(qRound(results[1].bounds.top()), 10803);
    }

    void qrScanDropsOldGenerationAndCoalescesDebouncedRequests()
    {
        QImage first(180, 180, QImage::Format_RGB32);
        QImage latest(180, 180, QImage::Format_RGB32);
        first.fill(Qt::white);
        latest.fill(Qt::white);
        QrFixtures::draw(first, QPoint(20, 20), QrFixtures::web);
        QrFixtures::draw(latest, QPoint(20, 20), QrFixtures::chinese);

        QrCodeService scanner;
        QSignalSpy started(&scanner, &QrCodeService::scanStarted);
        QList<QString> delivered;
        connect(&scanner, &QrCodeService::resultsReady, this, [&delivered](const QList<QrCodeResult>& results) {
            delivered.append(results.isEmpty() ? QString{} : results.front().text);
        });
        scanner.scan(first);
        QCOMPARE(started.count(), 1);
        scanner.scan(first, {}, 50);
        scanner.scan(latest, {}, 50);
        QCOMPARE(started.count(), 1);
        QTRY_COMPARE(delivered, QList<QString>{QrFixtures::chineseText});
        QCOMPARE(started.count(), 2);
    }

    void documentMergeFitsPhysicalPixelsInsideThePage()
    {
        QImage source(96, 48, QImage::Format_ARGB32);
        source.fill(Qt::transparent);
        QPainter(&source).fillRect(QRect(0, 0, 48, 48), Qt::red);
        source.setDevicePixelRatio(2);
        const DocumentMerge::Options options{{120, 100}, 10, Qt::blue, 90};
        const auto fixed = DocumentMerge::renderPage(source, source.size(), options);
        QCOMPARE(fixed.size(), QSize(120, 100));
        QCOMPARE(fixed.pixelColor(27, 50), QColor(Qt::red));
        QCOMPARE(fixed.pixelColor(5, 50), QColor(Qt::blue));
        QCOMPARE(fixed.pixelColor(96, 50), QColor(Qt::blue));
        QCOMPARE(DocumentMerge::renderPage(source, source.size(), options, {60, 60}).size(), QSize(60, 50));
        QCOMPARE(DocumentMerge::renderPage(source, source.size(), {}).size(), source.size());
        QCOMPARE(DocumentMerge::pageSize(source.size(), {.pageSize = QSize(120, 0)}), QSize(120, 48));
    }

    void exportsMergedImagesInPageOrderAndKeepsExistingFilesOnFailure()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QImage red(180, 120, QImage::Format_RGB32);
        QImage blue(120, 180, QImage::Format_RGB32);
        red.fill(Qt::red);
        blue.fill(Qt::blue);
        const auto redPath = folder.filePath(QStringLiteral("横向 图.png"));
        const auto bluePath = folder.filePath(QStringLiteral("纵向 图.png"));
        QVERIFY(ImageIO::writePng(redPath, red));
        QVERIFY(ImageIO::writePng(bluePath, blue));
        DocumentMerge document;
        document.append(ImageIO::readFiles({redPath, folder.filePath("wrong.png"), bluePath, redPath}, {32, 32}));
        QCOMPARE(document.pages().size(), 3);
        QCOMPARE(document.pages().first().sourceSize, red.size());
        QCOMPARE(document.pages().first().image.width(), 32);
        document.remove({2});
        document.move(1, 0);
        QCOMPARE(document.pages().first().path, bluePath);
        const auto pdfPath = folder.filePath(QStringLiteral("合并 文档.pdf"));
        const auto pptxPath = folder.filePath(QStringLiteral("合并 演示.pptx"));
        QCOMPARE(ExportService::saveDocument(pdfPath, DocumentExporter::Format::Pdf, document, {}), QString{});
        QCOMPARE(ExportService::saveDocument(pptxPath, DocumentExporter::Format::Pptx, document, {}), QString{});

        const auto verifyColors = [&](const QList<QImage>& pages) {
            QCOMPARE(pages.size(), 2);
            QCOMPARE(pages.at(0).size(), blue.size());
            QCOMPARE(pages.at(1).size(), red.size());
            const auto first = pages.at(0).pixelColor(50, 50);
            const auto next = pages.at(1).pixelColor(50, 50);
            QVERIFY(first.blue() > 245 && first.red() < 10);
            QVERIFY(next.red() > 245 && next.blue() < 10);
        };
        QFile pdf(pdfPath);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        const auto originalPdf = pdf.readAll();
        pdf.close();
        QVERIFY(originalPdf.startsWith("%PDF-1.4"));
        QVERIFY(originalPdf.contains("/Count 2"));
        const auto portrait = originalPdf.indexOf("/MediaBox [0 0 90.00 135.00]");
        const auto landscape = originalPdf.indexOf("/MediaBox [0 0 135.00 90.00]");
        QVERIFY(portrait >= 0 && landscape > portrait);
        QList<QImage> pdfImages;
        for (qsizetype at = 0; (at = originalPdf.indexOf("/DCTDecode", at)) >= 0;) {
            const auto start = originalPdf.indexOf("\nstream\n", at) + 8;
            at = originalPdf.indexOf("\nendstream", start);
            QVERIFY(at > start);
            pdfImages.append(QImage::fromData(originalPdf.sliced(start, at - start), "JPEG"));
        }
        verifyColors(pdfImages);
        const auto xrefAt = originalPdf.lastIndexOf("startxref\n") + 10;
        const auto offset = originalPdf.sliced(xrefAt, originalPdf.indexOf('\n', xrefAt) - xrefAt).toInt();
        QVERIFY(originalPdf.sliced(offset).startsWith("xref\n"));

        QFile archive(pptxPath);
        QVERIFY(archive.open(QIODevice::ReadOnly));
        QDataStream zip(&archive);
        zip.setByteOrder(QDataStream::LittleEndian);
        QHash<QByteArray, QByteArray> entries;
        quint32 signature = 0;
        zip >> signature;
        while (signature == 0x04034b50) {
            QVERIFY(archive.seek(archive.pos() + 14));
            quint32 length, originalLength;
            quint16 nameLength, extraLength;
            zip >> length >> originalLength >> nameLength >> extraLength;
            QCOMPARE(originalLength, length);
            const auto name = archive.read(nameLength);
            QVERIFY(archive.seek(archive.pos() + extraLength));
            entries.insert(name, archive.read(length));
            zip >> signature;
        }
        QCOMPARE(signature, quint32(0x02014b50));
        const auto centralStart = archive.pos() - 4;
        const auto endOffset = archive.size() - 22;
        QVERIFY(archive.seek(endOffset));
        quint16 disk, centralDisk, onDisk, total, commentSize;
        quint32 centralSize, startOffset;
        zip >> signature >> disk >> centralDisk >> onDisk >> total >> centralSize >> startOffset >> commentSize;
        QCOMPARE(zip.status(), QDataStream::Ok);
        QCOMPARE(signature, quint32(0x06054b50));
        QCOMPARE(total, entries.size());
        QCOMPARE(startOffset, centralStart);
        QCOMPARE(startOffset + centralSize, endOffset);
        QVERIFY(entries.value("ppt/presentation.xml").contains("cx=\"1143000\" cy=\"1714500\""));
        QVERIFY(entries.value("ppt/slides/slide2.xml").contains("y=\"476250\""));
        QVERIFY(entries.value("ppt/slides/_rels/slide2.xml.rels").contains("../media/image2.jpeg"));
        verifyColors({QImage::fromData(entries.value("ppt/media/image1.jpeg")), QImage::fromData(entries.value("ppt/media/image2.jpeg"))});
        QVERIFY(QFile::remove(redPath));
        QVERIFY(ExportService::saveDocument(pdfPath, DocumentExporter::Format::Pdf, document, {}).contains(QStringLiteral("第 2 页")));
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QCOMPARE(pdf.readAll(), originalPdf);
    }

    void imageEditDocumentBakesAnnotationsAndUndoesInOrder()
    {
        QImage original(24, 16, QImage::Format_RGB32);
        original.fill(Qt::white);
        original.setPixelColor(20, 10, Qt::blue);
        original.setDevicePixelRatio(2);
        ImageEditDocument document(original);
        auto& annotations = document.annotations();
        annotations.style().color = Qt::red;
        annotations.size(AnnotationTool::Pen) = 2;
        annotations.begin(AnnotationTool::Pen, QPointF(5, 3));
        annotations.end(QPointF(8, 3), document.image());
        const auto baked = document.renderedImage();
        QCOMPARE(baked.pixelColor(12, 6), QColor(Qt::red));

        QVERIFY(document.crop(QRect(2, 1, 9, 6), QRect(0, 0, 12, 8)));
        const auto cropped = baked.copy(4, 2, 18, 12);
        QCOMPARE(document.image(), cropped);
        QCOMPARE(document.image().devicePixelRatio(), 2.0);
        QVERIFY(document.rotateClockwise());
        QCOMPARE(document.image().size(), QSize(12, 18));
        QCOMPARE(document.image().pixelColor(3, 16), QColor(Qt::blue));
        QVERIFY(document.flipHorizontally());
        QCOMPARE(document.image().pixelColor(8, 16), QColor(Qt::blue));
        QCOMPARE(document.image().devicePixelRatio(), 2.0);

        const auto transformed = document.image();
        annotations.begin(AnnotationTool::Pen, QPointF(1, 1));
        QVERIFY(!document.undo());
        QVERIFY(!document.rotateClockwise());
        annotations.end(QPointF(4, 1), document.image());
        QVERIFY(document.renderedImage() != transformed);
        QVERIFY(document.undo());
        QCOMPARE(document.renderedImage(), transformed);
        QVERIFY(document.undo());
        QCOMPARE(document.image().pixelColor(3, 16), QColor(Qt::blue));
        QVERIFY(document.undo());
        QCOMPARE(document.image(), cropped);
        QVERIFY(document.undo());
        QCOMPARE(document.image(), baked);
        QVERIFY(document.undo());
        QCOMPARE(document.image(), original);
        QVERIFY(!document.canUndo());
    }

    void imageEditDocumentLimitsHistoryAndResetsForNewImage()
    {
        QImage image(20, 16, QImage::Format_RGB32);
        image.fill(Qt::white);
        ImageEditDocument document(image);
        for (int step = 0; step < 13; ++step) QVERIFY(document.rotateClockwise());
        for (int step = 0; step < 12; ++step) QVERIFY(document.undo());
        QCOMPARE(document.image().size(), QSize(16, 20));
        QVERIFY(!document.undo());

        QVERIFY(document.rotateClockwise());
        document.annotations().begin(AnnotationTool::Pen, QPointF(4, 4));
        document.annotations().end(QPointF(8, 4), document.image());
        document.setImage(image);
        QVERIFY(!document.canUndo());
        QCOMPARE(document.renderedImage(), image);
    }

    void recordingSessionRetainsFailedExport_data()
    {
        QTest::addColumn<bool>("retry");
        QTest::newRow("retry") << true;
        QTest::newRow("discard") << false;
    }

    void recordingSessionRetainsFailedExport()
    {
        QFETCH(bool, retry);
        using Controller = CaptureSessionController;
        using State = Controller::State;
        const QRectF display(-200, 20, 120, 100);
        const QRectF region(-188, 35, 80, 60);
        const QRect crop(24, 30, 160, 120);
        QImage screen(240, 200, QImage::Format_RGB32);
        screen.fill(Qt::blue);
        QPainter(&screen).fillRect(crop, Qt::green);
        screen.setDevicePixelRatio(2);
        RecordingProbe probe;
        QSize writerSize;
        RecordingFormat writerFormat = RecordingFormat::Gif;
        int writerFps = 0;
        bool writerUsesBothTracks = false;
        qint64 now = 1000;
        std::function<void(ScreenCapture)> captureReady;
        std::function<void(bool)> microphoneReady;
        Controller session(Controller::Mode::Recording, region, display, 12, {
            .capture = [&](QObject&, auto completed) { captureReady = std::move(completed); },
            .controlsOverlap = [] { return false; },
            .createRecording = [&](RecordingFormat format, QSize size, int fps, bool systemAudio, bool microphone) {
                writerFormat = format;
                writerSize = size;
                writerFps = fps;
                writerUsesBothTracks = systemAudio && microphone;
                return std::make_unique<StubRecording>(probe);
            },
            .requestMicrophoneAccess = [&](QObject&, auto completed) { microphoneReady = std::move(completed); },
            .nowMs = [&] { return now; },
        });
        const auto deliverFrame = [&] { std::exchange(captureReady, {})({.image = screen}); };

        QCOMPARE(session.state(), State::Idle);
        session.start({RecordingFormat::Mp4, true, true});
        QCOMPARE(session.state(), State::Authorizing);
        QVERIFY(!captureReady);
        std::exchange(microphoneReady, {})(true);
        QCOMPARE(session.state(), State::Capturing);
        deliverFrame();
        QCOMPARE(session.state(), State::StartingAudio);
        QCOMPARE(writerFormat, RecordingFormat::Mp4);
        QCOMPARE(writerSize, crop.size());
        QCOMPARE(writerFps, 12);
        QVERIFY(writerUsesBothTracks);
        QVERIFY(probe.audioStarting);
        QVERIFY(!session.hasContent());

        std::exchange(probe.audioReady, {})(true);
        now = 1100;
        deliverFrame();
        QVERIFY(session.hasContent());
        QCOMPARE(session.recordingElapsedMs(), 0);
        QCOMPARE(probe.frames.first().size(), crop.size());
        QCOMPARE(probe.frames.first().devicePixelRatio(), qreal(1));
        auto expected = screen.copy(crop);
        expected.setDevicePixelRatio(1);
        QCOMPARE(probe.frames.first(), expected);

        QTRY_VERIFY(captureReady);
        now = 1250;
        deliverFrame();
        now = 1300;
        QCOMPARE(session.recordingElapsedMs(), 200);
        session.togglePause();
        QCOMPARE(session.state(), State::Paused);
        QVERIFY(!probe.audioStarting);
        now = 5000;
        QCOMPARE(session.recordingElapsedMs(), 200);
        session.togglePause();
        QCOMPARE(session.state(), State::StartingAudio);
        QVERIFY(probe.audioStarting);
        std::exchange(probe.audioReady, {})(true);
        now = 5200;
        deliverFrame();
        QCOMPARE(probe.timestamps, (QList<qint64>{0, 150, 200}));
        QCOMPARE(probe.audioSegments, (QList<qint64>{0, 200}));

        now = 5300;
        session.prepareRecordingExport();
        QCOMPARE(session.recordingElapsedMs(), 300);
        QCOMPARE(session.state(), State::ReadyToExport);
        QVERIFY(!probe.audioStarting);
        QCOMPARE(session.missingAudioTracks(), QStringList{QStringLiteral("麦克风")});
        QVERIFY(!session.saveRecording(QStringLiteral("missing/recording.mp4")));
        QCOMPARE(session.state(), State::ExportFailed);
        QVERIFY(session.hasContent());
        QCOMPARE(probe.destroyed, 0);
        session.prepareRecordingExport();
        QCOMPARE(session.state(), State::ExportFailed);
        if (retry) {
            QVERIFY(session.saveRecording(QStringLiteral("retry.mp4")));
            QCOMPARE(probe.saveAttempts, (QStringList{QStringLiteral("missing/recording.mp4"), QStringLiteral("retry.mp4")}));
        } else {
            session.discard();
            QCOMPARE(probe.saveAttempts, QStringList{QStringLiteral("missing/recording.mp4")});
        }
        QCOMPARE(session.state(), State::Finished);
        QVERIFY(!session.hasContent());
        QCOMPARE(probe.destroyed, 1);
    }

    void captureSessionTimesOutCurrentRequestAndIgnoresStaleFrames()
    {
        using Controller = CaptureSessionController;
        using State = Controller::State;
        const QRectF display(0, 0, 160, 120);
        qint64 now = 0;
        std::function<void(ScreenCapture)> captureReady;
        Controller session(Controller::Mode::LongCapture, display, display, 6, {
            .capture = [&](QObject&, auto completed) { captureReady = std::move(completed); },
            .controlsOverlap = [] { return false; },
            .nowMs = [&] { return now; },
        });
        session.start({});
        auto beforePause = std::exchange(captureReady, {});
        session.togglePause();
        session.togglePause();
        auto afterResume = std::exchange(captureReady, {});
        beforePause({.error = QStringLiteral("stale request")});
        QCOMPARE(session.state(), State::Capturing);

        now = 6001;
        QTRY_COMPARE(session.state(), State::Blocked);
        QCOMPARE(session.status(), QStringLiteral("采集屏幕超时。"));
        QImage lateFrame(display.size().toSize(), QImage::Format_RGB32);
        lateFrame.fill(Qt::green);
        afterResume({.image = lateFrame});
        QVERIFY(!session.hasContent());
        QVERIFY(!captureReady);
    }

    void enforcesSampleDeadlineBeforeNextTimerTick_data()
    {
        QTest::addColumn<qint64>("elapsed");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("at deadline") << qint64(6000) << true;
        QTest::newRow("past deadline") << qint64(6001) << false;
    }

    void enforcesSampleDeadlineBeforeNextTimerTick()
    {
        QFETCH(qint64, elapsed);
        QFETCH(bool, accepted);
        using Controller = CaptureSessionController;
        const QRectF display(0, 0, 160, 120);
        qint64 now = 0;
        std::function<void(ScreenCapture)> captureReady;
        Controller session(Controller::Mode::LongCapture, display, display, 6, {
            .capture = [&](QObject&, auto completed) { captureReady = std::move(completed); },
            .controlsOverlap = [] { return false; },
            .nowMs = [&] { return now; },
        });
        session.start({});
        QImage frame(display.size().toSize(), QImage::Format_RGB32);
        frame.fill(Qt::green);
        now = elapsed;
        captureReady({.image = frame});
        QCOMPARE(session.hasContent(), accepted);
        QCOMPARE(session.state(), accepted ? Controller::State::Capturing : Controller::State::Blocked);
        if (!accepted) QCOMPARE(session.status(), QStringLiteral("采集屏幕超时。"));
    }

#ifdef Q_OS_UNIX
    void retriesGifAfterFileSizeLimitDuringFinalization()
    {
        const QSize size(96, 64);
        const QList<QColor> colors{Qt::green, Qt::red, Qt::blue, Qt::white, Qt::black};
        const auto recording = RecordingBackends::gif(size, 6);
        for (qsizetype i = 0; i < colors.size(); ++i) {
            QImage frame(size, QImage::Format_RGB32);
            frame.fill(colors[i]);
            QVERIFY(recording->add(frame, i * 200));
        }

        const auto firstPath = temp_.filePath(QStringLiteral("limited.gif"));
        struct rlimit original;
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &original), 0);
        auto limited = original;
        limited.rlim_cur = 8;
        const auto previousHandler = std::signal(SIGXFSZ, SIG_IGN);
        QVERIFY(previousHandler != SIG_ERR);
        const int applied = setrlimit(RLIMIT_FSIZE, &limited);
        const bool savedUnderLimit = applied == 0 && recording->save(firstPath);
        const int restored = setrlimit(RLIMIT_FSIZE, &original);
        std::signal(SIGXFSZ, previousHandler);
        QCOMPARE(applied, 0);
        QCOMPARE(restored, 0);
        QVERIFY(!savedUnderLimit);
        QVERIFY(!QFile::exists(firstPath));
        QCOMPARE(recording->frames(), colors.size());

        const auto retryPath = temp_.filePath(QStringLiteral("retry.gif"));
        QVERIFY(recording->save(retryPath));
        QImageReader reader(retryPath);
        QCOMPARE(reader.imageCount(), colors.size());
        for (const auto& color : colors) {
            const auto frame = reader.read();
            QCOMPARE(frame.size(), size);
            QCOMPARE(frame.pixelColor(0, 0), color);
        }
    }
#endif

    void longCaptureStitchesUndoesAndKeepsFullSizeAndDpr()
    {
        using Controller = CaptureSessionController;
        using State = Controller::State;
        const QRectF display(-200, 20, 120, 100);
        const QRectF region(-188, 35, 80, 60);
        const QRect crop(24, 30, 160, 120);
        QImage document(160, 216, QImage::Format_RGB32);
        QRandomGenerator random(123);
        for (int y = 0; y < document.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(document.scanLine(y));
            for (int x = 0; x < document.width(); ++x) line[x] = random.generate() | 0xff000000;
        }
        int scrollOffset = 0;
        Controller session(Controller::Mode::LongCapture, region, display, 6, {
            .capture = [&](QObject&, auto completed) {
                QImage screen(240, 200, QImage::Format_RGB32);
                screen.fill(Qt::black);
                QPainter(&screen).drawImage(crop.topLeft(), document, QRect(QPoint(0, scrollOffset), crop.size()));
                screen.setDevicePixelRatio(2);
                completed({.image = std::move(screen)});
            },
            .controlsOverlap = [] { return false; },
            .scroll = [&] {
                scrollOffset = qMin(scrollOffset + 48, document.height() - crop.height());
                return Controller::ScrollResult::Scrolled;
            },
        });
        session.setAutoScroll(true);
        session.start({});
        const QSize previewBounds(160, 220);
        QTRY_COMPARE(session.preview(previewBounds), document);
        QCOMPARE(session.preview(previewBounds).devicePixelRatio(), qreal(1));
        QVERIFY(session.canUndo());
        QCOMPARE(scrollOffset, 96);
        session.undoLongCapture();
        QCOMPARE(session.state(), State::Paused);
        QVERIFY(!session.autoScroll());
        QVERIFY(!session.canUndo());
        auto expected = document.copy(0, 0, 160, 168);
        QCOMPARE(session.preview(previewBounds), expected);
        expected.setDevicePixelRatio(2);
        const auto image = session.finishLongCapture();
        QCOMPARE(session.state(), State::Finished);
        QCOMPARE(image.size(), QSize(160, 168));
        QCOMPARE(image.devicePixelRatio(), qreal(2));
        QCOMPARE(image, expected);
    }

    void registersEightGlobalActionsWithStableKeysAndDefaults()
    {
        const std::array expectedKeys{
            QStringLiteral("capture/shortcut"), QStringLiteral("capture/fullScreenShortcut"),
            QStringLiteral("capture/repeatShortcut"), QStringLiteral("capture/focusedWindowShortcut"),
            QStringLiteral("record/shortcut"), QStringLiteral("demo/shortcut"),
            QStringLiteral("capture/longShortcut"), QStringLiteral("translation/shortcut")
        };
#ifdef Q_OS_MACOS
        const QKeySequence defaultRegion(Qt::META | Qt::ALT | Qt::Key_A);
#else
        const QKeySequence defaultRegion(Qt::CTRL | Qt::Key_1);
#endif
        QSet<QString> keys;
        QSet<int> ids;
        const auto defaults = ActionRegistry::defaultShortcuts();
        for (const auto& action : ActionRegistry::actions()) {
            const int id = int(action.id);
            QCOMPARE(&ActionRegistry::info(action.id), &action);
            QVERIFY(!ids.contains(id));
            ids.insert(id);
            QVERIFY(!action.name.isEmpty());
            if (!action.supportsGlobalShortcut()) {
                QVERIFY(action.defaultShortcut.isEmpty());
                continue;
            }
            QVERIFY(id < int(expectedKeys.size()));
            QCOMPARE(action.shortcutKey, expectedKeys[id]);
            QVERIFY(!keys.contains(action.shortcutKey));
            keys.insert(action.shortcutKey);
            QCOMPARE(action.defaultShortcut, action.id == ActionId::Region ? defaultRegion : QKeySequence());
            QCOMPARE(defaults[id], action.defaultShortcut);
        }
        QCOMPARE(keys.size(), 8);
        QCOMPARE(CapturePreferences::load().shortcuts, defaults);

        auto preferences = CapturePreferences::load();
        preferences.shortcuts[int(ActionId::LongCapture)] = QKeySequence(Qt::AltModifier | Qt::Key_L);
        preferences.shortcuts[int(ActionId::QuickTranslate)] = QKeySequence(Qt::AltModifier | Qt::Key_T);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().shortcuts, preferences.shortcuts);
        const QSettings settings;
        QCOMPARE(settings.value(expectedKeys[int(ActionId::LongCapture)]).toString(), QStringLiteral("Alt+L"));
        QCOMPARE(settings.value(expectedKeys[int(ActionId::QuickTranslate)]).toString(), QStringLiteral("Alt+T"));
    }

    void readsExifOrientationAndWritesPngAtomically()
    {
        QImage input(12, 8, QImage::Format_ARGB32);
        input.fill(Qt::red);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(input.save(&buffer, "JPEG"));
        // APP1 Exif segment with orientation 6 (90 degrees clockwise).
        jpeg.insert(2, QByteArray::fromHex("ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        const auto jpegPath = temp_.filePath("orientation.jpg");
        QFile jpegFile(jpegPath);
        QVERIFY(jpegFile.open(QIODevice::WriteOnly));
        QCOMPARE(jpegFile.write(jpeg), jpeg.size());
        jpegFile.close();
        QCOMPARE(ImageIO::read(jpegPath).size(), QSize(8, 12));
        QCOMPARE(ImageIO::read(jpegPath, QSize(8, 6)).size(), QSize(4, 6));

        const auto pngPath = temp_.filePath("atomic.png");
        QVERIFY(ImageIO::writePng(pngPath, input));
        QVERIFY(!ImageIO::writePng(pngPath, {}));
        QCOMPARE(ImageIO::read(pngPath).pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(ImageIO::read(pngPath, QSize(6, 6)).size(), QSize(6, 4));
        QCOMPARE(ImageIO::read(pngPath, QSize(100, 100)).size(), input.size());
    }

    void mapsSelectionToImagePixels_data()
    {
        QTest::addColumn<QRectF>("selection");
        QTest::addColumn<QRectF>("bounds");
        QTest::addColumn<QSize>("imageSize");
        QTest::addColumn<QRect>("expected");
        QTest::newRow("fractional overlay") << QRectF(1, 2, 3, 5.25) << QRectF(0, 0, 100, 80)
            << QSize(150, 160) << QRect(1, 4, 5, 11);
        QTest::newRow("negative display origin") << QRectF(-1919, 34, 3, 5.25) << QRectF(-1920, 32, 1280, 800)
            << QSize(1920, 1600) << QRect(1, 4, 5, 11);
        QTest::newRow("negative fractional display origin") << QRectF(-1919.2, 0, 8, 10) << QRectF(-1920, 0, 1920, 1080)
            << QSize(2400, 1350) << QRect(1, 0, 10, 13);
        QTest::newRow("clipped preview") << QRectF(-2, 8, 6, 4) << QRectF(0, 0, 8, 10)
            << QSize(20, 40) << QRect(0, 32, 10, 8);
        QTest::newRow("full image") << QRectF(0, 0, 7, 11) << QRectF(0, 0, 7, 11)
            << QSize(29, 31) << QRect(0, 0, 29, 31);
        QTest::newRow("outside preview") << QRectF(8, 2, 4, 4) << QRectF(0, 0, 8, 10)
            << QSize(20, 40) << QRect();
        QTest::newRow("empty selection") << QRectF(3.5, 4, 0, 4) << QRectF(0, 0, 8, 10)
            << QSize(20, 40) << QRect();
        QTest::newRow("floating pixel boundary") << QRectF(100, 20, 20, 40) << QRectF(0, 0, 300, 900)
            << QSize(1305, 3915) << QRect(435, 87, 87, 174);
        QTest::newRow("genuine fractional edges") << QRectF(99.999, 20, 20.002, 40) << QRectF(0, 0, 300, 900)
            << QSize(1305, 3915) << QRect(434, 87, 89, 174);
    }

    void mapsSelectionToImagePixels()
    {
        QFETCH(QRectF, selection);
        QFETCH(QRectF, bounds);
        QFETCH(QSize, imageSize);
        QFETCH(QRect, expected);
        QCOMPARE(CoordinateMapper::toImagePixels(selection, bounds, imageSize), expected);
    }

    void mapsIntegerPreviewBoundariesExactly()
    {
        const QRect preview(0, 0, 300, 900);
        const QSize image(1305, 3915);
        QCOMPARE(CoordinateMapper::toImagePixels(QRect(100, 20, 20, 40), preview, image), QRect(435, 87, 87, 174));
        QCOMPARE(CoordinateMapper::toImagePixels(QRect(99, 19, 21, 41), preview, image), QRect(430, 82, 92, 179));
        QCOMPARE(CoordinateMapper::toImagePixels(QRect(-1, 899, 2, 3), preview, image), QRect(0, 3910, 5, 5));
    }

    void mapsPointerToOnePhysicalPixel()
    {
        const QRectF retina(0, 0, 300, 900);
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(20.5, 87.75), retina, QSize(600, 1800)), QPoint(41, 175));
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(-6, 905), retina, QSize(600, 1800)), QPoint(0, 1799));
        const QRectF offset(-1920, 0, 1920, 1080);
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(-1919.2, 5.2), offset, QSize(2400, 1350)), QPoint(1, 6));
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(-1919.201, 5.2), offset, QSize(2400, 1350)), QPoint(0, 6));
    }

    void centersCropsToFillThePinViewport()
    {
        const QSize image(240, 160);
        QCOMPARE(CoordinateMapper::centeredCrop(image, QSize(50, 50)), QRect(40, 0, 160, 160));
        QCOMPARE(CoordinateMapper::centeredCrop(image, QSize(50, 50), 2), QRect(80, 40, 80, 80));
        QCOMPARE(CoordinateMapper::centeredCrop(image, QSize(120, 80)), QRect(0, 0, 240, 160));
        QCOMPARE(CoordinateMapper::centeredCrop(QSize(1, 3), QSize(50, 50), 10), QRect(0, 1, 1, 1));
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

    void usesIndependentOutputDirectoriesAndExpandsNameTemplates()
    {
        using Kind = CaptureOutputKind;
        const auto shots = temp_.filePath(QStringLiteral("named-shots"));
        const auto videos = temp_.filePath(QStringLiteral("named-recordings"));
        QVERIFY(QDir().mkpath(shots) && QDir().mkpath(videos));
        CapturePreferences prefs;
        prefs.output(Kind::Screenshot) = {shots, QStringLiteral("截图_{{YYYY-MM-DD}}_{{HH-mm-ss}}.PNG"), 7};
        prefs.output(Kind::Recording) = {videos, QStringLiteral("项目_{{YYYYMMDD}}"), 30};
        QVERIFY(prefs.save());
        QCOMPARE(CapturePreferences::load().fileOutput, prefs.fileOutput);
        const QDateTime time(QDate(2026, 12, 2), QTime(8, 7, 5));
        const auto shot = CaptureOutput::suggestedPath(Kind::Screenshot, prefs.output(Kind::Screenshot), QStringLiteral("png"), time);
        QCOMPARE(shot, QDir(shots).filePath(QStringLiteral("截图_2026-12-02_08-07-05.png")));
        QCOMPARE(CaptureOutput::suggestedPath(Kind::Recording, prefs.output(Kind::Recording), QStringLiteral("gif"), time),
                 QDir(videos).filePath(QStringLiteral("项目_20261202.gif")));
        QFile existing(shot);
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(CaptureOutput::suggestedPath(Kind::Screenshot, prefs.output(Kind::Screenshot), QStringLiteral("png"), time),
                 QDir(shots).filePath(QStringLiteral("截图_2026-12-02_08-07-05-2.png")));
        QCOMPARE(CaptureOutput::fileName(Kind::Screenshot, QStringLiteral("../工作/图:1"), QStringLiteral("png"), time),
                 QStringLiteral(".._工作_图_1.png"));
        QCOMPARE(screenshotDirectory(), shots);
    }

    void expiresEachOutputHistoryWithoutDeletingFiles()
    {
        using Kind = CaptureOutputKind;
        const auto shot = temp_.filePath(QStringLiteral("expired-shot.png"));
        const auto video = temp_.filePath(QStringLiteral("older-recording.mp4"));
        const auto added = QDateTime::currentDateTimeUtc().addDays(-10);
        for (const auto& path : {shot, video}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QSettings entries;
        entries.setValue(QStringLiteral("history/files/old"), QVariantMap{{QStringLiteral("path"), shot},
                                                                          {QStringLiteral("savedAt"), added}});
        entries.setValue(QStringLiteral("history/recordings/old"), QVariantMap{{QStringLiteral("path"), video},
                                                                               {QStringLiteral("savedAt"), added}});
        recordSavedCapture(temp_.filePath(QStringLiteral("today.png")), QSize(10, 10), true);
        CapturePreferences prefs;
        prefs.output(Kind::Screenshot).retentionDays = 7;
        prefs.output(Kind::Recording).retentionDays = 30;
        QVERIFY(prefs.save());
        QVERIFY(!entries.contains(QStringLiteral("history/files/old")));
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(savedCaptures({}, Kind::Recording).size(), 1);
        prefs.output(Kind::Recording).retentionDays = 3;
        QVERIFY(prefs.save());
        QVERIFY(savedCaptures({}, Kind::Recording).isEmpty());
        QVERIFY(QFile::exists(shot) && QFile::exists(video));
    }

    void readsTheFirstMjpegAviFrameAtThumbnailSize()
    {
        QCOMPARE(recordingFormatForSuffix(QStringLiteral("AVI")), std::optional(RecordingFormat::Avi));
        QVERIFY(!recordingFormatForSuffix(QStringLiteral("exe")));
        QImage frame(96, 64, QImage::Format_RGB32);
        frame.fill(Qt::green);
        const auto recording = RecordingBackends::avi(frame.size(), 6);
        QVERIFY(recording->add(frame, 0));
        frame.fill(Qt::red);
        QVERIFY(recording->add(frame, 200));
        const auto path = temp_.filePath(QStringLiteral("cover-test.avi"));
        QVERIFY(recording->save(path));
        const auto preview = readMjpegAviThumbnail(path, QSize(48, 32));
        QCOMPARE(preview.size(), QSize(48, 32));
        QVERIFY(preview.pixelColor(10, 10).green() > 240);
        QFile truncated(path);
        QVERIFY(truncated.resize(224));
        QVERIFY(readMjpegAviThumbnail(path, QSize(48, 32)).isNull());
    }

    void classifiesClipboardLinksColorsAndImageFiles()
    {
        ClipboardHistoryEntry entry{.text = QStringLiteral(" #3C8 ")};
        QCOMPARE(entry.color(), QColor("#33cc88"));
        QCOMPARE(entry.typeLabel(), QStringLiteral("色值"));
        entry.text = QStringLiteral("#00FF0080");
        QCOMPARE(entry.color(), QColor(0, 255, 0, 128));
        entry.text = QStringLiteral("rgba(12, 34, 56, 0.5)");
        QCOMPARE(entry.color(), QColor(12, 34, 56, 128));
        entry.text = QStringLiteral("rgb(255, 1, 0)");
        QCOMPARE(entry.color(), QColor(255, 1, 0));
        for (const auto& value : {QStringLiteral("#nothex"), QStringLiteral("rgb(0, 256, 0)"),
                                  QStringLiteral("rgba(0, 1, 2, NaN)"), QStringLiteral("rgba(0, 1, 2, 0.5, 1)")}) {
            entry.text = value;
            QVERIFY(!entry.color().isValid());
            QCOMPARE(entry.typeLabel(), QStringLiteral("文字"));
        }
        entry.text = QStringLiteral(" https://example.org/test?q=hi ");
        QCOMPARE(entry.webUrl(), QUrl(QStringLiteral("https://example.org/test?q=hi")));
        QCOMPARE(entry.typeLabel(), QStringLiteral("链接"));
        for (const auto& value : {QStringLiteral("file:///tmp/example"), QStringLiteral("javascript:alert(1)"),
                                  QStringLiteral("https://example.org@other.example/"), QStringLiteral("https://example.org/ other")}) {
            entry.text = value;
            QVERIFY(entry.webUrl().isEmpty());
        }
        entry = {.files = {QStringLiteral("/photos/first.PNG"), QStringLiteral("/photos/second.jpg")}};
        QVERIFY(entry.hasImageFiles());
        QCOMPARE(entry.typeLabel(), QStringLiteral("图片文件"));
        entry.files.append(QStringLiteral("/photos/notes.txt"));
        QVERIFY(!entry.hasImageFiles());
        QCOMPARE(entry.typeLabel(), QStringLiteral("文件"));
    }

    void persistsAndDeduplicatesClipboardHistory()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard"));
        const auto text = QStringLiteral(" 第一行 Alpha\n第二行\n");
        QImage image(18, 20, QImage::Format_ARGB32);
        image.fill(QColor(15, 100, 25, 190));
        {
            ClipboardHistory history(directory);
            history.recordText(text);
            history.recordImage(image);
            history.recordImage(image.convertToFormat(QImage::Format_RGBA8888));
            QCOMPARE(history.entries().size(), 2);
            QVERIFY(history.entries().first().isImage());
            history.recordText(text);
            QCOMPARE(history.entries().first().text, text);
            QCOMPARE(history.entries().size(), 2);
            QCOMPARE(history.entries({.keyword = QStringLiteral("  alpHa ")}).size(), 1);
            QVERIFY(history.entries({.keyword = QStringLiteral("未匹配")}).isEmpty());
        }
        ClipboardHistory restored(directory);
        QCOMPARE(restored.entries().size(), 2);
        QCOMPARE(restored.entries({.keyword = QStringLiteral("第二行")}).first().text, text);
        const auto photos = restored.entries({.keyword = QStringLiteral("图片")});
        QCOMPARE(photos.size(), 1);
        QVERIFY(restored.restore(photos.first()));
        QCOMPARE(QGuiApplication::clipboard()->image().convertToFormat(image.format()), image);
    }

    void persistsFileClipboardBatchesAndRestoresFileUrls()
    {
        QTemporaryDir sources(temp_.filePath(QStringLiteral("file-sources-XXXXXX")));
        QVERIFY(sources.isValid());
        const QStringList files{sources.filePath(QStringLiteral("预算 Report #1.txt")),
                                sources.filePath(QStringLiteral("参考图.png"))};
        for (const auto& path : files) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("fixture"), 7);
        }
        auto* clipboard = QGuiApplication::clipboard();
        const QList<QUrl> urls{QUrl::fromLocalFile(files.first()), QUrl::fromLocalFile(files.last())};
        const auto directory = temp_.filePath(QStringLiteral("file-clipboard"));
        {
            ClipboardHistory history(directory);
            const auto publish = [&](const QList<QUrl>& paths) {
                auto* mime = new QMimeData;
                mime->setUrls(paths);
                mime->setText(QStringLiteral("file label"));
                mime->setImageData(QImage(4, 4, QImage::Format_RGB32));
                clipboard->setMimeData(mime);
                history.captureClipboard();
            };
            publish({urls.first()});
            QCOMPARE(history.entries().size(), 1);
            QCOMPARE(history.entries().first().files, QStringList{files.first()});
            QVERIFY(!history.entries().first().isImage());
            publish(urls);
            QCOMPARE(history.entries({.keyword = QStringLiteral("report")}).size(), 2);
            QCOMPARE(history.entries({.keyword = QStringLiteral("参考图.PNG")}).first().files, files);
            QVERIFY(history.entries({.keyword = QStringLiteral("file-sources")}).isEmpty());
            QVERIFY(history.entries({.keyword = QStringLiteral("file label")}).isEmpty());

            auto* link = new QMimeData;
            link->setUrls({QUrl(QStringLiteral("https://example.com/path"))});
            clipboard->setMimeData(link);
            history.captureClipboard();
            QCOMPARE(history.entries().first().text, QStringLiteral("https://example.com/path"));
            publish({urls.last(), urls.first()});
            QCOMPARE(history.entries().size(), 3);
            QCOMPARE(history.entries().first().files, files);
        }

        ClipboardHistory restored(directory);
        QCOMPARE(restored.entries().size(), 3);
        const auto batch = restored.entries({.keyword = QStringLiteral("参考图")}).first();
        QCOMPARE(batch.files, files);
        QVERIFY(restored.restore(batch));
        QCOMPARE(clipboard->mimeData()->urls(), urls);
        QVERIFY(QFile::remove(files.last()));
        clipboard->setText(clipboardText);
        QVERIFY(!restored.restore(batch));
        QCOMPARE(clipboard->text(), clipboardText);
    }

    void combinesClipboardHistoryDatesTagsAndKeyword()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-tags"));
        const QDate day(2026, 11, 12);
        ClipboardHistory seed(directory);
        const QStringList content{QStringLiteral("预算 Alpha"), QStringLiteral("预算 yesterday"),
                                  QStringLiteral("预算 other tag"), QStringLiteral("会议记录")};
        const QStringList work{QStringLiteral("Work")};
        for (int index = 0; index < content.size(); ++index) {
            seed.recordText(content.at(index));
            const auto path = seed.entries().first().path;
            QVERIFY(seed.setTags(path, index == 2 ? QStringList{QStringLiteral("私人")} : work));
            QFile record(path);
            QVERIFY(record.open(QIODevice::ReadWrite));
            QVERIFY(record.setFileTime(QDateTime(index == 1 ? day.addDays(-1) : day, QTime(23, 59)),
                                       QFileDevice::FileModificationTime));
        }
        ClipboardHistory history(directory);
        const ClipboardHistoryFilter filter{.keyword = QStringLiteral(" 预算 "), .tag = QStringLiteral("work"),
                                            .from = day, .through = day};
        const auto matches = history.entries(filter);
        QCOMPARE(matches.size(), 1);
        QCOMPARE(matches.first().text, content.first());
        QCOMPARE(history.entries({.keyword = QStringLiteral("WORK")}).size(), 3);
        const auto selected = matches.first();
        const QStringList tags{QStringLiteral("项目 Alpha"), QStringLiteral("Work")};
        QVERIFY(history.setTags(selected.path, {QStringLiteral(" 项目 Alpha "), QStringLiteral("Work"),
                                                QStringLiteral("work"), QStringLiteral(" ")}));
        QCOMPARE(history.entries(filter).first().copiedAt, selected.copiedAt);
        QCOMPARE(history.entries(filter).first().tags, tags);
        ClipboardHistory reopened(directory);
        QCOMPARE(reopened.entries({.tag = QStringLiteral("项目 alpha")}).first().tags, tags);
        QCOMPARE(reopened.entries(filter).first().copiedAt, selected.copiedAt);
        reopened.recordText(selected.text);
        QCOMPARE(reopened.entries().first().tags, tags);
        QVERIFY(reopened.setTags(selected.path, {}));
        QVERIFY(reopened.entries({.keyword = QStringLiteral("项目 Alpha")}).isEmpty());
        QVERIFY(ClipboardHistory(directory).entries({.keyword = selected.text}).first().tags.isEmpty());
    }

    void deletesClipboardHistoryPayloadsAndKeepsSourceFiles()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-deletion"));
        ClipboardHistory history(directory);
        history.recordText(QStringLiteral("待清空文字"));
        QImage image(18, 12, QImage::Format_RGB32);
        image.fill(Qt::green);
        history.recordImage(image);
        const auto imagePath = history.entries().first().path;
        const auto thumbnailPath = imagePath + QStringLiteral(".thumb");
        const auto tagsPath = imagePath + QStringLiteral(".tags");
        QVERIFY(history.setTags(imagePath, {QStringLiteral("测试标签")}));
        QVERIFY(QFileInfo::exists(tagsPath));
        QVERIFY(QFileInfo::exists(thumbnailPath));
        const auto textPath = history.entries().last().path;

        const auto original = QDir(directory).filePath(QStringLiteral("原文件.txt"));
        QVERIFY(QFile::copy(textPath, original));
        auto* mime = new QMimeData;
        const QList<QUrl> urls{QUrl::fromLocalFile(original)};
        mime->setUrls(urls);
        auto* clipboard = QGuiApplication::clipboard();
        clipboard->setMimeData(mime);
        history.captureClipboard();
        QCOMPARE(history.entries().size(), 3);

        QVERIFY(history.removeEntry(imagePath));
        QVERIFY(!QFileInfo::exists(imagePath) && !QFileInfo::exists(thumbnailPath));
        QVERIFY(!QFileInfo::exists(tagsPath));
        QCOMPARE(ClipboardHistory(directory).entries().size(), 2);
        QCOMPARE(clipboard->mimeData()->urls(), urls);

        history.recordImage(image);
        QVERIFY(history.entries().first().tags.isEmpty());
        QVERIFY(history.setTags(imagePath, {QStringLiteral("待清空标签")}));
        QVERIFY(QFileInfo::exists(thumbnailPath));
        const auto unindexed = QDir(directory).filePath(QString(64, QLatin1Char('a')) + QStringLiteral(".txt"));
        QVERIFY(QFile::copy(textPath, unindexed));
        QVERIFY(history.clearHistory());
        QVERIFY(history.isEmpty() && ClipboardHistory(directory).isEmpty());
        QVERIFY(!QFileInfo::exists(unindexed) && !QFileInfo::exists(thumbnailPath));
        QVERIFY(!QFileInfo::exists(tagsPath));
        QVERIFY(QFileInfo::exists(original));
        QCOMPARE(clipboard->mimeData()->urls(), urls);
    }

    void filtersCaptureHistoryByFileNameAndLocalDate()
    {
        const QDate date(2026, 12, 2);
        QSettings settings;
        settings.beginGroup(QStringLiteral("history/files"));
        const auto add = [&](const QString& key, const QString& path, QDate day, QTime time) {
            settings.setValue(key, QVariantMap{{QStringLiteral("path"), path},
                {QStringLiteral("savedAt"), QDateTime(day, time).toUTC()}});
        };
        add(QStringLiteral("early"), QStringLiteral("/shots/Work-early.png"), date, QTime(0, 0));
        add(QStringLiteral("late"), QStringLiteral("/shots/work-late.png"), date, QTime(23, 59));
        add(QStringLiteral("past"), QStringLiteral("/work/older.png"), date.addDays(-1), QTime(23, 59));
        QCOMPARE(savedCaptures().size(), 3);
        const auto matches = savedCaptures({QStringLiteral(" WORK "), date, date});
        QCOMPARE(matches.size(), 2);
        QCOMPARE(matches.first().path, QStringLiteral("/shots/work-late.png"));
        QCOMPARE(matches.last().path, QStringLiteral("/shots/Work-early.png"));
        QCOMPARE(savedCaptures({QStringLiteral("work"), {}, {}}).size(), 2);
        QVERIFY(savedCaptures({{}, date.addDays(1), {}}).isEmpty());
    }

    void discoversUnindexedMediaOnlyInConfiguredOutputs()
    {
        using Kind = CaptureOutputKind;
        const auto root = temp_.filePath(QStringLiteral("history-output"));
        const auto nested = QDir(root).filePath(QStringLiteral("sub"));
        QVERIFY(QDir().mkpath(nested));
        const auto indexed = QDir(nested).filePath(QStringLiteral("indexed.png"));
        const auto image = QDir(nested).filePath(QStringLiteral("other.JPG"));
        const auto movie = QDir(root).filePath(QStringLiteral("other.mp4"));
        const auto text = QDir(root).filePath(QStringLiteral("metadata.txt"));
        for (const auto& path : {indexed, image, movie, text}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        recordSavedCapture(indexed, QSize(12, 9), true);
        QVERIFY(otherCaptures().isEmpty());
        CapturePreferences preferences;
        preferences.output(Kind::Screenshot).directory = root;
        preferences.output(Kind::Recording).directory = nested;
        QVERIFY(preferences.save());
        QVERIFY(setCaptureHistoryTags(image, {QStringLiteral(" Project "), QStringLiteral("project")}));
        const auto other = otherCaptures();
        QCOMPARE(other.size(), 2);
        const auto shot = std::ranges::find(other, image, &SavedCapture::path);
        const auto video = std::ranges::find(other, movie, &SavedCapture::path);
        QVERIFY(shot != other.end() && video != other.end());
        QCOMPARE(shot->kind, Kind::Screenshot);
        QCOMPARE(video->kind, Kind::Recording);
        QCOMPARE(shot->tags, QStringList{QStringLiteral("Project")});
        const CaptureHistoryFilter filter{.fileName = QStringLiteral("project"), .tag = QStringLiteral("PROJECT")};
        QVERIFY(filter.matches(*shot));
        QVERIFY(!filter.matches(*video));
        QVERIFY(!trashCaptureHistoryFile(nested));
        QVERIFY(QFileInfo::exists(indexed));
    }

    void exportServiceAppliesSideEffectsOnlyAfterSuccess()
    {
        QImage input(100, 80, QImage::Format_RGB32);
        input.fill(Qt::white);
        input.setDevicePixelRatio(2);
        const QRectF region(3, 4, 50, 40);
        const ExportContext capture{12, QGuiApplication::primaryScreen(), region};
        CapturePreferences preferences;
        preferences.copyAutomatically = true;
        const auto path = temp_.filePath("rounded.png");

        QVERIFY(!ExportService::savePng(temp_.filePath("missing/rounded.png"), input, preferences, capture));
        QVERIFY(savedCaptures().isEmpty());
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
        QCOMPARE(QGuiApplication::clipboard()->text(), clipboardText);
        QVERIFY(ExportService::copyImage(input, capture));
        QVERIFY(savedCaptures().isEmpty());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);
        const auto copied = QGuiApplication::clipboard()->image();
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(50, 40), QColor(Qt::white));
        QCOMPARE(input.pixelColor(0, 0), QColor(Qt::white));

        QSettings().clear();
        QVERIFY(ExportService::savePng(path, input, preferences, capture));
        const auto png = ImageIO::read(path);
        QCOMPARE(png.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(0, 0), png.pixelColor(0, 0));
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(savedCaptures().first().path, path);
        QCOMPARE(savedCaptures().first().size, input.size());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);

        preferences.recordHistory = false;
        const auto workspacePath = temp_.filePath("workspace.png");
        QVERIFY(ExportService::savePng(workspacePath, input, preferences, {.cornerRadius = 12}));
        QCOMPARE(ImageIO::read(workspacePath).pixelColor(0, 0).alpha(), 0);
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);
    }

    void exportServiceSharesTheRetinaShadowBetweenCopyAndSave()
    {
        QImage input(100, 80, QImage::Format_RGB32);
        input.fill(Qt::white);
        input.setDevicePixelRatio(2);
        const QRectF region(3, 4, 50, 40);
        const ExportContext context{6, QGuiApplication::primaryScreen(), region, QColor(190, 20, 35, 64)};
        QVERIFY(ExportService::copyImage(input, context));
        const auto copied = QGuiApplication::clipboard()->image();
        QCOMPARE(copied.size(), QSize(180, 160));
        QCOMPARE(copied.devicePixelRatio(), 2.0);
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(90, 80), QColor(Qt::white));
        const auto shadow = copied.pixelColor(90, 124);
        QVERIFY(shadow.alpha() > 0 && shadow.alpha() < 255);
        QVERIFY(shadow.red() > shadow.green());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);

        const auto path = temp_.filePath(QStringLiteral("shadow.png"));
        QVERIFY(ExportService::savePng(path, input, CapturePreferences{}, context));
        auto saved = ImageIO::read(path).convertToFormat(copied.format());
        saved.setDevicePixelRatio(copied.devicePixelRatio());
        QCOMPARE(saved, copied);
        QCOMPARE(savedCaptures().first().size, copied.size());
    }

    void rendersNewAnnotationFormsAndLaserTrail()
    {
        QImage base(240, 180, QImage::Format_RGB32);
        base.fill(QColor(220, 180, 140));
        AnnotationDocument doc;
        doc.setGeometry(QRectF(0, 0, 240, 180), QRectF(0, 0, 240, 180));

        // 1. Arrow forms (Big, Fun, Double, Annot)
        for (const auto form : {ArrowForm::Default, ArrowForm::Big, ArrowForm::Fun, ArrowForm::Double, ArrowForm::Annot}) {
            doc.style().arrowForm = form;
            doc.begin(AnnotationTool::Arrow, QPointF(20, 20), false);
            doc.end(QPointF(120, 40), base);
        }
        QCOMPARE(doc.annotations().size(), 5);

        // 2. Line / annotation forms (Dimension, Bubble, Burst, Angle, Wave)
        for (const auto form : {LineForm::Dimension, LineForm::Bubble, LineForm::Burst, LineForm::Angle, LineForm::Wave}) {
            doc.style().lineForm = form;
            doc.begin(AnnotationTool::Line, QPointF(30, 60), false);
            doc.end(QPointF(150, 130), base);
        }
        QCOMPARE(doc.annotations().size(), 10);

        // 3. Pen forms (Marker & Soft)
        doc.style().penForm = PenForm::Marker;
        doc.style().penOpacity = 50;
        doc.begin(AnnotationTool::Pen, QPointF(10, 10), false);
        doc.move(QPointF(60, 15));
        doc.end(QPointF(100, 25), base);
        doc.style().penForm = PenForm::Soft;
        doc.begin(AnnotationTool::Pen, QPointF(10, 40), false);
        doc.move(QPointF(50, 45));
        doc.end(QPointF(95, 55), base);

        // 4. Emoji number & Text stroke
        QCOMPARE(CaptureAnnotation::serialEmojis().size(), 28);
        doc.style().numberForm = NumberForm::Emoji;
        doc.style().numberEmoji = CaptureAnnotation::serialEmojis().first();
        doc.begin(AnnotationTool::Number, QPointF(200, 30), false);
        doc.end(QPointF(200, 30), base);

        doc.style().textStroke = {.enabled = true, .color = Qt::black, .width = 2};
        doc.begin(AnnotationTool::Text, QPointF(40, 140), false);
        doc.finishText(QStringLiteral("Zi-Snap"));

        const QImage rendered = doc.render(base);
        QCOMPARE(rendered.size(), base.size());
        QVERIFY(rendered != base);

        // 5. LaserTrail decay & rendering
        LaserTrail trail;
        trail.addPoint(QPointF(10, 10), 1000);
        trail.addPoint(QPointF(40, 25), 1050);
        trail.addPoint(QPointF(80, 40), 1100);
        QVERIFY(trail.visible(1200));
        QImage canvas(120, 80, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        {
            QPainter painter(&canvas);
            trail.paint(painter, QColor("#ff3d41"), 6.0, 1200);
        }
        QVERIFY(canvas.pixelColor(40, 25).alpha() > 0);
        trail.prune(2000);
        QVERIFY(!trail.visible(2000));
    }

    void splitsCollageLayerAndUndoesCleanly()
    {
        QImage img(100, 60, QImage::Format_RGB32);
        img.fill(Qt::red);
        CollageDocument doc;
        const auto id = doc.add({{QStringLiteral("a.png"), img}});
        QCOMPARE(doc.layers().size(), 1);
        const auto created = doc.splitLayer(id, true);
        QVERIFY(created.has_value());
        QCOMPARE(doc.layers().size(), 2);
        QVERIFY(doc.undo());
        QCOMPARE(doc.layers().size(), 1);
        QVERIFY(doc.redo());
        QCOMPARE(doc.layers().size(), 2);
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

    void persistsLastToolStyleAndMultiFormatExport()
    {
        CapturePreferences::clearLastToolStyle();
        const auto initial = CapturePreferences::loadLastToolStyle();
        QVERIFY(!initial.valid);
        QCOMPARE(initial.color, QColor("#ff272c"));
        CapturePreferences::LastToolStyle saved;
        saved.valid = true;
        saved.color = QColor("#1684fc");
        saved.rectShape = AnnotationShape::Star;
        saved.arrowForm = ArrowForm::Double;
        saved.lineWidth = 9;
        saved.textSize = 36;
        saved.mosaicSize = 22;
        saved.mosaicBrushWidth = mosaicBrushWidths.back();
        CapturePreferences::saveLastToolStyle(saved);
        const auto loaded = CapturePreferences::loadLastToolStyle();
        QCOMPARE(loaded, saved);
        CapturePreferences::clearLastToolStyle();

        QCOMPARE(ImageIO::formatForPath(QStringLiteral("/tmp/a.jpg")), QByteArrayLiteral("JPEG"));
        QCOMPARE(ImageIO::formatForPath(QStringLiteral("/tmp/a.PNG")), QByteArrayLiteral("PNG"));
        QVERIFY(ImageIO::saveFilter().contains(QStringLiteral("*.jpg")));

        QImage transparent(32, 24, QImage::Format_ARGB32_Premultiplied);
        transparent.fill(Qt::transparent);
        {
            QPainter p(&transparent);
            p.fillRect(8, 6, 16, 12, QColor("#ff3d41"));
        }
        const QString jpgPath = temp_.filePath(QStringLiteral("out.jpg"));
        CapturePreferences prefs;
        prefs.recordHistory = false;
        QVERIFY(ExportService::saveImage(jpgPath, transparent, prefs, {}));
        const QImage decodedJpg = ImageIO::read(jpgPath);
        QCOMPARE(decodedJpg.size(), QSize(32, 24));
        // Transparent corners must be composited onto white, not black.
        QVERIFY(decodedJpg.pixelColor(0, 0).lightness() > 240);
    }

    void matchesSaveFilterSuffixAndEncoder()
    {
        const auto filters = ImageIO::saveFilter().split(QStringLiteral(";;"));
        const auto jpeg = filters.at(1);
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/dir.v1/image"), jpeg), QStringLiteral("/tmp/dir.v1/image.jpg"));
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.bmp"), jpeg), QStringLiteral("/tmp/image.jpg"));
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.JPEG"), jpeg), QStringLiteral("/tmp/image.JPEG"));
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.jpg"), filters.front()), QStringLiteral("/tmp/image.png"));
        if (ImageIO::supportsWebp()) {
            const auto webp = ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.png"), filters.last());
            QCOMPARE(webp, QStringLiteral("/tmp/image.webp"));
            QCOMPARE(ImageIO::formatForPath(webp), QByteArrayLiteral("WEBP"));
        }

        const QString unsupported = temp_.filePath(QStringLiteral("unsupported.bmp"));
        QImage image(16, 16, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(!ExportService::saveImage(unsupported, image, CapturePreferences{}, {}));
        QVERIFY(!QFileInfo::exists(unsupported));
    }

    void locksCollageLayoutAndAppliesCustomGridRowsCols()
    {
        QImage img(40, 40, QImage::Format_RGB32);
        img.fill(Qt::green);
        CollageDocument doc;
        doc.add({{QStringLiteral("1.png"), img}, {QStringLiteral("2.png"), img},
                 {QStringLiteral("3.png"), img}, {QStringLiteral("4.png"), img}});
        auto props = doc.properties();
        props.gridCols = 4;
        props.gridRows = 1;
        doc.setProperties(props);
        // All 4 tiles should sit on the same row.
        QCOMPARE(qRound(doc.layers()[0].bounds.y()), qRound(doc.layers()[3].bounds.y()));
        QVERIFY(doc.layers()[3].bounds.x() > doc.layers()[0].bounds.x());

        props.layoutLocked = true;
        doc.setProperties(props);
        const auto id0 = doc.layers()[0].id;
        QVERIFY(!doc.splitLayer(id0, true).has_value());
        const auto before = doc.layers()[0].bounds;
        doc.setLayerBounds(id0, before.translated(50, 50));
        QCOMPARE(doc.layers()[0].bounds, before);
        QVERIFY(doc.undo());
        QVERIFY(!doc.properties().layoutLocked);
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

private:
    QTemporaryDir temp_;
};

} // namespace

QTEST_MAIN(CoreTests)
#include "core_tests.moc"
