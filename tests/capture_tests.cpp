#include "capture/capture_media.h"
#include "../src/internal/recording_backends.h"
#include "capture_recording.h"
#include "capture_session.h"
#include "clipboard_monitor.h"
#include "config/capture_history.h"
#include "config/clipboard_history.h"
#include "image_workspace.h"
#include "long_capture.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "platform/ocr_backend.h"
#include "region_overlay.h"
#include "platform/screen_capture.h"
#include "settings_window.h"
#include "text_tools.h"
#include "theme/theme_manager.h"
#include "text/translation_service.h"
#include "translation_key.h"
#include "vision/qrcode_service.h"
#include "widgets/dict_popover.h"
#include "widgets/floating_tip.h"
#include "widgets/popover_bubble.h"
#include "widgets/popup_menu.h"
#include "widgets/prop_slider.h"
#include "widgets/qr_result_card.h"
#include "widgets/settings_controls.h"
#include "qr_fixtures.h"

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
#include <QImageReader>
#include <QFileInfo>
#include <QFrame>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImageReader>
#include <QInputMethodEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QMutex>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSemaphore>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyleHints>
#include <QSettings>
#include <QTabBar>
#include <QTcpServer>
#include <QTcpSocket>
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
TextRecognition recognitionResult;
std::shared_ptr<QSemaphore> recognitionGate;
QHash<QString, QString> testTranslationKeys;

class EditorOcrBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Vision; }
    QString unavailableReason() const override { return {}; }
    TextRecognition recognize(const QImage& image) const override
    {
        QMutexLocker lock(&ocrMutex);
        recognizedImage = image;
        const auto result = recognitionResult;
        const auto gate = recognitionGate;
        lock.unlock();
        if (gate) gate->acquire();
        return result;
    }
};

class TranslationFixture : public QTcpServer
{
public:
    enum class Format { LibreTranslate, OpenAI };

    explicit TranslationFixture(QJsonValue reply, bool delayed = false, Format format = Format::LibreTranslate)
    {
        const auto body = QJsonDocument(format == Format::OpenAI ? reply.toObject()
            : QJsonObject{{QStringLiteral("translatedText"), reply}}).toJson(QJsonDocument::Compact);
        connect(this, &QTcpServer::newConnection, this, [this, body, delayed] {
            auto* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, body, delayed, data = QByteArray{}]() mutable {
                data += socket->readAll();
                const auto headersEnd = data.indexOf("\r\n\r\n");
                if (headersEnd < 0) return;
                qsizetype length = 0;
                for (const auto& header : data.first(headersEnd).split('\n')) {
                    if (header.toLower().startsWith("content-length:")) length = header.sliced(15).trimmed().toLongLong();
                }
                if (data.size() < headersEnd + 4 + length) return;
                headers.append(data.first(headersEnd));
                requests.append(QJsonDocument::fromJson(data.mid(headersEnd + 4, length)).object());
                if (delayed) return;
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }

    QString endpoint() const { return QStringLiteral("http://127.0.0.1:%1/translate").arg(serverPort()); }
    QList<QJsonObject> requests;
    QList<QByteArray> headers;
};

} // namespace

const OcrBackend* nativeOcrBackend()
{
    static const EditorOcrBackend backend;
    return &backend;
}

QString loadTranslationKey(const QString& endpoint)
{
    return testTranslationKeys.value(endpoint);
}

bool saveTranslationKey(const QString& endpoint, const QString& key)
{
    testTranslationKeys.insert(endpoint, key);
    return true;
}

bool excludeCaptureControls(QWidget&)
{
    return true;
}

bool setWindowMouseThrough(QWidget&, bool)
{
    return true;
}

bool isForegroundAppFullscreen()
{
    return false;
}

bool scrollCaptureTarget()
{
    scrollOffset = qMin(scrollOffset + qRound(48 * scrollDpr),
                        scrollDocument.height() - qRound(scrollArea.height() * scrollDpr));
    return true;
}

void captureScreen(QScreen& screen, QObject& context, bool, std::function<void(ScreenCapture)> finished,
                   bool, const QList<QWidget*>&)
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

class FileOpenReceiver final : public QObject
{
    Q_OBJECT

public:
    QUrl opened;

public slots:
    void receive(const QUrl& url) { opened = url; }
};

void hoverHistoryCard(QWidget& card)
{
    const auto point = card.rect().center();
    QEnterEvent enter(point, card.mapTo(card.window(), point), card.mapToGlobal(point));
    QApplication::sendEvent(&card, &enter);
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
        themes_.setToolbarAppearance({});
        testTranslationKeys.clear();
        const QMutexLocker lock(&ocrMutex);
        recognitionResult = {.text = QStringLiteral("OCR fixture")};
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
                && widget->objectName() != QStringLiteral("longCaptureControls")
                && widget->objectName() != QStringLiteral("longCaptureReview")
                && widget->objectName() != QStringLiteral("pinnedImage");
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

    void magnifiesRetinaPixelsWhileFramingAndCopiesEachFormat()
    {
        const QPoint start(64, 80);
        const QPoint first(160, 150);
        const QPoint end(195, 178);
        QImage image(QApplication::primaryScreen()->size() * 2, QImage::Format_RGB32);
        image.setDevicePixelRatio(2);
        image.fill(Qt::white);
        image.setPixelColor(first * 2, QColor("#123456"));
        image.setPixelColor(end * 2, QColor("#0B1621"));
        showOverlay(image);
        QTRY_VERIFY(overlay_->isActiveWindow());
        auto* lens = overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier"));
        QVERIFY(lens && !lens->isVisible());
        QTest::mouseMove(overlay_, start);
        QTest::mousePress(overlay_, Qt::LeftButton, {}, start);
        QVERIFY(!lens->isVisible());
        QTest::mouseMove(overlay_, first);
        QVERIFY(lens->isVisible());
        QCOMPARE(lens->pos(), first + QPoint(12, 12));
        QCOMPARE(lens->accessibleDescription(), QStringLiteral("320, 300 · #123456"));
        const auto preview = lens->grab();
        const int center = preview.width() / 2;
        QCOMPARE(preview.toImage().pixelColor(center, center), QColor("#123456"));

        const auto copy = QKeySequence(QKeySequence::Copy)[0];
        QTest::keyClick(overlay_, copy.key(), copy.keyboardModifiers());
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("#123456"));
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
        QTest::keyClick(overlay_, Qt::Key_Tab);
        QCOMPARE(lens->accessibleDescription(), QStringLiteral("320, 300 · rgb(18,52,86)"));
        QTest::mouseMove(overlay_, end);
        QCOMPARE(lens->pos(), end + QPoint(12, 12));
        QTest::keyClick(overlay_, copy.key(), copy.keyboardModifiers());
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("rgb(11,22,33)"));

        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, end);
        QVERIFY(!lens->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Return);
        QTRY_VERIFY(overlay_.isNull());
        const QRect selected(start * 2, QSize((end.x() - start.x()) * 2, (end.y() - start.y()) * 2));
        QCOMPARE(clipboardImage().convertToFormat(QImage::Format_RGB32), image.copy(selected));
    }

    void magnifiesTheActiveCornerAndKeepsTheLensInsideTheOverlay()
    {
        const QPoint origin(90, 94);
        const QSize original(180, 184);
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::blue);
        const auto corner = image.rect().bottomRight();
        image.setPixelColor(corner, QColor("#FBDE3A"));
        showOverlay(image);
        overlay_->selectRegion(QRectF(origin, original));
        auto* lens = overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier"));
        QVERIFY(lens && !lens->isVisible());

        const QPoint offset(3, 3);
        const auto grip = (QRectF(origin, original).bottomRight() - QPointF(offset)).toPoint();
        QTest::mousePress(overlay_, Qt::LeftButton, {}, grip);
        QTest::mouseMove(overlay_, corner - offset);
        QVERIFY(lens->isVisible());
        QVERIFY(overlay_->rect().contains(lens->geometry()));
        QVERIFY(lens->geometry().right() < corner.x() - offset.x());
        QVERIFY(lens->geometry().bottom() < corner.y() - offset.y());
        QCOMPARE(lens->accessibleDescription(), QStringLiteral("%1, %2 · #FBDE3A").arg(corner.x()).arg(corner.y()));
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, corner - offset);
        QVERIFY(!lens->isVisible());
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        const QRect selected(origin, QSize(corner.x() - origin.x(), corner.y() - origin.y()));
        QCOMPARE(clipboardImage().convertToFormat(QImage::Format_RGB32), image.copy(selected));
    }

    void locksRetinaSelectionRatioAndNudgesByPhysicalPixels()
    {
        startCapture({}, {}, 2);
        overlay_->selectRegion(QRectF(120, 100, 160, 80));
        auto* origin = overlay_->findChild<QLabel*>(QStringLiteral("captureSelectionOrigin"));
        auto* size = overlay_->findChild<QLabel*>(QStringLiteral("captureSelectionSize"));
        auto* lock = overlay_->findChild<QToolButton*>(QStringLiteral("captureAspectLock"));
        QVERIFY(origin && size && lock);
        QCOMPARE(origin->text(), QStringLiteral("240, 200"));
        QCOMPARE(size->text(), QStringLiteral("320 × 160 px"));
        QTest::mouseClick(lock, Qt::LeftButton);
        QVERIFY(lock->isChecked());
        drag(overlay_, QPoint(280, 180), QPoint(320, 188));
        QCOMPARE(size->text(), QStringLiteral("400 × 200 px"));
        QTRY_VERIFY(overlay_->isActiveWindow());
        QTest::keyClick(overlay_, Qt::Key_Down);
        QTest::keyClick(overlay_, Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(origin->text(), QStringLiteral("250, 201"));
        QCOMPARE(size->text(), QStringLiteral("400 × 200 px"));

        const QPoint corner(325, 201);
        QTest::mousePress(overlay_, Qt::LeftButton, {}, corner);
        QTest::mouseMove(overlay_, corner + QPoint(60, 30));
        QVERIFY(size->text() != QStringLiteral("400 × 200 px"));
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, corner + QPoint(60, 30));
        QCOMPARE(origin->text(), QStringLiteral("250, 201"));
        QCOMPARE(size->text(), QStringLiteral("400 × 200 px"));

        QTest::mouseDClick(overlay_, Qt::LeftButton, {}, QPoint(200, 150));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(clipboardImage().size(), QSize(400, 200));
        QCOMPARE(CapturePreferences::lastSelection().value(QStringLiteral("region")).toRectF(), QRectF(125, 100.5, 200, 100));
    }

    void roundsOnlyTheCurrentScreenshot()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::blue);
        showOverlay(image);
        overlay_->selectRegion(QRectF(120, 100, 160, 80));
        auto* toggle = overlay_->findChild<QToolButton*>(QStringLiteral("captureCornerToggle"));
        auto* radius = overlay_->findChild<QSpinBox*>(QStringLiteral("captureCornerSize"));
        auto* slider = overlay_->findChild<PropSlider*>(QStringLiteral("captureCornerSlider"));
        QVERIFY(toggle && radius && slider && !slider->isVisible());
        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(slider->isVisible());
        slider->setValue(14);
        QCOMPARE(radius->value(), 14);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        const auto result = QApplication::clipboard()->image();
        QCOMPARE(result.size(), QSize(160, 80));
        QCOMPARE(result.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(result.pixelColor(80, 40), QColor(Qt::blue));
        QCOMPARE(CapturePreferences::load().screenshotCornerRadius, 0);
    }

    void nudgesSelectionByWheelOnRetinaWithoutChangingItsSize()
    {
        startCapture({}, {}, 2);
        overlay_->selectRegion(QRectF(120, 100, 160, 80));
        auto* origin = overlay_->findChild<QLabel*>(QStringLiteral("captureSelectionOrigin"));
        auto* size = overlay_->findChild<QLabel*>(QStringLiteral("captureSelectionSize"));
        const auto scroll = [&](QPoint point, int angle, int pixels = 0) {
            QWheelEvent event(point, overlay_->mapToGlobal(point), QPoint(0, pixels), QPoint(0, angle),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(overlay_, &event);
        };
        scroll({180, 35}, 60);
        QCOMPARE(origin->text(), QStringLiteral("240, 200"));
        scroll({180, 35}, 60);
        QCOMPARE(origin->text(), QStringLiteral("240, 202"));
        scroll({90, 130}, 120);
        scroll({320, 130}, -120);
        QCOMPARE(origin->text(), QStringLiteral("244, 202"));
        scroll({180, 300}, 0, 15);
        QCOMPARE(origin->text(), QStringLiteral("244, 200"));
        scroll({100, 90}, 120);
        scroll({180, 130}, 120);
        QCOMPARE(origin->text(), QStringLiteral("244, 200"));
        QCOMPARE(size->text(), QStringLiteral("320 × 160 px"));
    }

    void previewsAndCopiesOnlyTheEnabledSelectionShadow()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRectF region(120, 110, 170, 120);
        overlay_->selectRegion(region);
        auto* shadow = overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowToggle"));
        auto* swatch = overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowColor"));
        QVERIFY(shadow && swatch && !shadow->isChecked() && !swatch->isVisible());
        const auto edge = [&] {
            const auto view = overlay_->grab();
            return view.toImage().pixelColor(QPoint(118, 175) * view.devicePixelRatio()).lightness();
        };
        const int bare = edge();
        QTest::mouseClick(shadow, Qt::LeftButton);
        QVERIFY(swatch->isVisible());
        QVERIFY(edge() < bare);
        QTest::mouseClick(shadow, Qt::LeftButton);
        QCOMPARE(edge(), bare);
        QTest::mouseClick(shadow, Qt::LeftButton);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        const auto copied = QApplication::clipboard()->image();
        QCOMPARE(copied.size(), QSize(210, 160));
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(60, 60), QColor(Qt::white));
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);
    }

    void remembersShadowPaletteChoicesAndPreservesOpacityInTheNextCapture()
    {
        using Shadow = CapturePreferences::ScreenshotShadow;
        const int opacity = 43;
        CapturePreferences::saveScreenshotShadow({false, QColor(0, 0, 0, opacity)});
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        const QRectF region(120, 110, 170, 120);
        showOverlay(image);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        const auto toggle = [&] { return overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowToggle")); };
        const auto swatch = [&] { return overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowColor")); };
        const auto preview = [&] {
            const auto view = overlay_->grab();
            return view.toImage().pixelColor(QPoint(118, 175) * view.devicePixelRatio());
        };
        QVERIFY(toggle() && !toggle()->isChecked() && swatch() && !swatch()->isVisible());
        QTest::mouseClick(toggle(), Qt::LeftButton);
        const auto blackShadow = preview();
        QVERIFY(swatch()->isVisible());
        QTest::mouseClick(swatch(), Qt::LeftButton);
        auto* palette = overlay_->findChild<PopoverBubble*>(QStringLiteral("captureShadowColorPopover"));
        QVERIFY(palette && palette->isVisible());
        const QColor blue("#1677ff");
        QStringList choices;
        QToolButton* blueButton = nullptr;
        for (auto* button : palette->findChildren<QToolButton*>()) {
            if (!button->isVisible()) continue;
            choices.append(button->accessibleName());
            if (button->property("popoverColor").value<QColor>() == blue) blueButton = button;
        }
        QCOMPARE(choices, (QStringList{QStringLiteral("红色"), QStringLiteral("绿色"), QStringLiteral("蓝色"),
                                      QStringLiteral("黄色"), QStringLiteral("黑色"), QStringLiteral("白色"),
                                      QStringLiteral("自定义颜色")}));
        QVERIFY(blueButton);
        QTest::mouseClick(blueButton, Qt::LeftButton);
        QVERIFY(!palette->isVisible());
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), (Shadow{true, QColor(22, 119, 255, opacity)}));
        const auto blueShadow = preview();
        QVERIFY(blueShadow != blackShadow && blueShadow.blue() > blueShadow.red());

        QTest::mouseClick(swatch(), Qt::LeftButton);
        QVERIFY(palette->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(overlay_ && !palette->isVisible());
        QTest::mouseClick(swatch(), Qt::LeftButton);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        auto* custom = palette->findChild<QToolButton*>(QStringLiteral("customColorButton"));
        QVERIFY(custom && custom->isVisible());
        QTest::mouseClick(custom, Qt::LeftButton);
        auto* dialog = overlay_->findChild<QColorDialog*>();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->windowTitle(), QStringLiteral("选择截图阴影颜色"));
        QCOMPARE(dialog->currentColor(), blue);
        dialog->setCurrentColor(QColor(185, 55, 118, 220));
        dialog->accept();
        QTRY_VERIFY(overlay_->isActiveWindow());
        const Shadow remembered{true, QColor(185, 55, 118, opacity)};
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), remembered);
        const auto customShadow = preview();
        QVERIFY(customShadow != blueShadow && customShadow.red() > customShadow.green());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QTRY_VERIFY(overlay_.isNull());

        showOverlay(image);
        overlay_->selectRegion(region);
        QVERIFY(toggle()->isChecked() && swatch()->isVisible());
        QCOMPARE(preview(), customShadow);
        QTest::mouseClick(toggle(), Qt::LeftButton);
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), (Shadow{false, remembered.color}));
        overlay_->close();
        QTRY_VERIFY(overlay_.isNull());

        showOverlay(image);
        overlay_->selectRegion(region);
        QVERIFY(!toggle()->isChecked() && !swatch()->isVisible());
        QTest::mouseClick(toggle(), Qt::LeftButton);
        QCOMPARE(preview(), customShadow);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        const auto copied = QApplication::clipboard()->image();
        QCOMPARE(copied.size(), QSize(210, 160));
        QImage expected(copied.size(), QImage::Format_ARGB32_Premultiplied);
        expected.fill(Qt::transparent);
        {
            QPainter painter(&expected);
            const QRectF content(QPointF(20, 20), region.size());
            ExportService::paintSelectionShadow(painter, content, 0, remembered.color);
            painter.fillRect(content, Qt::white);
        }
        QCOMPARE(copied.convertToFormat(expected.format()), expected);
    }

    void recordsAndClearsGlobalShortcuts()
    {
        CapturePreferences preferences;
        const auto previous = preferences.shortcuts[0];
        const QKeySequence replacement(Qt::AltModifier | Qt::Key_Z);
        QList<bool> suspension;
        QList<QKeySequence> changes;
        SettingsWindow window(themes_, clipboardHistory_, preferences, [&](const CapturePreferences& next, SettingsWindow::Change) {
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
        SettingsWindow window(themes_, clipboardHistory_, preferences, [&](const CapturePreferences&, SettingsWindow::Change) {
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
        SettingsWindow settings(themes_, clipboardHistory_, applied, [&](const CapturePreferences& next, SettingsWindow::Change change) {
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
        SettingsWindow settings(themes_, clipboardHistory_, CapturePreferences{}, [&](const CapturePreferences& next, SettingsWindow::Change) {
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
        auto* session = showLongCapture(themes_, region);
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
        auto* save = toolButton(QStringLiteral("保存图片"));
        QVERIFY(save);
        const auto lightIcon = save->icon().pixmap(24).toImage();
        verifyPalette(QColor("#f3f3f3"));
        for (auto* button : settings.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("外观设置")) button->click();
        }
        settings.findChild<QTabBar*>(QStringLiteral("appearanceTabs"))->setCurrentIndex(1);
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

    void editsToolbarLayoutAndAppliesItToNewCaptures()
    {
        using CaptureToolbar::Item;
        SettingsWindow settings(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        settings.show();
        for (auto* button : settings.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("外观设置")) button->click();
        }
        const auto* tabs = settings.findChild<QTabBar*>(QStringLiteral("appearanceTabs"));
        QVERIFY(tabs->isVisible());
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(tabs->tabText(0), QStringLiteral("工具栏外观"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("软件外观"));
        auto* visible = settings.findChild<QListWidget*>(QStringLiteral("visibleToolbarTools"));
        auto* hidden = settings.findChild<QListWidget*>(QStringLiteral("hiddenToolbarTools"));
        auto* hide = settings.findChild<QPushButton*>(QStringLiteral("hideToolbarTool"));
        auto* show = settings.findChild<QPushButton*>(QStringLiteral("showToolbarTool"));
        auto* reset = settings.findChild<QPushButton*>(QStringLiteral("resetToolbarLayout"));
        auto* preview = settings.findChild<QFrame*>(QStringLiteral("captureToolbar"));
        const auto defaults = CaptureToolbar::defaults();
        const auto dragTool = [](QListWidget& source, int row, QListWidget& target, QPoint position) {
            auto* input = source.viewport();
            const auto from = source.visualItemRect(source.item(row)).center();
            const auto global = target.viewport()->mapToGlobal(position);
            const auto local = input->mapFromGlobal(global);
            QMouseEvent press(QEvent::MouseButtonPress, from, input->mapToGlobal(from), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(input, &press);
            QMouseEvent move(QEvent::MouseMove, local, global, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(input, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(input, &release);
        };
        QCOMPARE(visible->count(), defaults.size());
        QVERIFY(!reset->isEnabled());
        visible->setCurrentRow(defaults.indexOf(Item::Copy));
        QVERIFY(!hide->isEnabled());
        dragTool(*visible, defaults.indexOf(Item::Copy), *hidden, hidden->viewport()->rect().center());
        QCOMPARE(hidden->count(), 0);
        dragTool(*visible, defaults.indexOf(Item::Ocr), *hidden, hidden->viewport()->rect().center());
        QCOMPARE(hidden->count(), 1);
        QCOMPARE(hidden->item(0)->data(Qt::UserRole).toInt(), int(Item::Ocr));
        hidden->setCurrentRow(0);
        show->click();
        auto expected = CaptureToolbar::moved(defaults, Item::Ocr, defaults.size());
        QCOMPARE(CapturePreferences::load().captureToolbar, expected);
        dragTool(*visible, expected.indexOf(Item::Ocr), *visible, QPoint(0, 0));
        expected = CaptureToolbar::moved(expected, Item::Ocr, 0);
        QCOMPARE(CapturePreferences::load().captureToolbar, expected);
        visible->setCurrentRow(expected.indexOf(Item::Pen));
        hide->click();
        expected = CaptureToolbar::moved(expected, Item::Pen, -1);
        QCOMPARE(CapturePreferences::load().captureToolbar, expected);
        QVERIFY(reset->isEnabled());

        startCapture(CapturePreferences::load());
        overlay_->enableTools([](CaptureTool, QImage, QRectF) {});
        overlay_->selectRegion(QRectF(30, 30, 130, 100));
        const auto* toolbar = overlay_->findChild<QFrame*>(QStringLiteral("captureToolbar"));
        const auto buttonOrder = [](const QFrame& bar) {
            CaptureToolbar::Layout order;
            for (int index = 0; index < bar.layout()->count(); ++index) {
                const auto* widget = bar.layout()->itemAt(index)->widget();
                if (widget->objectName() == QStringLiteral("captureToolbarDivider")) order.append(Item::Divider);
                else if (const auto item = widget->property("toolbarItem"); item.isValid()) order.append(Item(item.toInt()));
            }
            return order;
        };
        QCOMPARE(buttonOrder(*preview), expected);
        QCOMPARE(buttonOrder(*toolbar), expected);
        QVERIFY(!toolButton(QStringLiteral("画笔")));
        QVERIFY(toolButton(QStringLiteral("OCR 文字识别"))->isVisible());
        overlay_->close();
        QTRY_VERIFY(overlay_.isNull());
        reset->click();
        QCOMPARE(CapturePreferences::load().captureToolbar, defaults);
        QCOMPARE(buttonOrder(*preview), defaults);
    }

    void filtersHistoryCardsAndUsesFullImageForActions()
    {
        const auto today = QDate::currentDate();
        const QStringList names{QStringLiteral("Work-today.png"), QStringLiteral("Other.png"), QStringLiteral("Work-older.png")};
        QImage image(640, 360, QImage::Format_RGB32);
        image.fill(QColor("#42ba85"));
        {
            QSettings store;
            store.beginGroup(QStringLiteral("history/files"));
            const QList<int> offsets{0, -1, -12};
            for (int index = 0; index < names.size(); ++index) {
                const auto path = temp_.filePath(names.at(index));
                QVERIFY(ImageIO::writePng(path, image));
                store.setValue(QString::number(index), QVariantMap{{QStringLiteral("path"), path},
                    {QStringLiteral("size"), image.size()},
                    {QStringLiteral("savedAt"), QDateTime(today.addDays(offsets.at(index)), QTime(10, 30)).toUTC()}});
            }
        }

        SettingsWindow settings(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        settings.resize(930, 556);
        settings.show();
        settings.selectHistoryPage();
        settings.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(1);
        auto* screenshots = settings.findChild<QWidget*>(QStringLiteral("screenshotHistory"));
        QVERIFY(screenshots);
        const auto cards = [&] { return screenshots->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        QCOMPARE(cards().size(), 3);
        QTRY_VERIFY(cards()[0]->geometry().x() != cards()[1]->geometry().x());
        QCOMPARE(cards()[0]->geometry().y(), cards()[1]->geometry().y());
        auto* search = screenshots->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        auto* range = screenshots->findChild<QComboBox*>(QStringLiteral("historyTimeFilter"));
        search->setText(QStringLiteral("work"));
        QCOMPARE(cards().size(), 2);
        range->setCurrentIndex(range->findText(QStringLiteral("最近 7 天")));
        QCOMPARE(cards().size(), 1);
        QCOMPARE(cards().first()->accessibleName(), names.at(0));
        range->setCurrentIndex(range->findText(QStringLiteral("自选日期")));
        auto* from = screenshots->findChild<QDateEdit*>(QStringLiteral("historyDateFrom"));
        auto* through = screenshots->findChild<QDateEdit*>(QStringLiteral("historyDateThrough"));
        QVERIFY(from->isVisible() && through->isVisible());
        from->setDate(today.addDays(-12));
        through->setDate(today.addDays(-12));
        QCOMPARE(cards().size(), 1);
        QCOMPARE(cards().first()->accessibleName(), names.at(2));
        from->setDate(today);
        QVERIFY(cards().isEmpty());
        range->setCurrentIndex(range->findText(QStringLiteral("今天")));
        QCOMPARE(cards().size(), 1);

        auto* card = cards().first();
        auto* thumb = card->findChild<QLabel*>(QStringLiteral("historyThumbnail"));
        QTRY_VERIFY(!thumb->pixmap().isNull());
        QVERIFY(thumb->pixmap().deviceIndependentSize().width() < image.width());
        auto* popup = screenshots->findChild<QFrame*>(QStringLiteral("historyPreview"));
        const QPoint local = card->rect().center();
        QEnterEvent enter(local, card->mapTo(&settings, local), card->mapToGlobal(local));
        QApplication::sendEvent(card, &enter);
        QTRY_VERIFY(popup->isVisible());
        const auto* previewImage = popup->findChild<QLabel*>(QStringLiteral("historyPreviewImage"));
        QVERIFY(previewImage->pixmap().deviceIndependentSize().width() > thumb->pixmap().deviceIndependentSize().width());
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(card, &leave);
        QVERIFY(!popup->isVisible());

        card->findChild<QToolButton*>(QStringLiteral("historyCopy"))->click();
        QCOMPARE(QApplication::clipboard()->image().size(), image.size());
        QCOMPARE(QApplication::clipboard()->image().pixelColor(30, 30), image.pixelColor(30, 30));
        card->findChild<QToolButton*>(QStringLiteral("historyPin"))->click();
        QPointer<QWidget> pin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(pin && pin->isVisible());
        const auto closePin = qScopeGuard([&] { if (pin) pin->close(); });
        QCOMPARE(pin->findChild<QLabel*>(QStringLiteral("workspaceImage"))->pixmap().size(), image.size());

        FileOpenReceiver opener;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &opener, "receive");
        const auto restoreOpen = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
        card->findChild<QToolButton*>(QStringLiteral("historyOpen"))->click();
        QCOMPARE(opener.opened.toLocalFile(), temp_.filePath(names.at(0)));
        QCOMPARE(savedCaptures().size(), 3);
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
    }

    void browsesRecordingHistoryWithItsOwnFiltersAndRetention()
    {
        using Kind = CaptureOutputKind;
        constexpr auto kind = Kind::Recording;
#ifdef Q_OS_MACOS
        constexpr auto videoFormat = RecordingFormat::Mp4;
#else
        constexpr auto videoFormat = RecordingFormat::Avi;
#endif
        QImage first(120, 80, QImage::Format_RGB32);
        first.fill(Qt::green);
        const auto video = createVideoRecording(videoFormat, first.size(), 6);
        QVERIFY(video && video->add(first, 0) && video->add(first, 200));
        const auto movie = temp_.filePath(QStringLiteral("会议-今天.%1").arg(QLatin1String(recordingSuffix)));
        QVERIFY(video->save(movie));
        recordSavedCapture(movie, {}, true, kind);

        first.fill(Qt::blue);
        const auto gif = createVideoRecording(RecordingFormat::Gif, first.size(), 6);
        QVERIFY(gif && gif->add(first, 0) && gif->add(first, 200));
        const auto older = temp_.filePath(QStringLiteral("演示-上周.gif"));
        const auto expired = temp_.filePath(QStringLiteral("过期-录屏.gif"));
        QVERIFY(gif->save(older) && QFile::copy(older, expired));
        const auto now = QDateTime::currentDateTimeUtc();
        QSettings().setValue(QStringLiteral("history/recordings/older"), QVariantMap{
            {QStringLiteral("path"), older}, {QStringLiteral("savedAt"), now.addDays(-4)}});
        QSettings().setValue(QStringLiteral("history/recordings/expired"), QVariantMap{
            {QStringLiteral("path"), expired}, {QStringLiteral("savedAt"), now.addDays(-12)}});
        const auto shot = temp_.filePath(QStringLiteral("截图历史.png"));
        QVERIFY(ImageIO::writePng(shot, first));
        recordSavedCapture(shot, first.size(), true);
        CapturePreferences prefs;
        prefs.output(kind).retentionDays = 7;
        QVERIFY(prefs.save());

        SettingsWindow window(themes_, clipboardHistory_, prefs, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        auto* screenshots = window.findChild<QWidget*>(QStringLiteral("screenshotHistory"));
        auto* recordings = window.findChild<QWidget*>(QStringLiteral("recordingHistory"));
        QVERIFY(tabs && screenshots && recordings);
        QCOMPARE(tabs->count(), 5);
        QCOMPARE(tabs->tabText(2), QStringLiteral("录屏"));
        tabs->setCurrentIndex(1);
        QVERIFY(screenshots->isVisible() && !recordings->isVisible());
        auto* shotFilter = screenshots->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        QVERIFY(shotFilter);
        shotFilter->setText(QStringLiteral("截图"));
        QCOMPARE(screenshots->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")).size(), 1);

        tabs->setCurrentIndex(2);
        auto* filter = recordings->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        auto* time = recordings->findChild<QComboBox*>(QStringLiteral("historyTimeFilter"));
        const auto cards = [&] { return recordings->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        QVERIFY(filter && time && recordings->isVisible() && !screenshots->isVisible());
        QCOMPARE(cards().size(), 2);
        QVERIFY(QFileInfo::exists(expired));
        const auto thumb = [](QWidget* card) { return card->findChild<QLabel*>(QStringLiteral("historyThumbnail")); };
        QTRY_VERIFY(!thumb(cards().first())->pixmap().isNull());
        QTRY_VERIFY(!thumb(cards().last())->pixmap().isNull());
        QCOMPARE(cards().first()->accessibleName(), QFileInfo(movie).fileName());
        QVERIFY(thumb(cards().first())->pixmap().toImage().pixelColor(10, 10).green() > 220);
        QCOMPARE(thumb(cards().last())->pixmap().toImage().pixelColor(10, 10), QColor(Qt::blue));

        filter->setText(QStringLiteral("演示"));
        QCOMPARE(cards().size(), 1);
        QCOMPARE(cards().first()->accessibleName(), QFileInfo(older).fileName());
        time->setCurrentIndex(time->findText(QStringLiteral("今天")));
        QVERIFY(cards().isEmpty());
        filter->clear();
        QCOMPARE(cards().size(), 1);
        auto* open = cards().first()->findChild<QToolButton*>(QStringLiteral("historyOpenRecording"));
        auto* folder = cards().first()->findChild<QToolButton*>(QStringLiteral("historyOpenRecordingFolder"));
        QVERIFY(open && folder);
        FileOpenReceiver receiver;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &receiver, "receive");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
        open->click();
        QCOMPARE(receiver.opened.toLocalFile(), movie);
        folder->click();
        QCOMPARE(receiver.opened.toLocalFile(), QFileInfo(movie).absolutePath());

        window.selectHistoryPage();
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(shotFilter->text(), QStringLiteral("截图"));
        QCOMPARE(screenshots->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")).size(), 1);
        tabs->setCurrentIndex(2);
        QCOMPARE(time->currentText(), QStringLiteral("今天"));
        QCOMPARE(cards().size(), 1);
    }

    void browsesHistoryOverviewAndKeepsOtherFilesWhenClearing()
    {
        using Kind = CaptureOutputKind;
        const auto output = temp_.filePath(QStringLiteral("overview-media"));
        QVERIFY(QDir().mkpath(output));
        const auto other = QDir(output).filePath(QStringLiteral("外部图片.png"));
        QImage image(32, 28, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(ImageIO::writePng(other, image));
        const auto shot = QDir(output).filePath(QStringLiteral("索引截图.png"));
        const auto movie = QDir(output).filePath(QStringLiteral("索引录屏.mp4"));
        recordSavedCapture(shot, image.size(), true, Kind::Screenshot);
        recordSavedCapture(movie, {}, true, Kind::Recording);
        CapturePreferences prefs;
        prefs.output(Kind::Screenshot).directory = output;
        QVERIFY(prefs.save());
        ClipboardHistory history(temp_.filePath(QStringLiteral("overview-clipboard")));
        history.recordText(QStringLiteral("外部材料"));
        const auto tag = QStringLiteral("项目");
        QVERIFY(history.setTags(history.entries().first().path, {tag}));
        QVERIFY(setCaptureHistoryTags(other, {tag}));

        SettingsWindow window(themes_, history, prefs, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        const QStringList titles{QStringLiteral("全部"), QStringLiteral("截图"), QStringLiteral("录屏"),
                                 QStringLiteral("其他"), QStringLiteral("剪贴板")};
        QCOMPARE(tabs->count(), titles.size());
        for (int index = 0; index < titles.size(); ++index) QCOMPARE(tabs->tabText(index), titles.at(index));
        QCOMPARE(tabs->currentIndex(), 0);
        auto* all = window.findChild<QWidget*>(QStringLiteral("allHistory"));
        const auto cards = [](const QWidget* page) { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        QCOMPARE(cards(all).size(), 2);
        auto* tagFilter = all->findChild<QComboBox*>(QStringLiteral("historyTagFilter"));
        tagFilter->setCurrentIndex(tagFilter->findText(tag));
        QTRY_COMPARE(cards(all).size(), 2);
        QTRY_VERIFY(std::ranges::any_of(cards(all), [](QWidget* card) { return card->accessibleName() == QStringLiteral("外部图片.png"); }));
        auto* search = all->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        search->setText(QStringLiteral("材料"));
        QCOMPARE(cards(all).size(), 1);
        QVERIFY(cards(all).first()->findChild<QToolButton*>(QStringLiteral("historyRestoreClipboard")));

        tabs->setCurrentIndex(3);
        auto* others = window.findChild<QWidget*>(QStringLiteral("otherHistory"));
        QTRY_COMPARE(cards(others).size(), 1);
        QCOMPARE(cards(others).first()->accessibleName(), QFileInfo(other).fileName());
        tabs->setCurrentIndex(1);
        auto* screenshots = window.findChild<QWidget*>(QStringLiteral("screenshotHistory"));
        auto* card = cards(screenshots).first();
        card->findChild<QPushButton*>(QStringLiteral("historyEditTags"))->click();
        auto* editor = screenshots->findChild<QDialog*>(QStringLiteral("historyTagEditor"));
        QVERIFY(editor);
        editor->findChild<QLineEdit*>(QStringLiteral("historyNewTag"))->setText(QStringLiteral("待删"));
        editor->findChild<QPushButton*>(QStringLiteral("historySaveTags"))->click();
        QCOMPARE(savedCaptures().first().tags, QStringList{QStringLiteral("待删")});

        const auto removal = [](QWidget* page) {
            return page->findChild<QMessageBox*>(QStringLiteral("confirmMediaHistoryRemoval"));
        };
        const auto confirm = [](QMessageBox& dialog) {
            for (auto* button : dialog.buttons()) {
                if (dialog.buttonRole(button) == QMessageBox::DestructiveRole) button->click();
            }
        };
        cards(screenshots).first()->findChild<QToolButton*>(QStringLiteral("historyRemove"))->click();
        QPointer<QMessageBox> prompt = removal(screenshots);
        QVERIFY(prompt);
        QTest::keyClick(prompt, Qt::Key_Escape);
        QTRY_VERIFY(prompt.isNull());
        QCOMPARE(savedCaptures().size(), 1);
        cards(screenshots).first()->findChild<QToolButton*>(QStringLiteral("historyRemove"))->click();
        confirm(*removal(screenshots));
        QVERIFY(savedCaptures().isEmpty());
        QCOMPARE(savedCaptures({}, Kind::Recording).size(), 1);

        window.selectHistoryPage();
        all->findChild<QPushButton*>(QStringLiteral("historyClear"))->click();
        QVERIFY(removal(all));
        confirm(*removal(all));
        QVERIFY(savedCaptures({}, Kind::Recording).isEmpty());
        QVERIFY(history.isEmpty());
        QVERIFY(QFileInfo::exists(other));
    }

    void optsInAndPausesClipboardHistory()
    {
        const auto preferences = CapturePreferences::load();
        QVERIFY(!preferences.clipboardHistoryEnabled);
        ClipboardHistory history(temp_.filePath(QStringLiteral("clipboard-opt-in")));
        std::unique_ptr<QObject> monitor;
        SettingsWindow window(themes_, history, preferences, [&](const CapturePreferences& next, SettingsWindow::Change) {
            if (!next.save()) return SettingsWindow::ApplyResult{QStringLiteral("保存失败")};
            monitor = next.clipboardHistoryEnabled ? monitorClipboard(history) : nullptr;
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        tabs->setCurrentIndex(4);
        auto* toggle = window.findChild<QCheckBox*>(QStringLiteral("clipboardHistoryEnabled"));
        QVERIFY(toggle && toggle->isVisible() && !toggle->isChecked());

        auto* clipboard = QApplication::clipboard();
        clipboard->setText(QStringLiteral("启用前"));
        toggle->click();
        QVERIFY(CapturePreferences::load().clipboardHistoryEnabled);
        QCoreApplication::processEvents();
        QVERIFY(history.isEmpty());
        const auto recorded = QStringLiteral("启用后");
        clipboard->setText(recorded);
        QTRY_COMPARE(history.entries().size(), 1);

        clipboard->setText(QStringLiteral("即将暂停"));
        toggle->click();
        QVERIFY(!CapturePreferences::load().clipboardHistoryEnabled);
        clipboard->setText(QStringLiteral("暂停期间"));
        QCoreApplication::processEvents();
        QCOMPARE(history.entries().size(), 1);
        QCOMPARE(history.entries().first().text, recorded);

        toggle->click();
        QCoreApplication::processEvents();
        QCOMPARE(history.entries().size(), 1);
        const auto resumed = QStringLiteral("恢复后");
        clipboard->setText(resumed);
        QTRY_COMPARE(history.entries().size(), 2);
        QCOMPARE(history.entries().first().text, resumed);
    }

    void browsesAndCopiesTextAndImagesFromClipboardHistory()
    {
        using Kind = CaptureOutputKind;
        ClipboardHistory history(temp_.filePath(QStringLiteral("clipboard-ui")));
        auto* clipboard = QApplication::clipboard();
        const auto text = QStringLiteral("会议 Meeting\n<详细内容>\n");
        const auto image = [] {
            QImage result(280, 180, QImage::Format_ARGB32);
            result.fill(QColor("#40a678"));
            result.setPixelColor(80, 50, Qt::red);
            return result;
        }();
        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        const auto monitor = monitorClipboard(history);
        QVERIFY(history.entries().isEmpty());
        clipboard->setText(text);
        QTRY_COMPARE(history.entries().size(), 1);
        clipboard->setImage(image);
        QTRY_COMPARE(history.entries().size(), 2);
        auto* hidden = new QMimeData;
        hidden->setText(QStringLiteral("排除的内容"));
        hidden->setData(QStringLiteral("application/x-qt-windows-mime;value=\"ExcludeClipboardContentFromMonitorProcessing\""), "1");
        clipboard->setMimeData(hidden);
        QCoreApplication::processEvents();
        QCOMPARE(history.entries().size(), 2);

        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        QCOMPARE(tabs->tabText(4), QStringLiteral("剪贴板"));
        tabs->setCurrentIndex(4);
        auto* page = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        auto* search = page->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        const auto cards = [&] { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        auto* photo = page->findChild<QLabel*>(QStringLiteral("historyPreviewImage"));
        auto* content = page->findChild<QPlainTextEdit*>(QStringLiteral("historyPreviewText"));
        QVERIFY(page->isVisible());
        QCOMPARE(cards().size(), 2);
        QTRY_VERIFY(cards().first()->x() != cards().last()->x());
        auto* thumb = cards().first()->findChild<QLabel*>(QStringLiteral("historyThumbnail"));
        QVERIFY(thumb);
        QTRY_VERIFY(!thumb->pixmap().isNull());
        hoverHistoryCard(*cards().first());
        QTRY_VERIFY(!photo->pixmap().isNull());
        QVERIFY(photo->pixmap().width() > thumb->pixmap().width());
        search->setText(QStringLiteral("meeting"));
        QCOMPARE(cards().size(), 1);
        hoverHistoryCard(*cards().first());
        QTRY_VERIFY(content->isVisible());
        QCOMPARE(content->toPlainText(), text);
        const auto copyFirst = [&] {
            cards().first()->findChild<QToolButton*>(QStringLiteral("historyRestoreClipboard"))->click();
        };
        copyFirst();
        QCOMPARE(clipboard->text(), text);
        QTRY_COMPARE(history.entries().first().text, text);
        QCOMPARE(history.entries().size(), 2);
        search->setText(QStringLiteral("图片"));
        QCOMPARE(cards().size(), 1);
        hoverHistoryCard(*cards().first());
        QTRY_VERIFY(photo->isVisible() && !photo->pixmap().isNull());
        copyFirst();
        QCOMPARE(clipboard->image().convertToFormat(image.format()), image);
        QTRY_VERIFY(history.entries().first().isImage());
        QCOMPARE(history.entries().size(), 2);
        tabs->setCurrentIndex(2);
        QVERIFY(window.findChild<QWidget*>(QStringLiteral("recordingHistory"))->isVisible());
        tabs->setCurrentIndex(4);
        QCOMPARE(search->text(), QStringLiteral("图片"));
        QVERIFY(savedCaptures({}, Kind::Screenshot).isEmpty());
        QVERIFY(savedCaptures({}, Kind::Recording).isEmpty());
    }

    void showsClipboardColorSwatchesSafeLinkActionsAndImageFiles()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("clipboard-rich-cards")));
        const auto link = QStringLiteral("https://example.org/gallery");
        const auto unsafe = QStringLiteral("file:///tmp/foreign-command");
        history.recordText(link);
        history.recordText(unsafe);
        history.recordText(QStringLiteral("#34c759"));
        const auto path = temp_.filePath(QStringLiteral("剪贴板示例.png"));
        QImage image(230, 150, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(ImageIO::writePng(path, image));
        auto* files = new QMimeData;
        files->setUrls({QUrl::fromLocalFile(path)});
        auto* clipboard = QApplication::clipboard();
        clipboard->setMimeData(files);
        history.captureClipboard();

        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(4);
        auto* page = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        auto* search = page->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        const auto cards = [&] { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        QCOMPARE(cards().size(), 4);

        search->setText(QStringLiteral("色值"));
        QCOMPARE(cards().size(), 1);
        auto* swatch = cards().first()->findChild<QLabel*>(QStringLiteral("clipboardColorSwatch"));
        QVERIFY(swatch);
        QTRY_VERIFY(swatch->isVisible());
        const auto swatchImage = swatch->grab().toImage();
        const auto colorSample = QPoint(14, 14) * swatchImage.devicePixelRatio();
        QCOMPARE(swatchImage.pixelColor(colorSample), QColor("#34c759"));
        cards().first()->findChild<QToolButton*>(QStringLiteral("historyRestoreClipboard"))->click();
        QCOMPARE(clipboard->text(), QStringLiteral("#34c759"));

        search->setText(QStringLiteral("链接"));
        QCOMPARE(cards().size(), 1);
        auto* open = cards().first()->findChild<QToolButton*>(QStringLiteral("historyOpenLink"));
        QVERIFY(open);
        FileOpenReceiver receiver;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &receiver, "receive");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        open->click();
        QCOMPARE(receiver.opened, QUrl(link));

        search->setText(unsafe);
        QCOMPARE(cards().size(), 1);
        QVERIFY(!cards().first()->findChild<QToolButton*>(QStringLiteral("historyOpenLink")));
        cards().first()->findChild<QToolButton*>(QStringLiteral("historyClipboardDetails"))->click();
        auto* dialog = page->findChild<QDialog*>(QStringLiteral("clipboardDetails"));
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->findChild<QPlainTextEdit*>(QStringLiteral("clipboardDetailText"))->toPlainText(), unsafe);
        dialog->reject();

        search->setText(QStringLiteral("图片文件"));
        QCOMPARE(cards().size(), 1);
        auto* thumb = cards().first()->findChild<QLabel*>(QStringLiteral("historyThumbnail"));
        QVERIFY(thumb);
        QTRY_VERIFY(!thumb->pixmap().isNull());
        QCOMPARE(thumb->pixmap().toImage().pixelColor(10, 10), QColor(Qt::blue));
        cards().first()->findChild<QToolButton*>(QStringLiteral("historyRestoreClipboard"))->click();
        QCOMPARE(clipboard->mimeData()->urls(), QList<QUrl>{QUrl::fromLocalFile(path)});
    }

    void browsesAndRestoresClipboardFileCards()
    {
        QTemporaryDir sources(temp_.filePath(QStringLiteral("clipboard-sources-XXXXXX")));
        QVERIFY(sources.isValid());
        const QDir parent(sources.path());
        QVERIFY(parent.mkdir(QStringLiteral("素材")));
        const auto first = sources.filePath(QStringLiteral("Report final.txt"));
        const auto second = sources.filePath(QStringLiteral("素材/配图.png"));
        for (const auto& path : {first, second}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        const QList<QUrl> batch{QUrl::fromLocalFile(first), QUrl::fromLocalFile(second)};
        ClipboardHistory history(temp_.filePath(QStringLiteral("clipboard-files-ui")));
        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        const auto monitor = monitorClipboard(history);
        auto* clipboard = QApplication::clipboard();
        const auto publish = [&](const QList<QUrl>& urls) {
            auto* mime = new QMimeData;
            mime->setUrls(urls);
            clipboard->setMimeData(mime);
        };
        publish({batch.first()});
        QTRY_COMPARE(history.entries().size(), 1);
        publish(batch);
        QTRY_COMPARE(history.entries().size(), 2);

        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        tabs->setCurrentIndex(4);
        auto* page = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        auto* search = page->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        const auto cards = [&] { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        auto* preview = page->findChild<QPlainTextEdit*>(QStringLiteral("historyPreviewText"));
        QCOMPARE(cards().size(), 2);
        FileOpenReceiver opener;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &opener, "receive");
        const auto restoreOpen = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
        auto* single = cards().at(1);
        single->findChild<QToolButton*>(QStringLiteral("historyOpenClipboardFolder"))->click();
        QCOMPARE(opener.opened.toLocalFile(), QFileInfo(first).absolutePath());
        single->findChild<QToolButton*>(QStringLiteral("historyRestoreClipboard"))->click();
        QCOMPARE(clipboard->mimeData()->urls(), QList<QUrl>{batch.first()});
        QTRY_COMPARE(history.entries().first().files, QStringList{first});

        search->setText(QStringLiteral("配图.PNG"));
        QCOMPARE(cards().size(), 1);
        hoverHistoryCard(*cards().first());
        QTRY_VERIFY(preview->isVisible());
        QCOMPARE(preview->toPlainText(), first + QLatin1Char('\n') + second);
        auto* card = cards().first();
        auto* folder = card->findChild<QToolButton*>(QStringLiteral("historyOpenClipboardFolder"));
        folder->click();
        auto* menu = folder->findChild<QMenu*>();
        QVERIFY(menu);
        QCOMPARE(menu->actions().size(), 2);
        menu->actions().last()->trigger();
        QCOMPARE(opener.opened.toLocalFile(), QFileInfo(second).absolutePath());
        menu->close();
        card->findChild<QToolButton*>(QStringLiteral("historyRestoreClipboard"))->click();
        QCOMPARE(clipboard->mimeData()->urls(), batch);
        QTRY_COMPARE(history.entries().first().files.size(), 2);
        QCOMPARE(history.entries().size(), 2);
    }

    void editsClipboardCardTagsAndCombinesFilters()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-ui-tags"));
        const auto today = QDate::currentDate();
        const auto earlier = today.addDays(-10);
        const auto current = QStringLiteral("会议今日");
        const auto old = QStringLiteral("会议旧稿");
        const auto tag = QStringLiteral("工作");
        ClipboardHistory seed(directory);
        seed.recordText(old);
        const auto oldPath = seed.entries().first().path;
        QVERIFY(seed.setTags(oldPath, {tag}));
        QFile oldRecord(oldPath);
        QVERIFY(oldRecord.open(QIODevice::ReadWrite));
        QVERIFY(oldRecord.setFileTime(QDateTime(earlier, QTime(12, 0)), QFileDevice::FileModificationTime));
        oldRecord.close();
        seed.recordText(current);
        QVERIFY(seed.setTags(seed.entries().first().path, {QStringLiteral("旧标签")}));
        ClipboardHistory history(directory);
        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(4);
        auto* page = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        auto* search = page->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        const auto cards = [&] { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        auto* tags = page->findChild<QComboBox*>(QStringLiteral("historyTagFilter"));
        auto* dates = page->findChild<QComboBox*>(QStringLiteral("historyTimeFilter"));
        const auto excerpt = [&] { return cards().first()->findChild<QLabel*>(QStringLiteral("clipboardCardText"))->text(); };
        QCOMPARE(cards().size(), 2);
        const auto editFirst = [&] {
            cards().first()->findChild<QPushButton*>(QStringLiteral("historyEditTags"))->click();
            return page->findChild<QDialog*>(QStringLiteral("historyTagEditor"));
        };
        QPointer<QDialog> editor = editFirst();
        QVERIFY(editor && editor->isVisible());
        auto* draft = editor->findChild<QListWidget*>(QStringLiteral("historyDraftTags"));
        auto* input = editor->findChild<QLineEdit*>(QStringLiteral("historyNewTag"));
        QCOMPARE(draft->count(), 1);
        input->setText(tag);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(draft->count(), 2);
        draft->setCurrentRow(0);
        editor->findChild<QPushButton*>(QStringLiteral("historyRemoveTag"))->click();
        QCOMPARE(draft->count(), 1);
        editor->findChild<QPushButton*>(QStringLiteral("historySaveTags"))->click();
        QTRY_VERIFY(editor.isNull());
        QCOMPARE(history.entries().first().tags, QStringList{tag});
        QCOMPARE(tags->findText(QStringLiteral("旧标签")), -1);

        editor = editFirst();
        QVERIFY(editor);
        input = editor->findChild<QLineEdit*>(QStringLiteral("historyNewTag"));
        input->setText(QStringLiteral("取消后丢弃"));
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(editor && editor->isVisible());
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_VERIFY(editor.isNull());
        QCOMPARE(history.entries().first().tags, QStringList{tag});

        tags->setCurrentIndex(tags->findText(tag));
        search->setText(QStringLiteral("会议"));
        QCOMPARE(cards().size(), 2);
        dates->setCurrentIndex(dates->findText(QStringLiteral("今天")));
        QCOMPARE(cards().size(), 1);
        QCOMPARE(excerpt(), current);
        dates->setCurrentIndex(dates->findText(QStringLiteral("自选日期")));
        auto* from = page->findChild<QDateEdit*>(QStringLiteral("historyDateFrom"));
        auto* through = page->findChild<QDateEdit*>(QStringLiteral("historyDateThrough"));
        QVERIFY(from->isVisible() && through->isVisible());
        from->setDate(earlier);
        through->setDate(earlier);
        QCOMPARE(cards().size(), 1);
        QCOMPARE(excerpt(), old);
        search->setText(QStringLiteral("今日"));
        QCOMPARE(cards().size(), 0);
    }

    void deletesClipboardCardsAndConfirmsClearingTheEntireTab()
    {
        using Kind = CaptureOutputKind;
        const auto directory = temp_.filePath(QStringLiteral("clipboard-ui-deletion"));
        ClipboardHistory history(directory);
        history.recordText(QStringLiteral("保留到清空"));
        history.recordText(QStringLiteral("待删除的记录"));
        recordSavedCapture(temp_.filePath(QStringLiteral("保留截图.png")), QSize(10, 10), true, Kind::Screenshot);
        recordSavedCapture(temp_.filePath(QStringLiteral("保留录屏.mp4")), {}, true, Kind::Recording);
        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        tabs->setCurrentIndex(4);
        auto* page = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        auto* search = page->findChild<QLineEdit*>(QStringLiteral("historyFilter"));
        const auto cards = [&] { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        auto* clear = page->findChild<QPushButton*>(QStringLiteral("historyClear"));
        QCOMPARE(cards().size(), 2);

        search->setText(QStringLiteral("待删除"));
        QCOMPARE(cards().size(), 1);
        auto* card = cards().first();
        card->findChild<QToolButton*>(QStringLiteral("historyRemove"))->click();
        QTRY_COMPARE(cards().size(), 0);
        QCOMPARE(history.entries().size(), 1);
        QVERIFY(clear->isEnabled());

        clear->click();
        QPointer<QMessageBox> confirm = page->findChild<QMessageBox*>(QStringLiteral("confirmMediaHistoryRemoval"));
        QVERIFY(confirm && confirm->isVisible());
        QCOMPARE(confirm->buttonRole(confirm->defaultButton()), QMessageBox::RejectRole);
        QCOMPARE(history.entries().size(), 1);
        QTest::keyClick(confirm, Qt::Key_Escape);
        QTRY_VERIFY(confirm.isNull());
        QCOMPARE(history.entries().size(), 1);

        clear->click();
        confirm = page->findChild<QMessageBox*>(QStringLiteral("confirmMediaHistoryRemoval"));
        QVERIFY(confirm && confirm->isVisible());
        const auto buttons = confirm->buttons();
        const auto erase = std::find_if(buttons.cbegin(), buttons.cend(), [confirm](auto* button) {
            return confirm->buttonRole(button) == QMessageBox::DestructiveRole;
        });
        QVERIFY(erase != buttons.cend());
        (*erase)->click();
        QVERIFY(history.isEmpty());
        QVERIFY(!clear->isEnabled());
        QCOMPARE(savedCaptures({}, Kind::Screenshot).size(), 1);
        QCOMPARE(savedCaptures({}, Kind::Recording).size(), 1);
    }

    void togglesPinThumbnailFocusTopmostAndBorder()
    {
        const auto origin = QApplication::primaryScreen()->availableGeometry().topLeft();
        QImage image(180, 100, QImage::Format_RGB32);
        image.fill(Qt::white);
        showPinnedImage(image, QRectF(origin + QPoint(80, 70), image.size()));
        QPointer<QWidget> pin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(pin && pin->isVisible());
        auto* picture = pin->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(picture);
        const auto geometry = pin->geometry();
        const auto bordered = picture->grab().toImage();
        QCOMPARE(bordered.pixelColor(bordered.width() / 2, 1), QColor("#34c759"));
        pinAction(*pin, QStringLiteral("显示边框"));
        const auto unbordered = picture->grab().toImage();
        QCOMPARE(unbordered.pixelColor(unbordered.width() / 2, 1), QColor(Qt::white));
        pinAction(*pin, QStringLiteral("显示边框"));
        QCOMPARE(picture->grab().toImage(), bordered);

        QVERIFY(pin->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        pin->setWindowOpacity(0.8);
        const auto opacity = pin->windowOpacity();
        pinAction(*pin, QStringLiteral("置顶"));
        QVERIFY(pin->isVisible() && !pin->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        QCOMPARE(pin->geometry(), geometry);
        QCOMPARE(pin->windowOpacity(), opacity);
        pinAction(*pin, QStringLiteral("置顶"));
        QVERIFY(pin->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        pinAction(*pin, QStringLiteral("缩略图"));
        QCOMPARE(pin->size(), QSize(50, 50));
        QTest::mouseDClick(picture, Qt::LeftButton, {}, picture->rect().center());
        QCOMPARE(pin->geometry(), geometry);

        const QRect secondPosition(origin + QPoint(310, 240), image.size());
        showPinnedImage(image, secondPosition);
        QWidget* other = nullptr;
        for (auto* window : QApplication::topLevelWidgets()) {
            if (window->objectName() == QStringLiteral("pinnedImage") && window->geometry() == secondPosition) other = window;
        }
        QVERIFY(other && other->isVisible());
        pinAction(*pin, QStringLiteral("专注模式"));
        QVERIFY(pin->isVisible() && !other->isVisible());
        QCOMPARE(visiblePinnedImages(), QList<QWidget*>{pin.data()});
        pinAction(*pin, QStringLiteral("专注模式"));
        QVERIFY(other->isVisible());
        pinAction(*pin, QStringLiteral("专注模式"));
        const QRect thirdPosition(origin + QPoint(510, 330), image.size());
        showPinnedImage(image, thirdPosition);
        QWidget* late = nullptr;
        for (auto* window : QApplication::topLevelWidgets()) {
            if (window->objectName() == QStringLiteral("pinnedImage") && window->geometry() == thirdPosition) late = window;
        }
        QVERIFY(late && late->isVisible());
        QVERIFY(!other->isVisible());
        const auto visible = visiblePinnedImages();
        QCOMPARE(visible.size(), 2);
        QVERIFY(visible.contains(pin) && visible.contains(late));
        pin->close();
        QTRY_VERIFY(pin.isNull());
        QVERIFY(other->isVisible() && late->isVisible());
    }

    void zoomsPinnedPixelsAndExportsTheFullRetinaImage()
    {
        QImage image(240, 160, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QPainter(&image).fillRect(QRect(0, 0, 48, 160), Qt::red);
        image.setDevicePixelRatio(2);
        const auto origin = QApplication::primaryScreen()->availableGeometry().topLeft();
        showPinnedImage(image, QRectF(origin + QPoint(150, 170), image.deviceIndependentSize()));
        auto* pin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(pin);
        auto* picture = pin->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(picture);
        const QPoint at(90, 60);
        const auto wheel = [picture, at](int angle) {
            QWheelEvent event(at, picture->mapToGlobal(at), {}, QPoint(0, angle), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(picture, &event);
        };
        const auto initial = pin->geometry();
        wheel(120);
        QCOMPARE(pin->size(), QSize(132, 88));
        QCOMPARE(pin->pos(), initial.topLeft() - QPoint(9, 6));

        pinAction(*pin, QStringLiteral("裁切缩放"), QStringLiteral("缩放模式"));
        const auto viewport = pin->geometry();
        QCOMPARE(picture->pixmap().toImage().pixelColor(4, 44), QColor(Qt::red));
        wheel(8 * 120);
        QCOMPARE(pin->geometry(), viewport);
        QCOMPARE(picture->pixmap().toImage().pixelColor(4, 44), QColor(Qt::blue));

        pinAction(*pin, QStringLiteral("复制图片"));
        QCOMPARE(clipboardImage(), image);
        const auto path = temp_.filePath(QStringLiteral("pin-original.png"));
        pinAction(*pin, QStringLiteral("保存图片"));
        auto* dialog = pin->findChild<QFileDialog*>();
        QVERIFY(dialog);
        dialog->setDirectory(QFileInfo(path).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
        QMetaObject::invokeMethod(dialog, "accept");
        QTRY_VERIFY(QFileInfo::exists(path));
        auto expectedPng = image;
        expectedPng.setDevicePixelRatio(1);
        QCOMPARE(ImageIO::read(path).convertToFormat(QImage::Format_RGB32), expectedPng);

        pinAction(*pin, QStringLiteral("在图片编辑器中打开"));
        editor_ = imageEditor();
        QVERIFY(editor_);
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), image);
        pinAction(*pin, QStringLiteral("直接缩放"), QStringLiteral("缩放模式"));
        QCOMPARE(pin->geometry(), viewport);
        QCOMPARE(picture->pixmap().toImage().pixelColor(4, 44), QColor(Qt::red));
    }

    void exposesCaptureToolsInASingleRow()
    {
        startCapture();
        overlay_->resize(500, overlay_->height());
        std::optional<CaptureTool> selected;
        overlay_->enableTools([&selected](CaptureTool tool, QImage, QRectF) { selected = tool; });
        const QRectF region(40, 40, 100, 80);
        overlay_->selectRegion(region);

        auto* toolbar = overlay_->findChild<QFrame*>(QStringLiteral("captureToolbar"));
        QVERIFY(toolbar && toolbar->isVisible());
        QVERIFY(overlay_->rect().contains(toolbar->geometry()));
        const QPoint edge(int(region.center().x()), int(region.bottom()));
        QMouseEvent hover(QEvent::MouseMove, edge, overlay_->mapToGlobal(edge),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(overlay_, &hover);
        QCOMPARE(overlay_->cursor().shape(), Qt::SizeVerCursor);
        QCOMPARE(toolbar->cursor().shape(), Qt::ArrowCursor);
        const auto buttons = toolbar->findChildren<QToolButton*>();
        QCOMPARE(buttons.size(), 19);
        QVERIFY(!toolButton(QStringLiteral("标注")) && !toolButton(QStringLiteral("高亮"))
                && !toolButton(QStringLiteral("水印")) && !toolButton(QStringLiteral("包浆")));
        const int row = buttons.first()->geometry().center().y();
        for (const auto* button : buttons) {
            QVERIFY(button->isVisible());
            QVERIFY(toolbar->rect().contains(button->geometry()));
            QCOMPARE(button->geometry().center().y(), row);
            const auto cursor = button->objectName() == QStringLiteral("captureToolbarGrip")
                ? Qt::SizeAllCursor : Qt::PointingHandCursor;
            QCOMPARE(button->cursor().shape(), cursor);
        }
        for (const auto* name : {"屏幕录制", "贴图", "OCR 文字识别", "截图翻译", "滚动长截图", "在图片编辑器中打开"}) {
            auto* button = toolButton(QString::fromUtf8(name));
            QVERIFY2(button && !button->menu() && !button->icon().isNull(), name);
        }
        clickTool(QStringLiteral("屏幕录制"));
        QVERIFY(selected == CaptureTool::Record);
        QTRY_VERIFY(overlay_.isNull());
    }

    void dragsAndCollapsesTheToolbarWithAnnotationOptions()
    {
        startCapture();
        overlay_->selectRegion(QRectF(65, 95, 240, 140));
        QTRY_VERIFY(overlay_->isActiveWindow());
        auto* bar = overlay_->findChild<QFrame*>(QStringLiteral("captureToolbar"));
        auto* grip = bar->findChild<QToolButton*>(QStringLiteral("captureToolbarGrip"));
        auto* collapse = bar->findChild<QToolButton*>(QStringLiteral("captureToolbarCollapse"));
        auto* expand = overlay_->findChild<QToolButton*>(QStringLiteral("captureToolbarExpand"));
        auto* options = overlay_->findChild<QFrame*>(QStringLiteral("annotationOptions"));
        QVERIFY(grip && collapse && expand && options);
        QCOMPARE(expand->cursor().shape(), Qt::PointingHandCursor);
        clickTool(QStringLiteral("画笔"));
        QVERIFY(options->isVisible());
        const auto previous = bar->pos();
        const auto previousOptions = options->pos();
        const QPoint movement(35, 95);
        drag(grip, grip->rect().center(), grip->rect().center() + movement);
        QCOMPARE(bar->pos(), previous + movement);
        QVERIFY(options->pos() != previousOptions);
        const auto placed = bar->pos();

        QTest::keyClick(overlay_, Qt::Key_F1);
        QVERIFY(!bar->isVisible() && !options->isVisible() && expand->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Right);
        QCOMPARE(expand->pos(), placed);
        QTest::mouseClick(expand, Qt::LeftButton);
        QVERIFY(bar->isVisible() && options->isVisible() && !expand->isVisible());
        QCOMPARE(bar->pos(), placed);
        QVERIFY(toolButton(QStringLiteral("画笔"))->isChecked());
        QTest::mouseClick(collapse, Qt::LeftButton);
        QVERIFY(!bar->isVisible() && !options->isVisible() && expand->isVisible());
        QTest::keyClick(overlay_, Qt::Key_F1);
        QVERIFY(bar->isVisible() && options->isVisible() && !expand->isVisible());
        QCOMPARE(bar->pos(), placed);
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
        QrFixtures::draw(image, QPoint(474, 76), QrFixtures::chinese, 4);
        image.setDevicePixelRatio(2);
        showOverlay(image);
        const QRect region(70, 30, 270, 265);
        drag(overlay_, region.topLeft(), QPoint(region.x() + region.width(), region.y() + region.height()));

        const auto* card = overlay_->findChild<QWidget*>(QStringLiteral("qrResultBubble"));
        QVERIFY(card);
        QTRY_COMPARE(overlay_->findChildren<QPushButton*>(QStringLiteral("qrBadge")).size(), 2);
        auto badges = overlay_->findChildren<QPushButton*>(QStringLiteral("qrBadge"));
        std::ranges::sort(badges, {}, &QWidget::x);
        auto* webBadge = badges[0];
        auto* chineseBadge = badges[1];
        const auto centeredAt = [](const QPushButton* badge, QPointF expected) {
            return (QRectF(badge->geometry()).center() - expected).manhattanLength() <= 2;
        };
        QVERIFY(centeredAt(webBadge, QPointF(132.5, 118)));
        QVERIFY(centeredAt(chineseBadge, QPointF(264, 65)));
        for (const auto* badge : badges) {
            QVERIFY(badge->isVisible() && badge->text().isEmpty() && !badge->icon().isNull());
            QCOMPARE(badge->size(), QSize(36, 36));
        }
        auto* text = card->findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"));
        auto* link = card->findChild<QPushButton*>(QStringLiteral("qrOpenLink"));
        auto* copy = card->findChild<QPushButton*>(QStringLiteral("qrCopyContent"));
        QVERIFY(text && link && copy);
        QVERIFY(copy->text().isEmpty() && !copy->icon().isNull());
        QTest::mouseClick(webBadge, Qt::LeftButton);
        QVERIFY(card->isVisible());
        QCOMPARE(text->toPlainText(), QrFixtures::webText);
        QVERIFY(link->isVisible());
        QVERIFY(card->geometry().bottom() < webBadge->geometry().top());
        QTest::mouseClick(copy, Qt::LeftButton);
        QCOMPARE(QApplication::clipboard()->text(), QrFixtures::webText);

        FileOpenReceiver receiver;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &receiver, "receive");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        auto cursor = text->textCursor();
        cursor.setPosition(1);
        const auto start = text->cursorRect(cursor).center();
        cursor.setPosition(8);
        const auto end = text->cursorRect(cursor).center();
        auto* viewport = text->viewport();
        const auto blank = QPoint(viewport->width() - 1, start.y());
        QTest::mouseMove(viewport, start);
        QCOMPARE(viewport->cursor().shape(), Qt::PointingHandCursor);
        const auto hovered = text->extraSelections();
        QCOMPARE(hovered.size(), 1);
        QCOMPARE(hovered.front().format.foreground().color(), text->palette().color(QPalette::Link));
        QCOMPARE(hovered.front().cursor.selectedText(), QrFixtures::webText);
        QTest::mouseMove(viewport, blank);
        QCOMPARE(viewport->cursor().shape(), Qt::IBeamCursor);
        QVERIFY(text->extraSelections().isEmpty());
        QTest::mouseMove(viewport, start);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(viewport, &leave);
        QCOMPARE(viewport->cursor().shape(), Qt::IBeamCursor);
        QVERIFY(text->extraSelections().isEmpty());

        drag(viewport, start, end);
        QVERIFY(text->textCursor().hasSelection());
        QVERIFY(receiver.opened.isEmpty());
        QTest::mousePress(viewport, Qt::LeftButton, {}, start);
        QTest::mouseMove(viewport, end);
        QTest::mouseMove(viewport, start);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, start);
        QVERIFY(receiver.opened.isEmpty());
        QTest::mouseClick(viewport, Qt::LeftButton, {}, blank);
        QVERIFY(receiver.opened.isEmpty());
        QTest::mouseClick(viewport, Qt::LeftButton, {}, start);
        QCOMPARE(receiver.opened, QUrl(QrFixtures::webText));
        QVERIFY(card->isVisible() && overlay_->isVisible());

        QTest::mouseClick(chineseBadge, Qt::LeftButton);
        QVERIFY(!webBadge->isChecked() && chineseBadge->isChecked());
        QCOMPARE(text->toPlainText(), QrFixtures::chineseText);
        QVERIFY(!link->isVisible());
        QVERIFY(card->geometry().top() > chineseBadge->geometry().bottom());
        text->setFocus();
        QTest::keyClick(text, Qt::Key_Escape);
        QVERIFY(!card->isVisible() && overlay_->isVisible());
        QVERIFY(!chineseBadge->isChecked());

        QTest::mouseClick(webBadge, Qt::LeftButton);
        drag(overlay_, QPoint(310, 210), QPoint(322, 226));
        QVERIFY(!card->isVisible() && overlay_->isVisible());
        QVERIFY(webBadge->isVisible() && chineseBadge->isVisible());
        QTest::mouseClick(webBadge, Qt::LeftButton);
        QVERIFY(card->isVisible());

        clickTool(QStringLiteral("保存图片"));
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

    void qrBubbleIgnoresUnsafeHttpUrl()
    {
        QImage image(QSize(180, 180), QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(10, 10), QrFixtures::credentialsUrl);
        const auto results = QrCodeService::decode(image);
        QCOMPARE(results.size(), 1);

        QWidget host;
        host.resize(400, 300);
        host.show();
        QrResultCard card(&host, QrResultCard::Presentation::Bubble);
        card.showAt(QRect(180, 150, 36, 36), results.front());
        auto* text = card.findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"));
        QCOMPARE(text->toPlainText(), QrFixtures::credentialsUrlText);
        FileOpenReceiver receiver;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &receiver, "receive");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        auto cursor = text->textCursor();
        cursor.setPosition(1);
        const auto point = text->cursorRect(cursor).center();
        QTest::mouseMove(text->viewport(), point);
        QVERIFY(text->extraSelections().isEmpty());
        QTest::mouseClick(text->viewport(), Qt::LeftButton, {}, point);
        QVERIFY(receiver.opened.isEmpty());
        QCOMPARE(text->viewport()->cursor().shape(), Qt::IBeamCursor);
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

    void manuallyScansQrAndShowsAnEmptyCardWithoutClosingTheSelection()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(180, 92), QrFixtures::web, 5);
        QrFixtures::draw(image, QPoint(320, 115), QrFixtures::chinese, 3);
        showOverlay(image);
        QTRY_VERIFY(overlay_->isActiveWindow());
        overlay_->selectRegion(QRectF(20, 40, 140, 160));
        auto* card = overlay_->findChild<QWidget*>(QStringLiteral("qrResultBubble"));
        auto* text = card->findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"));
        auto* copy = card->findChild<QPushButton*>(QStringLiteral("qrCopyContent"));
        auto* open = card->findChild<QPushButton*>(QStringLiteral("qrOpenLink"));
        QTest::keyClick(overlay_, Qt::Key_Q);
        QVERIFY(card->isVisible());
        QTRY_COMPARE(text->toPlainText(), QStringLiteral("未识别到二维码"));
        QVERIFY(!copy->isVisible() && !open->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(overlay_->isVisible() && !card->isVisible());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);

        overlay_->selectRegion(QRectF(165, 75, 255, 185));
        QTest::keyClick(overlay_, Qt::Key_Q);
        QTRY_COMPARE(text->toPlainText(), QrFixtures::webText);
        QVERIFY(copy->isVisible() && open->isVisible());
        const auto badges = overlay_->findChildren<QPushButton*>(QStringLiteral("qrBadge"));
        QCOMPARE(badges.size(), 2);
        QCOMPARE(std::ranges::count_if(badges, [](QPushButton* badge) { return badge->isChecked(); }), 1);
        text->selectAll();
        text->setFocus();
        QTest::keyClick(text, Qt::Key_Return);
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QApplication::clipboard()->text(), QrFixtures::webText);
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
    }

    void editsAndExportsCollageAlongsideSingleImage()
    {
        QImage single(146, 82, QImage::Format_RGB32);
        single.fill(Qt::green);
        QImage red(240, 160, QImage::Format_RGB32);
        red.fill(Qt::red);
        QImage blue(red.size(), red.format());
        blue.fill(Qt::blue);
        const auto redPath = temp_.filePath(QStringLiteral("层 1.png"));
        const auto bluePath = temp_.filePath(QStringLiteral("层 2.png"));
        QVERIFY(ImageIO::writePng(redPath, red));
        QVERIFY(ImageIO::writePng(bluePath, blue));
        auto preferences = CapturePreferences::load();
        preferences.screenshotCornerRadius = 20;
        QVERIFY(preferences.save());

        showImageEditor(single);
        editor_ = imageEditor();
        QVERIFY(editor_);
        auto* mode = editor_->findChild<QTabBar*>(QStringLiteral("imageEditorMode"));
        auto* collage = editor_->findChild<QWidget*>(QStringLiteral("collageWorkspace"));
        QVERIFY(mode && collage && !collage->isVisible());
        QCOMPARE(mode->tabText(2), QStringLiteral("合并文档"));
        QVERIFY(mode->geometry().center().x() > editor_->width() / 2);
        QTest::mouseClick(mode, Qt::LeftButton, {}, mode->tabRect(1).center());
        QVERIFY(collage->isVisible());
        auto* canvas = collage->findChild<QFrame*>(QStringLiteral("collageCanvas"));
        auto* layers = collage->findChild<QListWidget*>(QStringLiteral("collageLayers"));
        auto* width = collage->findChild<QSpinBox*>(QStringLiteral("collageWidth"));
        auto* height = collage->findChild<QSpinBox*>(QStringLiteral("collageHeight"));
        auto* x = collage->findChild<QSpinBox*>(QStringLiteral("collageLayerX"));
        auto* copy = collage->findChild<QPushButton*>(QStringLiteral("collageCopy"));
        auto* save = collage->findChild<QPushButton*>(QStringLiteral("collageSave"));
        QVERIFY(canvas && layers && width && height && x && copy && save);
        auto* toggle = collage->findChild<QPushButton*>(QStringLiteral("collageToggleLayers"));
        QVERIFY(toggle && !layers->isVisible());
        toggle->click();
        QVERIFY(layers->isVisible());
        QCOMPARE(layers->parentWidget()->parentWidget(), canvas);
        QVERIFY(!save->isEnabled());
        width->setValue(640);
        height->setValue(400);

        QMimeData droppable;
        droppable.setUrls({QUrl::fromLocalFile(redPath), QUrl::fromLocalFile(bluePath)});
        const QPoint dropAt = canvas->mapTo(collage, canvas->rect().center());
        QDragEnterEvent enter(dropAt, Qt::CopyAction, &droppable, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(collage, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(dropAt, Qt::CopyAction, &droppable, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(collage, &drop);
        QVERIFY(drop.isAccepted());
        QTRY_COMPARE(layers->count(), 2);
        QCOMPARE(layers->item(0)->text(), QFileInfo(redPath).fileName());
        QVERIFY(save->isEnabled());
        const auto down = collage->findChild<QPushButton*>(QStringLiteral("collageLowerLayer"));
        QVERIFY(down && down->isEnabled());
        down->click();
        QCOMPARE(layers->item(0)->text(), QFileInfo(bluePath).fileName());
        copy->click();
        auto exported = QApplication::clipboard()->image();
        QCOMPARE(exported.size(), QSize(640, 400));
        QCOMPARE(exported.pixelColor(140, 200), QColor(Qt::blue));
        QCOMPARE(exported.pixelColor(470, 200), QColor(Qt::red));
        QCOMPARE(exported.pixelColor(0, 0), QColor(Qt::white));

        const QRectF canvasSpace(canvas->rect().adjusted(22, 22, -22, -22));
        QSizeF boardSize(exported.size());
        boardSize.scale(canvasSpace.size(), Qt::KeepAspectRatio);
        QRectF board(QPointF(), boardSize);
        board.moveCenter(canvasSpace.center());
        const auto mapping = CoordinateMapper::between(QRectF(exported.rect()), board);
        const auto from = mapping.map(QPointF(140, 200)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, from);
        const int previous = x->value();
        QTest::mouseMove(canvas, from + QPoint(17, 6));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, from + QPoint(17, 6));
        QTRY_VERIFY(x->value() > previous);
        QCOMPARE(layers->currentRow(), 0);

        const auto path = temp_.filePath(QStringLiteral("collage-export.jpg"));
        QTimer::singleShot(0, editor_, [this, path] {
            auto* dialog = editor_->findChild<QFileDialog*>();
            dialog->setDirectory(QFileInfo(path).absolutePath());
            dialog->selectNameFilter(dialog->nameFilters().at(1));
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QStringLiteral("collage-export.bmp"));
            QMetaObject::invokeMethod(dialog, "accept");
        });
        save->click();
        QTRY_VERIFY(QFileInfo::exists(path));
        QCOMPARE(QImageReader::imageFormat(path), QByteArrayLiteral("jpeg"));
        QVERIFY(!QFileInfo::exists(temp_.filePath(QStringLiteral("collage-export.bmp"))));
        QCOMPARE(ImageIO::read(path).size(), QSize(640, 400));
        QCOMPARE(ImageIO::read(path).pixelColor(0, 0), QColor(Qt::white));
        const int movedX = x->value();
        auto* listViewport = layers->viewport();
        const QPoint layerStart(18, layers->visualItemRect(layers->item(1)).center().y());
        const QPoint layerEnd(18, layers->visualItemRect(layers->item(0)).top() + 1);
        QTest::mousePress(listViewport, Qt::LeftButton, {}, layerStart);
        QTest::mouseMove(listViewport, layerEnd);
        QTest::mouseRelease(listViewport, Qt::LeftButton, {}, layerEnd);
        QCOMPARE(layers->item(0)->text(), QFileInfo(redPath).fileName());
        QTest::mouseClick(listViewport, Qt::LeftButton, {}, layers->visualItemRect(layers->item(1)).center());
        QCOMPARE(x->value(), movedX);

        QTest::mouseClick(mode, Qt::LeftButton, {}, mode->tabRect(0).center());
        QVERIFY(!collage->isVisible());
        for (auto* button : editor_->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("复制")) button->click();
        }
        QCOMPARE(QApplication::clipboard()->image(), single);
        mode->setCurrentIndex(1);
        QCOMPARE(layers->count(), 2);
        QCOMPARE(x->value(), movedX);

        QImage yellow(160, 260, QImage::Format_RGB32);
        yellow.fill(Qt::yellow);
        const auto replacementPath = temp_.filePath(QStringLiteral("替换.png"));
        QVERIFY(ImageIO::writePng(replacementPath, yellow));
        QMimeData replacement;
        replacement.setUrls({QUrl::fromLocalFile(replacementPath)});
        const auto onBlue = from + QPoint(17, 6);
        const auto replaceAt = canvas->mapTo(collage, onBlue);
        QDragEnterEvent replaceEnter(replaceAt, Qt::CopyAction, &replacement, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(collage, &replaceEnter);
        QDropEvent replaceDrop(replaceAt, Qt::CopyAction, &replacement, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(collage, &replaceDrop);
        QVERIFY(replaceDrop.isAccepted());
        QTRY_COMPARE(layers->item(1)->text(), QFileInfo(replacementPath).fileName());
        QCOMPARE(layers->count(), 2);
        QCOMPARE(x->value(), movedX);
        copy->click();
        const auto replaced = clipboardImage();
        QCOMPARE(replaced.pixelColor(mapping.inverted().map(QPointF(onBlue)).toPoint()), QColor(Qt::yellow));
        auto* undo = collage->findChild<QPushButton*>(QStringLiteral("collageUndo"));
        auto* redo = collage->findChild<QPushButton*>(QStringLiteral("collageRedo"));
        QVERIFY(undo && redo);
        undo->click();
        QCOMPARE(layers->item(1)->text(), QFileInfo(bluePath).fileName());
        redo->click();
        QCOMPARE(layers->item(1)->text(), QFileInfo(replacementPath).fileName());

        const auto top = mapping.map(QPointF(3, 3)).toPoint();
        const auto bottom = mapping.map(QPointF(637, 397)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, {}, top);
        QTest::mouseMove(canvas, bottom);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, bottom);
        QCOMPARE(layers->selectedItems().size(), 2);
        for (auto* button : collage->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("竖排")) button->click();
        }
        copy->click();
        const auto vertical = clipboardImage();
        QVERIFY(vertical != replaced);
        editor_->activateWindow();
        QTRY_VERIFY(editor_->isActiveWindow());
        const auto undoKey = QKeySequence(QKeySequence::Undo)[0];
        QTest::keyClick(canvas, undoKey.key(), undoKey.keyboardModifiers());
        copy->click();
        QCOMPARE(clipboardImage(), replaced);
        const auto redoKey = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(canvas, redoKey.key(), redoKey.keyboardModifiers());
        copy->click();
        QCOMPARE(clipboardImage(), vertical);

        auto* swap = collage->findChild<QPushButton*>(QStringLiteral("collageSwapDimensions"));
        QVERIFY(swap);
        swap->click();
        QCOMPARE(width->value(), 400);
        QCOMPARE(height->value(), 640);
        copy->click();
        QCOMPARE(clipboardImage().size(), QSize(400, 640));
        undo->click();
        copy->click();
        QCOMPARE(clipboardImage(), vertical);

        const auto fitted = canvas->grab().toImage();
        const auto center = canvas->rect().center();
        QWheelEvent wheel(center, canvas->mapToGlobal(center), {}, QPoint(0, 240), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        QVERIFY(canvas->grab().toImage() != fitted);
        copy->click();
        QCOMPARE(clipboardImage(), vertical);
        auto* fit = collage->findChild<QPushButton*>(QStringLiteral("collageFitView"));
        fit->click();
        QCOMPARE(canvas->grab().toImage(), fitted);
        QTest::mousePress(canvas, Qt::MiddleButton, {}, center);
        QTest::mouseMove(canvas, center + QPoint(32, 21));
        QTest::mouseRelease(canvas, Qt::MiddleButton, {}, center + QPoint(32, 21));
        QVERIFY(canvas->grab().toImage() != fitted);
        fit->click();
        QCOMPARE(canvas->grab().toImage(), fitted);

        QTest::mouseClick(mode, Qt::LeftButton, {}, mode->tabRect(2).center());
        auto* merge = editor_->findChild<QWidget*>(QStringLiteral("documentMergePage"));
        auto* documentSave = editor_->findChild<QPushButton*>(QStringLiteral("documentMergeSave"));
        QVERIFY(merge && merge->isVisible() && !collage->isVisible());
        QVERIFY(documentSave && !documentSave->isEnabled());
        const auto saveKey = QKeySequence(QKeySequence::Save)[0];
        QTest::keyClick(merge, saveKey.key(), saveKey.keyboardModifiers());
        QVERIFY(!editor_->findChild<QFileDialog*>());
        mode->setCurrentIndex(1);
        QVERIFY(layers->isVisible());
        QCOMPARE(layers->count(), 2);
        copy->click();
        QCOMPARE(clipboardImage(), vertical);
    }

    void importsReordersAndExportsMergedDocuments()
    {
        QTemporaryDir input;
        QVERIFY(input.isValid());
        QStringList paths;
        for (int i = 0; i < 7; ++i) {
            const auto path = input.filePath(QStringLiteral("第%1张.png").arg(i + 1));
            QImage image(QSize(120 + i * 10, 160 - i * 5), QImage::Format_RGB32);
            image.fill(QColor::fromHsv(35 * i, 220, 220));
            QVERIFY(ImageIO::writePng(path, image));
            paths.append(path);
        }
        showImageEditor();
        editor_ = imageEditor();
        auto* mode = editor_->findChild<QTabBar*>(QStringLiteral("imageEditorMode"));
        QTest::mouseClick(mode, Qt::LeftButton, {}, mode->tabRect(2).center());
        auto* merge = editor_->findChild<QWidget*>(QStringLiteral("documentMergePage"));
        auto* pages = merge->findChild<QListWidget*>(QStringLiteral("documentMergePages"));
        auto* add = merge->findChild<QPushButton*>(QStringLiteral("documentMergeAdd"));
        auto* remove = merge->findChild<QPushButton*>(QStringLiteral("documentMergeRemove"));
        auto* save = merge->findChild<QPushButton*>(QStringLiteral("documentMergeSave"));
        auto* format = merge->findChild<QComboBox*>(QStringLiteral("documentMergeFormat"));
        auto* status = merge->findChild<QLabel*>(QStringLiteral("documentMergeStatus"));
        QVERIFY(merge->isVisible() && !save->isEnabled());
        add->click();
        auto* picker = merge->findChild<QFileDialog*>();
        QVERIFY(picker && picker->fileMode() == QFileDialog::ExistingFiles);
        picker->selectFile(paths.first());
        QVERIFY(QMetaObject::invokeMethod(picker, "accept"));
        QTRY_COMPARE(pages->count(), 1);

        QMimeData mime;
        QList<QUrl> urls;
        for (const auto& path : paths.sliced(1)) urls.append(QUrl::fromLocalFile(path));
        urls.append(QUrl::fromLocalFile(input.filePath("missing.png")));
        mime.setUrls(urls);
        const QPoint position = merge->rect().center();
        QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(merge, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(merge, &drop);
        QVERIFY(drop.isAccepted());
        QTRY_COMPARE(pages->count(), paths.size());
        QVERIFY(status->text().contains(QStringLiteral("1 张无法读取")));
        QVERIFY(save->isEnabled());
        pages->scrollToTop();
        QTRY_VERIFY(!pages->visualItemRect(pages->item(5)).isEmpty());
        const auto from = pages->visualItemRect(pages->item(5)).center();
        const auto first = pages->visualItemRect(pages->item(0));
        QVERIFY(from.y() > first.center().y());
        const QPoint beforeFirst(first.left() + 3, first.center().y());
        QTest::mousePress(pages->viewport(), Qt::LeftButton, {}, from);
        QTest::mouseMove(pages->viewport(), beforeFirst);
        QTest::mouseRelease(pages->viewport(), Qt::LeftButton, {}, beforeFirst);
        QCOMPARE(pages->item(0)->data(Qt::UserRole).toString(), paths.at(5));
        QVERIFY(pages->item(0)->text().startsWith(QStringLiteral("1 ·")));
        pages->setCurrentRow(6);
        remove->click();
        QCOMPARE(pages->count(), 6);
        mode->setCurrentIndex(1);
        mode->setCurrentIndex(2);
        QCOMPARE(pages->item(0)->data(Qt::UserRole).toString(), paths.at(5));

        const QStringList suffixes{QStringLiteral("pdf"), QStringLiteral("pptx")};
        for (int index = 0; index < suffixes.size(); ++index) {
            const auto suffix = suffixes[index];
            format->setCurrentIndex(index);
            if (index == 0) save->click();
            else {
                editor_->activateWindow();
                QTRY_VERIFY(editor_->isActiveWindow());
                const auto key = QKeySequence(QKeySequence::Save)[0];
                QTest::keyClick(pages, key.key(), key.keyboardModifiers());
            }
            auto* dialog = merge->findChild<QFileDialog*>();
            QVERIFY(dialog && dialog->defaultSuffix() == suffix);
            const auto path = input.filePath(QStringLiteral("文档 成品.") + suffix);
            dialog->selectFile(path);
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
            QTRY_VERIFY(QFileInfo::exists(path));
            QFile output(path);
            QVERIFY(output.open(QIODevice::ReadOnly));
            QVERIFY(output.read(5).startsWith(index == 0 ? "%PDF-" : "PK\x03\x04"));
            QTRY_COMPARE(status->text(), QStringLiteral("文档已导出。"));
        }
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

        clickTool(QStringLiteral("保存图片"));
        auto* dialog = saveDialog();
        QVERIFY(dialog);
        dialog->reject();
        QVERIFY(overlay_->isVisible());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);

        clickTool(QStringLiteral("保存图片"));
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
        clickTool(QStringLiteral("保存图片"));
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

    void savesSelectedFormatAndConfirmsOverwriteAgainstTheFinalName()
    {
        const auto screenshot = temp_.filePath(QStringLiteral("selected-screenshot.jpg"));
        QFile existing(screenshot);
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("existing"), 8);
        existing.close();

        startCapture({});
        overlay_->selectRegion(QRectF(30, 40, 110, 90));
        clickTool(QStringLiteral("保存图片"));
        auto* dialog = saveDialog();
        QVERIFY(dialog);
        dialog->setDirectory(temp_.path());
        dialog->selectNameFilter(dialog->nameFilters().at(1));
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QStringLiteral("selected-screenshot.png"));
        bool prompted = false;
        QTimer::singleShot(0, dialog, [&] {
            auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (prompt && prompt->button(QMessageBox::No)) {
                prompted = true;
                prompt->button(QMessageBox::No)->click();
            }
        });
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QVERIFY(prompted);
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArrayLiteral("existing"));
        existing.close();
        QVERIFY(existing.remove());
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QImageReader::imageFormat(screenshot), QByteArrayLiteral("jpeg"));
        QVERIFY(!QFileInfo::exists(temp_.filePath(QStringLiteral("selected-screenshot.png"))));

        QImage source(110, 90, QImage::Format_RGB32);
        source.fill(Qt::white);
        showImageEditor(source);
        editor_ = imageEditor();
        QVERIFY(editor_);
        clickEditorButton(QStringLiteral("保存"));
        dialog = editor_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        dialog->setDirectory(temp_.path());
        dialog->selectNameFilter(dialog->nameFilters().at(1));
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QStringLiteral("selected-editor"));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QCOMPARE(QImageReader::imageFormat(temp_.filePath(QStringLiteral("selected-editor.jpg"))), QByteArrayLiteral("jpeg"));
        QVERIFY(!QFileInfo::exists(temp_.filePath(QStringLiteral("selected-editor.png"))));
    }

    void exportsIdenticalRetinaPixelsFromOverlayAndEditor()
    {
        CapturePreferences preferences;
        preferences.screenshotCornerRadius = 12;
        QVERIFY(preferences.save());
        const QRectF region(30, 40, 110, 90);

        startCapture(preferences, {}, 2);
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("保存图片"));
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
            QPointer<QWidget> session = showLongCapture(themes_, region);
            QVERIFY(session);
            auto* automatic = session->findChild<QToolButton*>(QStringLiteral("longCaptureAutomatic"));
            auto* sampling = session->findChild<QToolButton*>(QStringLiteral("longCaptureSampling"));
            auto* finish = session->findChild<QToolButton*>(QStringLiteral("longCaptureFinish"));
            QVERIFY(automatic && sampling && finish);
            QCursor::setPos(region.center());
            automatic->click();
            sampling->click();
            QTRY_VERIFY(!automatic->isChecked());
            QCOMPARE(scrollOffset, 600);
            finish->click();
            QTRY_VERIFY(session.isNull());
            auto* review = windowNamed(QStringLiteral("longCaptureReview"));
            QVERIFY(review);
            auto* edit = review->findChild<QPushButton*>(QStringLiteral("longReviewEditor"));
            QVERIFY(edit);
            edit->click();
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
        QCOMPARE(annotated.pixelColor(ink), defaultAnnotationColor);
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
        QCOMPARE(saved.pixelColor(ink), defaultAnnotationColor);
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
        SettingsWindow settings(themes_, clipboardHistory_, preferences, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        settings.show();
        settings.selectTranslationSettings();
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

    void appliesFileOutputSettingsToTheScreenshotSaveDialog()
    {
        using Kind = CaptureOutputKind;
        const auto shots = temp_.filePath(QStringLiteral("output-shots"));
        const auto videos = temp_.filePath(QStringLiteral("output-videos"));
        QVERIFY(QDir().mkpath(shots) && QDir().mkpath(videos));
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("功能设置")) button->click();
        }
        window.findChild<QTabBar*>(QStringLiteral("featureTabs"))->setCurrentIndex(2);
        const auto setText = [&window](const QString& name, const QString& value) {
            auto* field = window.findChild<QLineEdit*>(name);
            QVERIFY(field && field->isVisible());
            field->setText(value);
            QVERIFY(QMetaObject::invokeMethod(field, "editingFinished"));
        };
        setText(QStringLiteral("screenshotOutputDirectory"), shots);
        setText(QStringLiteral("screenshotOutputTemplate"), QStringLiteral("截图输出"));
        setText(QStringLiteral("recordingOutputDirectory"), videos);
        setText(QStringLiteral("recordingOutputTemplate"), QStringLiteral("录屏输出"));
        auto* shotRetention = window.findChild<QComboBox*>(QStringLiteral("screenshotOutputRetention"));
        auto* videoRetention = window.findChild<QComboBox*>(QStringLiteral("recordingOutputRetention"));
        QVERIFY(shotRetention && videoRetention);
        shotRetention->setCurrentIndex(shotRetention->findData(7));
        videoRetention->setCurrentIndex(videoRetention->findData(30));
        const auto prefs = CapturePreferences::load();
        QCOMPARE(prefs.output(Kind::Screenshot), (CaptureOutputSettings{shots, QStringLiteral("截图输出"), 7}));
        QCOMPARE(prefs.output(Kind::Recording), (CaptureOutputSettings{videos, QStringLiteral("录屏输出"), 30}));

        startCapture(prefs);
        overlay_->selectRegion(QRectF(100, 100, 80, 60));
        clickTool(QStringLiteral("保存图片"));
        auto* dialog = overlay_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        const auto target = QDir(shots).filePath(QStringLiteral("截图输出.png"));
        QCOMPARE(dialog->directory().absolutePath(), shots);
        QCOMPARE(dialog->selectedFiles(), QStringList{target});
        QMetaObject::invokeMethod(dialog, "accept");
        QTRY_VERIFY(overlay_.isNull());
        QVERIFY(QFileInfo::exists(target));
        QCOMPARE(savedCaptures().first().path, target);
    }

    void appliesNewSettingsAndKeepsTheToolbarPreviewInSync()
    {
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        const auto navigate = [&window](const QString& name) {
            for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
                if (button->text() == name) button->click();
            }
        };
        navigate(QStringLiteral("功能设置"));
        auto* finish = window.findChild<QComboBox*>(QStringLiteral("captureFinishAction"));
        auto* wheel = window.findChild<QComboBox*>(QStringLiteral("pinWheelAction"));
        auto* doubleClick = window.findChild<QComboBox*>(QStringLiteral("pinDoubleClick"));
        QVERIFY(finish && wheel && doubleClick);
        finish->setCurrentIndex(1);
        wheel->setCurrentIndex(2);
        doubleClick->setCurrentIndex(1);
        QCOMPARE(CapturePreferences::load().finishAction, CapturePreferences::FinishAction::SaveCopyImage);
        QCOMPARE(CapturePreferences::load().pinWheel, CapturePreferences::PinWheel::Opacity);
        QVERIFY(CapturePreferences::load().pinCloseOnDoubleClick);
        auto* reset = window.findChild<QPushButton*>(QStringLiteral("resetFeatureTab"));
        QVERIFY(reset->isEnabled());
        reset->click();
        QVERIFY(!reset->isEnabled());
        QCOMPARE(wheel->currentIndex(), 0);
        QCOMPARE(doubleClick->currentIndex(), 0);

        navigate(QStringLiteral("外观设置"));
        auto* size = window.findChild<QComboBox*>(QStringLiteral("toolbarSize"));
        size->setCurrentIndex(2);
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("toolbarThemeChoice"))) {
            if (button->property("themeIndex").toInt() == int(CaptureToolbar::Theme::Dark)) button->click();
        }
        auto* show = window.findChild<QPushButton*>(QStringLiteral("previewToolbarAppearance"));
        show->click();
        auto* preview = window.findChild<QDialog*>(QStringLiteral("toolbarPreviewDialog"));
        QVERIFY(preview && preview->isVisible());
        const auto buttons = preview->findChildren<QToolButton*>();
        QVERIFY(!buttons.isEmpty());
        QCOMPARE(buttons.first()->height(), 40);
        QCOMPARE(themes_.toolbarAppearance().theme, CaptureToolbar::Theme::Dark);
        QCOMPARE(CapturePreferences::load().toolbarAppearance.size, 2);
        window.findChild<QPushButton*>(QStringLiteral("resetToolbarLayout"))->click();
        QCoreApplication::processEvents();
        QCOMPARE(size->currentIndex(), 1);
        QCOMPARE(buttons.first()->height(), 34);
        QCOMPARE(themes_.toolbarAppearance(), CaptureToolbar::Appearance{});
        preview->close();
    }

    void rollsBackASettingWhenPersistenceFails()
    {
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{QStringLiteral("保存失败")};
        }, [](ActionId) {}, [](bool) {});
        auto* wheel = window.findChild<QComboBox*>(QStringLiteral("pinWheelAction"));
        wheel->setCurrentIndex(2);
        QCOMPARE(wheel->currentIndex(), 0);
        QCOMPARE(CapturePreferences::load().pinWheel, CapturePreferences::PinWheel::Zoom);
    }

    void usesConfiguredPinAppearanceWheelAndDoubleClick()
    {
        CapturePreferences preferences;
        preferences.pinBorderColor = Qt::red;
        preferences.pinBorderWidth = 4;
        preferences.pinWheel = CapturePreferences::PinWheel::Opacity;
        preferences.pinCloseOnDoubleClick = true;
        QVERIFY(preferences.save());
        QImage image(180, 100, QImage::Format_RGB32);
        image.fill(Qt::white);
        showPinnedImage(image, QRectF(20, 20, 180, 100));
        QPointer<QWidget> pin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(pin);
        auto* picture = pin->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QCOMPARE(picture->grab().toImage().pixelColor(90, 1), QColor(Qt::red));
        const auto geometry = pin->geometry();
        const auto at = picture->rect().center();
        QWheelEvent event(at, picture->mapToGlobal(at), {}, QPoint(0, -120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(picture, &event);
        QVERIFY(pin->windowOpacity() < 1.0);
        QCOMPARE(pin->geometry(), geometry);
        QTest::mouseDClick(picture, Qt::LeftButton, {}, at);
        QTRY_VERIFY(pin.isNull());
    }

    void restoresOnlyTheActiveFeatureTab_data()
    {
        QTest::addColumn<int>("tab");
        QTest::newRow("basic") << 0;
        QTest::newRow("recording") << 1;
        QTest::newRow("output") << 2;
        QTest::newRow("recognition") << 3;
        QTest::newRow("other") << 4;
    }

    void restoresOnlyTheActiveFeatureTab()
    {
        QFETCH(int, tab);
        using Provider = TranslationService::Provider;
        const CapturePreferences defaults;
        CapturePreferences custom;
        custom.snapToWindows = false;
        custom.snapToElements = false;
        custom.whiteboard = true;
        custom.finishAction = CapturePreferences::FinishAction::SaveCopyImage;
        custom.pinWheel = CapturePreferences::PinWheel::Opacity;
        custom.pinAutoFit = false;
        custom.pinCloseOnDoubleClick = true;
        custom.recordingFormat = RecordingFormat::Gif;
        custom.recordSystemAudio = true;
        custom.recordMicrophone = true;
        custom.ocrReflow = true;
        custom.quickTranslateNewSession = true;
        custom.historyHoverPreview = false;
        custom.featureTips = false;
        custom.recordFramesPerSecond = 9;
        custom.copyAutomatically = true;
        custom.recordHistory = false;
        custom.screenshotCornerRadius = 12;
        custom.ocrEngine = OcrEngine::Tesseract;
        custom.toolbarAlignment = CapturePreferences::ToolbarAlignment::Right;
        custom.theme = Qt::ColorScheme::Dark;
        custom.output(CaptureOutputKind::Screenshot) = {temp_.path(), QStringLiteral("shot"), 7};
        custom.output(CaptureOutputKind::Recording) = {temp_.path(), QStringLiteral("video"), 30};
        QVERIFY(custom.save());
        const TranslationService::Settings translationDefaults;
        TranslationService::Settings translation;
        translation.endpoint = QStringLiteral("https://example.com/translate");
        translation.provider = Provider::LibreTranslate;
        translation.screenshotSource = QStringLiteral("en");
        translation.target = QStringLiteral("ja");
        translation.quickSource = QStringLiteral("en");
        translation.quickTarget = QStringLiteral("ja");
        QVERIFY(TranslationService::saveSettings(translation));
        QVERIFY(saveTranslationKey(translation.endpoint, QStringLiteral("fixture-key")));

        SettingsWindow window(themes_, clipboardHistory_, custom, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("功能设置")) button->click();
        }
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("featureTabs"));
        auto* reset = window.findChild<QPushButton*>(QStringLiteral("resetFeatureTab"));
        QVERIFY(tabs && tabs->isVisible() && reset && reset->isVisible());
        const QStringList titles{QStringLiteral("基本功能"), QStringLiteral("视频录制"), QStringLiteral("文件输出"),
                                 QStringLiteral("识别模型"), QStringLiteral("其他功能")};
        QCOMPARE(tabs->count(), titles.size());
        QCOMPARE(tabs->elideMode(), Qt::ElideNone);
        for (int index = 0; index < titles.size(); ++index) QCOMPARE(tabs->tabText(index), titles.at(index));
        QCOMPARE(tabs->currentIndex(), 0);
        tabs->setCurrentIndex(tab);

        auto* options = window.findChild<QWidget*>(QStringLiteral("customTranslationOptions"));
        auto* service = window.findChild<QComboBox*>(QStringLiteral("translationProvider"));
        QVERIFY(options && service);
        if (tab == 3) {
            QVERIFY(options->isVisible());
            QCOMPARE(service->currentData().toInt(), int(Provider::LibreTranslate));
            service->setCurrentIndex(service->findData(int(Provider::Online)));
            QVERIFY(!options->isVisible());
            service->setCurrentIndex(service->findData(int(Provider::LibreTranslate)));
            QVERIFY(options->isVisible());
        }
        reset->click();
        QCOMPARE(tabs->currentIndex(), tab);
        QVERIFY(!options->isVisible());

        const auto actual = CapturePreferences::load();
        QCOMPARE(actual.snapToWindows, tab == 0 ? defaults.snapToWindows : custom.snapToWindows);
        QCOMPARE(actual.snapToElements, tab == 0 ? defaults.snapToElements : custom.snapToElements);
        QCOMPARE(actual.whiteboard, tab == 0 ? defaults.whiteboard : custom.whiteboard);
        QCOMPARE(actual.finishAction, tab == 0 ? defaults.finishAction : custom.finishAction);
        QCOMPARE(actual.pinWheel, tab == 0 ? defaults.pinWheel : custom.pinWheel);
        QCOMPARE(actual.pinAutoFit, tab == 0 ? defaults.pinAutoFit : custom.pinAutoFit);
        QCOMPARE(actual.pinCloseOnDoubleClick, tab == 0 ? defaults.pinCloseOnDoubleClick : custom.pinCloseOnDoubleClick);
        QCOMPARE(actual.recordingFormat, tab == 1 ? defaults.recordingFormat : custom.recordingFormat);
        QCOMPARE(actual.recordSystemAudio, tab == 1 ? defaults.recordSystemAudio : custom.recordSystemAudio);
        QCOMPARE(actual.recordMicrophone, tab == 1 ? defaults.recordMicrophone : custom.recordMicrophone);
        QCOMPARE(actual.ocrReflow, tab == 3 ? defaults.ocrReflow : custom.ocrReflow);
        QCOMPARE(actual.quickTranslateNewSession, tab == 3 ? defaults.quickTranslateNewSession : custom.quickTranslateNewSession);
        QCOMPARE(actual.historyHoverPreview, tab == 4 ? defaults.historyHoverPreview : custom.historyHoverPreview);
        QCOMPARE(actual.featureTips, tab == 4 ? defaults.featureTips : custom.featureTips);
        QCOMPARE(actual.recordFramesPerSecond, tab == 1 ? defaults.recordFramesPerSecond : custom.recordFramesPerSecond);
        QCOMPARE(actual.copyAutomatically, tab == 2 ? defaults.copyAutomatically : custom.copyAutomatically);
        QCOMPARE(actual.recordHistory, tab == 2 ? defaults.recordHistory : custom.recordHistory);
        QCOMPARE(actual.screenshotCornerRadius, tab == 2 ? defaults.screenshotCornerRadius : custom.screenshotCornerRadius);
        QCOMPARE(actual.fileOutput, tab == 2 ? defaults.fileOutput : custom.fileOutput);
        QCOMPARE(actual.ocrEngine, tab == 3 ? defaults.ocrEngine : custom.ocrEngine);
        QCOMPARE(actual.toolbarAlignment, tab == 4 ? defaults.toolbarAlignment : custom.toolbarAlignment);
        QCOMPARE(actual.theme, custom.theme);
        const auto saved = TranslationService::loadSettings();
        const auto& expected = tab == 3 ? translationDefaults : translation;
        QCOMPARE(saved.provider, expected.provider);
        QCOMPARE(saved.screenshotSource, expected.screenshotSource);
        QCOMPARE(saved.target, expected.target);
        QCOMPARE(saved.quickSource, expected.quickSource);
        QCOMPARE(saved.quickTarget, expected.quickTarget);
        QCOMPARE(saved.endpoint, translation.endpoint);
        QCOMPARE(loadTranslationKey(saved.endpoint), QStringLiteral("fixture-key"));
    }

    void featureTabsFillHeaderAndDropdownShowsCurrentChoice()
    {
        using Provider = TranslationService::Provider;
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectTranslationSettings();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("featureTabs"));
        auto* reset = window.findChild<QPushButton*>(QStringLiteral("resetFeatureTab"));
        QVERIFY(tabs && reset);
        for (int width : {930, window.minimumWidth()}) {
            window.resize(width, 556);
            QCoreApplication::processEvents();
            QCOMPARE(tabs->tabRect(0).left(), 0);
            QCOMPARE(tabs->tabRect(tabs->count() - 1).right(), tabs->width() - 1);
            for (int index = 1; index < tabs->count(); ++index) {
                QVERIFY(qAbs(tabs->tabRect(index).width() - tabs->tabRect(0).width()) <= 1);
            }
            const int gap = reset->mapTo(&window, QPoint()).x() - tabs->mapTo(&window, QPoint(tabs->width(), 0)).x();
            QVERIFY(gap > 0 && gap <= 16);
        }

        auto* provider = window.findChild<QComboBox*>(QStringLiteral("translationProvider"));
        QVERIFY(provider);
        auto* popup = provider->findChild<QMenu*>(QStringLiteral("settingsComboPopup"));
        QVERIFY(popup);
        QTest::mouseClick(provider, Qt::LeftButton);
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->width(), provider->width());
        QCOMPARE(popup->actions().size(), 3);
        QVERIFY(popup->rect().contains(popup->actionGeometry(popup->actions().last())));
        auto* current = popup->findChild<QPushButton*>(QStringLiteral("settingsComboPopupCurrent"));
        QVERIFY(current);
        QCOMPARE(current->accessibleName(), provider->currentText());
        QVERIFY(popup->actions().last()->text() != provider->currentText());
        QTest::keyClick(popup, Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
        QCOMPARE(provider->currentData().toInt(), int(Provider::Online));

        provider->showPopup();
        QTRY_VERIFY(popup->isVisible());
        QTest::mouseClick(popup, Qt::LeftButton, {}, popup->actionGeometry(popup->actions().at(1)).center());
        QTRY_VERIFY(!popup->isVisible());
        QCOMPARE(provider->currentData().toInt(), int(Provider::LibreTranslate));
        QVERIFY(window.findChild<QWidget*>(QStringLiteral("customTranslationOptions"))->isVisible());

        provider->showPopup();
        current = popup->findChild<QPushButton*>(QStringLiteral("settingsComboPopupCurrent"));
        QVERIFY(current);
        QCOMPARE(current->accessibleName(), provider->currentText());
        QTest::mouseClick(current, Qt::LeftButton);
        QTRY_VERIFY(!popup->isVisible());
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
        auto* shadow = overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowToggle"));
        QTest::mouseClick(shadow, Qt::LeftButton);
        QVERIFY(shadow->isChecked());
        clickTool(button);
        QVERIFY(dispatched);
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), remembersSelection ? region : QRectF());
        QVERIFY(savedCaptures().isEmpty());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
        QTRY_VERIFY(overlay_.isNull());
    }

    void quickTranslationOpensInlineAndSendsOnEnter()
    {
        using Provider = TranslationService::Provider;
        const auto result = QStringLiteral("こんにちは！");
        TranslationFixture server(result);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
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
    }

    void testsAndSavesTheOpenAiConfiguration()
    {
        const QJsonObject message{{QStringLiteral("content"), QStringLiteral("你好，世界！")}};
        const QJsonObject choice{{QStringLiteral("message"), message}};
        TranslationFixture server(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}}, false,
                                  TranslationFixture::Format::OpenAI);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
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
        auto* preview = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrOriginal"));
        QVERIFY(preview && preview->isVisible() && layer->isVisible());
        const auto comparison = preview->grab().toImage();
        QCOMPARE(comparison.pixelColor(comparison.rect().center()), original.pixelColor(0, 0));
        const auto previewPos = preview->pos();
        const auto handle = preview->rect().center();
        drag(preview, handle, handle + QPoint(12, 9));
        QCOMPARE(preview->pos(), previewPos + QPoint(12, 9));
        compare->click();
        QTRY_VERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrOriginal")));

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
        view->findChild<QPushButton*>(QStringLiteral("compareCaptureOcr"))->click();
        const QPointer<QWidget> preview = overlay_->findChild<QWidget*>(QStringLiteral("captureOcrOriginal"));
        QVERIFY(preview && preview->isVisible() && editor->isVisible());
        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_VERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("captureOcrView")) && !preview);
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

    void drawsAndPreviewsFreehandMosaicWithThreeBrushWidths()
    {
        startCapture();
        overlay_->selectRegion(QRectF(80, 80, 300, 250));
        clickTool(QStringLiteral("马赛克"));
        auto* options = overlay_->findChild<QFrame*>(QStringLiteral("annotationOptions"));
        QVERIFY(options && options->isVisible());
        auto* thin = options->findChild<QToolButton*>(QStringLiteral("mosaicBrushThin"));
        auto* medium = options->findChild<QToolButton*>(QStringLiteral("mosaicBrushMedium"));
        auto* thick = options->findChild<QToolButton*>(QStringLiteral("mosaicBrushThick"));
        QVERIFY(thin && thin->isVisible() && medium && medium->isChecked() && thick && thick->isVisible());
        QVERIFY(!options->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"))->isVisible());
        thick->click();
        const auto presets = options->findChildren<QToolButton*>(QStringLiteral("mosaicBrushThick"));
        QVERIFY(std::ranges::any_of(presets, [](auto* button) { return button->isVisible() && button->isChecked(); }));

        const QPoint first(126, 136), turn(214, 136), last(214, 226);
        QTest::mousePress(overlay_, Qt::LeftButton, {}, first);
        QMouseEvent move(QEvent::MouseMove, turn, overlay_->mapToGlobal(turn),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(overlay_, &move);
        const auto preview = overlay_->grab();
        const auto shaded = preview.toImage().pixelColor(QPoint(150, 136) * preview.devicePixelRatio());
        QVERIFY(shaded != Qt::white && shaded != Qt::black);
        QTest::mouseRelease(overlay_, Qt::LeftButton, {}, last);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        const auto result = clipboardImage();
        QCOMPARE(result.pixelColor(70, 56), shaded);
        const auto endStroke = result.pixelColor(134, 120);
        QVERIFY(endStroke != Qt::white && endStroke != Qt::black);
        QCOMPARE(result.pixelColor(80, 100), QColor(Qt::black));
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

    void keepsAnnotatedSelectionInPlaceUntilReselected()
    {
        startCapture();
        drag(overlay_, QPoint(80, 80), QPoint(380, 330));
        clickTool(QStringLiteral("编号"));
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(160, 160));
        clickTool(QStringLiteral("编号"));
        const auto* origin = overlay_->findChild<QLabel*>(QStringLiteral("captureSelectionOrigin"));
        QVERIFY(origin);
        const auto original = origin->text();
        drag(overlay_, QPoint(220, 220), QPoint(230, 230));
        QCOMPARE(origin->text(), original);
        auto* undo = toolButton(QStringLiteral("撤销"));
        QVERIFY(undo && undo->isEnabled());
        drag(overlay_, QPoint(50, 50), QPoint(280, 280));
        QVERIFY(!undo->isEnabled());
    }

    void movesResizesDeletesAndRedoesExistingScreenshotMarks()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRect region(80, 80, 300, 250);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("矩形"));
        drag(overlay_, QPoint(120, 120), QPoint(170, 160));
        drag(overlay_, QPoint(144, 120), QPoint(204, 146));
        drag(overlay_, QPoint(230, 186), QPoint(249, 214));
        clickTool(QStringLiteral("矩形"));
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(210, 146));
        QTest::keyClick(overlay_, Qt::Key_Right, Qt::ShiftModifier);
        const auto topStroke = [&] {
            const auto preview = overlay_->grab();
            return preview.toImage().pixelColor(QPoint(240, 146) * preview.devicePixelRatio());
        };
        QTest::keyClick(overlay_, Qt::Key_Delete);
        QCOMPARE(topStroke(), QColor(Qt::white));
        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(topStroke(), defaultAnnotationColor);
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(topStroke(), QColor(Qt::white));
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(220, 146));
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.begin(AnnotationTool::Rectangle, {190, 146});
        expected.end({259, 214}, image);
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void boxesGroupsRotatesAndReplaysMarksBeforeCopying()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRect region(70, 65, 420, 340);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        const std::array marks{QRectF(115, 140, 60, 38), QRectF(240, 140, 60, 38), QRectF(350, 225, 52, 40)};
        clickTool(QStringLiteral("矩形"));
        for (const auto& mark : marks) drag(overlay_, mark.topLeft().toPoint(), mark.bottomRight().toPoint());
        clickTool(QStringLiteral("矩形"));

        auto* group = overlay_->findChild<QToolButton*>(QStringLiteral("annotationGroup"));
        drag(overlay_, QPoint(105, 112), QPoint(311, 190));
        QVERIFY(group && group->isVisible());
        QCOMPARE(group->text(), QStringLiteral("编组"));
        QTest::mouseClick(group, Qt::LeftButton);
        QCOMPARE(group->text(), QStringLiteral("取消编组"));
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(!group->isVisible() && overlay_->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(145, 140));
        QVERIFY(group->isVisible());
        QCOMPARE(group->text(), QStringLiteral("取消编组"));

        const QPoint handle(208, 115);
        const QPoint destination(252, 159);
        QTest::mouseMove(overlay_, handle);
        QCOMPARE(overlay_->cursor().shape(), Qt::OpenHandCursor);
        const auto rotate = [&](bool cancel) {
            QTest::mousePress(overlay_, Qt::LeftButton, Qt::ShiftModifier, handle);
            QTest::mouseMove(overlay_, destination);
            if (cancel) QTest::keyClick(overlay_, Qt::Key_Escape);
            QTest::mouseRelease(overlay_, Qt::LeftButton, Qt::ShiftModifier, destination);
        };
        const auto colorAt = [&](QPoint point) {
            const auto preview = overlay_->grab();
            return preview.toImage().pixelColor(point * preview.devicePixelRatio());
        };
        rotate(true);
        QCOMPARE(colorAt({145, 140}), defaultAnnotationColor);
        QVERIFY(!group->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(145, 140));
        rotate(false);
        QCOMPARE(colorAt({145, 140}), QColor(Qt::white));
        QCOMPARE(colorAt({227, 97}), defaultAnnotationColor);

        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(colorAt({145, 140}), defaultAnnotationColor);
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(group->text(), QStringLiteral("编组"));
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(group->text(), QStringLiteral("取消编组"));
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(colorAt({227, 97}), defaultAnnotationColor);
        QTest::mouseClick(group, Qt::LeftButton);
        QCOMPARE(group->text(), QStringLiteral("编组"));
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(227, 97));
        QVERIFY(!group->isVisible());
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QVERIFY(group->isVisible());
        QCOMPARE(group->text(), QStringLiteral("取消编组"));
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        for (const auto& mark : marks) {
            expected.begin(AnnotationTool::Rectangle, mark.topLeft());
            expected.end(mark.bottomRight(), image);
        }
        const auto pivot = marks[0].united(marks[1]).center();
        QTransform turn;
        turn.translate(pivot.x(), pivot.y()).rotate(90).translate(-pivot.x(), -pivot.y());
        expected.beginEdit(QList<qsizetype>{0, 1});
        expected.transformEdit(turn, image);
        expected.finishEdit();
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void resizesNewAndReselectedScreenshotArrows()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRect region(80, 80, 460, 295);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("箭头"));
        auto* form = overlay_->findChild<QToolButton*>(QStringLiteral("arrowBig"));
        QVERIFY(form && form->isVisible());
        form->click();
        auto* slider = overlay_->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"));
        QVERIFY(slider && slider->isVisible());

        const QPoint firstStart(120, 155), firstEnd(365, 155);
        const QPoint secondStart(120, 255), secondEnd(365, 255);
        const QPoint firstInk(215, 162), secondInk(215, 262);
        const auto previewColor = [this](QPoint position) {
            const auto preview = overlay_->grab();
            return preview.toImage().pixelColor(position * preview.devicePixelRatio());
        };
        const auto red = defaultAnnotationColor;
        drag(overlay_, firstStart, firstEnd);
        QCOMPARE(previewColor(firstInk), QColor(Qt::white));
        auto* track = slider->childAt(QPoint(8, slider->height() / 2));
        QVERIFY(track);
        drag(track, {13, track->height() / 2}, track->rect().center());
        const int firstWidth = slider->value();
        QVERIFY(firstWidth > 12);
        QCOMPARE(previewColor(firstInk), red);

        drag(overlay_, secondStart, secondEnd);
        QCOMPARE(slider->value(), 4);
        QCOMPARE(previewColor(secondInk), QColor(Qt::white));
        clickTool(QStringLiteral("箭头"));
        QVERIFY(!slider->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, (firstStart + firstEnd) / 2);
        QVERIFY(slider->isVisible());
        QCOMPARE(slider->value(), firstWidth);
        QTest::keyClick(track, Qt::Key_Home);
        QCOMPARE(slider->value(), 1);
        QCOMPARE(previewColor(firstInk), QColor(Qt::white));

        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(slider->value(), firstWidth);
        QCOMPARE(previewColor(firstInk), red);
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(slider->value(), 1);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.style().arrowForm = ArrowForm::Big;
        expected.size(AnnotationTool::Arrow) = 1;
        expected.begin(AnnotationTool::Arrow, firstStart);
        expected.end(firstEnd, image);
        expected.size(AnnotationTool::Arrow) = 4;
        expected.begin(AnnotationTool::Arrow, secondStart);
        expected.end(secondEnd, image);
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void resizesOtherNewAndReselectedAnnotations_data()
    {
        QTest::addColumn<int>("toolId");
        QTest::addColumn<QString>("toolName");
        QTest::addColumn<QPoint>("hit");
        QTest::newRow("rectangle") << int(AnnotationTool::Rectangle) << QStringLiteral("矩形") << QPoint(225, 135);
        QTest::newRow("pen") << int(AnnotationTool::Pen) << QStringLiteral("画笔") << QPoint(225, 175);
        QTest::newRow("line") << int(AnnotationTool::Line) << QStringLiteral("标注") << QPoint(225, 175);
        QTest::newRow("text") << int(AnnotationTool::Text) << QStringLiteral("文字") << QPoint(166, 136);
        QTest::newRow("number") << int(AnnotationTool::Number) << QStringLiteral("编号") << QPoint(140, 135);
    }

    void resizesOtherNewAndReselectedAnnotations()
    {
        QFETCH(int, toolId);
        QFETCH(QString, toolName);
        QFETCH(QPoint, hit);
        const auto tool = AnnotationTool(toolId);
        const QRect region(80, 80, 440, 295);
        const QPoint start(140, 135), end(310, 215);
        const auto text = QStringLiteral("Resize me");
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        if (tool == AnnotationTool::Line) clickSubTool(CaptureToolbar::Item::Line);
        else clickTool(toolName);

        auto* slider = overlay_->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"));
        QVERIFY(slider && slider->isVisible());
        if (tool == AnnotationTool::Text) {
            QTest::mouseClick(overlay_, Qt::LeftButton, {}, start);
            auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
            QVERIFY(input && input->isVisible());
            QTest::keyClicks(input, text);
            QTest::keyClick(input, Qt::Key_Return);
            QVERIFY(!input->isVisible());
        } else if (tool == AnnotationTool::Number) {
            QTest::mouseClick(overlay_, Qt::LeftButton, {}, start);
        } else {
            drag(overlay_, start, end);
        }
        const auto preview = [&] { return overlay_->grab(QRect(100, 95, 300, 165)).toImage(); };
        const auto original = preview();
        const int originalSize = slider->value();
        auto* track = slider->childAt(QPoint(8, slider->height() / 2));
        QVERIFY(track);
        QTest::mouseClick(track, Qt::LeftButton, {}, track->rect().center());
        const int increased = slider->value();
        QVERIFY(increased > originalSize);
        QVERIFY(preview() != original);

        clickTool(toolName);
        QVERIFY(!slider->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, hit);
        QVERIFY(slider->isVisible());
        QCOMPARE(slider->value(), increased);
        QTest::keyClick(track, Qt::Key_Home);
        const int reduced = slider->value();
        QCOMPARE(reduced, slider->minimum());
        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(slider->value(), increased);
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(slider->value(), reduced);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.setFont(QApplication::font());
        expected.size(tool) = reduced;
        expected.begin(tool, tool == AnnotationTool::Text ? start + QPoint(4, 4) : start);
        if (tool == AnnotationTool::Text) expected.finishText(text);
        else expected.end(tool == AnnotationTool::Number ? start : end, image);
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void recolorsNewAndReselectedAnnotations_data()
    {
        resizesOtherNewAndReselectedAnnotations_data();
        QTest::newRow("arrow") << int(AnnotationTool::Arrow) << QStringLiteral("箭头") << QPoint(225, 175);
    }

    void recolorsNewAndReselectedAnnotations()
    {
        QFETCH(int, toolId);
        QFETCH(QString, toolName);
        QFETCH(QPoint, hit);
        const auto tool = AnnotationTool(toolId);
        const QRect region(80, 80, 440, 295);
        const QPoint start(140, 135), end(310, 215), next(0, 100);
        const auto text = QStringLiteral("Recolor me");
        const QColor green("#00ff40"), blue("#1677ff"), purple("#4c387b");
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        if (tool == AnnotationTool::Line) clickSubTool(CaptureToolbar::Item::Line);
        else clickTool(toolName);

        auto* options = overlay_->findChild<QFrame*>(QStringLiteral("annotationOptions"));
        QVERIFY(options);
        auto* colorButton = options->findChild<QToolButton*>(QStringLiteral("annotationColorPicker"));
        QVERIFY(colorButton && colorButton->isVisible());
        const auto displayedColor = [colorButton] {
            const auto swatch = colorButton->icon().pixmap(colorButton->iconSize()).toImage();
            return swatch.pixelColor(swatch.rect().center());
        };
        QCOMPARE(displayedColor(), QColor("#ff272c"));
        for (auto* button : options->findChildren<QToolButton*>()) {
            if (button->property("annotationColor").isValid()) QVERIFY(!button->isVisible());
        }
        const auto palette = [&] { return overlay_->findChild<PopoverBubble*>(QStringLiteral("colorPopover")); };
        QVERIFY(!palette());
        const auto pickPreset = [&](const QColor& color) {
            QTest::mouseClick(colorButton, Qt::LeftButton);
            auto* popup = palette();
            QVERIFY(popup && popup->isVisible());
            QStringList choices;
            QToolButton* swatch = nullptr;
            for (auto* button : popup->findChildren<QToolButton*>()) {
                if (!button->isVisible()) continue;
                choices.append(button->accessibleName());
                if (button->property("popoverColor").value<QColor>() == color) swatch = button;
            }
            QCOMPARE(choices, (QStringList{QStringLiteral("红色"), QStringLiteral("绿色"), QStringLiteral("蓝色"),
                                            QStringLiteral("黄色"), QStringLiteral("黑色"), QStringLiteral("白色"),
                                            QStringLiteral("自定义颜色")}));
            QVERIFY(swatch);
            QTest::mouseClick(swatch, Qt::LeftButton);
            QVERIFY(!popup->isVisible());
            QCOMPARE(displayedColor(), color);
        };
        pickPreset(green);

        const auto drawMark = [&](QPoint offset) {
            if (tool == AnnotationTool::Text) {
                QTest::mouseClick(overlay_, Qt::LeftButton, {}, start + offset);
                auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
                QVERIFY(input && input->isVisible());
                QTest::keyClicks(input, text);
                QTest::keyClick(input, Qt::Key_Return);
                QVERIFY(!input->isVisible());
            } else if (tool == AnnotationTool::Number) {
                QTest::mouseClick(overlay_, Qt::LeftButton, {}, start + offset);
            } else {
                drag(overlay_, start + offset, end + offset);
            }
        };
        const auto preview = [&] { return overlay_->grab(QRect(100, 100, 280, 130)).toImage(); };
        drawMark({});
        const auto original = preview();
        pickPreset(blue);
        QVERIFY(preview() != original);

        drawMark(next);
        QCOMPARE(displayedColor(), green);
        clickTool(toolName);
        QVERIFY(!colorButton->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, hit);
        QVERIFY(colorButton->isVisible());
        QCOMPARE(displayedColor(), blue);
        const auto beforeCustom = preview();
        QTest::mouseClick(colorButton, Qt::LeftButton);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        auto* popup = palette();
        QVERIFY(popup && popup->isVisible());
        auto* custom = popup->findChild<QToolButton*>(QStringLiteral("customColorButton"));
        QVERIFY(custom && custom->isVisible());
        QTest::mouseClick(custom, Qt::LeftButton);
        auto* dialog = overlay_->findChild<QColorDialog*>();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->currentColor(), blue);
        dialog->setCurrentColor(purple);
        dialog->accept();
        QTRY_VERIFY(overlay_->isActiveWindow());
        QCOMPARE(displayedColor(), purple);
        const auto afterCustom = preview();
        QVERIFY(afterCustom != beforeCustom);

        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(displayedColor(), blue);
        QCOMPARE(preview(), beforeCustom);
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(preview(), afterCustom);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.setFont(QApplication::font());
        const auto addMark = [&](QPoint offset, const QColor& color) {
            expected.style().color = color;
            expected.begin(tool, start + offset + (tool == AnnotationTool::Text ? QPoint(4, 4) : QPoint{}));
            if (tool == AnnotationTool::Text) expected.finishText(text);
            else expected.end((tool == AnnotationTool::Number ? start : end) + offset, image);
        };
        addMark({}, purple);
        addMark(next, green);
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void recolorsTheSelectedTextStrokeAndKeepsTheNextStrokeWhite()
    {
        const QRect region(80, 80, 440, 295);
        const QPoint first(140, 135), second(140, 235);
        const QString text = QStringLiteral("Outline");
        const QColor blue("#1677ff"), purple("#4c387b");
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::black);
        showOverlay(image);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("文字"));
        auto* stroke = overlay_->findChild<QToolButton*>(QStringLiteral("textStroke"));
        QVERIFY(stroke && stroke->isVisible());
        const auto openStroke = [&] {
            QTest::mouseClick(stroke, Qt::LeftButton);
            auto* panel = overlay_->findChild<PopoverBubble*>(QStringLiteral("nestedPropPopover"));
            return panel && panel->isVisible() ? panel : nullptr;
        };
        const auto visibleButton = [](QWidget* panel, const QString& name) -> QToolButton* {
            for (auto* button : panel->findChildren<QToolButton*>(name)) {
                if (button->isVisible()) return button;
            }
            return nullptr;
        };
        const auto colorAtCenter = [](const QToolButton* button) {
            const auto swatch = button->icon().pixmap(button->iconSize()).toImage();
            return swatch.pixelColor(swatch.rect().center());
        };
        auto* panel = openStroke();
        QVERIFY(panel);
        auto* swatch = visibleButton(panel, QStringLiteral("textStrokeColor"));
        auto* enabled = visibleButton(panel, QStringLiteral("textStrokeEnabled"));
        QVERIFY(swatch && enabled && !enabled->isChecked());
        QCOMPARE(colorAtCenter(swatch), QColor(Qt::white));
        enabled->click();
        QVERIFY(stroke->isChecked());
        QTest::mouseClick(stroke, Qt::LeftButton);
        QVERIFY(!panel->isVisible());

        const auto drawText = [&](QPoint position) {
            QTest::mouseClick(overlay_, Qt::LeftButton, {}, position);
            auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
            QVERIFY(input && input->isVisible());
            QTest::keyClicks(input, text);
            QTest::keyClick(input, Qt::Key_Return);
            QVERIFY(!input->isVisible());
        };
        drawText(first);
        clickTool(QStringLiteral("文字"));
        QVERIFY(!stroke->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, first + QPoint(20, 1));
        QVERIFY(stroke->isVisible() && stroke->isChecked());
        panel = openStroke();
        QVERIFY(panel);
        swatch = visibleButton(panel, QStringLiteral("textStrokeColor"));
        QVERIFY(swatch);
        QCOMPARE(colorAtCenter(swatch), QColor(Qt::white));

        const auto preview = [&] { return overlay_->grab(QRect(110, 110, 200, 80)).toImage(); };
        const auto whiteStroke = preview();
        QTest::mouseClick(swatch, Qt::LeftButton);
        auto* palette = overlay_->findChild<PopoverBubble*>(QStringLiteral("colorPopover"));
        QVERIFY(palette && palette->isVisible());
        QStringList choices;
        QToolButton* blueButton = nullptr;
        for (auto* button : palette->findChildren<QToolButton*>()) {
            if (!button->isVisible()) continue;
            choices.append(button->accessibleName());
            if (button->property("popoverColor").value<QColor>() == blue) blueButton = button;
        }
        QCOMPARE(choices, (QStringList{QStringLiteral("红色"), QStringLiteral("绿色"), QStringLiteral("蓝色"),
                                      QStringLiteral("黄色"), QStringLiteral("黑色"), QStringLiteral("白色"),
                                      QStringLiteral("自定义颜色")}));
        QVERIFY(blueButton);
        QTest::mouseClick(blueButton, Qt::LeftButton);
        QVERIFY(!palette->isVisible() && panel->isVisible());
        QCOMPARE(colorAtCenter(swatch), blue);
        const auto blueStroke = preview();
        QVERIFY(blueStroke != whiteStroke);

        QTest::mouseClick(swatch, Qt::LeftButton);
        auto* custom = visibleButton(palette, QStringLiteral("customColorButton"));
        QVERIFY(custom && palette->isVisible());
        QTest::mouseClick(custom, Qt::LeftButton);
        auto* dialog = overlay_->findChild<QColorDialog*>();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->currentColor(), blue);
        dialog->setCurrentColor(purple);
        dialog->accept();
        QTRY_VERIFY(overlay_->isActiveWindow());
        QCOMPARE(colorAtCenter(swatch), purple);
        const auto purpleStroke = preview();
        QVERIFY(purpleStroke != blueStroke);

        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(preview(), blueStroke);
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(preview(), purpleStroke);

        clickTool(QStringLiteral("文字"));
        panel = openStroke();
        QVERIFY(panel);
        swatch = visibleButton(panel, QStringLiteral("textStrokeColor"));
        QVERIFY(swatch && stroke->isChecked());
        QCOMPARE(colorAtCenter(swatch), QColor(Qt::white));
        QTest::mouseClick(stroke, Qt::LeftButton);
        drawText(second);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.setFont(QApplication::font());
        expected.style().textStroke = {.enabled = true, .color = purple};
        expected.begin(AnnotationTool::Text, first + QPoint(4, 4));
        expected.finishText(text);
        expected.style().textStroke.color = Qt::white;
        expected.begin(AnnotationTool::Text, second + QPoint(4, 4));
        expected.finishText(text);
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void usesWatermarkAndLinkedLineInTheScreenshotOverlay()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRect region(80, 90, 460, 315);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        const auto colorAt = [&](QPoint position) {
            const auto preview = overlay_->grab();
            return preview.toImage().pixelColor(position * preview.devicePixelRatio());
        };
        const auto undo = QKeySequence(QKeySequence::Undo)[0];
        const auto redo = QKeySequence(QKeySequence::Redo)[0];
        const auto key = [&](QKeyCombination combination) {
            QTest::keyClick(overlay_, combination.key(), combination.keyboardModifiers());
        };
        clickTool(QStringLiteral("矩形"));
        drag(overlay_, {115, 130}, {175, 190});
        drag(overlay_, {300, 130}, {360, 190});
        clickSubTool(CaptureToolbar::Item::Line);
        QTest::mouseMove(overlay_, QPoint(175, 160));
        QCOMPARE(overlay_->cursor().shape(), Qt::CrossCursor);
        drag(overlay_, {175, 160}, {330, 160});
        const QPoint stroke(220, 160);
        QCOMPARE(colorAt(stroke), defaultAnnotationColor);
        clickTool(QStringLiteral("标注"));
        const QPoint middle(238, 160);
        QTest::mouseMove(overlay_, middle);
        QCOMPARE(overlay_->cursor().shape(), Qt::PointingHandCursor);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, middle);
        QCOMPARE(colorAt(stroke), QColor(Qt::white));
        key(undo);
        QCOMPARE(colorAt(stroke), defaultAnnotationColor);
        key(redo);
        QCOMPARE(colorAt(stroke), QColor(Qt::white));
        key(undo);

        clickSubTool(CaptureToolbar::Item::Watermark);
        auto* options = overlay_->findChild<QFrame*>(QStringLiteral("annotationOptions"));
        QVERIFY(options && options->isVisible());
        const QPoint edge(region.center().x(), region.bottom());
        QMouseEvent hover(QEvent::MouseMove, edge, overlay_->mapToGlobal(edge),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(overlay_, &hover);
        QCOMPARE(overlay_->cursor().shape(), Qt::SizeVerCursor);
        QCOMPARE(options->cursor().shape(), Qt::ArrowCursor);
        for (const auto* button : options->findChildren<QToolButton*>()) {
            if (button->isVisible()) QCOMPARE(button->cursor().shape(), Qt::PointingHandCursor);
        }
        auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationWatermarkText"));
        auto* angle = overlay_->findChild<QSpinBox*>(QStringLiteral("annotationWatermarkAngle"));
        auto* angleBtn = overlay_->findChild<QToolButton*>(QStringLiteral("wmAnglePopover"));
        auto* size = options->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"));
        auto* opacity = options->findChild<PropSlider*>(QStringLiteral("annotationWatermarkOpacity"));
        QVERIFY(input && input->isVisible() && angle && angleBtn && angleBtn->isVisible());
        QVERIFY(size && size->isVisible() && opacity && opacity->isVisible());
        QCOMPARE(opacity->value(), 20);
        auto* colorButton = options->findChild<QToolButton*>(QStringLiteral("annotationColorPicker"));
        QVERIFY(colorButton && colorButton->isVisible());
        QCOMPARE(colorButton->accessibleName(), QStringLiteral("水印颜色"));
        for (auto* button : options->findChildren<QToolButton*>()) {
            if (button->property("annotationColor").isValid()) QVERIFY(!button->isVisible());
        }
        const auto displayedColor = [colorButton] {
            const auto swatch = colorButton->icon().pixmap(colorButton->iconSize()).toImage();
            return swatch.pixelColor(swatch.rect().center());
        };
        const QColor defaultColor("#ff272c");
        const QColor blue("#1677ff");
        QCOMPARE(displayedColor(), defaultColor);
        const auto left = [&](const QWidget* widget) { return widget->mapTo(options, QPoint()).x(); };
        QVERIFY(left(angleBtn) < left(colorButton) && left(colorButton) < left(size));
        QVERIFY(left(size) < left(opacity) && left(opacity) < left(input));

        const auto preview = [&] { return overlay_->grab(region.adjusted(4, 4, -4, -4)).toImage(); };
        const auto translucent = preview();
        auto* track = opacity->childAt(QPoint(8, opacity->height() / 2));
        QVERIFY(track);
        QTest::mouseClick(track, Qt::LeftButton, {}, QPoint(1, track->height() / 2));
        QCOMPARE(opacity->value(), 0);
        QVERIFY(preview() != translucent);
        key(undo);
        QCOMPARE(opacity->value(), 20);
        QCOMPARE(preview(), translucent);
        key(redo);
        QCOMPARE(opacity->value(), 0);
        opacity->setValue(65);
        QVERIFY(!overlay_->findChild<PopoverBubble*>(QStringLiteral("colorPopover")));
        colorButton->click();
        auto* colorPanel = overlay_->findChild<PopoverBubble*>(QStringLiteral("colorPopover"));
        QVERIFY(colorPanel && colorPanel->isVisible());
        QStringList choices;
        QToolButton* blueButton = nullptr;
        for (auto* button : colorPanel->findChildren<QToolButton*>()) {
            choices.append(button->accessibleName());
            if (button->property("popoverColor").value<QColor>() == blue) blueButton = button;
        }
        QCOMPARE(choices, (QStringList{QStringLiteral("红色"), QStringLiteral("绿色"), QStringLiteral("蓝色"),
                                        QStringLiteral("黄色"), QStringLiteral("黑色"), QStringLiteral("白色"),
                                        QStringLiteral("自定义颜色")}));
        QVERIFY(blueButton);
        blueButton->click();
        QVERIFY(!colorPanel->isVisible());
        QCOMPARE(displayedColor(), blue);
        key(undo);
        QCOMPARE(displayedColor(), defaultColor);
        key(redo);
        QCOMPARE(displayedColor(), blue);

        colorButton->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        auto* custom = colorPanel->findChild<QToolButton*>(QStringLiteral("customColorButton"));
        QVERIFY(custom && custom->isVisible());
        custom->click();
        auto* colorDialog = overlay_->findChild<QColorDialog*>();
        QVERIFY(colorDialog && colorDialog->isVisible());
        const QColor customColor("#4c387b");
        colorDialog->setCurrentColor(customColor);
        colorDialog->accept();
        QTRY_VERIFY(overlay_->isActiveWindow());
        QCOMPARE(displayedColor(), customColor);
        QCOMPARE(opacity->value(), 65);

        input->setFocus();
        input->setText(QStringLiteral("仅供内部使用"));
        QTest::keyClick(input, Qt::Key_Return);
        QTest::keyClick(overlay_, undo.key(), undo.keyboardModifiers());
        QCOMPARE(input->text(), QStringLiteral("Zi-Snap"));
        QTest::keyClick(overlay_, redo.key(), redo.keyboardModifiers());
        QCOMPARE(input->text(), QStringLiteral("仅供内部使用"));
        angle->setValue(0);
        input->setFocus();
        input->selectAll();
        QTest::keyClicks(input, QStringLiteral("Internal"));
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.setFont(QApplication::font());
        expected.begin(AnnotationTool::Rectangle, {115, 130});
        expected.end({175, 190}, image);
        expected.begin(AnnotationTool::Rectangle, {300, 130});
        expected.end({360, 190}, image);
        expected.begin(AnnotationTool::Line, {175, 160});
        expected.end({330, 160}, image);
        QVERIFY(expected.setWatermark(QStringLiteral("Internal"), customColor, 25, 0, 65));
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void previewsScreenshotTextFrameOnHoverAndSelectsAtTheBorder()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRectF region(80, 80, 300, 250);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("文字"));
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(115, 135));
        auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
        auto* options = overlay_->findChild<QFrame*>(QStringLiteral("annotationOptions"));
        QVERIFY(input && input->isVisible() && options);
        input->setText(QStringLiteral("frame selection"));
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(!input->isVisible());

        const QPoint inside(144, 152), corner(116, 136), topEdge(144, 136), outside(235, 209);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, inside);
        QVERIFY(!input->isVisible());
        QTest::mouseDClick(overlay_, Qt::LeftButton, {}, inside);
        QVERIFY(input->isVisible());
        QCOMPARE(input->text(), QStringLiteral("frame selection"));
        QTest::keyClick(input, Qt::Key_Escape);
        clickTool(QStringLiteral("文字"));
        QVERIFY(!options->isVisible());

        const auto frameStrip = [&] { return overlay_->grab(QRect(114, 132, 90, 7)).toImage(); };
        QTest::mouseMove(overlay_, outside);
        const auto withoutFrame = frameStrip();
        QTest::mouseMove(overlay_, inside);
        const auto withFrame = frameStrip();
        QVERIFY(withFrame != withoutFrame);
        QVERIFY(!options->isVisible());
        QCOMPARE(overlay_->cursor().shape(), Qt::ArrowCursor);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, inside);
        QVERIFY(!options->isVisible());
        QTest::mouseMove(overlay_, corner);
        QCOMPARE(frameStrip(), withFrame);
        QCOMPARE(overlay_->cursor().shape(), Qt::SizeAllCursor);
        QTest::mouseMove(overlay_, outside);
        QCOMPARE(frameStrip(), withoutFrame);

        QTest::mouseMove(overlay_, corner);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, corner);
        QVERIFY(options->isVisible());
        QTest::mouseMove(overlay_, outside);
        QCOMPARE(frameStrip(), withFrame);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, inside);
        QVERIFY(!options->isVisible());
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, topEdge);
        QVERIFY(options->isVisible());

        QTest::mouseClick(overlay_, Qt::LeftButton, {}, inside);
        QTest::mouseMove(overlay_, outside);
        QTest::mouseMove(overlay_, inside);
        QCOMPARE(frameStrip(), withFrame);
        QTest::keyClick(overlay_, Qt::Key_Return);
        QTRY_VERIFY(overlay_.isNull());

        AnnotationDocument expected;
        expected.setGeometry(image.rect(), region);
        expected.setFont(QApplication::font());
        expected.begin(AnnotationTool::Text, {119, 139});
        expected.finishText(QStringLiteral("frame selection"));
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));
    }

    void revisitsScreenshotTextAndEscDeselectsTheMark()
    {
        startCapture();
        overlay_->selectRegion(QRectF(80, 80, 300, 250));
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("文字"));
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, QPoint(115, 135));
        auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
        QVERIFY(input && input->isVisible());
        input->setText(QStringLiteral("first note"));
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(!input->isVisible());
        QTest::mouseDClick(overlay_, Qt::LeftButton, {}, QPoint(140, 150));
        QVERIFY(input->isVisible());
        QCOMPARE(input->text(), QStringLiteral("first note"));
        input->setText(QStringLiteral("revised note"));
        QTest::keyClick(input, Qt::Key_Return);
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(overlay_ && overlay_->isVisible());
        QTest::mouseDClick(overlay_, Qt::LeftButton, {}, QPoint(140, 150));
        QVERIFY(input->isVisible());
        QCOMPARE(input->text(), QStringLiteral("revised note"));
        QTest::keyClick(input, Qt::Key_Escape);
        const QPoint blank(230, 200);
        QTest::mouseClick(overlay_, Qt::RightButton, {}, blank);
        QVERIFY(toolButton(QStringLiteral("文字"))->isChecked());
        QTest::mouseClick(overlay_, Qt::RightButton, {}, blank);
        QVERIFY(!toolButton(QStringLiteral("文字"))->isChecked());
        QTest::mouseClick(overlay_, Qt::RightButton, {}, blank);
        QVERIFY(!toolButton(QStringLiteral("复制图片"))->isVisible());
        QTest::mouseClick(overlay_, Qt::RightButton, {}, blank);
        QTRY_VERIFY(overlay_.isNull());
        QCOMPARE(QApplication::clipboard()->text(), clipboardText);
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
        auto* colorButton = options->findChild<QToolButton*>(QStringLiteral("annotationColorPicker"));
        QVERIFY(colorButton && colorButton->isVisible());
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
        QPointer<QWidget> session = showLongCapture(themes_, region);
        QVERIFY(session);
        QVERIFY(session->windowFlags().testFlag(Qt::FramelessWindowHint));
        auto* grip = session->findChild<QToolButton*>(QStringLiteral("longCaptureGrip"));
        auto* automatic = session->findChild<QToolButton*>(QStringLiteral("longCaptureAutomatic"));
        auto* preview = session->findChild<QLabel*>(QStringLiteral("longCapturePreview"));
        auto* showPreview = session->findChild<QToolButton*>(QStringLiteral("longCaptureShowPreview"));
        auto* undo = session->findChild<QToolButton*>(QStringLiteral("longCaptureUndo"));
        auto* sampling = session->findChild<QToolButton*>(QStringLiteral("longCaptureSampling"));
        auto* finish = session->findChild<QToolButton*>(QStringLiteral("longCaptureFinish"));
        QVERIFY(grip && automatic && preview && showPreview && undo && sampling && finish);
        QVERIFY(!preview->isVisible() && !automatic->isChecked() && !undo->isEnabled());
        QVERIFY(session->height() < 60);

        const auto at = grip->rect().center();
        const auto oldPosition = session->pos();
        const QPoint delta(-24, 14);
        QTest::mousePress(grip, Qt::LeftButton, {}, at);
        QTest::mouseMove(grip, at + delta);
        QTest::mouseRelease(grip, Qt::LeftButton, {}, at);
        QCOMPARE(session->pos(), oldPosition + delta);
        QCursor::setPos(region.center());
        automatic->click();
        sampling->click();
        QTRY_VERIFY(!automatic->isChecked());
        QCOMPARE(scrollOffset, 96);
        QCOMPARE(sampling->accessibleName(), QStringLiteral("暂停滚动"));
        sampling->click();
        QCOMPARE(sampling->accessibleName(), QStringLiteral("继续滚动"));
        sampling->click();
        QCOMPARE(sampling->accessibleName(), QStringLiteral("暂停滚动"));

        showPreview->click();
        QVERIFY(preview->isVisible());
        const QRect full(QPoint(), scrollDocument.size());
        QCOMPARE(preview->pixmap().size(), full.size().scaled(preview->size(), Qt::KeepAspectRatio));
        QVERIFY(undo->isEnabled());
        undo->click();
        QVERIFY(!undo->isEnabled() && !automatic->isChecked());
        const QRect undone(0, 0, region.width(), region.height() + 48);
        QCOMPARE(preview->pixmap().size(), undone.size().scaled(preview->size(), Qt::KeepAspectRatio));

        finish->click();
        QTRY_VERIFY(session.isNull());
        auto* review = windowNamed(QStringLiteral("longCaptureReview"));
        QVERIFY(review);
        auto* copy = review->findChild<QPushButton*>(QStringLiteral("longReviewCopy"));
        QVERIFY(copy);
        copy->click();
        QCOMPARE(clipboardImage(), scrollDocument.copy(undone));
    }

    void annotatesCopiesAndSavesLongReviewAndKeepsEditableMarks()
    {
        QImage image(440, 2000, QImage::Format_RGB32);
        image.fill(Qt::white);
        image.setDevicePixelRatio(2);
        showLongCaptureReview(image);
        QPointer<QWidget> review = windowNamed(QStringLiteral("longCaptureReview"));
        QVERIFY(review);
        auto* picture = review->findChild<QWidget*>(QStringLiteral("workspaceImage"));
        auto* view = review->findChild<QScrollArea*>(QStringLiteral("longCaptureScroll"));
        auto* copy = review->findChild<QPushButton*>(QStringLiteral("longReviewCopy"));
        auto* save = review->findChild<QPushButton*>(QStringLiteral("longReviewSave"));
        auto* edit = review->findChild<QPushButton*>(QStringLiteral("longReviewEditor"));
        QVERIFY(picture && view && copy && save && edit);
        QTRY_VERIFY(view->verticalScrollBar()->maximum() > 0);
        view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
        QCOMPARE(picture->size(), QSize(220, 1000));

        QToolButton* pen = nullptr;
        for (auto* button : review->findChildren<QToolButton*>()) {
            if (button->accessibleName() == QStringLiteral("画笔")) pen = button;
        }
        QVERIFY(pen);
        pen->click();
        drag(picture, QPoint(30, 940), QPoint(100, 940));
        copy->click();
        const auto annotated = clipboardImage();
        QCOMPARE(annotated.size(), image.size());
        QCOMPARE(annotated.devicePixelRatio(), 2.0);
        QCOMPARE(annotated.pixelColor(140, 1880), defaultAnnotationColor);

        const auto path = temp_.filePath(QStringLiteral("review-long.png"));
        save->click();
        auto* dialog = review->findChild<QFileDialog*>();
        QVERIFY(dialog);
        dialog->setDirectory(QFileInfo(path).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
        QMetaObject::invokeMethod(dialog, "accept");
        QTRY_VERIFY(QFileInfo::exists(path));
        QCOMPARE(ImageIO::read(path).pixelColor(140, 1880), defaultAnnotationColor);
        QCOMPARE(savedCaptures().first().path, path);

        edit->click();
        QTRY_VERIFY(review.isNull());
        editor_ = imageEditor();
        QVERIFY(editor_);
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), annotated);
        clickEditorButton(QStringLiteral("撤销"));
        clickEditorButton(QStringLiteral("复制"));
        QCOMPARE(clipboardImage(), image);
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
        QCOMPARE(finish->accessibleName(), QStringLiteral("重试或另存为"));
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

    void providesSemanticThemeTokensAndSharedFloatingWidgets()
    {
        const auto light = ThemeManager::tokensFor(Qt::ColorScheme::Light);
        const auto dark = ThemeManager::tokensFor(Qt::ColorScheme::Dark);
        QVERIFY(light.canvas.lightness() > dark.canvas.lightness());
        QVERIFY(light.menuBg != dark.menuBg);
        QVERIFY(light.accent == QColor("#34c759"));

        CaptureToolbar::Appearance customToolbar;
        customToolbar.theme = CaptureToolbar::Theme::Custom;
        customToolbar.background = QColor("#123456");
        customToolbar.foreground = QColor("#abcdef");
        customToolbar.accent = QColor("#ff8800");
        const auto customTokens = ThemeManager::tokensFor(Qt::ColorScheme::Light, customToolbar);
        QCOMPARE(customTokens.toolbarBg, customToolbar.background);
        QCOMPARE(customTokens.toolbarForeground, customToolbar.foreground);
        QCOMPARE(customTokens.toolbarAccent, customToolbar.accent);

        const QRect workArea(0, 0, 400, 300);
        const auto below = PopoverBubble::computePlacement(workArea, QRect(180, 40, 40, 30), QSize(120, 50), 2, true);
        QVERIFY(!below.tipDown);
        QCOMPARE(below.position.y(), 72);
        QCOMPARE(below.position.x(), 140);

        const auto flippedAbove = PopoverBubble::computePlacement(workArea, QRect(180, 260, 40, 30), QSize(120, 50), 2, true);
        QVERIFY(flippedAbove.tipDown);
        QCOMPARE(flippedAbove.position.y(), 208);

        PopoverBubble bubble(nullptr, false);
        bubble.resize(120, 50);
        bubble.setCaretX(60);
        QVERIFY(!bubble.bubblePath().isEmpty());
        bubble.setBorderless(true);
        QVERIFY(bubble.isBorderless());

        PropSlider slider(0, 100, 25, nullptr, true, QStringLiteral("%"));
        QSignalSpy valueSpy(&slider, &PropSlider::valueChanged);
        slider.setStep(5);
        slider.setValue(40);
        QCOMPARE(slider.value(), 40);
        QCOMPARE(valueSpy.size(), 1);
        slider.setValue(999);
        QCOMPARE(slider.value(), 100);

        const auto tipAbove = FloatingTip::computePosition(workArea, QRect(180, 100, 40, 24), QSize(80, 24), 6);
        QCOMPARE(tipAbove.y(), 70);
        const auto tipBelow = FloatingTip::computePosition(workArea, QRect(180, 4, 40, 24), QSize(80, 24), 6);
        QCOMPARE(tipBelow.y(), 34);

        QWidget host;
        host.resize(200, 100);
        auto* target = new QPushButton(QStringLiteral("按钮"), &host);
        target->setGeometry(50, 40, 60, 28);
        host.show();
        FloatingTip tip(&host);
        tip.setDelayMs(0);
        tip.showAbove(target, QStringLiteral("提示文字"));
        QVERIFY(tip.isVisible());
        tip.hideFor(target);
        QVERIFY(!tip.isVisible());

        int triggered = 0;
        int slidValue = 0;
        QList<PopupMenu::Item> items;
        items.append({.text = QStringLiteral("操作"), .action = [&] { ++triggered; }});
        items.append({.separator = true});
        items.append({.text = QStringLiteral("透明度"), .slider = true, .sliderMin = 10, .sliderMax = 100,
                      .sliderValue = 80, .sliderSuffix = QStringLiteral("%"),
                      .onSlide = [&](int v) { slidValue = v; }});
        PopupMenu menu(items);
        QCOMPARE(menu.rowCount(), 3);
        auto* embeddedSlider = menu.findChild<PropSlider*>();
        QVERIFY(embeddedSlider);
        embeddedSlider->setValue(55);
        QCOMPARE(slidValue, 55);
        menu.triggerRow(0);
        QCOMPARE(triggered, 1);

        const auto menuPos = PopupMenu::computePosition(workArea, QPoint(390, 290), QSize(168, 100));
        QVERIFY(workArea.contains(QRect(menuPos, QSize(168, 100))));
        const auto subPos = PopupMenu::computeSubmenuPosition(workArea, QRect(250, 50, 140, 100),
                                                              QRect(250, 60, 140, 28), QSize(120, 60));
        QCOMPARE(subPos.x(), 130);

        SegmentedTabBar segmented(SegmentedTabBar::TrackStyle::Canvas);
        segmented.addTab(QStringLiteral("截图工具栏"));
        segmented.addTab(QStringLiteral("软件外观"));
        segmented.setTabDropdown(0, true);
        segmented.resize(240, 32);
        segmented.show();
        QCoreApplication::processEvents();
        QSignalSpy dropdownSpy(&segmented, &SegmentedTabBar::dropdownRequested);
        QTest::mouseClick(&segmented, Qt::LeftButton, {}, segmented.tabRect(0).center());
        QCOMPARE(dropdownSpy.size(), 1);
        QCOMPARE(dropdownSpy.front().front().toInt(), 0);
        segmented.setCurrentIndex(1);
        QTRY_VERIFY(qAbs(segmented.indicatorRect().left() - segmented.tabRect(1).left()) <= 1.0);
    }

    void opensHoverToolPickerAndNestedAnnotationPopovers()
    {
        startCapture();
        overlay_->selectRegion(QRectF(80, 80, 320, 240));
        QTRY_VERIFY(overlay_->isActiveWindow());

        // 1. Hover Mosaic button -> ToolPickerPopover opens with Mosaic/Watermark
        auto* mosaicBtn = toolButton(QStringLiteral("马赛克"));
        QVERIFY(mosaicBtn && mosaicBtn->isVisible());
        QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
        QApplication::sendEvent(mosaicBtn, &enter);
        auto* picker = overlay_->findChild<QWidget*>(QStringLiteral("toolPickerPopover"));
        QVERIFY(picker && picker->isVisible());
        QStringList choices;
        QToolButton* watermarkEntry = nullptr;
        for (auto* btn : picker->findChildren<QToolButton*>()) {
            const auto key = btn->property("pickerEntryId").toString();
            choices.append(key);
            if (key == QStringLiteral("watermark")) watermarkEntry = btn;
        }
        QCOMPARE(choices, (QStringList{QStringLiteral("mosaic"), QStringLiteral("watermark")}));
        QVERIFY(watermarkEntry);
        const auto mosaicIcon = mosaicBtn->icon().cacheKey();
        watermarkEntry->click();
        QVERIFY(!picker->isVisible());
        QCOMPARE(mosaicBtn->accessibleName(), QStringLiteral("水印"));
        QCOMPARE(mosaicBtn->actions().size(), 1);
        QVERIFY(mosaicBtn->isChecked() && mosaicBtn->icon().cacheKey() != mosaicIcon);
        auto* watermark = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationWatermarkText"));
        QVERIFY(watermark && watermark->isVisible());

        clickTool(QStringLiteral("画笔"));
        QVERIFY(!mosaicBtn->isChecked());
        mosaicBtn->click();
        QVERIFY(mosaicBtn->isChecked() && watermark->isVisible());

        // 2. Rectangle tool -> icon forms & NestedPropPopover corner slider + ColorPopover
        clickTool(QStringLiteral("矩形"));
        auto* cornerBtn = overlay_->findChild<QToolButton*>(QStringLiteral("formCorner"));
        QVERIFY(cornerBtn && cornerBtn->isVisible());
        cornerBtn->click();
        auto* nested = overlay_->findChild<QWidget*>(QStringLiteral("nestedPropPopover"));
        QVERIFY(nested && nested->isVisible());
        auto* slider = nested->findChild<PropSlider*>(QStringLiteral("nestedPropSlider"));
        QVERIFY(slider);
        slider->setValue(16);
        QCOMPARE(slider->value(), 16);

        // Esc closes nested popover first without closing overlay
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(!nested->isVisible());
        QVERIFY(overlay_ && overlay_->isVisible());

        // ColorPopover opens from the current color swatch.
        auto* colorTrigger = overlay_->findChild<QToolButton*>(QStringLiteral("annotationColorPicker"));
        QVERIFY(colorTrigger && colorTrigger->isVisible());
        colorTrigger->click();
        auto* colorPop = overlay_->findChild<QWidget*>(QStringLiteral("colorPopover"));
        QVERIFY(colorPop && colorPop->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(!colorPop->isVisible());

        // Number tool -> Emoji popover with 28 SnowAir emojis
        clickTool(QStringLiteral("编号"));
        auto* emojiBtn = overlay_->findChild<QToolButton*>(QStringLiteral("numEmoji"));
        QVERIFY(emojiBtn && emojiBtn->isVisible());
        emojiBtn->click();
        QVERIFY(nested->isVisible());
        QCOMPARE(nested->findChildren<QToolButton*>().size(), 28);
    }

    void demoCanvasProvidesLaserWhiteboardAndMouseThrough()
    {
        auto& screen = *QApplication::primaryScreen();
        QImage blank(screen.size(), QImage::Format_ARGB32_Premultiplied);
        blank.fill(Qt::transparent);
        auto* demo = new RegionOverlay(themes_, screen, blank, {}, CapturePreferences{}, {}, {}, true);
        const auto closeDemo = qScopeGuard([demo] { demo->close(); });
        demo->show();
        QTRY_VERIFY(demo->isActiveWindow());

        auto* laser = demo->findChild<QToolButton*>(QStringLiteral("demoLaser"));
        auto* board = demo->findChild<QToolButton*>(QStringLiteral("demoBoard"));
        auto* through = demo->findChild<QToolButton*>(QStringLiteral("demoMouseThrough"));
        QVERIFY(laser && board && through);
        QVERIFY(laser->isVisible() && board->isVisible() && through->isVisible());

        QVERIFY(laser->isChecked()); // demoDefaultTool defaults to Laser (0)
        laser->click();
        QVERIFY(!laser->isChecked());
        laser->click();
        QVERIFY(laser->isChecked());
        board->click();
        QVERIFY(board->isChecked());
        auto* nested = demo->findChild<QWidget*>(QStringLiteral("nestedPropPopover"));
        QVERIFY(nested && nested->isVisible());
        through->click();
        QVERIFY(through->isChecked());
        through->click();
        QVERIFY(!through->isChecked());
    }

    void pinWindowSupportsPopupMenuTransformsAndInPlaceEditing()
    {
        QImage image(200, 120, QImage::Format_RGB32);
        image.fill(Qt::white);
        const auto origin = QApplication::primaryScreen()->availableGeometry().topLeft();
        showPinnedImage(image, QRectF(origin + QPoint(80, 80), image.size()));
        QPointer<QWidget> pin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(pin && pin->isVisible());
        const auto closePin = qScopeGuard([&] { if (pin) pin->close(); });

        // Custom PopupMenu with continuous opacity slider and transforms
        const QPoint center = pin->rect().center();
        QContextMenuEvent ctx(QContextMenuEvent::Mouse, center, pin->mapToGlobal(center));
        QApplication::sendEvent(pin, &ctx);
        auto* menu = pin->findChild<PopupMenu*>(QStringLiteral("pinnedImageMenu"));
        QVERIFY(menu && menu->isVisible());
        auto* opacitySlider = menu->findChild<PropSlider*>();
        QVERIFY(opacitySlider);
        opacitySlider->setValue(65);
        QVERIFY(menu->triggerSubmenuRow(QStringLiteral("变换"), QStringLiteral("向右旋转 90°")));
        QCOMPARE(pin->size(), QSize(120, 200));

        // In-place annotation mode via menu
        pinAction(*pin, QStringLiteral("原位编辑"));
        QWidget* editBar = nullptr;
        for (auto* w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QStringLiteral("captureToolbar") && w->isVisible()
                && w->findChild<QToolButton*>(QStringLiteral("pinEditDone"))) {
                editBar = w;
                break;
            }
        }
        QVERIFY(editBar);
        editBar->findChild<QToolButton*>(QStringLiteral("pinEditDone"))->click();
        QVERIFY(!editBar->isVisible());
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
        through->click();
        QVERIFY(through->isChecked());
        annotate->click();
        QVERIFY(!annotate->isChecked());
    }

    void configuresFourToolbarsInitialPropertiesAndCustomSystemKeys()
    {
        CapturePreferences prefs;
        SettingsWindow window(themes_, clipboardHistory_, prefs, [&](const CapturePreferences& next, SettingsWindow::Change) {
            prefs = next;
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();

        // 1. Appearance -> Initial Properties panel toggles & persists
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("外观设置")) button->click();
        }
        auto* initBtn = window.findChild<QPushButton*>(QStringLiteral("toolbarInitialProps"));
        auto* initPanel = window.findChild<QFrame*>(QStringLiteral("initialPropsPanel"));
        QVERIFY(initBtn && initPanel && !initPanel->isVisible());
        initBtn->click();
        QVERIFY(initPanel->isVisible());
        auto* lineSlider = initPanel->findChild<PropSlider*>(QStringLiteral("initLineWidth"));
        QVERIFY(lineSlider);
        lineSlider->setValue(10);
        QCOMPARE(prefs.initialTools.lineWidth, 10);

        // 2. System Keys page allows live rebinding and reset
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("系统按键")) button->click();
        }
        auto* ocrKey = window.findChild<QKeySequenceEdit*>(QStringLiteral("systemKey_%1").arg(int(OverlayShortcut::Ocr)));
        auto* resetKeys = window.findChild<QPushButton*>(QStringLiteral("resetSystemKeys"));
        QVERIFY(ocrKey && resetKeys);
        ocrKey->setKeySequence(QKeySequence(Qt::Key_O));
        emit ocrKey->editingFinished();
        QCOMPARE(prefs.overlayShortcuts[int(OverlayShortcut::Ocr)], QKeySequence(Qt::Key_O));
        QVERIFY(resetKeys->isEnabled());
        resetKeys->click();
        QCOMPARE(prefs.overlayShortcuts[int(OverlayShortcut::Ocr)], ActionRegistry::defaultOverlayShortcuts()[int(OverlayShortcut::Ocr)]);
    }

    void pluginsAboutAndDictionaryPopoverWorkCleanly()
    {
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        QVERIFY(window.findChildren<QLabel*>(QStringLiteral("settingUnavailable")).isEmpty());

        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("插件集成")) button->click();
        }
        QVERIFY(window.findChild<QPushButton*>(QStringLiteral("choosePluginDirectory")));
        QVERIFY(window.findChild<QPushButton*>(QStringLiteral("openPluginDirectory")));
        QVERIFY(window.findChild<QLabel*>(QStringLiteral("pluginDirectoryLabel")));

        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("关于")) button->click();
        }
        QVERIFY(window.findChild<QPushButton*>(QStringLiteral("aboutCheckUpdate")));
        QVERIFY(window.findChild<QLabel*>(QStringLiteral("aboutUpdateStatus")));
        QVERIFY(window.findChild<QLabel*>(QStringLiteral("aboutVersionBadge")));
        QVERIFY(window.findChild<QPushButton*>(QStringLiteral("aboutOpenConfigDir")));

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

    void polishesRuntimePreferencesBubbleSliderAndCollageLock()
    {
        CapturePreferences::clearLastToolStyle();
        CapturePreferences prefs;
        prefs.rememberToolStyle = true;
        prefs.demoDefaultTool = 1; // Pen
        prefs.demoEdgeBehavior = 2; // Off

        auto& screen = *QApplication::primaryScreen();
        QImage blank(screen.size(), QImage::Format_ARGB32_Premultiplied);
        blank.fill(Qt::transparent);
        {
            auto* demo = new RegionOverlay(themes_, screen, blank, {}, prefs, {}, {}, true);
            demo->show();
            QTRY_VERIFY(demo->isActiveWindow());
            auto* laser = demo->findChild<QToolButton*>(QStringLiteral("demoLaser"));
            auto* bubble = demo->findChild<PopoverBubble*>(QStringLiteral("annotationOptions"));
            auto* slider = demo->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"));
            QVERIFY(laser && !laser->isChecked()); // Pen is active instead of Laser
            QVERIFY(bubble && bubble->isVisible());
            QVERIFY(slider && slider->isVisible());
            slider->setValue(11);
            demo->close();
        }
        QCOMPARE(CapturePreferences::loadLastToolStyle().lineWidth, 11);
        CapturePreferences::clearLastToolStyle();

        // Collage layout lock & grid rows/cols controls
        showImageEditor();
        editor_ = imageEditor();
        QVERIFY(editor_);
        auto* modeTabs = editor_->findChild<QTabBar*>(QStringLiteral("imageEditorMode"));
        QVERIFY(modeTabs);
        modeTabs->setCurrentIndex(1);
        auto* lockBtn = editor_->findChild<QPushButton*>(QStringLiteral("collageLayoutLock"));
        auto* rowsBox = editor_->findChild<QSpinBox*>(QStringLiteral("collageGridRows"));
        auto* colsBox = editor_->findChild<QSpinBox*>(QStringLiteral("collageGridCols"));
        QVERIFY(lockBtn && rowsBox && colsBox);
        QVERIFY(rowsBox->isEnabled() && colsBox->isEnabled());
        lockBtn->click();
        QVERIFY(lockBtn->isChecked());
        QVERIFY(!rowsBox->isEnabled() && !colsBox->isEnabled());
        lockBtn->click();
        QVERIFY(!lockBtn->isChecked());
        QVERIFY(rowsBox->isEnabled() && colsBox->isEnabled());
    }

private:
    void pinAction(QWidget& pin, const QString& text, const QString& submenu = {})
    {
        const auto point = pin.rect().center();
        QContextMenuEvent context(QContextMenuEvent::Mouse, point, pin.mapToGlobal(point));
        QApplication::sendEvent(&pin, &context);
        const auto menus = pin.findChildren<PopupMenu*>(QStringLiteral("pinnedImageMenu"), Qt::FindDirectChildrenOnly);
        QVERIFY(!menus.isEmpty());
        auto* menu = menus.last();
        if (!submenu.isEmpty()) {
            QVERIFY2(menu->triggerSubmenuRow(submenu, text), qPrintable(submenu + " -> " + text));
            return;
        }
        const int row = menu->findRow(text);
        QVERIFY2(row >= 0, qPrintable(text));
        menu->triggerRow(row);
    }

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
        auto* toolbar = overlay_->findChild<QFrame*>(QStringLiteral("captureToolbar"));
        for (auto* button : toolbar->findChildren<QToolButton*>()) {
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

    void clickSubTool(CaptureToolbar::Item item)
    {
        const auto& tool = CaptureToolbar::entry(item);
        auto* toolbar = overlay_->findChild<QFrame*>(QStringLiteral("captureToolbar"));
        const auto buttons = toolbar->findChildren<QToolButton*>();
        const auto slot = std::ranges::find_if(buttons, [&](auto* button) {
            return button->property("toolbarItem") == int(*tool.parentSlot);
        });
        QVERIFY(slot != buttons.end());
        const auto center = (*slot)->rect().center();
        QEnterEvent enter(center, (*slot)->mapTo(overlay_, center), (*slot)->mapToGlobal(center));
        QApplication::sendEvent(*slot, &enter);
        auto* picker = overlay_->findChild<PopoverBubble*>(QStringLiteral("toolPickerPopover"));
        QVERIFY(picker && picker->isVisible());
        const auto* layout = picker->contentWidget()->layout();
        for (int i = 0; i < layout->count(); ++i) {
            auto* option = static_cast<QToolButton*>(layout->itemAt(i)->widget());
            if (option->property("pickerEntryId") != tool.key) continue;
            option->click();
            return;
        }
        QFAIL("Missing annotation option");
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
    ClipboardHistory clipboardHistory_{temp_.filePath(QStringLiteral("clipboard"))};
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
        auto* themes = new ThemeManager(app, Qt::ColorScheme::Light);
        themes->setParent(&app);
        const auto* session = showRecordingSession(*themes, QRectF(origin, QSize(96, 64)), 6);
        if (!session || !session->isVisible()) return 1;
        session->findChild<QToolButton*>(QStringLiteral("recordingToggle"))->setFocus();
        app.processEvents();
        return 0; // Leave the session open while QApplication tears down its screens.
    }
    app.setOrganizationName(QStringLiteral("ZiSnapTests"));
    app.setApplicationName(QStringLiteral("ZiSnapTests"));
    CaptureTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "capture_tests.moc"
