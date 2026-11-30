#include "capture/capture_media.h"
#include "../src/internal/recording_backends.h"
#include "capture_recording.h"
#include "capture_session.h"
#include "config/capture_history.h"
#include "image_workspace.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/image_io.h"
#include "platform/ocr_backend.h"
#include "region_overlay.h"
#include "platform/screen_capture.h"
#include "settings_window.h"
#include "text_tools.h"
#include "theme/theme_manager.h"
#include "vision/qrcode_service.h"
#include "qr_fixtures.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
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
#include <QMutex>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSet>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyleHints>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QtEndian>

#include <algorithm>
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
int nextCaptureDelayMs = 0;
qreal scrollDpr = 1;
QMutex ocrMutex;
QImage recognizedImage;

class EditorOcrBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Vision; }
    QString unavailableReason() const override { return {}; }
    TextRecognition recognize(const QImage& image) const override
    {
        const QMutexLocker lock(&ocrMutex);
        recognizedImage = image;
        return {.text = QStringLiteral("OCR fixture")};
    }
};

} // namespace

const OcrBackend* nativeOcrBackend()
{
    static const EditorOcrBackend backend;
    return &backend;
}

bool excludeCaptureControls(QWidget&)
{
    return true;
}

bool scrollCaptureTarget()
{
    scrollOffset = qMin(scrollOffset + qRound(48 * scrollDpr),
                        scrollDocument.height() - qRound(scrollArea.height() * scrollDpr));
    return true;
}

void captureScreen(QScreen& screen, QObject& context, bool, std::function<void(ScreenCapture)> finished, bool)
{
    QImage frame(screen.size() * scrollDpr, QImage::Format_RGB32);
    frame.fill(Qt::green);
    if (!scrollDocument.isNull()) {
        QPainter painter(&frame);
        painter.drawImage(scrollArea.topLeft() * scrollDpr, scrollDocument,
                          QRect(QPoint(0, scrollOffset), scrollArea.size() * scrollDpr));
    }
    frame.setDevicePixelRatio(scrollDpr);
    const int delay = std::exchange(nextCaptureDelayMs, 0);
    auto deliver = [finished = std::move(finished), frame = std::move(frame)]() mutable {
        finished({.image = std::move(frame)});
    };
    if (delay) QTimer::singleShot(delay, &context, std::move(deliver));
    else deliver();
}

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
        nextCaptureDelayMs = 0;
        auto sessions = QApplication::topLevelWidgets();
        sessions.removeIf([](const QWidget* widget) {
            return widget->objectName() != QStringLiteral("recordingControls")
                && widget->objectName() != QStringLiteral("longCaptureControls");
        });
        for (auto* session : sessions) delete session;
        if (editor_) editor_->close();
        if (overlay_) overlay_->close();
        QTRY_VERIFY(editor_.isNull());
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
        SettingsWindow window(themes_, preferences, [&](const CapturePreferences& next, SettingsWindow::Change) {
            changes.append(next.shortcuts[0]);
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [&](bool paused) { suspension.append(paused); });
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
        preferences.shortcuts[int(ActionId::Recording)] = assigned;
        int attempts = 0;
        SettingsWindow window(themes_, preferences, [&](const CapturePreferences&, SettingsWindow::Change) {
            ++attempts;
            return SettingsWindow::ApplyResult{QStringLiteral("无法注册热键"), int(ActionId::Region)};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        auto* record = window.findChildren<QPushButton*>(QStringLiteral("shortcutRecord")).first();
        auto* editor = record->parentWidget()->findChild<QKeySequenceEdit*>();
        const auto messages = window.findChildren<QLabel*>(QStringLiteral("shortcutMessage"));
        auto* regionError = messages[0];
        const auto otherRows = messages.mid(1);

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyClick(editor, Qt::Key_X, Qt::AltModifier);
        QCOMPARE(attempts, 0);
        QTRY_VERIFY(regionError->isVisible());
        QVERIFY(regionError->text().contains(QStringLiteral("屏幕录制")));
        for (auto* other : otherRows) QVERIFY(!other->isVisible());

        QTest::mouseClick(record, Qt::LeftButton);
        QTest::keyClick(editor, Qt::Key_Y, Qt::AltModifier);
        QTRY_COMPARE(attempts, 1);
        QCOMPARE(regionError->text(), QStringLiteral("无法注册热键"));
        QCOMPARE(record->text(), preferences.shortcuts[0].toString(QKeySequence::NativeText));
        for (auto* other : otherRows) QVERIFY(!other->isVisible());
    }

    void recordsConflictsClearsAndResetsNewGlobalShortcuts()
    {
        CapturePreferences applied;
        int saves = 0;
        SettingsWindow settings(themes_, applied, [&](const CapturePreferences& next, SettingsWindow::Change change) {
            if (change == SettingsWindow::Change::Shortcut) ++saves;
            applied = next;
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        settings.show();
        const auto buttons = settings.findChildren<QPushButton*>(QStringLiteral("shortcutRecord"));
        QCOMPARE(buttons.size(), 8);
        const auto recordFor = [&](const QString& name) {
            for (auto* button : buttons) if (button->accessibleName() == name) return button;
            return static_cast<QPushButton*>(nullptr);
        };
        auto* longCapture = recordFor(QStringLiteral("滚动长截图"));
        auto* translate = recordFor(QStringLiteral("快捷翻译"));
        QVERIFY(longCapture && translate);
        QCOMPARE(longCapture->text(), QStringLiteral("点击设置"));
        QCOMPARE(translate->text(), QStringLiteral("点击设置"));

        const auto record = [](QPushButton* button, Qt::Key key) {
            button->click();
            auto* editor = button->parentWidget()->findChild<QKeySequenceEdit*>();
            QTest::keyClick(editor, key, Qt::AltModifier);
        };
        record(longCapture, Qt::Key_L);
        QTRY_COMPARE(saves, 1);
        QCOMPARE(applied.shortcuts[int(ActionId::LongCapture)], QKeySequence(Qt::AltModifier | Qt::Key_L));
        record(translate, Qt::Key_L);
        const auto errors = settings.findChildren<QLabel*>(QStringLiteral("shortcutMessage"));
        QTRY_VERIFY(std::ranges::any_of(errors, [](const QLabel* label) {
            return !label->isHidden() && label->text().contains(QStringLiteral("滚动长截图"));
        }));
        QCOMPARE(saves, 1);
        record(translate, Qt::Key_T);
        QTRY_COMPARE(saves, 2);
        QCOMPARE(applied.shortcuts[int(ActionId::QuickTranslate)], QKeySequence(Qt::AltModifier | Qt::Key_T));

        for (auto* button : settings.findChildren<QPushButton*>(QStringLiteral("shortcutClear"))) {
            if (button->accessibleName() == QStringLiteral("清空快捷翻译热键")) button->click();
        }
        QCOMPARE(saves, 3);
        QVERIFY(applied.shortcuts[int(ActionId::QuickTranslate)].isEmpty());
        for (auto* button : settings.findChildren<QPushButton*>()) {
            if (button->isVisible() && button->text() == QStringLiteral("恢复默认")) button->click();
        }
        QCOMPARE(saves, 4);
        QCOMPARE(applied.shortcuts, ActionRegistry::defaultShortcuts());
    }

    void appliesThemeToOpenWindowsAndFollowsSystem()
    {
        auto* hints = QApplication::styleHints();
        emit hints->colorSchemeChanged(Qt::ColorScheme::Light);
        themes_.setPreference(Qt::ColorScheme::Light);
        const auto restoreTheme = qScopeGuard([&] {
            themes_.setPreference(Qt::ColorScheme::Light);
            emit hints->colorSchemeChanged(hints->colorScheme());
        });
        SettingsWindow settings(themes_, CapturePreferences{}, [&](const CapturePreferences& next, SettingsWindow::Change) {
            if (!next.save()) return SettingsWindow::ApplyResult{QStringLiteral("无法写入设置")};
            themes_.setPreference(next.theme);
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        settings.show();
        startCapture();
        overlay_->selectRegion(QRectF(20, 20, 130, 100));
        QImage image(100, 80, QImage::Format_RGB32);
        image.fill(Qt::white);
        auto& screen = *QApplication::primaryScreen();
        auto* demo = new RegionOverlay(themes_, screen, image, {}, CapturePreferences{}, {}, {}, true);
        demo->show();
        const QRectF region(screen.geometry().topLeft() + QPoint(20, 20), image.size());
        showImageEditor(image);
        editor_ = imageEditor();
        showPinnedImage(image, region);
        auto* pin = windowNamed(QStringLiteral("pinnedImage"));
        showTextTools();
        auto* text = windowNamed(QStringLiteral("textTools"));
        auto* session = showCaptureSession(region, false, 6);
        const auto closeWindows = qScopeGuard([=] {
            for (auto* window : {static_cast<QWidget*>(demo), pin, text, session}) if (window) window->close();
        });
        QVERIFY(editor_ && pin && text && session);
        pin->setWindowOpacity(0.6);
        const auto opacity = pin->windowOpacity();
        const QList<QWidget*> windows{&settings, overlay_, demo, editor_, pin, text, session};
        const auto verifyPalette = [&](const QColor& expected) {
            for (auto* window : windows) {
                QVERIFY(window->isVisible());
                QCOMPARE(window->palette().color(QPalette::Window), expected);
            }
            QCOMPARE(pin->windowOpacity(), opacity);
            QVERIFY(demo->testAttribute(Qt::WA_TranslucentBackground));
        };
        auto* save = toolButton(QStringLiteral("保存 PNG"));
        QVERIFY(save);
        const auto lightIcon = save->icon().pixmap(24).toImage();
        verifyPalette(QColor("#f3f3f3"));
        for (auto* button : settings.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("外观设置")) button->click();
        }
        auto* picker = settings.findChild<QComboBox*>(QStringLiteral("appearanceTheme"));
        QVERIFY(picker && picker->isVisible());
        const auto selectTheme = [&](Qt::ColorScheme scheme) { picker->setCurrentIndex(picker->findData(int(scheme))); };
        QSignalSpy changes(&themes_, &ThemeManager::themeChanged);
        selectTheme(Qt::ColorScheme::Dark);
        QCOMPARE(CapturePreferences::load().theme, Qt::ColorScheme::Dark);
        verifyPalette(QColor("#262626"));
        QVERIFY(save->icon().pixmap(24).toImage() != lightIcon);
        selectTheme(Qt::ColorScheme::Light);
        verifyPalette(QColor("#f3f3f3"));
        emit hints->colorSchemeChanged(Qt::ColorScheme::Dark);
        QCOMPARE(themes_.effectiveScheme(), Qt::ColorScheme::Light);
        QCOMPARE(changes.size(), 2);
        selectTheme(Qt::ColorScheme::Unknown);
        QCOMPARE(CapturePreferences::load().theme, Qt::ColorScheme::Unknown);
        verifyPalette(QColor("#262626"));
        emit hints->colorSchemeChanged(Qt::ColorScheme::Light);
        verifyPalette(QColor("#f3f3f3"));
        QCOMPARE(changes.size(), 4);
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

    void overlayFindsQrCopiesTextAndExportsOriginalPixels()
    {
        const auto& screen = *QApplication::primaryScreen();
        QImage image(screen.size() * 2, QImage::Format_RGB32);
        image.fill(Qt::white);
        {
            QPainter painter(&image);
            painter.fillRect(QRect(20, 24, 980, 620), QColor("#bac9df"));
        }
        QrFixtures::draw(image, QPoint(184, 155), QrFixtures::web, 6);
        image.setDevicePixelRatio(2);
        showOverlay(image);
        const QRect region(70, 55, 270, 240);
        drag(overlay_, region.topLeft(), QPoint(region.x() + region.width(), region.y() + region.height()));

        const auto* card = overlay_->findChild<QWidget*>(QStringLiteral("qrResultCard"));
        auto* badge = overlay_->findChild<QPushButton*>(QStringLiteral("qrBadge"));
        QVERIFY(card && badge);
        QTRY_VERIFY(badge->isVisible());
        QTest::mouseClick(badge, Qt::LeftButton);
        QVERIFY(card->isVisible());
        QCOMPARE(card->findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"))->toPlainText(), QrFixtures::webText);
        QVERIFY(card->findChild<QPushButton*>(QStringLiteral("qrOpenLink"))->isVisible());
        QTest::mouseClick(card->findChild<QPushButton*>(QStringLiteral("qrCopyContent")), Qt::LeftButton);
        QCOMPARE(QApplication::clipboard()->text(), QrFixtures::webText);

        clickTool(QStringLiteral("保存 PNG"));
        auto* dialog = saveDialog();
        QVERIFY(dialog);
        const auto path = temp_.filePath("qr-overlay.png");
        dialog->selectFile(path);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_VERIFY(overlay_.isNull());
        auto expected = image.copy(QRect(region.topLeft() * 2, region.size() * 2));
        expected.setDevicePixelRatio(1);
        QCOMPARE(ImageIO::read(path).convertToFormat(QImage::Format_RGB32), expected);
    }

    void closesOverlayWithQrScanInFlight()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(80, 80), QrFixtures::web);
        showOverlay(image);
        auto* scanner = overlay_->findChild<QrCodeService*>();
        QVERIFY(scanner);
        QSignalSpy started(scanner, &QrCodeService::scanStarted);
        connect(scanner, &QrCodeService::scanStarted, overlay_, &QWidget::close);
        overlay_->selectRegion(QRectF(50, 50, 280, 240));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(started.count(), 1);
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
    }

    void editorReadsQrCodesWithTheSharedResultCard()
    {
        QImage image(360, 180, QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(20, 28), QrFixtures::web);
        QrFixtures::draw(image, QPoint(200, 28), QrFixtures::chinese);
        const auto path = temp_.filePath("qr-editor.png");
        QVERIFY(ImageIO::writePng(path, image));
        showImageEditor();
        editor_ = imageEditor();
        QVERIFY(editor_);
        auto* scan = editor_->findChild<QPushButton*>(QStringLiteral("scanQrCode"));
        QVERIFY(scan && !scan->isEnabled());
        clickEditorButton(QStringLiteral("打开"));
        auto* dialog = editor_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        dialog->selectFile(path);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_VERIFY(scan->isEnabled());
        scan->click();

        const auto* card = editor_->findChild<QWidget*>(QStringLiteral("qrResultCard"));
        QVERIFY(card);
        QTRY_VERIFY(card->isVisible());
        auto* selector = card->findChild<QComboBox*>();
        auto* text = card->findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"));
        const auto* link = card->findChild<QPushButton*>(QStringLiteral("qrOpenLink"));
        QCOMPARE(selector->count(), 2);
        QSet<QString> payloads;
        for (int index = 0; index < selector->count(); ++index) {
            selector->setCurrentIndex(index);
            payloads.insert(text->toPlainText());
            QCOMPARE(link->isVisible(), text->toPlainText() == QrFixtures::webText);
        }
        QVERIFY(payloads.contains(QrFixtures::webText));
        QVERIFY(payloads.contains(QrFixtures::chineseText));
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

    void exportsIdenticalRetinaPixelsFromOverlayAndEditor()
    {
        CapturePreferences preferences;
        preferences.screenshotCornerRadius = 12;
        QVERIFY(preferences.save());
        const QRectF region(30, 40, 110, 90);

        startCapture(preferences, {}, 2);
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("保存 PNG"));
        auto* dialog = saveDialog();
        QVERIFY(dialog);
        const auto directPath = temp_.filePath("retina-overlay.png");
        dialog->selectFile(directPath);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_VERIFY(overlay_.isNull());
        const auto direct = ImageIO::read(directPath);
        QCOMPARE(direct.size(), QSize(220, 180));
        QCOMPARE(direct.pixelColor(14, 0).alpha(), 0);

        startCapture(preferences, {}, 2);
        overlay_->enableTools([](CaptureTool tool, QImage image, QRectF) {
            QCOMPARE(tool, CaptureTool::Editor);
            QCOMPARE(image.devicePixelRatio(), 2.0);
            showImageEditor(std::move(image));
        });
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("在图片编辑器中打开"));
        editor_ = imageEditor();
        QVERIFY(editor_);
        clickEditorButton(QStringLiteral("保存"));
        dialog = editor_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        const auto editorPath = temp_.filePath("retina-editor.png");
        dialog->selectFile(editorPath);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QCOMPARE(ImageIO::read(editorPath), direct);

        auto* picture = editor_->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(picture);
        clickEditorButton(QStringLiteral("裁剪"));
        drag(picture, QPoint(5, 10), QPoint(114, 99));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(QApplication::clipboard()->image().size(), QSize(110, 90));
        QCOMPARE(QApplication::clipboard()->image().devicePixelRatio(), 2.0);
        clickEditorButton(QStringLiteral("旋转 90°"));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(QApplication::clipboard()->image().size(), QSize(90, 110));
        QCOMPARE(QApplication::clipboard()->image().devicePixelRatio(), 2.0);
        clickEditorButton(QStringLiteral("水平翻转"));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(QApplication::clipboard()->image().devicePixelRatio(), 2.0);
        for (int i = 0; i < 3; ++i) clickEditorButton(QStringLiteral("撤销"));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(QApplication::clipboard()->image().size(), QSize(220, 180));
        QCOMPARE(QApplication::clipboard()->image().devicePixelRatio(), 2.0);
    }

    void undoesImageEditsWithTheStandardShortcut()
    {
        const auto original = patternedDocument(QSize(140, 90));
        showImageEditor(original);
        editor_ = imageEditor();
        QVERIFY(editor_);
        clickEditorButton(QStringLiteral("旋转 90°"));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage().size(), QSize(90, 140));
        editor_->activateWindow();
        QTRY_VERIFY(editor_->isActiveWindow());
        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        QTest::keyClick(editor_, undo.key(), undo.keyboardModifiers());
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), original);
    }

    void annotatesTransformsExportsAndRecognizesEditorImage_data()
    {
        QTest::addColumn<bool>("longCapture");
        QTest::newRow("opened-image") << false;
        QTest::newRow("retina-long-capture") << true;
    }

    void annotatesTransformsExportsAndRecognizesEditorImage()
    {
        QFETCH(bool, longCapture);
        auto preferences = CapturePreferences::load();
        preferences.copyAutomatically = true;
        preferences.screenshotCornerRadius = 12;
        QVERIFY(preferences.save());
        QImage original;
        if (longCapture) {
            const auto display = QApplication::primaryScreen()->geometry();
            const QRect region(display.topLeft() + QPoint(430, 190), QSize(160, 200));
            scrollArea = region.translated(-display.topLeft());
            scrollDpr = 2;
            scrollOffset = 0;
            scrollDocument = patternedDocument(QSize(320, 1000));
            const auto restoreCapture = qScopeGuard([] {
                scrollDocument = {};
                scrollDpr = 1;
                scrollOffset = 0;
            });
            QPointer<QWidget> session = showCaptureSession(region, false, 6);
            QVERIFY(session);
            auto* preview = session->findChild<QLabel*>(QStringLiteral("longCapturePreview"));
            QCursor::setPos(region.center());
            auto* automatic = session->findChild<QCheckBox*>();
            automatic->setChecked(true);
            const auto clickSession = [&session](const QString& name) {
                for (auto* button : session->findChildren<QPushButton*>()) {
                    if (button->text() == name) {
                        QVERIFY(button->isEnabled());
                        button->click();
                        return;
                    }
                }
                QFAIL(qPrintable(name));
            };
            clickSession(QStringLiteral("开始"));
            QTRY_VERIFY(!automatic->isChecked());
            QCOMPARE(scrollOffset, 600);
            QCOMPARE(preview->pixmap().size(), scrollDocument.size().scaled(QSize(370, 125), Qt::KeepAspectRatio));
            clickSession(QStringLiteral("完成并预览"));
            QTRY_VERIFY(session.isNull());
            original = scrollDocument;
            original.setDevicePixelRatio(2);
            editor_ = imageEditor();
        } else {
            original = QImage(1500, 1000, QImage::Format_RGB32);
            original.fill(Qt::white);
            const auto path = temp_.filePath("annotation-input.png");
            QVERIFY(ImageIO::writePng(path, original));
            showImageEditor();
            editor_ = imageEditor();
            QVERIFY(editor_);
            clickEditorButton(QStringLiteral("打开"));
            auto* dialog = editor_->findChild<QFileDialog*>();
            QVERIFY(dialog);
            dialog->selectFile(path);
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        }
        QVERIFY(editor_);
        auto* picture = editor_->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(picture && picture->height() < original.height());
        const auto clickPen = [&] {
            for (auto* button : editor_->findChildren<QToolButton*>()) {
                if (button->accessibleName() == QStringLiteral("画笔")) {
                    if (!button->isChecked()) button->click();
                    return;
                }
            }
            QFAIL("pen tool");
        };
        const auto addStroke = [&] {
            clickPen();
            drag(picture, QPoint(30, 85), QPoint(130, 85));
        };
        const auto copied = [&] {
            clickEditorButton(QStringLiteral("复制"));
            return QApplication::clipboard()->image();
        };
        const auto verifyImage = [&](const QImage& actual, const QImage& expected) {
            QCOMPARE(actual.size(), expected.size());
            QCOMPARE(actual.devicePixelRatio(), expected.devicePixelRatio());
            QCOMPARE(actual.convertToFormat(QImage::Format_RGB32), expected.convertToFormat(QImage::Format_RGB32));
        };
        verifyImage(copied(), original);
        addStroke();
        const auto annotated = copied();
        const QPoint ink(int(80.0 * original.width() / picture->width()),
                         int(85.0 * original.height() / picture->height()));
        QCOMPARE(annotated.pixelColor(ink), QColor("#ff3d41"));
        editor_->activateWindow();
        QTRY_VERIFY(editor_->isActiveWindow());
        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        QTest::keyClick(editor_, undo.key(), undo.keyboardModifiers());
        verifyImage(copied(), original);

        addStroke();
        clickEditorButton(QStringLiteral("旋转 90°"));
        const auto rotated = annotated.transformed(QTransform().rotate(90));
        verifyImage(copied(), rotated);
        addStroke();
        QVERIFY(copied() != rotated);
        clickEditorButton(QStringLiteral("撤销"));
        verifyImage(copied(), rotated);
        clickEditorButton(QStringLiteral("撤销"));
        verifyImage(copied(), annotated);
        clickEditorButton(QStringLiteral("撤销"));
        verifyImage(copied(), original);

        addStroke();
        clickEditorButton(QStringLiteral("水平翻转"));
        verifyImage(copied(), annotated.transformed(QTransform().scale(-1, 1)));
        clickEditorButton(QStringLiteral("撤销"));
        clickEditorButton(QStringLiteral("撤销"));
        verifyImage(copied(), original);

        addStroke();
        clickEditorButton(QStringLiteral("裁剪"));
        const QRect crop(QPoint(10, 25), QPoint(145, 120));
        const auto cropPixels = CoordinateMapper::toImagePixels(crop, picture->rect(), original.size());
        drag(picture, crop.topLeft(), crop.bottomRight());
        verifyImage(copied(), annotated.copy(cropPixels));
        clickEditorButton(QStringLiteral("撤销"));
        verifyImage(copied(), annotated);
        clickEditorButton(QStringLiteral("撤销"));
        verifyImage(copied(), original);

        addStroke();
        clickEditorButton(QStringLiteral("保存"));
        auto* dialog = editor_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        const auto path = temp_.filePath(QStringLiteral("annotated-%1.png").arg(longCapture));
        dialog->selectFile(path);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        const auto saved = ImageIO::read(path);
        QCOMPARE(saved.size(), original.size());
        QCOMPARE(saved.pixelColor(ink), QColor("#ff3d41"));
        QCOMPARE(saved.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(saved.pixelColor(5, 5).alpha(), longCapture ? 0 : 255);
        const auto automaticCopy = QApplication::clipboard()->image();
        QCOMPARE(automaticCopy.devicePixelRatio(), original.devicePixelRatio());
        auto savedPixels = saved.convertToFormat(QImage::Format_ARGB32);
        savedPixels.setDevicePixelRatio(automaticCopy.devicePixelRatio());
        QCOMPARE(automaticCopy.convertToFormat(QImage::Format_ARGB32), savedPixels);

        {
            const QMutexLocker lock(&ocrMutex);
            recognizedImage = {};
        }
        clickEditorButton(QStringLiteral("OCR 文字识别"));
        QPointer<QWidget> ocr = windowNamed(QStringLiteral("textTools"));
        QVERIFY(ocr);
        const auto closeOcr = qScopeGuard([&ocr] { if (ocr) ocr->close(); });
        auto* result = ocr->findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
        QTRY_COMPARE(result->toPlainText(), QStringLiteral("OCR fixture"));
        {
            const QMutexLocker lock(&ocrMutex);
            verifyImage(recognizedImage, annotated);
            for (const auto point : {original.rect().topLeft(), original.rect().topRight(),
                                     original.rect().bottomLeft(), original.rect().bottomRight()}) {
                QCOMPARE(recognizedImage.pixelColor(point), original.pixelColor(point));
            }
        }
    }

    void editorCommitsAndCancelsSharedCanvasText()
    {
        QImage base(300, 240, QImage::Format_RGB32);
        base.fill(Qt::white);
        showImageEditor(base);
        editor_ = imageEditor();
        QVERIFY(editor_);
        auto* picture = editor_->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        auto* input = editor_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
        QVERIFY(picture && input);
        for (auto* button : editor_->findChildren<QToolButton*>()) {
            if (button->accessibleName() == QStringLiteral("文字")) button->click();
        }
        QTest::mouseClick(picture, Qt::LeftButton, {}, QPoint(30, 30));
        QVERIFY(input->isVisible());
        QTest::keyClicks(input, "Committed");
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(!input->isVisible());
        clickEditorButton(QStringLiteral("复制"));
        const auto committed = clipboardImage();
        QVERIFY(committed != base);

        QTest::mouseClick(picture, Qt::LeftButton, {}, QPoint(40, 100));
        QVERIFY(input->isVisible());
        QTest::keyClicks(input, "Canceled");
        QTest::keyClick(input, Qt::Key_Escape);
        QVERIFY(!input->isVisible());
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), committed);
        clickEditorButton(QStringLiteral("撤销"));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), base);
    }

    void persistsOcrPreference()
    {
        const auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.ocrEngine, OcrEngine::Automatic);
        SettingsWindow settings(themes_, preferences, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        settings.show();
        for (auto* button : settings.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("插件集成")) button->click();
        }
        auto* choice = settings.findChild<QComboBox*>(QStringLiteral("ocrEngine"));
        QTRY_VERIFY(choice->isEnabled());
        QCOMPARE(choice->currentData().toInt(), int(OcrEngine::Automatic));
        const auto values = settings.findChildren<QLabel*>(QStringLiteral("keyValue"));
        QVERIFY(std::ranges::any_of(values, [](const QLabel* label) {
            return label->accessibleName() == QStringLiteral("OCR 后端") && label->text().contains(QStringLiteral("Tesseract"));
        }));
        choice->setCurrentIndex(choice->findData(int(OcrEngine::Tesseract)));
        QCOMPARE(CapturePreferences::load().ocrEngine, OcrEngine::Tesseract);
    }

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

    void hidesPreviousAnnotationsWhileReselectingAndRestoresOnCancel()
    {
        startCapture();
        overlay_->selectRegion(QRectF(80, 80, 300, 250));
        const QPoint mark(190, 170);
        const QPoint start(30, 100);
        const QPoint end(280, 255);
        const auto pixelAtMark = [&] {
            const auto preview = overlay_->grab();
            return preview.toImage().pixelColor(mark * preview.devicePixelRatio());
        };
        const auto background = pixelAtMark();
        clickTool(QStringLiteral("画笔"));
        drag(overlay_, mark - QPoint(25, 0), mark + QPoint(25, 0));
        clickTool(QStringLiteral("画笔"));
        const auto stroke = pixelAtMark();
        QVERIFY(stroke != background);
        auto* undo = toolButton(QStringLiteral("撤销"));
        QVERIFY(undo && undo->isEnabled());

        QTest::mousePress(overlay_, Qt::LeftButton, {}, start);
        QVERIFY(pixelAtMark() != stroke);
        const QPoint tooNarrow(start.x() + 1, end.y());
        QTest::mouseMove(overlay_, tooNarrow);
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, tooNarrow);
        QCOMPARE(pixelAtMark(), stroke);
        QVERIFY(undo->isVisible() && undo->isEnabled());

        overlay_->activateWindow();
        QTRY_VERIFY(overlay_->isActiveWindow());
        QTest::mousePress(overlay_, Qt::LeftButton, {}, start);
        QTest::mouseMove(overlay_, end);
        QVERIFY(pixelAtMark() != stroke);
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(overlay_ && overlay_->isVisible());
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, end);
        QCOMPARE(pixelAtMark(), stroke);
        QVERIFY(undo->isVisible() && undo->isEnabled());

        QTest::mousePress(overlay_, Qt::LeftButton, {}, start);
        QTest::mouseMove(overlay_, end);
        QCOMPARE(pixelAtMark(), background);
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, end);
        QCOMPARE(pixelAtMark(), background);
        QVERIFY(undo->isVisible() && !undo->isEnabled());
    }

    void eraserWidthIsIndependentAndChangesTheHitArea()
    {
        startCapture();
        overlay_->selectRegion(QRectF(80, 80, 300, 250));
        const QPoint mark(200, 170);
        const auto pixelAtMark = [&] {
            const auto preview = overlay_->grab();
            return preview.toImage().pixelColor(mark * preview.devicePixelRatio());
        };
        const auto background = pixelAtMark();
        clickTool(QStringLiteral("画笔"));
        auto* size = overlay_->findChild<QSpinBox*>(QStringLiteral("annotationSize"));
        QVERIFY(size);
        size->setValue(6);
        drag(overlay_, mark - QPoint(30, 0), mark + QPoint(30, 0));
        const auto stroke = pixelAtMark();
        QVERIFY(stroke != background);
        clickTool(QStringLiteral("橡皮擦"));
        QCOMPARE(size->value(), 10);
        auto* options = overlay_->findChild<QFrame*>(QStringLiteral("annotationOptions"));
        QVERIFY(options);
        for (auto* button : options->findChildren<QToolButton*>()) QVERIFY(!button->isVisible());
        size->setValue(4);
        const QPoint eraser = mark + QPoint(0, 11);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, eraser);
        QCOMPARE(pixelAtMark(), stroke);
        size->setValue(24);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, eraser);
        QCOMPARE(pixelAtMark(), background);
        clickTool(QStringLiteral("画笔"));
        QCOMPARE(size->value(), 6);
        QVERIFY(std::ranges::any_of(options->findChildren<QToolButton*>(), [](QToolButton* button) {
            return button->accessibleName() == QStringLiteral("红色") && button->isVisible();
        }));
        clickTool(QStringLiteral("橡皮擦"));
        QCOMPARE(size->value(), 24);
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
        editor_ = imageEditor();
        QVERIFY(editor_);
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), scrollDocument.copy(undone));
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

private:
    void startCapture(const CapturePreferences& preferences = {}, QList<QRectF> windows = {}, int scale = 1)
    {
        auto& screen = *QApplication::primaryScreen();
        QImage image(screen.size() * scale, QImage::Format_RGB32);
        image.setDevicePixelRatio(scale);
        image.fill(Qt::white);
        for (int y = 100; y < 300; ++y) {
            for (int x = 100; x < 360; ++x) {
                image.setPixel(x, y, (x + y) % 2 == 0 ? qRgb(0, 0, 0) : qRgb(255, 255, 255));
            }
        }
        showOverlay(image, preferences, std::move(windows));
    }

    void showOverlay(const QImage& image, const CapturePreferences& preferences = {}, QList<QRectF> windows = {})
    {
        overlay_ = new RegionOverlay(themes_, *QApplication::primaryScreen(), image, std::move(windows), preferences, {});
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

    QWidget* imageEditor()
    {
        return windowNamed(QStringLiteral("imageEditor"));
    }

    QWidget* windowNamed(const QString& name)
    {
        for (auto* window : QApplication::topLevelWidgets()) {
            if (window->objectName() == name) return window;
        }
        return nullptr;
    }

    void clickEditorButton(const QString& name)
    {
        for (auto* button : editor_->findChildren<QPushButton*>()) {
            if (button->text() == name) {
                QVERIFY(button->isEnabled());
                button->click();
                return;
            }
        }
        QFAIL(qPrintable(name));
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

    ThemeManager themes_{*qApp, Qt::ColorScheme::Light};
    QTemporaryDir temp_;
    QPointer<RegionOverlay> overlay_;
    QPointer<QWidget> editor_;
};

} // namespace

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    if (app.arguments().value(1) == QStringLiteral("--exit-with-capture-session")) {
        const auto origin = app.primaryScreen()->geometry().topLeft();
        const auto* session = showCaptureSession(QRectF(origin, QSize(96, 64)), true, 6);
        if (!session || !session->isVisible()) return 1;
        for (auto* button : session->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("开始")) button->setFocus();
        }
        app.processEvents();
        return 0; // Leave the session open while QApplication tears down its screens.
    }
    app.setOrganizationName(QStringLiteral("ZiSnapTests"));
    app.setApplicationName(QStringLiteral("ZiSnapTests"));
    CaptureTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "capture_tests.moc"
