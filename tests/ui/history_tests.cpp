#include "support/ui_test_harness.h"
#include "capture_recording.h"
#include "clipboard_monitor.h"
#include "config/capture_history.h"
#include "config/clipboard_history.h"
#include "editor/image_workspace.h"
#include "history/capture_history_page.h"
#include "history/history_entry_card.h"
#include "imaging/image_io.h"
#include "settings/settings_controls.h"
#include "settings/settings_window.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QToolButton>
#include <QUrl>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>

namespace {

class HistoryTests final : public CaptureUiTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initUiTestCase(); }
    void init() { resetUiTestState(); }
    void cleanup() { cleanupUiTestState(); }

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

    void releasesCardsAndThumbnailsWhenHistoryPageHides()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("history-hide-release")));
        QImage image(64, 48, QImage::Format_ARGB32);
        image.fill(QColor(40, 140, 220));
        history.recordImage(image);

        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.show();
        window.selectHistoryPage();
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(1);
        auto* page = window.findChild<QWidget*>(QStringLiteral("clipboardHistory"));
        const auto cards = [&] { return page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")); };
        QCOMPARE(cards().size(), 1);
        QTRY_VERIFY(!cards().first()->findChild<QLabel*>(QStringLiteral("historyThumbnail"))->pixmap().isNull());

        window.hide();
        QCOMPARE(cards().size(), 0);

        window.show();
        QTRY_COMPARE(cards().size(), 1);
        QTRY_VERIFY(!cards().first()->findChild<QLabel*>(QStringLiteral("historyThumbnail"))->pixmap().isNull());
    }

    void evictsOffscreenCardThumbnailsWhenScrolledFarAway()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("history-viewport-evict")));
        for (int i = 0; i < 40; ++i) {
            QImage image(80, 60, QImage::Format_ARGB32);
            image.fill(QColor((i * 37) % 255, (i * 73) % 255, (i * 19) % 255));
            history.recordImage(image);
        }

        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.resize(880, 520);
        window.show();
        window.selectHistoryPage();
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(1);
        auto* page = static_cast<CaptureHistoryPage*>(window.findChild<QWidget*>(QStringLiteral("clipboardHistory")));
        QVERIFY(page);
        auto* scroll = page->findChild<QScrollArea*>();
        QVERIFY(scroll);
        QTRY_VERIFY(page->loadedThumbnailCardCount() > 0);
        const auto cards = page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard"));
        QCOMPARE(cards.size(), 40);
        QTRY_VERIFY(!cards.first()->findChild<QLabel*>(QStringLiteral("historyThumbnail"))->pixmap().isNull());

        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        QTRY_VERIFY(cards.first()->findChild<QLabel*>(QStringLiteral("historyThumbnail"))->pixmap().isNull());
        QTRY_VERIFY(!cards.last()->findChild<QLabel*>(QStringLiteral("historyThumbnail"))->pixmap().isNull());
        QVERIFY(page->thumbnailCacheBytes() <= 16LL * 1024 * 1024);
    }

    void resumesThumbnailLoadingAfterStaleGenerationWorkersFinish()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("history-stale-workers")));
        // First 4 entries are favorites (older); next 8 are non-favorites (newer, appear at top first).
        for (int i = 0; i < 12; ++i) {
            QImage image(160, 120, QImage::Format_ARGB32);
            image.fill(QColor((i * 29) % 255, (i * 53) % 255, (i * 89) % 255));
            history.recordImage(image);
            if (i < 4) QVERIFY(history.setFavorite(history.entries().first().path, true));
        }

        std::mutex gateMutex;
        std::condition_variable gateCv;
        bool releaseOldWorkers = false;
        std::atomic<int> blockedOld{0};
        std::atomic<int> inFlight{0};
        std::atomic<int> peakInFlight{0};
        const auto resetHook = qScopeGuard([&] {
            {
                std::lock_guard<std::mutex> lock(gateMutex);
                releaseOldWorkers = true;
            }
            gateCv.notify_all();
            HistoryMedia::setThumbnailDecodeHookForTesting({});
            QThreadPool::globalInstance()->waitForDone(2000);
        });
        HistoryMedia::setThumbnailDecodeHookForTesting([&](const QString&) {
            const int active = inFlight.fetch_add(1) + 1;
            int prevPeak = peakInFlight.load();
            while (active > prevPeak && !peakInFlight.compare_exchange_weak(prevPeak, active)) {}
            const auto leave = qScopeGuard([&] { inFlight.fetch_sub(1); });

            std::unique_lock<std::mutex> lock(gateMutex);
            if (!releaseOldWorkers) {
                blockedOld.fetch_add(1);
                gateCv.wait(lock, [&] { return releaseOldWorkers; });
            }
        });

        SettingsWindow window(themes_, history, {}, [](const CapturePreferences&, SettingsWindow::Change) {
            return SettingsWindow::ApplyResult{};
        }, [](ActionId) {}, [](bool) {});
        window.resize(880, 520);
        window.show();
        window.selectHistoryPage();
        window.findChild<QTabBar*>(QStringLiteral("historyTabs"))->setCurrentIndex(1);
        auto* page = static_cast<CaptureHistoryPage*>(window.findChild<QWidget*>(QStringLiteral("clipboardHistory")));
        auto* fav = page->findChild<QCheckBox*>(QStringLiteral("clipboardFavoritesOnly"));
        QVERIFY(page && fav);

        // Deterministically verify all 4 worker slots are occupied by the old generation.
        QTRY_COMPARE(blockedOld.load(), 4);
        QCOMPARE(page->activeThumbnailWorkerCount(), 4);

        // Switch filter while all 4 slots are still saturated by stale tasks.
        fav->setChecked(true);
        QCoreApplication::processEvents();
        QCOMPARE(page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard")).size(), 4);
        QCOMPARE(page->loadedThumbnailCardCount(), 0);
        QCOMPARE(page->activeThumbnailWorkerCount(), 4);

        // Release the 4 stale workers; the current page must resume loading automatically without scrolling.
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            releaseOldWorkers = true;
        }
        gateCv.notify_all();

        QTRY_COMPARE(page->loadedThumbnailCardCount(), 4);
        for (auto* card : page->findChildren<QFrame*>(QStringLiteral("captureHistoryCard"))) {
            auto* thumb = card->findChild<QLabel*>(QStringLiteral("historyThumbnail"));
            QVERIFY(thumb && !thumb->pixmap().isNull());
        }
        QVERIFY(peakInFlight.load() <= 4);
    }
};

} // namespace

ZISNAP_UI_TEST_MAIN(HistoryTests, "ZiSnapHistoryTests")
#include "history_tests.moc"
