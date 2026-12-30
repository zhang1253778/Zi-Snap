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
#include <QFontMetrics>
#include <QInputMethodEvent>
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

class OverlayAnnotationTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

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
        QCOMPARE(slider->value(), firstWidth);
        QCOMPARE(previewColor(secondInk), red);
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
        expected.size(AnnotationTool::Arrow) = firstWidth;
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
        QCOMPARE(displayedColor(), blue);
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
        // Reselecting an older mark does not overwrite the active drawing default (blue).
        if (tool == AnnotationTool::Line) clickSubTool(CaptureToolbar::Item::Line);
        else clickTool(toolName);
        QCOMPARE(displayedColor(), blue);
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
        addMark(next, blue);
        QCOMPARE(clipboardImage().convertToFormat(image.format()), expected.render(image, region));

        // Opening a fresh overlay resets both selected tool (none) and color (default red).
        showOverlay(image);
        overlay_->selectRegion(region);
        for (auto* btn : overlay_->findChildren<QToolButton*>()) {
            if (btn->isCheckable() && btn->defaultAction() && btn->defaultAction()->isCheckable()) {
                QVERIFY(!btn->isChecked());
            }
        }
        if (auto* options = overlay_->findChild<QWidget*>(QStringLiteral("annotationOptions"))) {
            QVERIFY(!options->isVisible());
        }
        if (tool == AnnotationTool::Line) clickSubTool(CaptureToolbar::Item::Line);
        else clickTool(toolName);
        auto* freshColorButton = overlay_->findChild<QToolButton*>(QStringLiteral("annotationColorPicker"));
        QVERIFY(freshColorButton && freshColorButton->isVisible());
        const auto freshSwatch = freshColorButton->icon().pixmap(freshColorButton->iconSize()).toImage();
        QCOMPARE(freshSwatch.pixelColor(freshSwatch.rect().center()), defaultAnnotationColor);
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
        QStringList mapToWarnings;
        static QStringList* activeWarnings = nullptr;
        activeWarnings = &mapToWarnings;
        const auto prevHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (activeWarnings && msg.contains(QStringLiteral("QWidget::mapTo"))) {
                activeWarnings->append(msg);
            }
            if (type == QtFatalMsg) abort();
            fprintf(stderr, "%s\n", qPrintable(msg));
        });
        const auto restoreHandler = qScopeGuard([prevHandler] {
            activeWarnings = nullptr;
            qInstallMessageHandler(prevHandler);
        });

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

        // Number tool -> Emoji popover with 28 SnowAir emojis (must anchor without mapTo warning)
        clickTool(QStringLiteral("编号"));
        auto* emojiBtn = overlay_->findChild<QToolButton*>(QStringLiteral("numEmoji"));
        QVERIFY(emojiBtn && emojiBtn->isVisible());
        emojiBtn->click();
        QVERIFY(nested->isVisible());
        QCOMPARE(nested->findChildren<QToolButton*>().size(), 28);
        QVERIFY(nested->x() > 0 && nested->y() > 0);

        // Polygon & Marker first-click nested popovers also rebuild buttons cleanly without warnings
        clickTool(QStringLiteral("矩形"));
        auto* polyBtn = overlay_->findChild<QToolButton*>(QStringLiteral("formPolygon"));
        QVERIFY(polyBtn && polyBtn->isVisible());
        polyBtn->click();
        QVERIFY(nested->isVisible());

        clickTool(QStringLiteral("画笔"));
        auto* markerBtn = overlay_->findChild<QToolButton*>(QStringLiteral("penMarker"));
        QVERIFY(markerBtn && markerBtn->isVisible());
        markerBtn->click();
        QVERIFY(nested->isVisible());

        QVERIFY2(mapToWarnings.isEmpty(), qPrintable(mapToWarnings.join(QStringLiteral(" | "))));
    }

    void sizesTextEditorToFourCjkCharsAndGrowsWithInput()
    {
        QImage image(QApplication::primaryScreen()->size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        showOverlay(image);
        const QRectF region(80, 80, 620, 260);
        overlay_->selectRegion(region);
        QTRY_VERIFY(overlay_->isActiveWindow());
        clickTool(QStringLiteral("文字"));

        const QPoint origin(120, 135);
        QTest::mouseClick(overlay_, Qt::LeftButton, {}, origin);
        auto* input = overlay_->findChild<QLineEdit*>(QStringLiteral("annotationTextEditor"));
        QVERIFY(input && input->isVisible());

        const QFontMetrics metrics(input->font());
        const int expectedInitial = metrics.horizontalAdvance(QStringLiteral("输入文字")) + 18;
        QCOMPARE(input->font().pixelSize(), 24);
        QVERIFY(input->styleSheet().contains(QStringLiteral("font-size: 24px")));
        QCOMPARE(input->width(), expectedInitial);
        QVERIFY(input->width() < qFloor(region.right()) - input->x());

        // Adjusting size, bold, and italic before typing keeps the text box open and updates it live.
        auto* slider = overlay_->findChild<PropSlider*>(QStringLiteral("annotationSizeSlider"));
        QVERIFY(slider && slider->isVisible());
        QCOMPARE(slider->value(), 24);
        auto* track = slider->childAt(QPoint(8, slider->height() / 2));
        QVERIFY(track);
        QTest::mouseClick(track, Qt::LeftButton, {}, track->rect().center());
        QVERIFY(input->isVisible());
        const int resizedValue = slider->value();
        QVERIFY(resizedValue > 24);
        QCOMPARE(input->font().pixelSize(), resizedValue);
        QVERIFY(input->styleSheet().contains(QStringLiteral("font-size: %1px").arg(resizedValue)));
        QVERIFY(input->width() > expectedInitial);

        auto* boldBtn = overlay_->findChild<QToolButton*>(QStringLiteral("textBold"));
        auto* italicBtn = overlay_->findChild<QToolButton*>(QStringLiteral("textItalic"));
        QVERIFY(boldBtn && italicBtn);
        QTest::mouseClick(boldBtn, Qt::LeftButton);
        QVERIFY(input->isVisible());
        QVERIFY(input->font().bold());
        QTest::mouseClick(italicBtn, Qt::LeftButton);
        QVERIFY(input->isVisible());
        QVERIFY(input->font().italic());

        // Reset back to 24px normal for width-growth assertions.
        slider->setValue(24);
        QTest::mouseClick(overlay_->findChild<QToolButton*>(QStringLiteral("textBold")), Qt::LeftButton);
        QTest::mouseClick(overlay_->findChild<QToolButton*>(QStringLiteral("textItalic")), Qt::LeftButton);
        QCOMPARE(input->font().pixelSize(), 24);
        QCOMPARE(input->width(), expectedInitial);

        // Typing within 4 CJK characters keeps the minimum 4-char width.
        input->setText(QStringLiteral("测试"));
        QCOMPARE(input->width(), expectedInitial);

        // Typing beyond 4 CJK characters expands smoothly.
        input->setText(QStringLiteral("这是一段会自动变宽的中文标注文字"));
        const int expandedWidth = input->width();
        QVERIFY(expandedWidth > expectedInitial);
        QVERIFY(expandedWidth <= qFloor(region.right()) - input->x());

        // IME preedit expands before commit.
        QInputMethodEvent ime(QStringLiteral("zhongwen"), {});
        QCoreApplication::sendEvent(input, &ime);
        QVERIFY(input->width() > expandedWidth);

        // Clearing shrinks back to the 4-CJK-character minimum width.
        QInputMethodEvent clearIme(QString{}, {});
        QCoreApplication::sendEvent(input, &clearIme);
        input->clear();
        QCOMPARE(input->width(), expectedInitial);

        // Very long text clamps inside the selection right border.
        input->setText(QString(60, QChar(0x6D4B)));
        QCOMPARE(input->width(), qFloor(region.right()) - input->x());
    }
};

} // namespace

ZISNAP_UI_TEST_MAIN(OverlayAnnotationTests, "ZiSnapOverlayAnnotationTests")
#include "overlay_annotation_tests.moc"
