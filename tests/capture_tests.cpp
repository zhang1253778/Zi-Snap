#include "capture/capture_media.h"
#include "capture_session.h"
#include "config/capture_history.h"
#include "image_workspace.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "region_overlay.h"
#include "platform/screen_capture.h"
#include "settings_window.h"
#include "text_tools.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QCursor>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QImageReader>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QtEndian>

#include <utility>

namespace {

#ifdef Q_OS_MACOS
constexpr auto recordingSuffix = "mp4";
constexpr auto recordingSaveLabel = "保存 MP4";
#else
constexpr auto recordingSuffix = "avi";
constexpr auto recordingSaveLabel = "保存 AVI";
#endif

QImage scrollDocument;
QRect scrollArea;
int scrollOffset = 0;
QImage editedImage;
int nextCaptureDelayMs = 0;

} // namespace

bool excludeCaptureControls(QWidget&)
{
    return true;
}

bool scrollCaptureTarget()
{
    scrollOffset = qMin(scrollOffset + 48, scrollDocument.height() - scrollArea.height());
    return true;
}

void captureScreen(QScreen& screen, QObject& context, bool, std::function<void(ScreenCapture)> finished, bool)
{
    QImage frame(screen.size(), QImage::Format_RGB32);
    frame.fill(Qt::green);
    if (!scrollDocument.isNull()) {
        QPainter painter(&frame);
        painter.drawImage(scrollArea.topLeft(), scrollDocument, QRect(QPoint(0, scrollOffset), scrollArea.size()));
    }
    const int delay = std::exchange(nextCaptureDelayMs, 0);
    auto deliver = [finished = std::move(finished), frame = std::move(frame)]() mutable {
        finished({.image = std::move(frame)});
    };
    if (delay) QTimer::singleShot(delay, &context, std::move(deliver));
    else deliver();
}

void showImageEditor(QImage image)
{
    editedImage = std::move(image);
}

void showTextTools(QImage, bool) {}

#ifdef Q_OS_MACOS
bool requestWindowElementAccess() { return false; }
#endif

namespace {

const QString clipboardText = QStringLiteral("Clipboard before capture");

QImage patternedDocument(QSize size)
{
    QImage document(size, QImage::Format_RGB32);
    quint32 seed = 123;
    for (int y = 0; y < document.height(); ++y) {
        for (int x = 0; x < document.width(); ++x) {
            if (x % 13 == 0) seed = 1664525 * seed + 1013904223;
            const int gray = seed >> 24;
            document.setPixel(x, y, qRgb(gray, gray, gray));
        }
    }
    return document;
}

void drag(QWidget* widget, QPoint start, QPoint end)
{
    QTest::mousePress(widget, Qt::LeftButton, {}, start);
    QTest::mouseMove(widget, end);
    QTest::mouseRelease(widget, Qt::LeftButton, {}, end);
}

class CaptureTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(temp_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp_.path());
        QApplication::setQuitOnLastWindowClosed(false);
    }

    void init()
    {
        QSettings().clear();
        QApplication::clipboard()->setText(clipboardText);
    }

    void cleanup()
    {
        scrollDocument = {};
        scrollOffset = 0;
        editedImage = {};
        if (overlay_) overlay_->close();
        QTRY_VERIFY(overlay_.isNull());
    }

    void snapsToWindowAndCopiesAtCaptureResolution()
    {
        const QRectF window(80, 80, 300, 250);
        startCapture({}, {window}, 2);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, window.center().toPoint());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QApplication::clipboard()->image().size(), QSize(600, 500));
    }

    void recordsAndClearsGlobalShortcuts()
    {
        CapturePreferences preferences;
        const auto previous = preferences.shortcuts[0];
        const QKeySequence replacement(Qt::AltModifier | Qt::Key_Z);
        QList<bool> suspension;
        QList<QKeySequence> changes;
        SettingsWindow window(preferences, [&](const CapturePreferences& next, SettingsWindow::Change) {
            changes.append(next.shortcuts[0]);
            return SettingsWindow::ApplyResult{};
        }, [](CaptureMode) {}, [&](bool paused) { suspension.append(paused); });
        window.show();
        auto* record = window.findChildren<QPushButton*>(QStringLiteral("shortcutRecord")).first();
        auto* editor = record->parentWidget()->findChild<QKeySequenceEdit*>();
        auto* clear = window.findChildren<QPushButton*>(QStringLiteral("shortcutClear")).first();

        QTest::mouseClick(record, Qt::LeftButton);
        QCOMPARE(suspension, QList<bool>({true}));
        QVERIFY(editor->isVisible());
        QCOMPARE(editor->findChild<QLineEdit*>()->placeholderText(), QStringLiteral("按下快捷键"));
        QTest::keyClick(editor, Qt::Key_Escape);
        QCOMPARE(suspension, QList<bool>({true, false}));
        QCOMPARE(record->text(), previous.toString(QKeySequence::NativeText));
        QVERIFY(changes.isEmpty());

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyPress(editor, Qt::Key_Z, Qt::AltModifier);
        QVERIFY(changes.isEmpty());
        QVERIFY(suspension.last());
        QTest::keyRelease(editor, Qt::Key_Z, Qt::AltModifier);
        QTRY_COMPARE(changes, QList<QKeySequence>({replacement}));
        QVERIFY(!suspension.last());
        QCOMPARE(record->text(), replacement.toString(QKeySequence::NativeText));

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyClick(editor, Qt::Key_Backspace);
        QCOMPARE(changes.size(), 2);
        QVERIFY(changes.last().isEmpty());
        QVERIFY(!clear->isVisible());

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyClick(editor, Qt::Key_Z, Qt::AltModifier);
        QTRY_VERIFY(clear->isVisible());
        QTest::mouseClick(clear, Qt::LeftButton);
        QCOMPARE(changes.size(), 4);
        QVERIFY(changes.last().isEmpty());

        QTest::mouseClick(record, Qt::LeftButton);
        window.hide();
        QVERIFY(!suspension.last());
        QCOMPARE(changes.size(), 4);
    }

    void showsShortcutFailuresOnTheEditedRow()
    {
        CapturePreferences preferences;
        const QKeySequence assigned(Qt::AltModifier | Qt::Key_X);
        preferences.shortcuts[int(CaptureMode::Recording)] = assigned;
        int attempts = 0;
        SettingsWindow window(preferences, [&](const CapturePreferences&, SettingsWindow::Change) {
            ++attempts;
            return SettingsWindow::ApplyResult{QStringLiteral("无法注册热键"), int(CaptureMode::Region)};
        }, [](CaptureMode) {}, [](bool) {});
        window.show();
        auto* record = window.findChildren<QPushButton*>(QStringLiteral("shortcutRecord")).first();
        auto* editor = record->parentWidget()->findChild<QKeySequenceEdit*>();
        const auto messages = window.findChildren<QLabel*>(QStringLiteral("shortcutMessage"));
        auto* regionError = messages[0];
        auto* recordingError = messages[1];

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyClick(editor, Qt::Key_X, Qt::AltModifier);
        QCOMPARE(attempts, 0);
        QTRY_VERIFY(regionError->isVisible());
        QVERIFY(regionError->text().contains(QStringLiteral("屏幕录制")));
        QVERIFY(!recordingError->isVisible());

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyClick(editor, Qt::Key_Y, Qt::AltModifier);
        QTRY_COMPARE(attempts, 1);
        QCOMPARE(regionError->text(), QStringLiteral("无法注册热键"));
        QCOMPARE(record->text(), preferences.shortcuts[0].toString(QKeySequence::NativeText));
        QVERIFY(!recordingError->isVisible());
    }

    void exposesCaptureToolsInASingleRow()
    {
        startCapture();
        overlay_->resize(500, overlay_->height());
        std::optional<CaptureTool> selected;
        overlay_->enableTools([&selected](CaptureTool tool, QImage, QRectF) { selected = tool; });
        overlay_->selectRegion(QRectF(40, 40, 100, 80));

        auto* toolbar = overlay_->findChild<QFrame*>(QStringLiteral("captureToolbar"));
        QVERIFY(toolbar && toolbar->isVisible());
        QVERIFY(overlay_->rect().contains(toolbar->geometry()));
        const auto buttons = toolbar->findChildren<QToolButton*>();
        QCOMPARE(buttons.size(), 17);
        const int row = buttons.first()->geometry().center().y();
        for (const auto* button : buttons) {
            QVERIFY(button->isVisible());
            QVERIFY(toolbar->rect().contains(button->geometry()));
            QCOMPARE(button->geometry().center().y(), row);
        }
        for (const auto* name : {"屏幕录制", "贴图", "OCR 文字识别", "截图翻译", "滚动长截图", "在图片编辑器中打开"}) {
            auto* button = toolButton(QString::fromUtf8(name));
            QVERIFY2(button && !button->menu() && !button->icon().isNull(), name);
        }
        clickTool(QStringLiteral("屏幕录制"));
        QVERIFY(selected == CaptureTool::Record);
        QTRY_VERIFY(overlay_.isNull());
    }

    void saveAndCopy_data()
    {
        QTest::addColumn<bool>("copyAutomatically");
        QTest::newRow("save only") << false;
        QTest::newRow("save and copy") << true;
    }

    void saveAndCopy()
    {
        QFETCH(bool, copyAutomatically);
        CapturePreferences preferences;
        preferences.copyAutomatically = copyAutomatically;
        preferences.screenshotCornerRadius = 12;
        startCapture(preferences);
        drawMosaic();

        clickTool(QStringLiteral("保存 PNG"));
        auto* dialog = saveDialog();
        QVERIFY(dialog);
        dialog->reject();
        QVERIFY(overlay_->isVisible());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);

        clickTool(QStringLiteral("保存 PNG"));
        dialog = saveDialog();
        QVERIFY(dialog);
        dialog->selectFile(temp_.filePath("missing/destination.png"));
        // Bypass the dialog's path validation to test the actual PNG writer's error path.
        static_cast<QDialog*>(dialog)->done(QDialog::Accepted);
        auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        QVERIFY(warning);
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        warning->accept();
        QVERIFY(overlay_->isVisible());

        const QString path = temp_.filePath(QString::fromLatin1(QTest::currentDataTag()) + ".png");
        clickTool(QStringLiteral("保存 PNG"));
        dialog = saveDialog();
        QVERIFY(dialog);
        dialog->selectFile(path);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_VERIFY(overlay_.isNull());

        const QImage file(path);
        QCOMPARE(file.size(), QSize(300, 250));
        QCOMPARE(file.pixelColor(0, 0).alpha(), 0);
        const QColor redacted = file.pixelColor(61, 60);
        QVERIFY(redacted != Qt::white && redacted != Qt::black);
        if (copyAutomatically) {
            QCOMPARE(clipboardImage(), file.convertToFormat(QImage::Format_RGB32));
        } else {
            QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        }

        QApplication::clipboard()->setText(clipboardText);
        startCapture(preferences);
        drawMosaic();
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(clipboardImage(), file.convertToFormat(QImage::Format_RGB32));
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

    void exportServiceAppliesSideEffectsOnlyAfterSuccess()
    {
        QImage input(100, 80, QImage::Format_RGB32);
        input.fill(Qt::white);
        const QRectF region(3, 4, 50, 40);
        const ExportContext capture{12, QApplication::primaryScreen(), region};
        CapturePreferences preferences;
        preferences.copyAutomatically = true;
        const auto path = temp_.filePath("rounded.png");

        QVERIFY(!ExportService::savePng(temp_.filePath("missing/rounded.png"), input, preferences, capture));
        QVERIFY(savedCaptures().isEmpty());
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        QVERIFY(ExportService::copyImage(input, capture));
        QVERIFY(savedCaptures().isEmpty());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);
        const auto copied = QApplication::clipboard()->image();
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(50, 40), QColor(Qt::white));
        QCOMPARE(input.pixelColor(0, 0), QColor(Qt::white));

        QSettings().clear();
        QVERIFY(ExportService::savePng(path, input, preferences, capture));
        const auto png = ImageIO::read(path);
        QCOMPARE(png.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(QApplication::clipboard()->image().pixelColor(0, 0), png.pixelColor(0, 0));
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

    void dispatchesCaptureToolsByPurpose_data()
    {
        QTest::addColumn<QString>("button");
        QTest::addColumn<CaptureTool>("tool");
        QTest::addColumn<bool>("needsImage");
        QTest::addColumn<bool>("remembersSelection");
        QTest::newRow("ocr") << QStringLiteral("OCR 文字识别") << CaptureTool::Ocr << true << false;
        QTest::newRow("translation") << QStringLiteral("截图翻译") << CaptureTool::Translate << true << false;
        QTest::newRow("pin") << QStringLiteral("贴图") << CaptureTool::Pin << true << true;
        QTest::newRow("editor") << QStringLiteral("在图片编辑器中打开") << CaptureTool::Editor << true << true;
        QTest::newRow("long capture") << QStringLiteral("滚动长截图") << CaptureTool::Long << false << false;
        QTest::newRow("recording") << QStringLiteral("屏幕录制") << CaptureTool::Record << false << false;
    }

    void dispatchesCaptureToolsByPurpose()
    {
        QFETCH(QString, button);
        QFETCH(CaptureTool, tool);
        QFETCH(bool, needsImage);
        QFETCH(bool, remembersSelection);
        CapturePreferences preferences;
        preferences.screenshotCornerRadius = 20;
        const QRectF region(30, 40, 110, 90);
        startCapture(preferences, {}, 2);
        bool dispatched = false;
        overlay_->enableTools([&](CaptureTool selected, QImage image, QRectF position) {
            dispatched = true;
            QCOMPARE(selected, tool);
            QCOMPARE(position, region.translated(QApplication::primaryScreen()->geometry().topLeft()));
            QCOMPARE(!image.isNull(), needsImage);
            if (needsImage) {
                QCOMPARE(image.size(), QSize(220, 180));
                QCOMPARE(image.pixelColor(0, 0).alpha(), 255);
            }
        });
        overlay_->selectRegion(region);
        clickTool(button);
        QVERIFY(dispatched);
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), remembersSelection ? region : QRectF());
        QVERIFY(savedCaptures().isEmpty());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        QTRY_VERIFY(overlay_.isNull());
    }

    void escapesWithoutChangingClipboard()
    {
        startCapture();
        drawMosaic();
        overlay_->setFocus();
        QTRY_VERIFY(overlay_->isActiveWindow());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
    }

    void keepsAnnotationsWhenMovingSelectionAndClearsThemOnReselect()
    {
        startCapture();
        drag(overlay_, QPoint(80, 80), QPoint(380, 330));
        clickTool(QStringLiteral("编号"));
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(160, 160));
        clickTool(QStringLiteral("编号"));
        drag(overlay_, QPoint(220, 220), QPoint(230, 230));
        auto* undo = toolButton(QStringLiteral("撤销"));
        QVERIFY(undo && undo->isEnabled());
        drag(overlay_, QPoint(50, 50), QPoint(280, 280));
        QVERIFY(!undo->isEnabled());
    }

    void stitchesOverlappingFrames()
    {
        const auto document = patternedDocument(QSize(320, 560));

        LongImage capture;
        const auto first = document.copy(0, 0, 320, 280);
        QCOMPARE(capture.append(first), LongImage::Append::Added);
        QCOMPARE(capture.append(first), LongImage::Append::Unchanged);
        QCOMPARE(capture.append(document.copy(0, 120, 320, 280)), LongImage::Append::Added);
        QCOMPARE(capture.image(), document.copy(0, 0, 320, 400));
        QCOMPARE(capture.append(document.copy(0, 0, 319, 280)), LongImage::Append::NoOverlap);
        QCOMPARE(capture.image().size(), QSize(320, 400));
    }

    void stitchesWithFixedHeaderAndFooter_data()
    {
        QTest::addColumn<bool>("textPage");
        QTest::newRow("textured content") << false;
        QTest::newRow("page with text and white space") << true;
    }

    void stitchesWithFixedHeaderAndFooter()
    {
        QFETCH(bool, textPage);
        auto document = patternedDocument(QSize(320, 850));
        const auto header = document.copy(0, 700, 320, 48);
        const auto footer = document.copy(0, 750, 320, 56);
        if (textPage) {
            document.fill(Qt::white);
            QPainter painter(&document);
            for (int y = 19, line = 1; y < document.height(); ++line) {
                painter.drawText(8 + line % 7, y, QStringLiteral("Section %1  ·  %2")
                    .arg(line).arg(QString(2 + line % 11, QChar(char16_t(u'A' + line % 26)))));
                y += 13 + line % 9;
            }
        }
        const auto render = [&](int offset, int bodyHeight) {
            QImage frame(320, header.height() + bodyHeight + footer.height(), QImage::Format_RGB32);
            QPainter painter(&frame);
            painter.drawImage(0, 0, header);
            painter.drawImage(0, header.height(), document.copy(0, offset, 320, bodyHeight));
            painter.drawImage(0, header.height() + bodyHeight, footer);
            return frame;
        };

        LongImage capture;
        const auto first = render(0, 200);
        QCOMPARE(capture.append(first), LongImage::Append::Added);
        QCOMPARE(capture.append(render(420, 200)), LongImage::Append::NoOverlap);
        QCOMPARE(capture.image(), first);
        QCOMPARE(capture.append(render(113, 200)), LongImage::Append::Added);
        QCOMPARE(capture.append(render(130, 200)), LongImage::Append::Added);
        QCOMPARE(capture.append(render(130, 200)), LongImage::Append::Unchanged);
        QCOMPARE(capture.image(), render(0, 330));
        QVERIFY(capture.canUndo());
        capture.undo();
        QCOMPARE(capture.image(), render(0, 313));
        QCOMPARE(capture.append(render(130, 200)), LongImage::Append::Added);
        QCOMPARE(capture.image(), render(0, 330));
    }

    void rejectsAmbiguousRepeatingContent()
    {
        const auto tile = patternedDocument(QSize(160, 40));
        QImage document(160, 400, QImage::Format_RGB32);
        QPainter painter(&document);
        for (int y = 0; y < document.height(); y += tile.height()) painter.drawImage(0, y, tile);
        painter.end();

        LongImage capture;
        const auto first = document.copy(0, 0, 160, 200);
        QCOMPARE(capture.append(first), LongImage::Append::Added);
        QCOMPARE(capture.append(document.copy(0, 17, 160, 200)), LongImage::Append::NoOverlap);
        QCOMPARE(capture.image(), first);
    }

    void autoScrollsPreviewsAndUndoesLastLongCaptureStrip()
    {
        auto* screen = QApplication::primaryScreen();
        const auto display = screen->geometry();
        const QRect region(display.center(), QSize(160, 120));
        scrollArea = region.translated(-display.topLeft());
        scrollDocument = patternedDocument(QSize(region.width(), region.height() + 96));
        showCaptureSession(region, false, 6);
        QPointer<QWidget> session;
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == QStringLiteral("longCaptureControls")) session = widget;
        }
        QVERIFY(session);

        auto* automatic = session->findChild<QCheckBox*>();
        auto* preview = session->findChild<QLabel*>(QStringLiteral("longCapturePreview"));
        QVERIFY(automatic && preview);
        QPushButton* undo = nullptr;
        QPushButton* start = nullptr;
        QPushButton* finish = nullptr;
        for (auto* button : session->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("撤销上一段")) undo = button;
            if (button->text() == QStringLiteral("开始")) start = button;
            if (button->text() == QStringLiteral("完成并预览")) finish = button;
        }
        QVERIFY(undo && start && finish);
        QVERIFY(!automatic->isChecked() && !undo->isEnabled());
        QCursor::setPos(region.center());
        automatic->setChecked(true);
        start->click();
        QTRY_VERIFY(!automatic->isChecked());
        QCOMPARE(scrollOffset, 96);
        const QRect full(QPoint(), scrollDocument.size());
        QCOMPARE(preview->pixmap().size(), full.size().scaled(QSize(370, 125), Qt::KeepAspectRatio));
        QVERIFY(undo->isEnabled());

        undo->click();
        QVERIFY(!undo->isEnabled() && !automatic->isChecked());
        const QRect undone(0, 0, region.width(), region.height() + 48);
        QCOMPARE(preview->pixmap().size(), undone.size().scaled(QSize(370, 125), Qt::KeepAspectRatio));
        finish->click();
        QTRY_VERIFY(session.isNull());
        QCOMPARE(editedImage, scrollDocument.copy(undone));
    }

    void retriesIndexedMjpegAviExport()
    {
        const auto path = temp_.filePath("recording.avi");
        QImage frame(96, 64, QImage::Format_RGB32);
        frame.fill(Qt::green);
        AviRecording recording(frame.size(), 6);
        QVERIFY(recording.add(frame, 200));
        frame.fill(Qt::red);
        QVERIFY(recording.add(frame, 400));
        QCOMPARE(recording.frames(), 3);
        QVERIFY(!recording.save(temp_.filePath("missing/recording.avi")));
        QCOMPARE(recording.frames(), 3);
        QVERIFY(recording.save(path));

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
        for (int i = 0; i < recording.frames(); ++i) {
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
        Mp4Recording recording(QSize(96, 64), 6, true);
        QCOMPARE(recording.missingAudioTracks(), QStringList{QStringLiteral("系统声音")});
    }

    void writesTimestampedMp4AndRetriesFailedExport()
    {
        const auto path = temp_.filePath("recording.mp4");
        QImage frame(96, 64, QImage::Format_RGB32);
        frame.fill(Qt::green);
        Mp4Recording recording(frame.size(), 6);
        QVERIFY(recording.add(frame, 0));
        frame.fill(Qt::red);
        QVERIFY(recording.add(frame, 300));
        QCOMPARE(recording.frames(), 2);
        QVERIFY(!recording.save(temp_.filePath("missing/recording.mp4")));
        QCOMPARE(recording.frames(), 2);
        QVERIFY(recording.save(path));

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
        const auto origin = QApplication::primaryScreen()->geometry().topLeft();
        QPointer<QWidget> session = showCaptureSession(QRectF(origin, QSize(96, 64)), true, 6);
        QVERIFY(session);
#ifdef Q_OS_MACOS
        QVERIFY(session->testAttribute(Qt::WA_MacAlwaysShowToolWindow));
        nextCaptureDelayMs = 200;
#endif
        const auto button = [&session](const QString& text) -> QPushButton* {
            for (auto* candidate : session->findChildren<QPushButton*>()) {
                if (candidate->text() == text) return candidate;
            }
            return nullptr;
        };
        QTest::mouseClick(button(QStringLiteral("开始")), Qt::LeftButton);
        QVERIFY(!QApplication::activeModalWidget());
        auto* finish = button(QStringLiteral("结束并保存"));
        QTRY_VERIFY(finish && finish->isEnabled());
        auto* pause = button(QStringLiteral("暂停"));
        QVERIFY(pause && pause->isEnabled());
        QTest::mouseClick(pause, Qt::LeftButton);
        QCOMPARE(pause->text(), QStringLiteral("继续"));
        QVERIFY(finish->isEnabled());
        QTest::mouseClick(pause, Qt::LeftButton);
        QCOMPARE(pause->text(), QStringLiteral("暂停"));
        QTimer::singleShot(0, session, [&] { session->findChild<QFileDialog*>()->reject(); });
        QTest::mouseClick(finish, Qt::LeftButton);
        QCOMPARE(finish->text(), QString::fromUtf8(recordingSaveLabel));

        QTimer::singleShot(0, session, [&] {
            auto* dialog = session->findChild<QFileDialog*>();
            dialog->setDirectory(temp_.path());
            dialog->findChild<QLineEdit*>("fileNameEdit")->setText(
                QStringLiteral("missing/session.%1").arg(QLatin1String(recordingSuffix)));
            static_cast<QDialog*>(dialog)->done(QDialog::Accepted);
        });
        QTest::mouseClick(finish, Qt::LeftButton);
        QCOMPARE(finish->text(), QStringLiteral("重试或另存为"));
        QVERIFY(finish->isEnabled());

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

        session = showCaptureSession(QRectF(origin, QSize(96, 64)), true, 6);
        QVERIFY(session);
        QTest::mouseClick(button(QStringLiteral("开始")), Qt::LeftButton);
        QTimer::singleShot(0, session, [&] { session->findChild<QFileDialog*>()->reject(); });
        QTest::mouseClick(button(QStringLiteral("结束并保存")), Qt::LeftButton);
        QTimer::singleShot(0, session, [&] {
            auto* confirm = session->findChild<QMessageBox*>();
            for (auto* choice : confirm->buttons()) {
                if (confirm->buttonRole(choice) == QMessageBox::DestructiveRole) choice->click();
            }
        });
        QTest::mouseClick(button(QStringLiteral("放弃录制")), Qt::LeftButton);
        QTRY_VERIFY(session.isNull());
    }

private:
    void startCapture(const CapturePreferences& preferences = {}, QList<QRectF> windows = {}, int scale = 1)
    {
        auto& screen = *QApplication::primaryScreen();
        QImage image(screen.size() * scale, QImage::Format_RGB32);
        image.fill(Qt::white);
        for (int y = 100; y < 300; ++y) {
            for (int x = 100; x < 360; ++x) {
                image.setPixel(x, y, (x + y) % 2 == 0 ? qRgb(0, 0, 0) : qRgb(255, 255, 255));
            }
        }
        overlay_ = new RegionOverlay(screen, image, windows, preferences, {});
        overlay_->show();
        overlay_->activateWindow();
        overlay_->setFocus();
    }

    QToolButton* toolButton(const QString& name)
    {
        for (auto* button : overlay_->findChildren<QToolButton*>()) {
            if (button->accessibleName() == name) return button;
        }
        return nullptr;
    }

    void clickTool(const QString& name)
    {
        auto* button = toolButton(name);
        QVERIFY2(button && button->isVisible() && button->isEnabled(), qPrintable(name));
        QTest::mouseClick(button, Qt::LeftButton);
    }

    QFileDialog* saveDialog()
    {
        return qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
    }

    QImage clipboardImage()
    {
        return QApplication::clipboard()->image().convertToFormat(QImage::Format_RGB32);
    }

    void drawMosaic()
    {
        drag(overlay_, QPoint(80, 80), QPoint(380, 330));
        clickTool(QStringLiteral("马赛克"));
        QTest::mousePress(overlay_, Qt::LeftButton, {}, QPoint(105, 105));
        QTest::mouseMove(overlay_, QPoint(210, 210));
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, QPoint(210, 210));
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
    }

    QTemporaryDir temp_;
    QPointer<RegionOverlay> overlay_;
};

} // namespace

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("ZiSnapTests"));
    app.setApplicationName(QStringLiteral("ZiSnapTests"));
    CaptureTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "capture_tests.moc"
