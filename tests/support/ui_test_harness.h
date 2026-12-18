#pragma once

#include "actions/capture_toolbar.h"
#include "config/capture_preferences.h"
#include "config/clipboard_history.h"
#include "platform/ocr_backend.h"
#include "overlay/region_overlay.h"
#include "theme/theme_manager.h"
#include "common/popover_bubble.h"
#include "common/popup_menu.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFrame>
#include <QHash>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLayout>
#include <QMutex>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSemaphore>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <utility>

#ifdef Q_OS_MACOS
inline constexpr auto recordingSuffix = "mp4";
inline constexpr auto recordingSaveLabel = "保存 MP4";
extern bool accessibilityPermissionGranted;
extern int accessibilityPermissionRequests;
#else
inline constexpr auto recordingSuffix = "avi";
inline constexpr auto recordingSaveLabel = "保存 AVI";
#endif

extern QImage scrollDocument;
extern QRect scrollArea;
extern int scrollOffset;
extern int nextCaptureDelayMs;
extern qreal scrollDpr;
extern QMutex ocrMutex;
extern QImage recognizedImage;
extern TextRecognition recognitionResult;
extern std::shared_ptr<QSemaphore> recognitionGate;
extern QHash<QString, QString> testTranslationKeys;

inline const QString clipboardText = QStringLiteral("Clipboard before capture");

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

class FileOpenReceiver final : public QObject
{
    Q_OBJECT

public:
    QUrl opened;

public slots:
    void receive(const QUrl& url) { opened = url; }
};

QImage patternedDocument(QSize size);
void drag(QWidget* widget, QPoint start, QPoint end);
void hoverHistoryCard(QWidget& card);

class CaptureUiTestBase : public QObject
{
protected:
    void initUiTestCase()
    {
        QVERIFY(temp_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp_.path());
        QApplication::setQuitOnLastWindowClosed(false);
    }

    void resetUiTestState()
    {
        QSettings().clear();
        CapturePreferences::invalidateCache();
        themes_.setToolbarAppearance({});
        testTranslationKeys.clear();
        const QMutexLocker lock(&ocrMutex);
        recognitionResult = {.text = QStringLiteral("OCR fixture")};
        QApplication::clipboard()->setText(clipboardText);
    }

    void cleanupUiTestState()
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

    QWidget* imageEditor() { return windowNamed(QStringLiteral("imageEditor")); }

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

#define ZISNAP_UI_TEST_MAIN(TestClass, OrgName) \
    int main(int argc, char** argv) \
    { \
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs); \
        QApplication app(argc, argv); \
        app.setOrganizationName(QStringLiteral(OrgName)); \
        app.setApplicationName(QStringLiteral(OrgName)); \
        TestClass tests; \
        return QTest::qExec(&tests, argc, argv); \
    }
