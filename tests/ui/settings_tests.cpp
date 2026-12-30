#include "support/ui_test_harness.h"
#include "capture/long_capture.h"
#include "common/prop_slider.h"
#include "config/capture_history.h"
#include "editor/image_workspace.h"
#include "text/quick_translation_session.h"
#include "text/text_tools.h"
#include "translation_key.h"
#include "overlay/region_overlay.h"
#include "theme/brand_icons.h"
#include "text/translation_service.h"
#include "common/floating_tip.h"
#include "common/popup_menu.h"
#include "settings/settings_controls.h"
#include "settings/settings_window.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSet>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyleHints>
#include <QTabBar>
#include <QTest>
#include <QToolButton>
#include <QWheelEvent>
#include <QtEndian>

#include <algorithm>
#include <memory>
#include <utility>

namespace {

class SettingsTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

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

    void ordersAndEditsGlobalShortcuts()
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
        QCOMPARE(buttons.size(), globalShortcutCount);
        QCOMPARE(buttons[0]->accessibleName(), QStringLiteral("区域截图"));
        QCOMPARE(buttons[1]->accessibleName(), QStringLiteral("快捷剪贴板"));
        auto* translate = buttons[2];
        QCOMPARE(translate->accessibleName(), QStringLiteral("快捷翻译"));
        QCOMPARE(translate->text(), QStringLiteral("点击设置"));
        const auto recordFor = [&](const QString& name) {
            for (auto* button : buttons) if (button->accessibleName() == name) return button;
            return static_cast<QPushButton*>(nullptr);
        };
        auto* longCapture = recordFor(QStringLiteral("滚动长截图"));
        QVERIFY(longCapture);
        QCOMPARE(longCapture->text(), QStringLiteral("点击设置"));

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

    void settingsHelpUsesInvertedTextInBothThemes()
    {
        const auto restoreTheme = qScopeGuard([&] { themes_.setPreference(Qt::ColorScheme::Light); });
        SettingsWindow settings(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        settings.show();
        settings.selectClipboardSettings();
        auto* tabs = settings.findChild<QTabBar*>(QStringLiteral("featureTabs"));
        const auto buttons = settings.findChildren<QPushButton*>(QStringLiteral("settingHelp"));
        QVERIFY(tabs && !buttons.isEmpty());

        for (const auto scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark}) {
            themes_.setPreference(scheme);
            const auto& tokens = themes_.tokens();
            QSet<QPushButton*> checked;
            for (int tab = 0; tab < tabs->count(); ++tab) {
                tabs->setCurrentIndex(tab);
                for (auto* help : buttons) {
                    if (!help->isVisible()) continue;
                    const auto position = help->rect().center();
                    QEnterEvent enter(position, help->mapTo(&settings, position), help->mapToGlobal(position));
                    QApplication::sendEvent(help, &enter);
                    const auto labels = settings.findChildren<QLabel*>(QStringLiteral("settingHelpText"));
                    const auto visible = std::ranges::find_if(labels, &QLabel::isVisible);
                    QVERIFY2(visible != labels.end(), qPrintable(help->accessibleName()));
                    auto* label = *visible;
                    QVERIFY(!label->text().isEmpty());
                    QCOMPARE(label->palette().color(QPalette::WindowText), tokens.hoverTipFg);

                    auto* bubble = label->window();
                    const auto painted = bubble->grab().toImage().convertToFormat(QImage::Format_ARGB32);
                    QCOMPARE(painted.pixelColor(qRound(4 * painted.devicePixelRatio()), painted.height() / 2), tokens.hoverTipBg);
                    bool contrastingText = false;
                    for (int y = 0; y < painted.height() && !contrastingText; ++y) {
                        const auto* pixels = reinterpret_cast<const QRgb*>(painted.constScanLine(y));
                        contrastingText = std::any_of(pixels, pixels + painted.width(), [&](QRgb pixel) {
                            return qAlpha(pixel) == 255 && qAbs(QColor::fromRgb(pixel).lightness() - tokens.hoverTipFg.lightness()) <= 24;
                        });
                    }
                    QVERIFY2(contrastingText, qPrintable(help->accessibleName()));
                    QEvent leave(QEvent::Leave);
                    QApplication::sendEvent(help, &leave);
                    checked.insert(help);
                }
            }
            QCOMPARE(checked.size(), buttons.size());
        }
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

#ifdef Q_OS_MACOS
    void refreshesAccessibilityStatusInBothFeatureTabs()
    {
        accessibilityPermissionGranted = false;
        accessibilityPermissionRequests = 0;
        const auto resetPermission = qScopeGuard([] {
            accessibilityPermissionGranted = false;
            accessibilityPermissionRequests = 0;
        });
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectClipboardSettings();
        const auto buttons = window.findChildren<QPushButton*>(QStringLiteral("accessibilityPermission"));
        QCOMPARE(buttons.size(), 2);
        for (const auto* button : buttons) {
            QCOMPARE(button->text(), QStringLiteral("请求权限"));
            QVERIFY(button->isEnabled());
        }
        QCOMPARE(accessibilityPermissionRequests, 0);
        const auto clipboardButton = std::ranges::find_if(buttons, &QPushButton::isVisible);
        QVERIFY(clipboardButton != buttons.end());
        (*clipboardButton)->click();
        QCOMPARE(accessibilityPermissionRequests, 1);

        accessibilityPermissionGranted = true;
        emit qApp->applicationStateChanged(Qt::ApplicationActive);
        for (auto* button : buttons) {
            QCOMPARE(button->text(), QStringLiteral("已开启"));
            QVERIFY(!button->isEnabled());
            button->click();
        }
        QCOMPARE(accessibilityPermissionRequests, 1);
        QVERIFY(window.findChild<QLabel*>(QStringLiteral("message"))->text().isEmpty());

        accessibilityPermissionGranted = false;
        window.findChild<QTabBar*>(QStringLiteral("featureTabs"))->setCurrentIndex(0);
        for (const auto* button : buttons) {
            QCOMPARE(button->text(), QStringLiteral("请求权限"));
            QVERIFY(button->isEnabled());
        }
        QCOMPARE(accessibilityPermissionRequests, 1);
    }
#endif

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
        auto* status = settings.findChild<QLabel*>(QStringLiteral("ocrStatus"));
        auto* ppPanel = settings.findChild<QWidget*>(QStringLiteral("ppOcrPanel"));
        auto* jumpPp = settings.findChild<QPushButton*>(QStringLiteral("ocrJumpToPpOcr"));
        QVERIFY(choice && status && ppPanel && jumpPp);
        QTRY_VERIFY(choice->isEnabled());
        QCOMPARE(choice->currentData().toInt(), int(OcrEngine::Automatic));
        QCOMPARE(status->accessibleName(), QStringLiteral("OCR 后端"));
        QVERIFY(status->isVisible());
        QVERIFY(status->text().contains(QStringLiteral("Tesseract")));
        QVERIFY(!ppPanel->isVisible());

        // Switching to PP-OCRv6 (via shortcut button or dropdown) reveals the model panel in-place.
        if (jumpPp->isVisible()) {
            jumpPp->click();
        } else {
            choice->setCurrentIndex(choice->findData(int(OcrEngine::PpOcr)));
        }
        QCOMPARE(CapturePreferences::load().ocrEngine, OcrEngine::PpOcr);
        QVERIFY(ppPanel->isVisible());
        QVERIFY(!status->isVisible());

        choice->setCurrentIndex(choice->findData(int(OcrEngine::Tesseract)));
        QCOMPARE(CapturePreferences::load().ocrEngine, OcrEngine::Tesseract);
        QVERIFY(!ppPanel->isVisible());
        QVERIFY(status->isVisible());
        QVERIFY(status->text().contains(QStringLiteral("Tesseract")));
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

        auto* shadowToggle = window.findChild<QCheckBox*>(QStringLiteral("screenshotExportShadow"));
        auto* resetFeature = window.findChild<QPushButton*>(QStringLiteral("resetFeatureTab"));
        QVERIFY(shadowToggle && resetFeature);
        QVERIFY(!shadowToggle->isChecked());
        shadowToggle->click();
        QVERIFY(CapturePreferences::load().screenshotExportShadow);
        QVERIFY(resetFeature->isEnabled());
        resetFeature->click();
        QVERIFY(!CapturePreferences::load().screenshotExportShadow);
        QVERIFY(!shadowToggle->isChecked());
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
        doubleClick->setCurrentIndex(0);
        QCOMPARE(CapturePreferences::load().finishAction, CapturePreferences::FinishAction::SaveCopyImage);
        QCOMPARE(CapturePreferences::load().pinWheel, CapturePreferences::PinWheel::Opacity);
        QVERIFY(!CapturePreferences::load().pinCloseOnDoubleClick);
        auto* reset = window.findChild<QPushButton*>(QStringLiteral("resetFeatureTab"));
        QVERIFY(reset->isEnabled());
        reset->click();
        QVERIFY(!reset->isEnabled());
        QCOMPARE(wheel->currentIndex(), 0);
        QCOMPARE(doubleClick->currentIndex(), 1);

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
        window.selectClipboardSettings();
        auto* wheel = window.findChild<QComboBox*>(QStringLiteral("pinWheelAction"));
        wheel->setCurrentIndex(2);
        QCOMPARE(wheel->currentIndex(), 0);
        QCOMPARE(CapturePreferences::load().pinWheel, CapturePreferences::PinWheel::Zoom);
    }

    void usesConfiguredPinAppearanceWheelAndDoubleClick()
    {
        CapturePreferences preferences;
        preferences.pinBorder = true;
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
        QTest::newRow("clipboard") << 4;
        QTest::newRow("other") << 5;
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
        custom.pinCloseOnDoubleClick = false;
        custom.recordingFormat = RecordingFormat::Gif;
        custom.recordSystemAudio = true;
        custom.recordMicrophone = true;
        custom.ocrReflow = true;
        custom.quickTranslateNewSession = true;
        custom.historyHoverPreview = false;
        custom.clipboardHistoryEnabled = false;
        custom.clipboardHoverPreview = false;
        custom.clipboardAutoPaste = false;
        custom.clipboardRecordText = false;
        custom.clipboardRecordImages = false;
        custom.clipboardRecordFiles = false;
        custom.clipboardEntryLimit = 40;
        custom.clipboardDiskBudgetMiB = 128;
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
                                 QStringLiteral("识别模型"), QStringLiteral("剪贴板"), QStringLiteral("其他功能")};
        QCOMPARE(tabs->count(), titles.size());
        QCOMPARE(tabs->elideMode(), Qt::ElideNone);
        for (int index = 0; index < titles.size(); ++index) QCOMPARE(tabs->tabText(index), titles.at(index));
        QCOMPARE(tabs->currentIndex(), 0);
        tabs->setCurrentIndex(tab);

        if (tab == 3) {
            auto* options = window.findChild<QWidget*>(QStringLiteral("customTranslationOptions"));
            auto* service = window.findChild<QComboBox*>(QStringLiteral("translationProvider"));
            QVERIFY(options && service);
            QVERIFY(options->isVisible());
            QCOMPARE(service->currentData().toInt(), int(Provider::LibreTranslate));
            service->setCurrentIndex(service->findData(int(Provider::Online)));
            QVERIFY(!options->isVisible());
            service->setCurrentIndex(service->findData(int(Provider::LibreTranslate)));
            QVERIFY(options->isVisible());
            reset->click();
            QCOMPARE(tabs->currentIndex(), tab);
            QVERIFY(!options->isVisible());
        } else {
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("customTranslationOptions")));
            reset->click();
            QCOMPARE(tabs->currentIndex(), tab);
        }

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
        QCOMPARE(actual.historyHoverPreview, tab == 5 ? defaults.historyHoverPreview : custom.historyHoverPreview);
        const auto& clipboard = tab == 4 ? defaults : custom;
        QCOMPARE(actual.clipboardHistoryEnabled, clipboard.clipboardHistoryEnabled);
        QCOMPARE(actual.clipboardHoverPreview, clipboard.clipboardHoverPreview);
        QCOMPARE(actual.clipboardAutoPaste, clipboard.clipboardAutoPaste);
        QCOMPARE(actual.clipboardRecordText, clipboard.clipboardRecordText);
        QCOMPARE(actual.clipboardRecordImages, clipboard.clipboardRecordImages);
        QCOMPARE(actual.clipboardRecordFiles, clipboard.clipboardRecordFiles);
        QCOMPARE(actual.clipboardEntryLimit, clipboard.clipboardEntryLimit);
        QCOMPARE(actual.clipboardDiskBudgetMiB, clipboard.clipboardDiskBudgetMiB);
        QCOMPARE(actual.featureTips, tab == 5 ? defaults.featureTips : custom.featureTips);
        QCOMPARE(actual.recordFramesPerSecond, tab == 1 ? defaults.recordFramesPerSecond : custom.recordFramesPerSecond);
        QCOMPARE(actual.copyAutomatically, tab == 2 ? defaults.copyAutomatically : custom.copyAutomatically);
        QCOMPARE(actual.recordHistory, tab == 2 ? defaults.recordHistory : custom.recordHistory);
        QCOMPARE(actual.screenshotCornerRadius, tab == 2 ? defaults.screenshotCornerRadius : custom.screenshotCornerRadius);
        QCOMPARE(actual.fileOutput, tab == 2 ? defaults.fileOutput : custom.fileOutput);
        QCOMPARE(actual.ocrEngine, tab == 3 ? defaults.ocrEngine : custom.ocrEngine);
        QCOMPARE(actual.toolbarAlignment, tab == 5 ? defaults.toolbarAlignment : custom.toolbarAlignment);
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
        QCOMPARE(popup->actions().size(), int(TranslationService::providers().size()));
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
        QTest::mouseClick(popup, Qt::LeftButton, {}, popup->actionGeometry(popup->actions().at(2)).center());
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
        auto* kindPicker = window.findChild<QComboBox*>(QStringLiteral("toolbarKindPicker"));
        auto* appearanceTabs = window.findChild<QTabBar*>(QStringLiteral("appearanceTabs"));
        QVERIFY(initBtn && initPanel && !initPanel->isVisible());
        QVERIFY(kindPicker && appearanceTabs);

        // Header tab bar width must stay stable across tab switches (no horizontal jump)
        QCoreApplication::processEvents();
        const int tabWidthOnToolbar = appearanceTabs->width();
        appearanceTabs->setCurrentIndex(1);
        QCoreApplication::processEvents();
        QCOMPARE(appearanceTabs->width(), tabWidthOnToolbar);
        auto* pinRadius = window.findChild<QSpinBox*>(QStringLiteral("pinBorderRadius"));
        QVERIFY(pinRadius);
        QCOMPARE(pinRadius->suffix(), QStringLiteral(" px"));
        // Verify SettingsSpinBox renders visible text inside its center edit area (never blank)
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("功能设置")) button->click();
        }
        auto* featureTabs = window.findChild<QTabBar*>(QStringLiteral("featureTabs"));
        QVERIFY(featureTabs);
        featureTabs->setCurrentIndex(1);
        QCoreApplication::processEvents();
        auto* fpsSpin = window.findChild<QSpinBox*>(QStringLiteral("recordingFrameRate"));
        QVERIFY(fpsSpin && fpsSpin->isVisible());
        auto* fpsEdit = fpsSpin->findChild<QLineEdit*>();
        QVERIFY(fpsEdit && fpsEdit->width() >= 50 && fpsEdit->height() >= 18);
        const QImage rendered = fpsSpin->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        const QRgb bg = rendered.pixel(rendered.width() / 2, 3);
        int textPixels = 0;
        for (int y = rendered.height() / 4; y < rendered.height() * 3 / 4; ++y) {
            for (int x = rendered.width() / 3; x < rendered.width() * 2 / 3; ++x) {
                if (rendered.pixel(x, y) != bg) ++textPixels;
            }
        }
        QVERIFY2(textPixels > 10, "SettingsSpinBox center text must render visibly");
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("外观设置")) button->click();
        }
        appearanceTabs->setCurrentIndex(0);
        QCoreApplication::processEvents();

        // Initial Properties toggle + inline back button
        initBtn->click();
        QVERIFY(initPanel->isVisible());
        auto* lineSlider = initPanel->findChild<PropSlider*>(QStringLiteral("initLineWidth"));
        QVERIFY(lineSlider);
        lineSlider->setValue(10);
        QCOMPARE(prefs.initialTools.lineWidth, 10);
        auto* backBtn = initPanel->findChild<QPushButton*>(QStringLiteral("backToToolbarLayout"));
        QVERIFY(backBtn);
        backBtn->click();
        QVERIFY(!initPanel->isVisible());
        QVERIFY(!initBtn->isChecked());

        // Switching to Pin toolbar keeps hidden pool scoped to Pin tools and updates preview title
        kindPicker->setCurrentIndex(int(CaptureToolbar::Kind::Pin));
        QCoreApplication::processEvents();
        auto* visibleList = window.findChild<QListWidget*>(QStringLiteral("visibleToolbarTools"));
        auto* hiddenList = window.findChild<QListWidget*>(QStringLiteral("hiddenToolbarTools"));
        auto* previewDialog = window.findChild<QDialog*>(QStringLiteral("toolbarPreviewDialog"));
        QVERIFY(visibleList && hiddenList && previewDialog);
        QCOMPARE(visibleList->count(), CaptureToolbar::defaults(CaptureToolbar::Kind::Pin).size());
        QCOMPARE(hiddenList->count(), 0);
        QCOMPARE(previewDialog->windowTitle(), QStringLiteral("贴图工具栏预览"));
        QCOMPARE(CaptureToolbar::Item(visibleList->item(0)->data(Qt::UserRole).toInt()), CaptureToolbar::Item::PinShadow);
        QCOMPARE(CaptureToolbar::Item(visibleList->item(visibleList->count() - 1)->data(Qt::UserRole).toInt()), CaptureToolbar::Item::PinDone);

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

    void loadsBrandIconsAcrossWindowTrayAndSettings()
    {
        QCOMPARE(snowAirIconFont(17).family(), QStringLiteral("ZiSnapIcons"));

        const QIcon app = BrandIcons::appIcon();
        QList<QSize> appSizes;
        for (const int size : {16, 20, 24, 32, 40, 48, 64, 128, 256}) {
            appSizes.append(QSize(size, size));
            const QImage image = app.pixmap(QSize(size, size), 1.0).toImage();
            QCOMPARE(image.size(), QSize(size, size));
            QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
            QCOMPARE(image.pixelColor(size / 2, size / 2).alpha(), 255);
            QVERIFY(image.pixelColor(size / 2, size / 2).lightness() < 32);
            QVERIFY(image.pixelColor(size / 6, size / 2).lightness() > 210);
        }
        const auto availableAppSizes = app.availableSizes();
        QCOMPARE(availableAppSizes.size(), appSizes.size());
        for (const QSize& size : appSizes) QVERIFY(availableAppSizes.contains(size));
        for (const int logicalSize : {40, 72}) {
            for (const qreal dpr : {1.0, 2.0}) {
                const QPixmap pixmap = BrandIcons::appPixmap(logicalSize, dpr);
                QCOMPARE(pixmap.size(), QSize(logicalSize, logicalSize) * dpr);
                QCOMPARE(pixmap.devicePixelRatio(), dpr);
                QCOMPARE(pixmap.toImage().pixelColor(0, 0).alpha(), 0);
            }
        }

        const QIcon light = BrandIcons::trayLightIcon();
        const QIcon dark = BrandIcons::trayDarkIcon();
        const QIcon lightActive = BrandIcons::trayLightAccentIcon();
        const QIcon darkActive = BrandIcons::trayDarkAccentIcon();
        for (const QIcon& variant : {light, dark, lightActive, darkActive}) {
            QCOMPARE(variant.availableSizes().size(), 6);
        }
        for (const int size : {16, 24, 32, 36, 44, 64}) {
            const QSize pixels(size, size);
            const QPoint center(size / 2, size / 2);
            const QPoint dot(size * 7 / 8, size / 8);
            const QRect belowDot(0, size / 4, size, size - size / 4);
            const auto trayImage = [size](const char* variant) {
                return QImage(QStringLiteral(":/zisnap/icons/tray/tray-%1-%2.png").arg(QLatin1String(variant)).arg(size));
            };
            const QImage lightIdle = trayImage("light");
            const QImage darkIdle = trayImage("dark");
            QCOMPARE(lightIdle.size(), pixels);
            QCOMPARE(darkIdle.size(), pixels);
            QCOMPARE(lightIdle.pixelColor(center).alpha(), darkIdle.pixelColor(center).alpha());
            QVERIFY(lightIdle.pixelColor(center).lightness() < darkIdle.pixelColor(center).lightness());
            for (const QIcon& variant : {light, dark, lightActive, darkActive}) {
                QVERIFY(variant.availableSizes().contains(pixels));
                QCOMPARE(variant.pixmap(pixels, 1.0).size(), pixels);
            }
            for (const auto& [idle, active] : {std::pair{lightIdle, trayImage("light-accent")},
                                               std::pair{darkIdle, trayImage("dark-accent")}}) {
                QCOMPARE(active.size(), pixels);
                QCOMPARE(idle.pixelColor(0, 0).alpha(), 0);
                QCOMPARE(active.pixelColor(0, 0).alpha(), 0);
                QCOMPARE(idle.pixelColor(dot).alpha(), 0);
                QCOMPARE(active.pixelColor(dot), QColor("#ff5500"));
                QCOMPARE(active.copy(belowDot), idle.copy(belowDot));
            }
        }
        const QImage template1x(QStringLiteral(":/zisnap/icons/tray/ZiSnapTemplate.png"));
        const QImage template2x(QStringLiteral(":/zisnap/icons/tray/ZiSnapTemplate@2x.png"));
        QCOMPARE(template1x.size(), QSize(22, 22));
        QCOMPARE(template2x.size(), QSize(44, 44));
        for (const QImage& mask : {template1x, template2x}) {
            const int size = mask.width();
            QCOMPARE(mask.pixelColor(0, 0).alpha(), 0);
            QCOMPARE(mask.pixelColor(size * 7 / 8, size / 8).alpha(), 0);
            const QColor ink = mask.pixelColor(size / 2, size / 2);
            QCOMPARE(ink.rgb(), qRgb(0, 0, 0));
            QVERIFY(ink.alpha() > 0);
        }
        for (const qreal dpr : {1.0, 2.0}) {
            const QPixmap mask = BrandIcons::trayMacTemplateIcon().pixmap(QSize(18, 18), dpr);
            QCOMPARE(mask.size(), QSize(18, 18) * dpr);
            QCOMPARE(mask.devicePixelRatio(), dpr);
        }

        CapturePreferences prefs;
        SettingsWindow window(themes_, clipboardHistory_, prefs, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        QCOMPARE(window.findChildren<QLabel*>(QStringLiteral("brandMark")).size(), 1);

        QPushButton* about = nullptr;
        for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
            if (button->text() == QStringLiteral("关于")) about = button;
        }
        QVERIFY(about);
        QVERIFY(!about->isChecked());
        const auto aboutIcon = [&] { return about->icon().pixmap(about->iconSize()).toImage(); };
        themes_.setPreference(Qt::ColorScheme::Light);
        const QImage lightIdle = aboutIcon();
        themes_.setPreference(Qt::ColorScheme::Dark);
        const QImage darkIdle = aboutIcon();
        QVERIFY(!lightIdle.isNull() && !darkIdle.isNull());
        QVERIFY(lightIdle != darkIdle);
        about->click();
        QVERIFY(about->isChecked());
        const auto marks = window.findChildren<QLabel*>(QStringLiteral("brandMark"));
        QCOMPARE(marks.size(), 2);
        QSet<QSize> markSizes;
        for (const auto* mark : marks) {
            QVERIFY(mark->text().isEmpty());
            const QPixmap pixmap = mark->pixmap();
            const QSize size = pixmap.deviceIndependentSize().toSize();
            markSizes.insert(size);
            const QImage image = pixmap.toImage();
            QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
            QCOMPARE(image.pixelColor(image.width() / 2, image.height() / 2).alpha(), 255);
        }
        QCOMPARE(markSizes, (QSet<QSize>{QSize(40, 40), QSize(72, 72)}));
        const QImage darkSelected = aboutIcon();
        themes_.setPreference(Qt::ColorScheme::Light);
        const QImage lightSelected = aboutIcon();
        QVERIFY(darkIdle != darkSelected);
        QVERIFY(lightIdle != lightSelected);
    }

    void lazyLoadsPagesAndTracksActiveTasks()
    {
        QuickTranslationSession session;
        {
            SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
                return SettingsWindow::ApplyResult{};
            }, [](ActionId) {}, [](bool) {}, &session);
            QVERIFY(!window.hasActiveTasks());
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("resetSystemKeys")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("featureTabs")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("aboutCheckUpdate")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("historyTabs")));

            for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
                if (button->text() == QStringLiteral("功能设置")) button->click();
            }
            QVERIFY(window.findChild<QWidget*>(QStringLiteral("snapToWindows")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("recordingFrameRate")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("screenshotOutputDirectory")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("translationProvider")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("clipboardHistoryEnabled")));
            QVERIFY(!window.findChild<QWidget*>(QStringLiteral("toolbarAlignment")));

            // Unsent draft is persisted to QuickTranslationSession and must NOT pin SettingsWindow in memory.
            window.selectTranslationPage(QStringLiteral("草稿内容"));
            QVERIFY(!window.hasActiveTasks());
            QCOMPARE(session.draft, QStringLiteral("草稿内容"));
        }

        // Re-creating SettingsWindow restores the unsent draft from QuickTranslationSession.
        SettingsWindow reopened(themes_, clipboardHistory_, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {}, &session);
        reopened.show();
        reopened.selectTranslationPage();
        auto* input = reopened.findChild<QPlainTextEdit*>(QStringLiteral("quickTranslationInput"));
        QVERIFY(input);
        QCOMPARE(input->toPlainText(), QStringLiteral("草稿内容"));
    }

    void segmentedTabBarsKeepFullPillHeightAndDemoComboFitsFullText()
    {
        SettingsWindow window(themes_, clipboardHistory_, {}, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.resize(880, 600);
        window.show();
        QCoreApplication::processEvents();

        const auto clickNav = [&](const QString& name) {
            for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
                if (button->text() == name) {
                    button->click();
                    break;
                }
            }
            QCoreApplication::processEvents();
        };

        const auto verifyTabBar = [](SegmentedTabBar* tabs) {
            QVERIFY(tabs && tabs->isVisible());
            QVERIFY2(tabs->height() >= 32, qPrintable(QStringLiteral("height=%1").arg(tabs->height())));
            const QRectF pill = tabs->indicatorRect();
            QVERIFY(!pill.isEmpty());
            QVERIFY(pill.top() >= 0.0);
            QVERIFY(pill.bottom() <= tabs->height() + 0.5);
            QVERIFY(qAbs(pill.height() - tabs->height()) <= 0.5);
        };

        clickNav(QStringLiteral("功能设置"));
        auto* fTabs = window.findChild<SegmentedTabBar*>(QStringLiteral("featureTabs"));
        verifyTabBar(fTabs);

        // UI-02: demoDefaultTool displays "渐隐画笔（激光笔）" without truncation and syncs tooltip under QSignalBlocker.
        auto* demoTool = window.findChild<SettingsComboBox*>(QStringLiteral("demoDefaultTool"));
        QVERIFY(demoTool && demoTool->isVisible());
        QCOMPARE(demoTool->currentText(), QStringLiteral("渐隐画笔（激光笔）"));
        const int textAdv = QFontMetrics(demoTool->font()).horizontalAdvance(demoTool->currentText());
        QVERIFY2(demoTool->width() >= textAdv + 38,
                 qPrintable(QStringLiteral("combo width=%1 textAdv=%2").arg(demoTool->width()).arg(textAdv)));
        {
            const QSignalBlocker blocker(demoTool);
            demoTool->setCurrentIndex(1);
        }
        QHelpEvent tipEvent(QEvent::ToolTip, demoTool->rect().center(), demoTool->mapToGlobal(demoTool->rect().center()));
        QApplication::sendEvent(demoTool, &tipEvent);
        QCOMPARE(demoTool->toolTip(), QStringLiteral("常规画笔"));
        demoTool->setCurrentIndex(0);

        // Minimum window width 856px keeps both columns equal width and tab bar unclipped.
        window.resize(856, 600);
        QCoreApplication::processEvents();
        verifyTabBar(fTabs);
        QVERIFY(demoTool->width() >= textAdv + 38);

        // Rapid switching + Appearance & History tab bars keep full pill height.
        fTabs->setCurrentIndex(2);
        fTabs->setCurrentIndex(0);
        QCoreApplication::processEvents();
        verifyTabBar(fTabs);

        clickNav(QStringLiteral("外观设置"));
        verifyTabBar(window.findChild<SegmentedTabBar*>(QStringLiteral("appearanceTabs")));

        clickNav(QStringLiteral("历史记录"));
        verifyTabBar(window.findChild<SegmentedTabBar*>(QStringLiteral("historyTabs")));
    }
};

} // namespace

ZISNAP_UI_TEST_MAIN(SettingsTests, "ZiSnapSettingsTests")
#include "settings_tests.moc"
