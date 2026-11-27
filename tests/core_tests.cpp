#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "text/ocr_service.h"

#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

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
