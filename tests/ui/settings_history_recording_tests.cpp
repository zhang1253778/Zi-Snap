#include "support/ui_test_harness.h"
#include "support/qr_fixtures.h"
#include "capture/capture_media.h"
#include "../../src/internal/recording_backends.h"
#include "capture_recording.h"
#include "capture/capture_session.h"
#include "clipboard_monitor.h"
#include "clipboard_paste.h"
#include "clipboard/clipboard_popup.h"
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
#include "theme/brand_icons.h"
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
#include <QShortcut>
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

class SettingsHistoryRecordingTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void quickClipboardSearchesSharedHistoryAndRestoresSelection()
    {
        auto preferences = CapturePreferences::load();
        preferences.clipboardHistoryEnabled = false;
        preferences.clipboardAutoPaste = true;
        QVERIFY(preferences.save());
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard")));
        history.recordText(QStringLiteral("first fixture"));
        history.recordText(QStringLiteral("second fixture"));
        QImage image(32, 24, QImage::Format_ARGB32);
        image.fill(Qt::red);
        history.recordImage(image);
        using CloseAction = ClipboardPopup::CloseAction;
        std::optional<CloseAction> request;
        QString pastedPath;
        bool prepared = false;
        ClipboardPopup popup(history, {
            .finished = [&](CloseAction action, QString path) {
                QVERIFY(prepared && !popup.isVisible());
                request = action;
                pastedPath = std::move(path);
            },
            .prepareFocusHandoff = [&] {
                QVERIFY(popup.isVisible());
                prepared = true;
            },
        });
        popup.openAt(QPoint(40, 40));
        auto* search = popup.findChild<QLineEdit*>(QStringLiteral("clipboardQuickSearch"));
        auto* list = popup.findChild<QListWidget*>(QStringLiteral("clipboardQuickList"));
        QVERIFY(!popup.findChild<QTabBar*>(QStringLiteral("clipboardQuickTypes")));
        QVERIFY(!popup.findChild<QPushButton*>(QStringLiteral("clipboardQuickRecording")));
        QVERIFY(popup.findChild<QLabel*>(QStringLiteral("clipboardQuickStatus"))->text().contains(QStringLiteral("记录已暂停")));
        QCOMPARE(list->count(), 3);
        QCOMPARE(list->item(0)->text(), QStringLiteral("图片 32 × 24"));
        QCOMPARE(list->item(1)->text(), QStringLiteral("second fixture"));
        search->setText(QStringLiteral("first"));
        QCOMPARE(list->count(), 1);
        QTest::keyClick(search, Qt::Key_Return);
        QCOMPARE(request, std::optional(CloseAction::Paste));
        QCOMPARE(pastedPath, history.entries({.keyword = QStringLiteral("first")}).first().path);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("first fixture"));
        QVERIFY(!popup.isVisible());
    }

    void clipboardPasteAcceptsAStableWindowWithoutAnAccessibilityMatch()
    {
        QVERIFY(matchesClipboardPasteWindow(true, 0, 0));
        QVERIFY(matchesClipboardPasteWindow(false, 41, 41));
        QVERIFY(!matchesClipboardPasteWindow(false, 41, 42));
        QVERIFY(!matchesClipboardPasteWindow(false, 41, 0));
        QVERIFY(!matchesClipboardPasteWindow(false, 0, 0));
    }

    void quickClipboardPinKeepsPanelOpenOnOutsideClick()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-pin")));
        using CloseAction = ClipboardPopup::CloseAction;
        std::optional<CloseAction> closed;
        bool targetDiscarded = false;
        ClipboardPopup popup(history, {.finished = [&](CloseAction action, QString) { closed = action; },
                                       .discardPasteTarget = [&] { targetDiscarded = true; }});
        popup.openAt(QPoint(40, 40));
        auto* pin = popup.findChild<QPushButton*>(QStringLiteral("clipboardQuickPin"));
        QVERIFY(pin && pin->isCheckable());
        QVERIFY(!pin->isChecked());
        pin->click();
        QVERIFY(pin->isChecked());
        popup.dismissFromOutside();
        QVERIFY(popup.isVisible());
        QVERIFY(targetDiscarded);
        QVERIFY(!closed.has_value());
        pin->click();
        QVERIFY(!pin->isChecked());
        popup.dismissFromOutside();
        QVERIFY(!popup.isVisible());
        QCOMPARE(closed, std::optional(CloseAction::ReleaseTarget));
    }

    void quickClipboardHeaderUsesIconsAndPanelHoverTips()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-pin-hover")));
        ClipboardPopup popup(history, {.finished = [](ClipboardPopup::CloseAction, QString) {}});
        popup.openAt(QPoint(40, 40));
        auto* tip = popup.findChild<FloatingTip*>();
        QVERIFY(tip);
        for (const auto* name : {"clipboardQuickPin", "clipboardQuickSettings", "clipboardQuickClose"}) {
            auto* button = popup.findChild<QPushButton*>(QString::fromLatin1(name));
            QVERIFY(button);
            QVERIFY(button->text().isEmpty());
            QVERIFY(!button->icon().isNull());
            QVERIFY(!button->accessibleName().isEmpty());
            const auto position = button->rect().center();
            QEnterEvent enter(position, button->mapTo(&popup, position), button->mapToGlobal(position));
            QApplication::sendEvent(button, &enter);
            QTRY_VERIFY(tip->isVisible());
            QCOMPARE(tip->window(), &popup);
            QVERIFY(!tip->windowHandle());
            QVERIFY(popup.rect().contains(tip->geometry()));
            QVERIFY(!button->isChecked());
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(button, &leave);
            QVERIFY(!tip->isVisible());
        }
    }

    void clipboardQuickSettingsCascadeBeyondPanelAndConfirmUnusedDeletion()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-options")));
        history.recordText(QStringLiteral("favorite"));
        QVERIFY(history.setFavorite(history.entries().first().path, true));
        history.recordText(QStringLiteral("first line\nsecond line\nthird line"));
        bool openedSettings = false;
        ClipboardPopup popup(history, {.finished = [](ClipboardPopup::CloseAction, QString) {},
            .settings = [&] { openedSettings = true; },
            .applyPreferences = [](const CapturePreferences& preferences) { return preferences.save(); }});
        popup.openAt(QPoint(40, 40));
        auto* settings = popup.findChild<QPushButton*>(QStringLiteral("clipboardQuickSettings"));
        auto* list = popup.findChild<QListWidget*>(QStringLiteral("clipboardQuickList"));
        const auto openMenu = [&] {
            settings->click();
            return popup.findChildren<PopupMenu*>().last();
        };
        const auto trigger = [](PopupMenu& menu, const QString& text) {
            const int row = menu.findRow(text);
            QVERIFY(row >= 0);
            menu.triggerRow(row);
        };
        const auto rowCenter = [](const PopupMenu& menu, int row, int separators = 0) {
            return QPoint(menu.width() / 2, PopupMenu::kMenuPadY + (row - separators) * PopupMenu::kRowHeight
                + separators * PopupMenu::kSeparatorHeight + PopupMenu::kRowHeight / 2);
        };
        const auto hover = [](PopupMenu& menu, QPoint position) {
            QMouseEvent move(QEvent::MouseMove, position, menu.mapToGlobal(position), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&menu, &move);
        };
        const auto singleLineHeight = list->sizeHintForRow(0);
        QPointer<PopupMenu> menu = openMenu();
        QVERIFY(menu->isVisible() && !menu->isWindow());
        const QRect panelBounds(popup.mapToGlobal(QPoint()), popup.size());
        const QRect menuBounds(menu->mapToGlobal(QPoint()), menu->size());
        const auto workArea = popup.screen()->availableGeometry();
        hover(*menu, rowCenter(*menu, menu->findRow(QStringLiteral("快速选项"))));
        QPointer<PopupMenu> options = popup.findChildren<PopupMenu*>().last();
        QVERIFY(options != menu && options->isVisible() && options->isWindow());
        QCOMPARE(options->parentWidget(), &popup);
        QVERIFY(options->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(workArea.contains(options->geometry()));
        QVERIFY(!panelBounds.contains(options->geometry()));
        QVERIFY(!menuBounds.intersects(options->geometry()));

        hover(*menu, rowCenter(*menu, menu->findRow(QStringLiteral("粘贴后移到顶部"))));
        hover(*options, rowCenter(*options, options->findRow(QStringLiteral("每剪贴项行数"))));
        QPointer<PopupMenu> rows = popup.findChildren<PopupMenu*>().last();
        QVERIFY(rows != options && rows != menu && rows->isVisible() && rows->isWindow());
        QCOMPARE(rows->parentWidget(), &popup);
        QVERIFY(workArea.contains(rows->geometry()));
        QVERIFY(!options->geometry().intersects(rows->geometry()));
        QTest::qWait(180);
        QVERIFY(menu && options && rows && menu->isVisible() && options->isVisible() && rows->isVisible());
        QTest::mouseClick(rows, Qt::LeftButton, {}, rowCenter(*rows, rows->findRow(QStringLiteral("3 行"))));
        QVERIFY(!openedSettings);
        QCOMPARE(CapturePreferences::current().clipboardPreviewLines, 3);
        QVERIFY(popup.isVisible());
        QVERIFY(list->sizeHintForRow(0) > singleLineHeight);

        menu = openMenu();
        trigger(*menu, QStringLiteral("粘贴后移到顶部"));
        QVERIFY(CapturePreferences::current().clipboardMovePastedToTop);
        menu = openMenu();
        hover(*menu, rowCenter(*menu, menu->findRow(QStringLiteral("删除所有未使用的剪贴项…")), 1));
        QCOMPARE(popup.findChildren<PopupMenu*>().last(), menu);
        trigger(*menu, QStringLiteral("删除所有未使用的剪贴项…"));
        QPointer<PopupMenu> confirmation = popup.findChildren<PopupMenu*>().last();
        QVERIFY(confirmation != menu && confirmation->isVisible());
        QCOMPARE(history.entries().size(), 2);
        auto* search = popup.findChild<QLineEdit*>(QStringLiteral("clipboardQuickSearch"));
        QTest::keyClick(search, Qt::Key_Escape);
        QVERIFY(menu && menu->isVisible() && (!confirmation || !confirmation->isVisible()));
        QCOMPARE(history.entries().size(), 2);
        trigger(*menu, QStringLiteral("删除所有未使用的剪贴项…"));
        confirmation = popup.findChildren<PopupMenu*>().last();
        QVERIFY(confirmation->findRow(QStringLiteral("将删除 1 条未使用的记录")) >= 0);
        trigger(*confirmation, QStringLiteral("确认删除"));
        QCOMPARE(history.entries().size(), 1);
        QVERIFY(history.entries().first().favorite);
        QVERIFY(popup.isVisible());
    }

    void quickClipboardDoubleClickWaitsForMouseRelease()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-double-click")));
        history.recordText(QStringLiteral("double-click fixture"));
        using CloseAction = ClipboardPopup::CloseAction;
        std::optional<CloseAction> closed;
        ClipboardPopup popup(history, {.finished = [&](CloseAction action, QString) { closed = action; }});
        popup.openAt(QPoint(40, 40));
        auto* list = popup.findChild<QListWidget*>(QStringLiteral("clipboardQuickList"));
        auto* viewport = list->viewport();
        const auto position = list->visualItemRect(list->item(0)).center();
        QSignalSpy doubleClicked(list, &QListWidget::doubleClicked);
        QTest::mouseClick(viewport, Qt::LeftButton, {}, position);
        QTest::mouseDClick(viewport, Qt::LeftButton, {}, position);
        QCOMPARE(doubleClicked.size(), 1);
        QCoreApplication::processEvents();
        QVERIFY(popup.isVisible());
        QVERIFY(!closed.has_value());
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, position);
        QTRY_COMPARE(closed, std::optional(CloseAction::Paste));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("double-click fixture"));
        QVERIFY(!popup.isVisible());
    }

    void quickClipboardTogglesFavoritesAndSelectsByNumber()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-keys")));
        history.recordText(QStringLiteral("first fixture"));
        history.recordText(QStringLiteral("second fixture"));
        using CloseAction = ClipboardPopup::CloseAction;
        std::optional<CloseAction> closed;
        ClipboardPopup popup(history, {.finished = [&](CloseAction action, QString) { closed = action; }});
        popup.openAt(QPoint(40, 40));
        auto* list = popup.findChild<QListWidget*>(QStringLiteral("clipboardQuickList"));
        const auto triggerShortcut = [&](const QKeySequence& sequence) {
            for (auto* shortcut : popup.findChildren<QShortcut*>()) {
                if (shortcut->key() != sequence) continue;
                QVERIFY(QMetaObject::invokeMethod(shortcut, "activated"));
                return;
            }
            QFAIL("Missing clipboard shortcut");
        };
        QCOMPARE(list->count(), 2);
        triggerShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
        const auto favorites = history.entries({.type = ClipboardHistoryFilter::Type::Favorites});
        QCOMPARE(favorites.size(), 1);
        QCOMPARE(favorites.first().text, QStringLiteral("second fixture"));
        QCOMPARE(list->count(), 2);
        QCOMPARE(list->item(0)->text(), QStringLiteral("★ second fixture"));
        triggerShortcut(QKeySequence(Qt::CTRL | Qt::Key_2));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("first fixture"));
        QCOMPARE(closed, std::optional(CloseAction::Paste));
        popup.openAt(QPoint(40, 40));
        popup.hide();
        QCOMPARE(closed, std::optional(CloseAction::ReleaseTarget));
    }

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
        settings.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(0);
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
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->tabText(0), QStringLiteral("截图"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("剪贴板"));
        QCOMPARE(tabs->tabText(2), QStringLiteral("录屏"));
        tabs->setCurrentIndex(0);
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

    void browsesHistoryTabsManagesSaveDirectoryAndClearsByCategory()
    {
        using Kind = CaptureOutputKind;
        const auto output = temp_.filePath(QStringLiteral("overview-media"));
        const auto recOutput = temp_.filePath(QStringLiteral("overview-recordings"));
        QVERIFY(QDir().mkpath(output));
        QVERIFY(QDir().mkpath(recOutput));
        QImage image(32, 28, QImage::Format_RGB32);
        image.fill(Qt::green);
        const auto shot = QDir(output).filePath(QStringLiteral("索引截图.png"));
        const auto movie = QDir(recOutput).filePath(QStringLiteral("索引录屏.mp4"));
        QVERIFY(ImageIO::writePng(shot, image));
        recordSavedCapture(shot, image.size(), true, Kind::Screenshot);
        recordSavedCapture(movie, {}, true, Kind::Recording);
        CapturePreferences prefs;
        prefs.output(Kind::Screenshot).directory = output;
        prefs.output(Kind::Recording).directory = recOutput;
        QVERIFY(prefs.save());
        ClipboardHistory history(temp_.filePath(QStringLiteral("overview-clipboard")));
        history.recordText(QStringLiteral("外部材料"));
        const auto tag = QStringLiteral("项目");
        QVERIFY(history.setTags(history.entries().first().path, {tag}));

        SettingsWindow window(themes_, history, prefs, [](const CapturePreferences& next, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{next.save() ? QString{} : QStringLiteral("save failed")};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("historyTabs"));
        const QStringList titles{QStringLiteral("截图"), QStringLiteral("剪贴板"), QStringLiteral("录屏")};
        QCOMPARE(tabs->count(), titles.size());
        for (int index = 0; index < titles.size(); ++index) QCOMPARE(tabs->tabText(index), titles.at(index));
        QCOMPARE(tabs->currentIndex(), 0);

        auto* dirPath = window.findChild<QLabel*>(QStringLiteral("historyDirectoryPath"));
        auto* changeDir = window.findChild<QPushButton*>(QStringLiteral("historyChangeDirectory"));
        auto* openDir = window.findChild<QPushButton*>(QStringLiteral("historyOpenDirectory"));
        QVERIFY(dirPath && changeDir && openDir);
        QVERIFY(dirPath->isVisible() && changeDir->isVisible() && openDir->isVisible());
        QCOMPARE(dirPath->text(), QDir::toNativeSeparators(output));

        const auto cards = [](const QWidget* page) { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        auto* screenshots = window.findChild<QWidget*>(QStringLiteral("screenshotHistory"));
        QCOMPARE(cards(screenshots).size(), 1);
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

        // Clipboard tab hides the media directory bar.
        tabs->setCurrentIndex(1);
        QVERIFY(!dirPath->isVisible());
        auto* clipPage = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        QCOMPARE(cards(clipPage).size(), 1);
        clipPage->findChild<QPushButton*>(QStringLiteral("historyClear"))->click();
        QVERIFY(removal(clipPage));
        confirm(*removal(clipPage));
        QVERIFY(history.isEmpty());

        // Recording tab shows recording save directory and clears recordings independently
        tabs->setCurrentIndex(2);
        QVERIFY(dirPath->isVisible());
        QCOMPARE(dirPath->text(), QDir::toNativeSeparators(recOutput));
        auto* recPage = window.findChild<QWidget*>(QStringLiteral("recordingHistory"));
        QCOMPARE(cards(recPage).size(), 1);
        recPage->findChild<QPushButton*>(QStringLiteral("historyClear"))->click();
        QVERIFY(removal(recPage));
        confirm(*removal(recPage));
        QVERIFY(savedCaptures({}, Kind::Recording).isEmpty());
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

    void recordsClipboardByDefaultAndPausesThroughSettings()
    {
        const auto preferences = CapturePreferences::load();
        QVERIFY(preferences.clipboardHistoryEnabled);
        ClipboardHistory history(temp_.filePath(QStringLiteral("clipboard-recording-settings")));
        auto* clipboard = QApplication::clipboard();
        clipboard->setText(QStringLiteral("启动前"));
        QCoreApplication::processEvents();
        auto monitor = monitorClipboard(history);
        SettingsWindow window(themes_, history, preferences, [&](const CapturePreferences& next, SettingsWindow::Change) {
            if (!next.save()) return SettingsWindow::ApplyResult{QStringLiteral("保存失败")};
            monitor = next.clipboardHistoryEnabled ? monitorClipboard(history) : nullptr;
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectClipboardSettings();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("featureTabs"));
        QVERIFY(tabs);
        QCOMPARE(tabs->currentIndex(), tabs->count() - 2);
        auto* toggle = window.findChild<QCheckBox*>(QStringLiteral("clipboardHistoryEnabled"));
        QVERIFY(toggle && toggle->isVisible() && toggle->isChecked());

        QCoreApplication::processEvents();
        QVERIFY(history.isEmpty());
        const auto recorded = QStringLiteral("启动后");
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
        QCOMPARE(tabs->tabText(1), QStringLiteral("剪贴板"));
        tabs->setCurrentIndex(1);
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
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(1);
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
        tabs->setCurrentIndex(1);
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
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(1);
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
        tabs->setCurrentIndex(1);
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
        const QIcon app = BrandIcons::appIcon();
        QList<QSize> appSizes;
        for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
            appSizes.append(QSize(size, size));
            const QImage image = app.pixmap(QSize(size, size), 1.0).toImage();
            QCOMPARE(image.size(), QSize(size, size));
            QCOMPARE(image.pixelColor(0, size / 2).alpha(), 0);
            QCOMPARE(image.pixelColor(size / 2, size / 2).alpha(), 255);
        }
        const auto availableAppSizes = app.availableSizes();
        QCOMPARE(availableAppSizes.size(), appSizes.size());
        for (const QSize& size : appSizes) QVERIFY(availableAppSizes.contains(size));
        QCOMPARE(app.pixmap(QSize(256, 256), 1.0).toImage().pixelColor(198, 50), QColor("#fc7e62"));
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
        const QImage darkSelected = aboutIcon();
        themes_.setPreference(Qt::ColorScheme::Light);
        const QImage lightSelected = aboutIcon();
        QVERIFY(darkIdle != darkSelected);
        QVERIFY(lightIdle != lightSelected);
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
    app.setOrganizationName(QStringLiteral("ZiSnapSettingsHistoryRecordingTests"));
    app.setApplicationName(QStringLiteral("ZiSnapSettingsHistoryRecordingTests"));
    SettingsHistoryRecordingTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "settings_history_recording_tests.moc"
