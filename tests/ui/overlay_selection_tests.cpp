#include "support/ui_test_harness.h"
#include "support/qr_fixtures.h"
#include "capture/capture_media.h"
#include "../../src/internal/recording_backends.h"
#include "capture_recording.h"
#include "capture/capture_session.h"
#include "clipboard_monitor.h"
#include "config/capture_history.h"
#include "config/clipboard_history.h"
#include "editor/image_workspace.h"
#include "capture/long_capture.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "platform/ocr_backend.h"
#include "overlay/region_overlay.h"
#include "platform/screen_capture.h"
#include "settings/settings_window.h"
#include "text/text_tools.h"
#include "theme/theme_manager.h"
#include "text/translation_service.h"
#include "translation_key.h"
#include "vision/qrcode_service.h"
#include "text/dict_popover.h"
#include "common/floating_tip.h"
#include "common/popover_bubble.h"
#include "common/popup_menu.h"
#include "common/prop_slider.h"
#include "common/qr_result_card.h"
#include "settings/settings_controls.h"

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
#include <QFileInfo>
#include <QFrame>
#include <QHash>
#include <QImageReader>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyleHints>
#include <QTabBar>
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

class OverlaySelectionTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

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
        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier")));
        QTest::mouseMove(overlay_, start);
        QTest::mousePress(overlay_, Qt::LeftButton, {}, start);
        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier")));
        QTest::mouseMove(overlay_, first);
        auto* lens = overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier"));
        QVERIFY(lens && lens->isVisible());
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
        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier")));

        const QPoint offset(3, 3);
        const auto grip = (QRectF(origin, original).bottomRight() - QPointF(offset)).toPoint();
        QTest::mousePress(overlay_, Qt::LeftButton, {}, grip);
        QTest::mouseMove(overlay_, corner - offset);
        auto* lens = overlay_->findChild<QWidget*>(QStringLiteral("pixelMagnifier"));
        QVERIFY(lens && lens->isVisible());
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
        QVERIFY(shadow && !shadow->isChecked());
        QVERIFY(!overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowColor")));
        const auto edge = [&] {
            const auto view = overlay_->grab();
            return view.toImage().pixelColor(QPoint(118, 175) * view.devicePixelRatio());
        };
        const QColor defaultPreview = edge();
        QTest::mouseClick(shadow, Qt::LeftButton);
        const QColor enabledEdge = edge();
        QVERIFY(enabledEdge != defaultPreview && enabledEdge.blue() > enabledEdge.red());
        QTest::mouseClick(shadow, Qt::LeftButton);
        QCOMPARE(edge(), defaultPreview);
        QTest::mouseClick(shadow, Qt::LeftButton);
        // Export shadow is off by default: copied image stays clean without shadow padding.
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        const auto cleanCopied = QApplication::clipboard()->image();
        QCOMPARE(cleanCopied.size(), QSize(170, 120));
        QCOMPARE(cleanCopied.pixelColor(0, 0), QColor(Qt::white));
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);

        // Enabling screenshotExportShadow includes the shadow in copied/saved exports.
        CapturePreferences exportPrefs;
        exportPrefs.screenshotExportShadow = true;
        showOverlay(image, exportPrefs);
        overlay_->selectRegion(region);
        clickTool(QStringLiteral("复制图片"));
        QTRY_VERIFY(overlay_.isNull());
        const auto copied = QApplication::clipboard()->image();
        QCOMPARE(copied.size(), QSize(210, 160));
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(60, 60), QColor(Qt::white));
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
        const auto preview = [&] {
            const auto view = overlay_->grab();
            return view.toImage().pixelColor(QPoint(118, 175) * view.devicePixelRatio());
        };
        QVERIFY(toggle() && !toggle()->isChecked());
        QVERIFY(!overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowColor")));

        // Hovering or right-clicking while shadow is disabled does not open the palette or clear the selection.
        QEnterEvent enter(QPointF(8, 8), QPointF(8, 8), QPointF(toggle()->mapToGlobal(QPoint(8, 8))));
        QApplication::sendEvent(toggle(), &enter);
        QTest::mouseClick(toggle(), Qt::RightButton);
        QVERIFY(!overlay_->findChild<PopoverBubble*>(QStringLiteral("captureShadowColorPopover")));
        QVERIFY(toggle()->isVisible());

        // Enabling shadow allows hovering to reveal the color palette and leaving to auto-hide it.
        QTest::mouseClick(toggle(), Qt::LeftButton);
        const auto blackShadow = preview();
        QApplication::sendEvent(toggle(), &enter);
        auto* palette = overlay_->findChild<PopoverBubble*>(QStringLiteral("captureShadowColorPopover"));
        QVERIFY(palette && palette->isVisible());
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(toggle(), &leave);
        QTRY_VERIFY(!palette->isVisible());

        // Right-clicking the enabled shadow button opens the palette pinned without dismissing the selection.
        QTest::mouseClick(toggle(), Qt::RightButton);
        QVERIFY(palette->isVisible());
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

        QTest::mouseClick(toggle(), Qt::RightButton);
        QVERIFY(palette->isVisible());
        QTest::keyClick(overlay_, Qt::Key_Escape);
        QVERIFY(overlay_ && !palette->isVisible());
        QTest::mouseClick(toggle(), Qt::RightButton);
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
        QVERIFY(toggle()->isChecked());
        QVERIFY(!overlay_->findChild<QToolButton*>(QStringLiteral("captureShadowColor")));
        QCOMPARE(preview(), customShadow);
        QTest::mouseClick(toggle(), Qt::LeftButton);
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), (Shadow{false, remembered.color}));
        overlay_->close();
        QTRY_VERIFY(overlay_.isNull());

        CapturePreferences exportPrefs;
        exportPrefs.screenshotExportShadow = true;
        showOverlay(image, exportPrefs);
        overlay_->selectRegion(region);
        QVERIFY(!toggle()->isChecked());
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

        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("qrResultBubble")));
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
        QTest::mouseClick(webBadge, Qt::LeftButton);
        const auto* card = overlay_->findChild<QWidget*>(QStringLiteral("qrResultBubble"));
        QVERIFY(card && card->isVisible());
        auto* text = card->findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"));
        auto* link = card->findChild<QPushButton*>(QStringLiteral("qrOpenLink"));
        auto* copy = card->findChild<QPushButton*>(QStringLiteral("qrCopyContent"));
        QVERIFY(text && link && copy);
        QVERIFY(copy->text().isEmpty() && !copy->icon().isNull());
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
        QrResultCard card(&host);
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
        QVERIFY(!overlay_->findChild<QWidget*>(QStringLiteral("qrResultBubble")));
        QTest::keyClick(overlay_, Qt::Key_Q);
        auto* card = overlay_->findChild<QWidget*>(QStringLiteral("qrResultBubble"));
        QVERIFY(card && card->isVisible());
        auto* text = card->findChild<QPlainTextEdit*>(QStringLiteral("qrResultText"));
        auto* copy = card->findChild<QPushButton*>(QStringLiteral("qrCopyContent"));
        auto* open = card->findChild<QPushButton*>(QStringLiteral("qrOpenLink"));
        QVERIFY(text && copy && open);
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
        auto* saveCollage = editor_->findChild<QPushButton*>(QStringLiteral("collageSave"));
        QVERIFY(saveCollage && saveCollage->isEnabled());
        saveCollage->click();
        dialog = editor_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        dialog->setDirectory(temp_.path());
        dialog->selectNameFilter(dialog->nameFilters().at(1));
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QStringLiteral("selected-editor"));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QCOMPARE(QImageReader::imageFormat(temp_.filePath(QStringLiteral("selected-editor.jpg"))), QByteArrayLiteral("jpeg"));
        QVERIFY(!QFileInfo::exists(temp_.filePath(QStringLiteral("selected-editor.png"))));
    }

    void exportsIdenticalRetinaPixelsFromOverlayAndHandsOffToCollageEditor()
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
        auto* layers = editor_->findChild<QListWidget*>(QStringLiteral("collageLayers"));
        auto* saveCollage = editor_->findChild<QPushButton*>(QStringLiteral("collageSave"));
        QVERIFY(layers && saveCollage && saveCollage->isEnabled());
        QCOMPARE(layers->count(), 1);
        saveCollage->click();
        dialog = editor_->findChild<QFileDialog*>();
        QVERIFY(dialog);
        const auto editorPath = temp_.filePath("retina-editor.png");
        dialog->selectFile(editorPath);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QVERIFY(!ImageIO::read(editorPath).isNull());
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
        QTemporaryDir tempOutput;
        QVERIFY(tempOutput.isValid());
        preferences.output(CaptureOutputKind::Screenshot).directory = tempOutput.path();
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
        if (tool == CaptureTool::Pin) {
            QTRY_COMPARE(savedCaptures().size(), 1);
            const auto captures = savedCaptures();
            QCOMPARE(captures.size(), 1);
            QVERIFY(captures.first().path.startsWith(tempOutput.path()));
            QVERIFY(!ImageIO::read(captures.first().path).isNull());
        } else {
            QVERIFY(savedCaptures().isEmpty());
        }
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
};

} // namespace

ZISNAP_UI_TEST_MAIN(OverlaySelectionTests, "ZiSnapOverlaySelectionTests")
#include "overlay_selection_tests.moc"
