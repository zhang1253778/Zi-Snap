#include "capture/capture_media.h"
#include "capture/capture_session_controller.h"
#include "../../src/internal/recording_backends.h"
#include "support/core_test_base.h"
#include "support/recording_fixtures.h"

#include <QDataStream>
#include <QFile>
#include <QImageReader>
#include <QPainter>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

namespace {

using namespace TestSupport;

class CoreCaptureSessionTests final : public CoreTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initCoreTestCase(QStringLiteral("ZiSnapCoreCaptureSessionTests")); }
    void init() { resetCoreTestState(); }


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
};

} // namespace

QTEST_MAIN(CoreCaptureSessionTests)
#include "capture_session_tests.moc"
