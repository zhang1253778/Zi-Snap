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

class WorkspaceTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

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
        const auto unbordered = picture->grab().toImage();
        QCOMPARE(unbordered.pixelColor(unbordered.width() / 2, 1), QColor(Qt::white));
        pinAction(*pin, QStringLiteral("显示边框"));
        const auto bordered = picture->grab().toImage();
        QCOMPARE(bordered.pixelColor(bordered.width() / 2, 1), QColor("#34c759"));
        pinAction(*pin, QStringLiteral("显示边框"));
        QCOMPARE(picture->grab().toImage(), unbordered);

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
            if (window->objectName() == QStringLiteral("pinnedImage")
                && window->geometry() == secondPosition.adjusted(-20, -20, 20, 20)) other = window;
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
            if (window->objectName() == QStringLiteral("pinnedImage")
                && window->geometry() == thirdPosition.adjusted(-20, -20, 20, 20)) late = window;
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
        QCOMPARE(picture->size(), QSize(132, 88));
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
        QCOMPARE(pin->findChild<QLabel*>(QStringLiteral("workspaceImage"))->size(), QSize(120, 200));

        // In-place annotation mode via menu starts with no tool selected and default red color
        pinAction(*pin, QStringLiteral("原位编辑"));
        QWidget* editBar = nullptr;
        QWidget* editOptions = nullptr;
        for (auto* w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QStringLiteral("captureToolbar") && w->isVisible()
                && w->findChild<QToolButton*>(QStringLiteral("pinEditDone"))) {
                editBar = w;
            } else if (w->objectName() == QStringLiteral("annotationOptions")) {
                editOptions = w;
            }
        }
        QVERIFY(editBar);
        QVERIFY(editOptions);
        auto checkedToolCount = [&] {
            int count = 0;
            for (auto* btn : editBar->findChildren<QToolButton*>()) {
                if (btn->defaultAction() && btn->isCheckable() && btn->isChecked()) ++count;
            }
            return count;
        };
        QCOMPARE(checkedToolCount(), 0);
        QVERIFY(!editOptions->isVisible());

        // Pin edit bar provides drag handle, shadow toggle (reusing setPinShadow), and opacity slider popover.
        QVERIFY(editBar->findChild<QToolButton*>(QStringLiteral("toolbarDragHandle")));
        auto* shadowBtn = editBar->findChild<QToolButton*>(QStringLiteral("pinEditShadow"));
        auto* opacityBtn = editBar->findChild<QToolButton*>(QStringLiteral("pinEditOpacity"));
        QVERIFY(shadowBtn && shadowBtn->isCheckable() && shadowBtn->isChecked());
        QVERIFY(opacityBtn && opacityBtn->isCheckable() && !opacityBtn->isChecked());
        auto* picture = pin->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(picture);
        shadowBtn->click();
        QVERIFY(!shadowBtn->isChecked());
        QCOMPARE(pin->size(), picture->size());
        shadowBtn->click();
        QVERIFY(shadowBtn->isChecked());
        QCOMPARE(pin->size(), picture->size() + QSize(40, 40));

        // Pin edit bar tracks ThemeManager toolbar size (Small/Medium/Large) and live layout edits.
        auto pinPrefs = CapturePreferences::load();
        const auto savedAppearance = pinPrefs.toolbarAppearance;
        const auto savedPinLayout = pinPrefs.toolbarLayout(CaptureToolbar::Kind::Pin);
        pinPrefs.toolbarAppearance.size = 2;
        themes_.setToolbarAppearance(pinPrefs.toolbarAppearance);
        QCoreApplication::processEvents();
        QCOMPARE(editBar->findChild<QToolButton*>(QStringLiteral("pinEditDone"))->height(), 40);
        pinPrefs.toolbarLayout(CaptureToolbar::Kind::Pin) = CaptureToolbar::moved(savedPinLayout, CaptureToolbar::Item::PinShadow, -1, CaptureToolbar::Kind::Pin);
        QVERIFY(pinPrefs.save());
        themes_.notifyToolbarLayoutsChanged();
        QCoreApplication::processEvents();
        QVERIFY(!editBar->findChild<QToolButton*>(QStringLiteral("pinEditShadow")));
        pinPrefs.toolbarAppearance = savedAppearance;
        pinPrefs.toolbarLayout(CaptureToolbar::Kind::Pin) = savedPinLayout;
        QVERIFY(pinPrefs.save());
        themes_.setToolbarAppearance(savedAppearance);
        themes_.notifyToolbarLayoutsChanged();
        QCoreApplication::processEvents();
        opacityBtn = editBar->findChild<QToolButton*>(QStringLiteral("pinEditOpacity"));
        QVERIFY(opacityBtn);

        opacityBtn->click();
        QVERIFY(opacityBtn->isChecked());
        QWidget* opacityPop = nullptr;
        for (auto* w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QStringLiteral("pinOpacityPopover") && w->isVisible()) {
                opacityPop = w;
                break;
            }
        }
        QVERIFY(opacityPop);
        auto* pinOpacitySlider = opacityPop->findChild<PropSlider*>(QStringLiteral("nestedPropSlider"));
        QVERIFY(pinOpacitySlider);
        QCOMPARE(pinOpacitySlider->value(), 65);
        pinOpacitySlider->setValue(45);
        QCOMPARE(qRound(pin->windowOpacity() * 100), 45);

        auto* penBtn = [&]() -> QToolButton* {
            for (auto* btn : editBar->findChildren<QToolButton*>()) {
                if (btn->accessibleName() == QStringLiteral("画笔")) return btn;
            }
            return nullptr;
        }();
        QVERIFY(penBtn);
        penBtn->click();
        QVERIFY(!opacityPop->isVisible());
        QVERIFY(!opacityBtn->isChecked());
        QVERIFY(editOptions->isVisible());
        auto* colorBtn = editOptions->findChild<QToolButton*>(QStringLiteral("annotationColorPicker"));
        QVERIFY(colorBtn);
        colorBtn->click();
        QWidget* colorPop = nullptr;
        for (auto* w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QStringLiteral("colorPopover") && w->isVisible()) {
                colorPop = w;
                break;
            }
        }
        QVERIFY(colorPop);
        for (auto* btn : colorPop->findChildren<QToolButton*>()) {
            if (btn->accessibleName() == QStringLiteral("黑色")) {
                btn->click();
                break;
            }
        }
        editBar->findChild<QToolButton*>(QStringLiteral("pinEditDone"))->click();
        QVERIFY(!editBar->isVisible());

        // Re-entering in-place edit resets both tool selection and color to default red
        pinAction(*pin, QStringLiteral("原位编辑"));
        QVERIFY(editBar->isVisible());
        QCOMPARE(checkedToolCount(), 0);
        QVERIFY(!editOptions->isVisible());
        penBtn->click();
        QVERIFY(editOptions->isVisible());
        const auto resetSwatch = colorBtn->icon().pixmap(colorBtn->iconSize()).toImage();
        QCOMPARE(resetSwatch.pixelColor(resetSwatch.rect().center()), defaultAnnotationColor);
        editBar->findChild<QToolButton*>(QStringLiteral("pinEditDone"))->click();
        QVERIFY(!editBar->isVisible());
    }

    void pinWindowFollowsScreenshotShadowColorAndTogglesShadow()
    {
        QImage image(220, 120, QImage::Format_RGB32);
        image.fill(Qt::white);
        const auto origin = QApplication::primaryScreen()->availableGeometry().topLeft();

        // 1. Even with screenshot export shadow disabled, pin opens with default elevated neutral shadow.
        CapturePreferences::saveScreenshotShadow({false, QColor(22, 119, 255, 64)});
        showPinnedImage(image, QRectF(origin + QPoint(80, 80), image.size()));
        QPointer<QWidget> defaultPin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(defaultPin && defaultPin->isVisible());
        auto* defaultPicture = defaultPin->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(defaultPicture);
        QCOMPARE(defaultPicture->size(), image.size());
        QCOMPARE(defaultPin->size(), image.size() + QSize(40, 40));
        const QImage defaultShot = defaultPin->grab().toImage();
        const QColor defaultShadowPx = defaultShot.pixelColor(defaultShot.width() / 2, defaultShot.height() - 12);
        QVERIFY(defaultShadowPx.alpha() > 0 && defaultShadowPx.alpha() < 255);
        defaultPin->close();
        QTRY_VERIFY(defaultPin.isNull());

        // 2. When screenshot shadow is enabled with a custom color, pin follows that color.
        CapturePreferences::saveScreenshotShadow({true, QColor(0, 220, 40, 180)});
        showPinnedImage(image, QRectF(origin + QPoint(80, 80), image.size()));
        QPointer<QWidget> pin = windowNamed(QStringLiteral("pinnedImage"));
        QVERIFY(pin && pin->isVisible());
        const auto closePin = qScopeGuard([&] { if (pin) pin->close(); });
        auto* picture = pin->findChild<QLabel*>(QStringLiteral("workspaceImage"));
        QVERIFY(picture);

        QCOMPARE(picture->size(), image.size());
        QCOMPARE(pin->size(), image.size() + QSize(40, 40));
        const QPoint imageTopLeft = pin->mapToGlobal(picture->pos());
        const QImage withShadow = pin->grab().toImage();
        const QColor shadowPx = withShadow.pixelColor(withShadow.width() / 2, withShadow.height() - 12);
        QVERIFY(shadowPx.alpha() > 0);
        QVERIFY(shadowPx.green() > shadowPx.red());

        // Hover shadow button toggles the shadow off without shifting the image on screen.
        const QPoint shadowBtnPos(picture->width() - 10 - 32 * 3 - 8 * 2 + 16, 10 + 16);
        QMouseEvent hover(QEvent::MouseMove, shadowBtnPos, picture->mapToGlobal(shadowBtnPos),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(picture, &hover);
        QTest::mouseClick(picture, Qt::LeftButton, {}, shadowBtnPos);
        QCOMPARE(pin->size(), image.size());
        QCOMPARE(pin->mapToGlobal(picture->pos()), imageTopLeft);

        // Context menu "显示阴影" re-enables the colored shadow and keeps the image stationary.
        pinAction(*pin, QStringLiteral("显示阴影"));
        QCOMPARE(pin->size(), image.size() + QSize(40, 40));
        QCOMPARE(pin->mapToGlobal(picture->pos()), imageTopLeft);

        // Left double-click closes the pinned image by default.
        QTest::mouseDClick(picture, Qt::LeftButton, {}, picture->rect().center());
        QTRY_VERIFY(pin.isNull());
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

    void polishesRuntimePreferencesBubbleSliderAndCollageLock()
    {
        CapturePreferences prefs;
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
        {
            // Opening a fresh demo canvas resets back to configured initial defaults (never carries over across sessions).
            auto* fresh = new RegionOverlay(themes_, screen, blank, {}, prefs, {}, {}, true);
            fresh->show();
            QTRY_VERIFY(fresh->isActiveWindow());
            auto* slider = fresh->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"));
            QVERIFY(slider && slider->isVisible());
            QCOMPARE(slider->value(), prefs.initialTools.lineWidth);
            fresh->close();
        }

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
        lockBtn->click();
        lockBtn->click();
        QCOMPARE(lockBtn->findChildren<QObject*>(QStringLiteral("__editorChromeIconBinding"), Qt::FindDirectChildrenOnly).size(), 1);
    }
};

} // namespace

ZISNAP_UI_TEST_MAIN(WorkspaceTests, "ZiSnapWorkspaceTests")
#include "workspace_tests.moc"
