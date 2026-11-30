#include "annotation/annotation_document.h"
#include "capture/capture_session_controller.h"
#include "../src/internal/recording_backends.h"
#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_edit_document.h"
#include "imaging/image_io.h"
#include "text/ocr_service.h"
#include "vision/qrcode_service.h"
#include "qr_fixtures.h"

#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QImageReader>
#include <QPainter>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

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
        QCOMPARE(document.annotations().last().mosaic.size(), QSize(4, 4));
        const auto mosaic = document.render(base);
        QCOMPARE(mosaic.pixelColor(61, 61), mosaic.pixelColor(62, 61));
        QVERIFY(mosaic.pixelColor(61, 61) != base.pixelColor(61, 61));
        QCOMPARE(mosaic.pixelColor(5, 5), base.pixelColor(5, 5));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), base);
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
        QVERIFY(document.undo());
        QCOMPARE(document.annotations().size(), 1);
        QVERIFY(document.undo());
        QVERIFY(!document.canUndo());
        QCOMPARE(document.render(base), base);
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
        QCOMPARE(probe.frames.first().size(), crop.size());
        QCOMPARE(probe.frames.first().devicePixelRatio(), qreal(1));
        auto expected = screen.copy(crop);
        expected.setDevicePixelRatio(1);
        QCOMPARE(probe.frames.first(), expected);

        QTRY_VERIFY(captureReady);
        now = 1250;
        deliverFrame();
        now = 1300;
        session.togglePause();
        QCOMPARE(session.state(), State::Paused);
        QVERIFY(!probe.audioStarting);
        now = 5000;
        session.togglePause();
        QCOMPARE(session.state(), State::StartingAudio);
        QVERIFY(probe.audioStarting);
        std::exchange(probe.audioReady, {})(true);
        now = 5200;
        deliverFrame();
        QCOMPARE(probe.timestamps, (QList<qint64>{0, 150, 200}));
        QCOMPARE(probe.audioSegments, (QList<qint64>{0, 200}));

        session.prepareRecordingExport();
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

        const auto pngPath = temp_.filePath("atomic.png");
        QVERIFY(ImageIO::writePng(pngPath, input));
        QVERIFY(!ImageIO::writePng(pngPath, {}));
        QCOMPARE(ImageIO::read(pngPath).pixelColor(0, 0), QColor(Qt::red));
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

private:
    QTemporaryDir temp_;
};

} // namespace

QTEST_MAIN(CoreTests)
#include "core_tests.moc"
