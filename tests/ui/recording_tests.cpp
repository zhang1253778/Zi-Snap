#include "support/ui_test_harness.h"
#include "../../src/internal/recording_backends.h"
#include "capture_recording.h"
#include "capture/capture_session.h"
#include "config/capture_history.h"
#include "imaging/image_io.h"
#include "settings/settings_controls.h"
#include "settings/settings_window.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QScopeGuard>
#include <QScreen>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QtEndian>

#include <algorithm>
#include <memory>
#include <utility>

namespace {

class RecordingTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

    void exposesExactlyTheFormatsAcceptedByTheRecorder()
    {
        const auto& formats = supportedRecordingFormats();
        QCOMPARE(formats.size(), 2);
        QCOMPARE(formats.last().id, RecordingFormat::Gif);
        for (const auto& format : formats) {
            const auto writer = createVideoRecording(format.id, QSize(96, 72), 6);
            QVERIFY(writer);
            QVERIFY(format.label.startsWith(writer->formatName()));
        }
        const auto unavailable = formats.first().id == RecordingFormat::Mp4 ? RecordingFormat::Avi : RecordingFormat::Mp4;
        QVERIFY(!createVideoRecording(unavailable, QSize(96, 72), 6));
    }

    void retriesIndexedMjpegAviExport()
    {
        const auto path = temp_.filePath("recording.avi");
        QImage frame(96, 64, QImage::Format_RGB32);
        frame.fill(Qt::green);
        const auto recording = RecordingBackends::avi(frame.size(), 6);
        QVERIFY(recording->add(frame, 200));
        frame.fill(Qt::red);
        QVERIFY(recording->add(frame, 400));
        QCOMPARE(recording->frames(), 3);
        QVERIFY(!recording->save(temp_.filePath("missing/recording.avi")));
        QCOMPARE(recording->frames(), 3);
        QVERIFY(recording->save(path));

        QFile avi(path);
        QVERIFY(avi.open(QIODevice::ReadOnly));
        const QByteArray bytes = avi.readAll();
        QVERIFY(bytes.startsWith("RIFF") && bytes.mid(8, 4) == "AVI ");
        QCOMPARE(qFromLittleEndian<quint32>(bytes.constData() + 4), quint32(bytes.size() - 8));
        const auto index = bytes.lastIndexOf("idx1");
        QCOMPARE(index + 8 + 3 * 16, bytes.size());
        QCOMPARE(qFromLittleEndian<quint32>(bytes.constData() + index + 4), 3u * 16);
        const auto movie = bytes.indexOf("movi");
        QVERIFY(movie >= 0 && movie + 12 < index);
        for (int i = 0; i < recording->frames(); ++i) {
            const auto* entry = bytes.constData() + index + 8 + i * 16;
            const auto chunk = movie + qFromLittleEndian<quint32>(entry + 8);
            const auto jpegSize = qFromLittleEndian<quint32>(entry + 12);
            QVERIFY(chunk >= movie + 4 && jpegSize > 0 && chunk + 8 + jpegSize <= index);
            QCOMPARE(bytes.mid(chunk, 4), QByteArray("00dc"));
            QCOMPARE(qFromLittleEndian<quint32>(bytes.constData() + chunk + 4), jpegSize);
            const auto image = QImage::fromData(bytes.mid(chunk + 8, jpegSize), "JPEG");
            QCOMPARE(image.size(), frame.size());
            const auto pixel = image.pixelColor(0, 0);
            QVERIFY(i < 2 ? pixel.green() > 240 : pixel.red() > 240);
        }
    }

    void retriesGifExportAndDecodesBothFrames()
    {
        const auto path = temp_.filePath("recording.gif");
        QImage first(96, 64, QImage::Format_RGB32);
        first.fill(Qt::green);
        QImage second(first.size(), first.format());
        second.fill(Qt::red);
        auto recording = createVideoRecording(RecordingFormat::Gif, first.size(), 6);
        QVERIFY(recording->add(first, 0));
        QVERIFY(recording->add(second, 300));
        QVERIFY(!recording->save(temp_.filePath("missing/recording.gif")));
        QVERIFY(recording->save(path));

        QImageReader reader(path);
        QCOMPARE(reader.imageCount(), 2);
        QCOMPARE(reader.read().convertToFormat(first.format()), first);
        QCOMPARE(reader.read().convertToFormat(second.format()), second);
    }

#ifdef Q_OS_MACOS

    void reportsSystemAudioWithoutSamples()
    {
        const auto recording = createVideoRecording(RecordingFormat::Mp4, QSize(96, 64), 6, true);
        QCOMPARE(recording->missingAudioTracks(), QStringList{QStringLiteral("系统声音")});
    }

    void writesTimestampedMp4AndRetriesFailedExport()
    {
        const auto path = temp_.filePath("recording.mp4");
        QImage frame(96, 64, QImage::Format_RGB32);
        frame.fill(Qt::green);
        const auto recording = createVideoRecording(RecordingFormat::Mp4, frame.size(), 6);
        QVERIFY(recording->add(frame, 0));
        frame.fill(Qt::red);
        QVERIFY(recording->add(frame, 300));
        QCOMPARE(recording->frames(), 2);
        QVERIFY(!recording->save(temp_.filePath("missing/recording.mp4")));
        QCOMPARE(recording->frames(), 2);
        QVERIFY(recording->save(path));

        QFile mp4(path);
        QVERIFY(mp4.open(QIODevice::ReadOnly));
        const auto bytes = mp4.readAll();
        QVERIFY(bytes.size() > 0);
        QCOMPARE(bytes.mid(4, 4), QByteArray("ftyp"));
        const auto mediaData = bytes.indexOf("mdat");
        QVERIFY(mediaData >= 4);
        const auto mediaDataSize = qFromBigEndian<quint32>(bytes.constData() + mediaData - 4);
        QVERIFY(mediaDataSize == 1 ? qFromBigEndian<quint64>(bytes.constData() + mediaData + 4) > 16
                                   : mediaDataSize > 8);
        QVERIFY(bytes.contains("moov"));
        const auto mvhd = bytes.indexOf("mvhd");
        const auto stts = bytes.indexOf("stts");
        QVERIFY(mvhd >= 0 && stts >= 0);
        const auto timeScale = qFromBigEndian<quint32>(bytes.constData() + mvhd + 16);
        const auto sampleCount = qFromBigEndian<quint32>(bytes.constData() + stts + 12);
        const auto sampleDelta = qFromBigEndian<quint32>(bytes.constData() + stts + 16);
        QCOMPARE(sampleCount, 2u);
        QVERIFY(sampleDelta * 1000 / timeScale >= 250 && sampleDelta * 1000 / timeScale <= 350);
    }
#endif

    void keepsRecordingUntilExportOrDiscard()
    {
        constexpr auto kind = CaptureOutputKind::Recording;
        CapturePreferences prefs;
        const auto videoDirectory = temp_.filePath(QStringLiteral("configured-videos"));
        QVERIFY(QDir().mkpath(videoDirectory));
        prefs.output(kind) = {videoDirectory, QStringLiteral("录屏测试"), 7};
        QVERIFY(prefs.save());
        const auto origin = QApplication::primaryScreen()->geometry().topLeft();
        QPointer<QWidget> session = showRecordingSession(themes_, QRectF(origin, QSize(96, 64)), 6);
        QVERIFY(session);
        QVERIFY(session->windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(session->height() < 60);
#ifdef Q_OS_MACOS
        QVERIFY(session->testAttribute(Qt::WA_MacAlwaysShowToolWindow));
        nextCaptureDelayMs = 200;
#endif
        const auto button = [&session](const char* name) {
            return session->findChild<QToolButton*>(QString::fromLatin1(name));
        };
        auto* grip = button("recordingGrip");
        auto* toggle = button("recordingToggle");
        auto* finish = button("recordingFinish");
        auto* time = session->findChild<QLabel*>(QStringLiteral("recordingDuration"));
        auto* format = session->findChild<QComboBox*>(QStringLiteral("recordingFormat"));
        QVERIFY(grip && toggle && finish && time && format);
        QCOMPARE(time->text(), QStringLiteral("00:00:00"));
        QCOMPARE(format->count(), supportedRecordingFormats().size());
        for (int index = 0; index < format->count(); ++index) {
            QCOMPARE(format->itemData(index).toInt(), int(supportedRecordingFormats()[index].id));
        }
#ifdef Q_OS_MACOS
        auto* systemAudio = button("recordingSystemAudio");
        auto* microphone = button("recordingMicrophone");
        QVERIFY(systemAudio && microphone);
        QVERIFY(systemAudio->isEnabled());
        QCOMPARE(microphone->isEnabled(), microphoneCaptureAvailable());
        QTest::mouseClick(systemAudio, Qt::LeftButton);
        QVERIFY(systemAudio->isChecked());
        if (microphone->isEnabled()) {
            QTest::mouseClick(microphone, Qt::LeftButton);
            QVERIFY(microphone->isChecked());
            QTest::mouseClick(microphone, Qt::LeftButton);
        }
        format->setCurrentIndex(format->findData(int(RecordingFormat::Gif)));
        QVERIFY(!systemAudio->isEnabled() && !microphone->isEnabled());
        format->setCurrentIndex(format->findData(int(RecordingFormat::Mp4)));
        QVERIFY(systemAudio->isChecked());
        QTest::mouseClick(systemAudio, Qt::LeftButton);
#endif

        const auto at = grip->rect().center();
        const auto oldPosition = session->pos();
        const QPoint delta(32, 16);
        QTest::mousePress(grip, Qt::LeftButton, {}, at);
        QTest::mouseMove(grip, at + delta);
        QTest::mouseRelease(grip, Qt::LeftButton, {}, at);
        QCOMPARE(session->pos(), oldPosition + delta);

        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(!QApplication::activeModalWidget());
        QTRY_VERIFY(finish->isEnabled());
        QCOMPARE(toggle->accessibleName(), QStringLiteral("暂停录制"));
        QVERIFY(!format->isEnabled());
#ifdef Q_OS_MACOS
        QVERIFY(!systemAudio->isEnabled() && !microphone->isEnabled());
#endif
        QTRY_VERIFY(time->text() > QStringLiteral("00:00:00"));
        QTest::mouseClick(toggle, Qt::LeftButton);
        QCOMPARE(toggle->accessibleName(), QStringLiteral("继续录制"));
        QVERIFY(finish->isEnabled());
        const auto pausedAt = time->text();
        QTest::qWait(1100);
        QCOMPARE(time->text(), pausedAt);
        QTest::mouseClick(toggle, Qt::LeftButton);
        QCOMPARE(toggle->accessibleName(), QStringLiteral("暂停录制"));
        QTRY_VERIFY(time->text() > pausedAt);
        QString suggested;
        QTimer::singleShot(0, session, [&] {
            auto* dialog = session->findChild<QFileDialog*>();
            suggested = dialog->selectedFiles().value(0);
            dialog->reject();
        });
        QTest::mouseClick(finish, Qt::LeftButton);
        QCOMPARE(suggested, QDir(videoDirectory).filePath(QStringLiteral("录屏测试.%1").arg(QLatin1String(recordingSuffix))));
        QCOMPARE(finish->accessibleName(), QString::fromUtf8(recordingSaveLabel));

        QTimer::singleShot(0, session, [&] {
            auto* dialog = session->findChild<QFileDialog*>();
            dialog->setDirectory(temp_.path());
            dialog->findChild<QLineEdit*>("fileNameEdit")->setText(
                QStringLiteral("missing/session.%1").arg(QLatin1String(recordingSuffix)));
            static_cast<QDialog*>(dialog)->done(QDialog::Accepted);
        });
        QTest::mouseClick(finish, Qt::LeftButton);
        QTRY_COMPARE(finish->accessibleName(), QStringLiteral("重试或另存为"));
        QTRY_VERIFY(finish->isEnabled());

        QTimer::singleShot(0, session, [&] { session->findChild<QMessageBox*>()->reject(); });
        QApplication::closeAllWindows();
        QVERIFY(session && session->isVisible());
        QVERIFY(finish->isEnabled());

        const auto path = temp_.filePath(QStringLiteral("session.%1").arg(QLatin1String(recordingSuffix)));
        QTimer::singleShot(0, session, [&] {
            auto* dialog = session->findChild<QFileDialog*>();
            dialog->setDirectory(temp_.path());
            dialog->findChild<QLineEdit*>("fileNameEdit")->setText(
                QStringLiteral("session.%1").arg(QLatin1String(recordingSuffix)));
            QMetaObject::invokeMethod(dialog, "accept");
        });
        QTest::mouseClick(finish, Qt::LeftButton);
        QTRY_VERIFY(session.isNull());
        QVERIFY(QFileInfo(path).size() > 224);
        QCOMPARE(savedCaptures({}, kind).first().path, path);
        QVERIFY(savedCaptures().isEmpty());
#ifdef Q_OS_MACOS
        QFile mp4(path);
        QVERIFY(mp4.open(QIODevice::ReadOnly));
        const auto bytes = mp4.readAll();
        const auto edits = bytes.indexOf("elst", bytes.indexOf("moov"));
        if (edits >= 0) {
            const auto* box = bytes.constData() + edits;
            const auto mediaTime = box[4] == 1 ? qFromBigEndian<qint64>(box + 20)
                                               : qFromBigEndian<qint32>(box + 16);
            QVERIFY2(mediaTime >= 0, "A delayed first frame must not insert a black lead-in.");
        }
#endif

        session = showRecordingSession(themes_, QRectF(origin, QSize(96, 64)), 6);
        QVERIFY(session);
        QTest::mouseClick(button("recordingToggle"), Qt::LeftButton);
        QTimer::singleShot(0, session, [&] { session->findChild<QFileDialog*>()->reject(); });
        QTest::mouseClick(button("recordingFinish"), Qt::LeftButton);
        QTimer::singleShot(0, session, [&] {
            auto* confirm = session->findChild<QMessageBox*>();
            for (auto* choice : confirm->buttons()) {
                if (confirm->buttonRole(choice) == QMessageBox::DestructiveRole) choice->click();
            }
        });
        QTest::mouseClick(button("recordingCancel"), Qt::LeftButton);
        QTRY_VERIFY(session.isNull());
    }

    void exitsWithAnOpenCaptureSession()
    {
        QProcess child;
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--exit-with-capture-session")});
        QVERIFY2(child.waitForFinished(5000), qPrintable(child.errorString()));
        const auto output = child.readAll();
        QVERIFY2(child.exitStatus() == QProcess::NormalExit, output.constData());
        QCOMPARE(child.exitCode(), 0);
    }

    void recordingToolbarTogglesAnnotationOverlayAndMouseThrough()
    {
        const auto origin = QApplication::primaryScreen()->availableGeometry().topLeft();
        QPointer<QWidget> session = showRecordingSession(themes_, QRectF(origin + QPoint(40, 40), QSize(200, 140)), 6);
        QVERIFY(session && session->isVisible());
        const auto closeSession = qScopeGuard([&] { if (session) session->close(); });
        auto* annotate = session->findChild<QToolButton*>(QStringLiteral("recordingAnnotate"));
        auto* through = session->findChild<QToolButton*>(QStringLiteral("recordingMouseThrough"));
        QVERIFY(annotate && through);
        annotate->click();
        QVERIFY(annotate->isChecked());
        QWidget* annotWin = windowNamed(QStringLiteral("recordingAnnotationOverlay"));
        QVERIFY(annotWin && annotWin->isVisible());
        QWidget* annotBar = windowNamed(QStringLiteral("recordingAnnotationToolbar"));
        QVERIFY(annotBar && annotBar->isVisible());
        QWidget* annotOptions = windowNamed(QStringLiteral("annotationOptions"));
        QVERIFY(annotOptions && annotOptions->isVisible());
        // Annotation toolbar anchors adjacent to the recording controls bar rather than jumping above the region.
        QVERIFY(qAbs(annotBar->geometry().top() - session->geometry().bottom()) <= 16
                || qAbs(session->geometry().top() - annotBar->geometry().bottom()) <= 16);
        // Options bubble anchors adjacent to the annotation toolbar.
        QVERIFY(qAbs(annotOptions->geometry().top() - annotBar->geometry().bottom()) <= 16
                || qAbs(annotBar->geometry().top() - annotOptions->geometry().bottom()) <= 16);

        through->click();
        QVERIFY(through->isChecked());
        QVERIFY(!annotBar->isVisible());
        QVERIFY(!annotOptions->isVisible());
        through->click();
        QVERIFY(!through->isChecked());
        QVERIFY(annotBar->isVisible());
        QVERIFY(annotOptions->isVisible());

        annotate->click();
        QVERIFY(!annotate->isChecked());
        QVERIFY(!annotWin->isVisible());
        QVERIFY(!annotBar->isVisible());
        QVERIFY(!annotOptions->isVisible());
    }
};

} // namespace

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    if (app.arguments().value(1) == QStringLiteral("--exit-with-capture-session")) {
        const auto origin = app.primaryScreen()->geometry().topLeft();
        auto* themes = new ThemeManager(app, Qt::ColorScheme::Light);
        themes->setParent(&app);
        const auto* session = showRecordingSession(*themes, QRectF(origin, QSize(96, 64)), 6);
        if (!session || !session->isVisible()) return 1;
        session->findChild<QToolButton*>(QStringLiteral("recordingToggle"))->setFocus();
        app.processEvents();
        return 0; // Leave the session open while QApplication tears down its screens.
    }
    app.setOrganizationName(QStringLiteral("ZiSnapRecordingTests"));
    app.setApplicationName(QStringLiteral("ZiSnapRecordingTests"));
    RecordingTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "recording_tests.moc"
