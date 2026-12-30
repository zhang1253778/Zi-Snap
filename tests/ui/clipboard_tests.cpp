#include "support/ui_test_harness.h"
#include "clipboard_paste.h"
#include "clipboard/clipboard_popup.h"
#include "history/history_entry_card.h"
#include "config/clipboard_history.h"
#include "common/floating_tip.h"
#include "common/popup_menu.h"
#include "settings/settings_controls.h"
#include "settings/settings_window.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QClipboard>
#include <QEnterEvent>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QShortcut>
#include <QSignalSpy>
#include <QTabBar>
#include <QTest>
#include <QThreadPool>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <QtEndian>

#include <algorithm>
#include <memory>
#include <utility>

namespace {

class ClipboardTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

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

    void quickClipboardDismissSilentlyClosesPinnedPanelWithoutFocusHandoff()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-silent-dismiss")));
        history.recordText(QStringLiteral("pinned fixture"));
        using CloseAction = ClipboardPopup::CloseAction;
        int finishedCount = 0;
        std::optional<CloseAction> closed;
        bool handoffPrepared = false;
        ClipboardPopup popup(history, {
            .finished = [&](CloseAction action, QString) {
                ++finishedCount;
                closed = action;
            },
            .prepareFocusHandoff = [&] { handoffPrepared = true; },
        });
        popup.openAt(QPoint(40, 40));
        auto* pin = popup.findChild<QPushButton*>(QStringLiteral("clipboardQuickPin"));
        auto* settings = popup.findChild<QPushButton*>(QStringLiteral("clipboardQuickSettings"));
        QVERIFY(pin && settings);
        pin->click();
        QVERIFY(pin->isChecked());
        settings->click();
        QPointer<PopupMenu> menu = popup.findChildren<PopupMenu*>().last();
        QVERIFY(menu && menu->isVisible());

        popup.dismissSilently();
        QVERIFY(!popup.isVisible());
        QVERIFY(!menu || !menu->isVisible());
        QCOMPARE(finishedCount, 1);
        QCOMPARE(closed, std::optional(CloseAction::ReleaseTarget));
        QVERIFY(!handoffPrepared);

        popup.dismissSilently();
        QCOMPARE(finishedCount, 1);
    }

    void quickClipboardTitleDragsPanelAndSavesLastPosition()
    {
        auto preferences = CapturePreferences::load();
        preferences.clipboardPopupPosition = CapturePreferences::ClipboardPopupPosition::LastPosition;
        QVERIFY(preferences.save());

        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-drag")));
        ClipboardPopup popup(history, {.finished = [](ClipboardPopup::CloseAction, QString) {}});
        popup.openAt(QPoint(40, 40));
        auto* title = popup.findChild<QLabel*>(QStringLiteral("clipboardQuickTitle"));
        QVERIFY(title);
        QCOMPARE(title->cursor().shape(), Qt::SizeAllCursor);

        const QPoint initialPos = popup.pos();
        const QPoint localCenter = title->rect().center();
        const QPoint globalStart = title->mapToGlobal(localCenter);
        const QPoint delta(80, 60);
        QMouseEvent press(QEvent::MouseButtonPress, localCenter, globalStart,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(title, &press);
        QMouseEvent move(QEvent::MouseMove, localCenter + delta, globalStart + delta,
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(title, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, localCenter + delta, globalStart + delta,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(title, &release);

        const QPoint movedPos = popup.pos();
        QCOMPARE(movedPos, initialPos + delta);
        QCOMPARE(CapturePreferences::lastClipboardPopupPosition(), std::optional(movedPos));

        popup.hide();
        popup.openAt(QPoint(10, 10));
        QCOMPARE(popup.pos(), movedPos);
    }

    void quickClipboardPinsAndReordersViaShortcutAndContextMenu()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-pin-order")));
        history.recordText(QStringLiteral("first"));
        history.recordText(QStringLiteral("second"));
        history.recordText(QStringLiteral("third"));
        ClipboardPopup popup(history, {.finished = [](ClipboardPopup::CloseAction, QString) {}});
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
        const auto openItemMenu = [&](int row) {
            const auto pos = list->visualItemRect(list->item(row)).center();
            emit list->customContextMenuRequested(pos);
            return popup.findChildren<PopupMenu*>().last();
        };
        const auto trigger = [](PopupMenu& menu, const QString& text) {
            const int row = menu.findRow(text);
            QVERIFY(row >= 0);
            menu.triggerRow(row);
        };

        QCOMPARE(list->item(0)->text(), QStringLiteral("third"));
        QCOMPARE(list->item(1)->text(), QStringLiteral("second"));
        QCOMPARE(list->item(2)->text(), QStringLiteral("first"));

        // Pin "first" via Cmd/Ctrl+P -> jumps to top (row 0).
        list->setCurrentRow(2);
        triggerShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
        QCOMPARE(list->item(0)->text(), QStringLiteral("first"));
        QCOMPARE(list->currentRow(), 0);

        // Pin "second" (now at row 2) -> jumps to row 0 above "first".
        list->setCurrentRow(2);
        triggerShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
        QCOMPARE(list->item(0)->text(), QStringLiteral("second"));
        QCOMPARE(list->item(1)->text(), QStringLiteral("first"));

        // Right-click row 1 ("first") and move to top.
        QPointer<PopupMenu> menu = openItemMenu(1);
        QVERIFY(menu && menu->findRow(QStringLiteral("取消置顶")) >= 0);
        trigger(*menu, QStringLiteral("移到最顶"));
        QCOMPARE(list->item(0)->text(), QStringLiteral("first"));
        QCOMPARE(list->item(1)->text(), QStringLiteral("second"));

        // Right-click row 0 ("first") and move down.
        menu = openItemMenu(0);
        trigger(*menu, QStringLiteral("下移"));
        QCOMPARE(list->item(0)->text(), QStringLiteral("second"));
        QCOMPARE(list->item(1)->text(), QStringLiteral("first"));

        // Right-click row 0 ("second") and unpin.
        menu = openItemMenu(0);
        trigger(*menu, QStringLiteral("取消置顶"));
        QCOMPARE(list->item(0)->text(), QStringLiteral("first"));
    }

    void quickClipboardSupportsChineseSearchAndImePreedit()
    {
        auto preferences = CapturePreferences::load();
        preferences.clipboardAutoPaste = true;
        QVERIFY(preferences.save());
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-chinese-ime")));
        history.recordText(QStringLiteral("你好世界"));
        history.recordText(QStringLiteral("截屏标注工具"));
        history.recordText(QStringLiteral("alpha"));
        std::optional<ClipboardPopup::CloseAction> closed;
        ClipboardPopup popup(history, {.finished = [&](ClipboardPopup::CloseAction action, QString) { closed = action; }});
        popup.openAt(QPoint(40, 40));
        auto* search = popup.findChild<QLineEdit*>(QStringLiteral("clipboardQuickSearch"));
        auto* list = popup.findChild<QListWidget*>(QStringLiteral("clipboardQuickList"));
        QShortcut* escapeShortcut = nullptr;
        for (auto* shortcut : popup.findChildren<QShortcut*>()) {
            if (shortcut->key() == QKeySequence(Qt::Key_Escape)) escapeShortcut = shortcut;
        }
        QVERIFY(search && list && escapeShortcut);
        QCOMPARE(list->count(), 3);
        QCOMPARE(list->currentRow(), 0);
        QVERIFY(escapeShortcut->isEnabled());

        // Active IME preedit (e.g. typing Pinyin) must not trigger paste, list navigation, or Esc close.
        QInputMethodEvent composing(QStringLiteral("nihao"), {});
        QApplication::sendEvent(search, &composing);
        QVERIFY(!escapeShortcut->isEnabled());
        QTest::keyClick(search, Qt::Key_Down);
        QCOMPARE(list->currentRow(), 0);
        QTest::keyClick(search, Qt::Key_Return);
        QVERIFY(popup.isVisible());
        QVERIFY(!closed.has_value());

        // Committing Chinese text clears preedit, filters Chinese entries, and re-enables shortcuts.
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("你好"));
        QApplication::sendEvent(search, &commit);
        QVERIFY(escapeShortcut->isEnabled());
        QCOMPARE(search->text(), QStringLiteral("你好"));
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->text(), QStringLiteral("你好世界"));

        // Pressing Enter after IME commit pastes the matched Chinese entry.
        QTest::keyClick(search, Qt::Key_Return);
        QCOMPARE(closed, std::optional(ClipboardPopup::CloseAction::Paste));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("你好世界"));
        QVERIFY(!popup.isVisible());
    }

    void rapidHideReopenAndDestructionDuringImageThumbnailLoadStaySafe()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("quick-clipboard-rapid-reopen")));
        QImage image(160, 120, QImage::Format_ARGB32);
        image.fill(QColor(80, 140, 220));
        history.recordImage(image);
        QCOMPARE(history.entries().size(), 1);
        const QString targetPath = history.entries().first().path;

        std::mutex gateMutex;
        std::condition_variable gateCv;
        bool releaseFirst = false;
        bool releaseSecond = false;
        std::atomic<int> callsForPath{0};
        std::atomic<bool> firstReturned{false};
        std::atomic<bool> secondReturned{false};
        const auto resetHook = qScopeGuard([&] {
            {
                std::lock_guard<std::mutex> lock(gateMutex);
                releaseFirst = true;
                releaseSecond = true;
            }
            gateCv.notify_all();
            HistoryMedia::setThumbnailDecodeHookForTesting({});
            QThreadPool::globalInstance()->waitForDone(2000);
        });
        HistoryMedia::setThumbnailDecodeHookForTesting([&](const QString& path) {
            if (path != targetPath) return;
            const int call = callsForPath.fetch_add(1) + 1;
            std::unique_lock<std::mutex> lock(gateMutex);
            if (call == 1) {
                gateCv.wait(lock, [&] { return releaseFirst; });
                firstReturned.store(true);
            } else if (call == 2) {
                gateCv.wait(lock, [&] { return releaseSecond; });
                secondReturned.store(true);
            }
        });

        auto popup = std::make_unique<ClipboardPopup>(history, ClipboardPopup::Actions{
            .finished = [](ClipboardPopup::CloseAction, QString) {},
        });

        // 1. Open popup and start stale generation decode for targetPath.
        popup->openAt(QPoint(40, 40));
        popup->grab();
        QTRY_COMPARE(callsForPath.load(), 1);

        // 2. Hide (bumps generation_) and reopen to start a new-generation decode for the SAME path.
        popup->dismissSilently();
        popup->openAt(QPoint(40, 40));
        popup->grab();
        QTRY_COMPARE(callsForPath.load(), 2);

        // 3. Let the stale generation task return while the new generation task is still running.
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            releaseFirst = true;
        }
        gateCv.notify_all();
        QTRY_VERIFY(firstReturned.load());
        QCoreApplication::processEvents();
        QTest::qWait(30);

        // 4. Stale task MUST NOT clear new generation's pendingPath_: repainting must not trigger a 3rd duplicate decode.
        popup->grab();
        QCoreApplication::processEvents();
        QCOMPARE(callsForPath.load(), 2);

        // 5. Release the new generation task; icon is cached and subsequent repaints do not decode again.
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            releaseSecond = true;
        }
        gateCv.notify_all();
        QTRY_VERIFY(secondReturned.load());
        QCoreApplication::processEvents();
        QTest::qWait(30);
        popup->grab();
        QCOMPARE(callsForPath.load(), 2);

        // 6. Destroying popup cleanly afterwards must not crash.
        popup.reset();
        QTest::qWait(30);
    }
};

} // namespace

ZISNAP_UI_TEST_MAIN(ClipboardTests, "ZiSnapClipboardTests")
#include "clipboard_tests.moc"
