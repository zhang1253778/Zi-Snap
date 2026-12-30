#include "actions/action_registry.h"
#include "actions/capture_toolbar.h"
#include "config/app_logger.h"
#include "config/capture_history.h"
#include "config/capture_output.h"
#include "config/capture_preferences.h"
#include "config/clipboard_history.h"
#include "config/single_instance_guard.h"
#include "imaging/image_io.h"
#include "support/core_test_base.h"

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

namespace {

using namespace TestSupport;

class CoreConfigHistoryTests final : public CoreTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initCoreTestCase(QStringLiteral("ZiSnapCoreConfigHistoryTests")); }
    void init() { resetCoreTestState(); }


    void persistsSettingsAppearanceAndBehavior()
    {
        QVERIFY(CapturePreferences::load().clipboardHistoryEnabled);
        CapturePreferences preferences;
        preferences.finishAction = CapturePreferences::FinishAction::SaveCopyFile;
        preferences.pinWheel = CapturePreferences::PinWheel::Opacity;
        preferences.pinCloseOnDoubleClick = false;
        preferences.pinAutoFit = false;
        preferences.pinBorder = true;
        preferences.pinBorderColor = QColor("#aabbcc");
        preferences.pinBorderWidth = 5;
        preferences.pinBorderRadius = 18;
        preferences.recordingFormat = RecordingFormat::Gif;
        preferences.recordSystemAudio = true;
        preferences.recordMicrophone = true;
        preferences.ocrReflow = true;
        preferences.quickTranslateNewSession = true;
        preferences.clipboardHistoryEnabled = false;
        preferences.historyHoverPreview = false;
        preferences.featureTips = false;
        preferences.toolbarAppearance = {2, CaptureToolbar::Theme::Custom, QColor("#123456"), QColor("#eeeeee"), QColor("#ff8800")};
        QVERIFY(preferences.save());
        QVERIFY(CapturePreferences::load() == preferences);
        preferences.reset(CapturePreferences::Section::Basic);
        QCOMPARE(preferences.finishAction, CapturePreferences::FinishAction::CopyImage);
        QCOMPARE(preferences.pinWheel, CapturePreferences::PinWheel::Zoom);
        QVERIFY(preferences.atDefaults(CapturePreferences::Section::Basic));
        QVERIFY(!preferences.atDefaults(CapturePreferences::Section::Appearance));
        QVERIFY(!preferences.atDefaults(CapturePreferences::Section::Recording));
        QCOMPARE(preferences.toolbarAppearance.theme, CaptureToolbar::Theme::Custom);
        preferences.reset(CapturePreferences::Section::Toolbar);
        QVERIFY(preferences.atDefaults(CapturePreferences::Section::Toolbar));
        QCOMPARE(preferences.pinBorderColor, QColor("#aabbcc"));
        QVERIFY(preferences.save());
        QVERIFY(CapturePreferences::load() == preferences);
    }
    void remembersScreenshotShadowSeparatelyFromOtherCaptureSettings()
    {
        using Shadow = CapturePreferences::ScreenshotShadow;
        const Shadow defaults{false, QColor(22, 119, 255, 64)};
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), defaults);

        // Legacy unversioned entries reset once to the clean default (off + soft blue).
        QSettings().setValue(QStringLiteral("capture/screenshotShadow"), QVariantMap{
            {QStringLiteral("enabled"), true},
            {QStringLiteral("color"), QColor(255, 0, 0, 128)},
        });
        CapturePreferences::invalidateCache();
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), defaults);

        const Shadow enabled{true, QColor(22, 119, 255, 43)};
        CapturePreferences::saveScreenshotShadow(enabled);
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), enabled);
        auto preferences = CapturePreferences::load();
        preferences.screenshotCornerRadius = 12;
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), enabled);

        const Shadow disabled{false, enabled.color};
        CapturePreferences::saveScreenshotShadow(disabled);
        QCOMPARE(CapturePreferences::loadScreenshotShadow(), disabled);
        QCOMPARE(CapturePreferences::load().screenshotCornerRadius, 12);
    }
    void persistsOrderedCaptureToolbarAndKeepsRequiredTools()
    {
        using CaptureToolbar::Item;
        const auto defaults = CaptureToolbar::defaults();
        QCOMPARE(CaptureToolbar::subTools(Item::Arrow), (CaptureToolbar::Layout{Item::Arrow, Item::Line}));
        QCOMPARE(CaptureToolbar::subTools(Item::Mosaic), (CaptureToolbar::Layout{Item::Mosaic, Item::Watermark}));
        QVERIFY(!defaults.contains(Item::Watermark) && !defaults.contains(Item::Line));
        auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.captureToolbar, defaults);
        const auto hidden = CaptureToolbar::moved(defaults, Item::Pen, -1);
        QVERIFY(!hidden.contains(Item::Pen));
        QCOMPARE(CaptureToolbar::moved(hidden, Item::Copy, -1), hidden);
        const auto reordered = CaptureToolbar::moved(hidden, Item::Ocr, 0);
        QCOMPARE(reordered.first(), Item::Ocr);
        preferences.captureToolbar = CaptureToolbar::moved(reordered, Item::Pen, 2);
        QCOMPARE(preferences.captureToolbar.at(2), Item::Pen);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().captureToolbar, preferences.captureToolbar);

        const CaptureToolbar::Layout decoded{Item::Pin, Item::Copy, Item::Cancel};
        QCOMPARE(CaptureToolbar::decode({QStringLiteral("pin"), QStringLiteral("missing"),
                                         QStringLiteral("copy"), QStringLiteral("pin")}), decoded);
        QCOMPARE(CaptureToolbar::decode({QStringLiteral("patina"), QStringLiteral("watermark"),
                                         QStringLiteral("highlight"), QStringLiteral("line")}),
                 (CaptureToolbar::Layout{Item::Mosaic, Item::Arrow, Item::Cancel, Item::Copy}));
        QCOMPARE(CaptureToolbar::decode({QStringLiteral("highlight"), QStringLiteral("pin"), QStringLiteral("copy")}),
                 decoded);
        QSettings().setValue(QStringLiteral("appearance/captureToolbar"),
                             QStringList{QStringLiteral("highlight"), QStringLiteral("pin"), QStringLiteral("arrow"),
                                         QStringLiteral("line"), QStringLiteral("mosaic"), QStringLiteral("watermark"),
                                         QStringLiteral("copy")});
        const auto migrated = CapturePreferences::load().captureToolbar;
        QCOMPARE(migrated, (CaptureToolbar::Layout{Item::Pin, Item::Arrow, Item::Mosaic, Item::Copy, Item::Cancel}));
        preferences.captureToolbar = CaptureToolbar::moved(migrated, Item::Mosaic, -1);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().captureToolbar, preferences.captureToolbar);
        preferences.captureToolbar = defaults;
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().captureToolbar, defaults);
    }
    void removesLegacyHighlightFromSavedToolbarLayouts()
    {
        const auto screenshotKey = QStringLiteral("appearance/captureToolbar");
        const auto demoKey = QStringLiteral("appearance/toolbarLayout_2");
        const auto pinKey = QStringLiteral("appearance/toolbarLayout_3");
        const auto sizeKey = QStringLiteral("appearance/toolbarSize");
        const auto highlight = QStringLiteral("highlight");
        const QStringList screenshot{QStringLiteral("pin"), QStringLiteral("watermark"),
                                     QStringLiteral("unknown-tool"), QStringLiteral("copy")};
        const QStringList pin{QStringLiteral("pen"), QStringLiteral("divider"), QStringLiteral("copy")};
        QSettings settings;
        auto oldScreenshot = screenshot;
        oldScreenshot.prepend(highlight);
        oldScreenshot.insert(2, highlight);
        settings.setValue(screenshotKey, oldScreenshot);
        settings.setValue(demoKey, QStringList{highlight});
        settings.setValue(pinKey, pin);
        settings.setValue(sizeKey, 2);
        settings.sync();

        const auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.captureToolbar, CaptureToolbar::decode(screenshot, CaptureToolbar::Kind::Screenshot));
        QCOMPARE(preferences.toolbarLayout(CaptureToolbar::Kind::Demo), CaptureToolbar::decode({}, CaptureToolbar::Kind::Demo));
        QCOMPARE(preferences.toolbarLayout(CaptureToolbar::Kind::Pin), CaptureToolbar::decode(pin, CaptureToolbar::Kind::Pin));
        QVERIFY(preferences.toolbarLayout(CaptureToolbar::Kind::Pin).contains(CaptureToolbar::Item::PinDone));
        QVERIFY(!preferences.toolbarLayout(CaptureToolbar::Kind::Pin).contains(CaptureToolbar::Item::Copy));
        QCOMPARE(preferences.toolbarAppearance.size, 2);

        // Verify per-kind required tools & defaults match actual runtime toolbars
        using CaptureToolbar::Item;
        using CaptureToolbar::Kind;
        QVERIFY(CaptureToolbar::required(Item::PinDone, Kind::Pin));
        QVERIFY(CaptureToolbar::required(Item::Cancel, Kind::Pin));
        QVERIFY(!CaptureToolbar::required(Item::PinShadow, Kind::Pin));
        QVERIFY(CaptureToolbar::defaults(Kind::Pin).contains(Item::PinShadow));
        QVERIFY(CaptureToolbar::defaults(Kind::Pin).contains(Item::PinOpacity));
        QVERIFY(CaptureToolbar::defaults(Kind::Pin).contains(Item::PinDone));
        QVERIFY(CaptureToolbar::defaults(Kind::Recording).contains(Item::ClearAnnotations));
        QVERIFY(!CaptureToolbar::defaults(Kind::Recording).contains(Item::Save));
        QVERIFY(CaptureToolbar::defaults(Kind::Demo).contains(Item::Laser));
        QVERIFY(CaptureToolbar::defaults(Kind::Demo).contains(Item::Whiteboard));
        QVERIFY(CaptureToolbar::defaults(Kind::Demo).contains(Item::MouseThrough));
        QVERIFY(CaptureToolbar::defaults(Kind::Demo).contains(Item::ClearAnnotations));

        QFile file(settings.fileName());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("highlight"));
        QCOMPARE(settings.allKeys(), (QStringList{screenshotKey, demoKey, pinKey, sizeKey}));
        QCOMPARE(settings.value(screenshotKey).toStringList(), screenshot);
        QCOMPARE(settings.value(demoKey).toStringList(), QStringList{});
        QCOMPARE(settings.value(pinKey).toStringList(), pin);
        QCOMPARE(settings.value(sizeKey).toInt(), 2);
    }
    void registersGlobalActionsWithStableKeysAndDefaults()
    {
        const std::array expectedKeys{
            QStringLiteral("capture/shortcut"), QStringLiteral("clipboard/shortcut"), QStringLiteral("translation/shortcut"),
            QStringLiteral("capture/fullScreenShortcut"), QStringLiteral("capture/repeatShortcut"),
            QStringLiteral("capture/focusedWindowShortcut"), QStringLiteral("capture/longShortcut"),
            QStringLiteral("record/shortcut"), QStringLiteral("demo/shortcut")
        };
#ifdef Q_OS_MACOS
        const QKeySequence defaultRegion(Qt::META | Qt::ALT | Qt::Key_A);
        const QKeySequence defaultClipboard(Qt::META | Qt::ALT | Qt::Key_V);
#else
        const QKeySequence defaultRegion(Qt::CTRL | Qt::Key_1);
        const QKeySequence defaultClipboard(Qt::CTRL | Qt::ALT | Qt::Key_V);
#endif
        QSet<QString> keys;
        QSet<int> ids;
        const auto defaults = ActionRegistry::defaultShortcuts();
        for (const auto& action : ActionRegistry::actions()) {
            const int id = int(action.id);
            QCOMPARE(&ActionRegistry::info(action.id), &action);
            QVERIFY(!ids.contains(id));
            ids.insert(id);
            QVERIFY(!action.name.isEmpty());
            if (!action.supportsGlobalShortcut()) {
                QVERIFY(action.defaultShortcut.isEmpty());
                continue;
            }
            QVERIFY(id < int(expectedKeys.size()));
            QCOMPARE(action.shortcutKey, expectedKeys[id]);
            QVERIFY(!keys.contains(action.shortcutKey));
            keys.insert(action.shortcutKey);
            if (action.id == ActionId::Region) QCOMPARE(action.defaultShortcut, defaultRegion);
            else if (action.id == ActionId::Clipboard) QCOMPARE(action.defaultShortcut, defaultClipboard);
            else QVERIFY(action.defaultShortcut.isEmpty());
            QCOMPARE(defaults[id], action.defaultShortcut);
        }
        QCOMPARE(keys.size(), globalShortcutCount);
        QCOMPARE(CapturePreferences::load().shortcuts, defaults);
        QSettings settings;
        settings.setValue(QStringLiteral("translation/shortcut"), QStringLiteral("Alt+T"));

        auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.shortcuts[int(ActionId::QuickTranslate)], QKeySequence(Qt::AltModifier | Qt::Key_T));
        preferences.shortcuts[int(ActionId::LongCapture)] = QKeySequence(Qt::AltModifier | Qt::Key_L);
        preferences.shortcuts[int(ActionId::Clipboard)] = QKeySequence(Qt::AltModifier | Qt::Key_3);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().shortcuts, preferences.shortcuts);
        QCOMPARE(settings.value(expectedKeys[int(ActionId::LongCapture)]).toString(), QStringLiteral("Alt+L"));
        QCOMPARE(settings.value(expectedKeys[int(ActionId::Clipboard)]).toString(), QStringLiteral("Alt+3"));
    }
#ifdef Q_OS_MACOS
    void migratesTheLegacyClipboardShortcutOnce()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("clipboard/shortcut"), QStringLiteral("Alt+V"));
        const auto index = int(ActionId::Clipboard);
        auto preferences = CapturePreferences::load();
        QCOMPARE(preferences.shortcuts[index], ActionRegistry::info(ActionId::Clipboard).defaultShortcut);
        preferences.shortcuts[index] = QKeySequence(Qt::ALT | Qt::Key_V);
        QVERIFY(preferences.save());
        QCOMPARE(CapturePreferences::load().shortcuts[index], preferences.shortcuts[index]);
    }
#endif

    void clipboardLimitsKeepAtLeastOneRecord()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-low-limits"));
        {
            ClipboardHistory history(directory, -5, 0);
            history.recordText(QStringLiteral("first"));
            history.recordText(QStringLiteral("second"));
            QCOMPARE(history.entries().size(), 1);
        }
        ClipboardHistory history(directory);
        history.recordText(QStringLiteral("third"));
        QCOMPARE(history.entries().size(), 2);
        history.setLimits(-9, 0);
        QCOMPARE(history.entries().size(), 1);
        QCOMPARE(history.entries().first().text, QStringLiteral("third"));
    }

    void usesIndependentOutputDirectoriesAndExpandsNameTemplates()
    {
        using Kind = CaptureOutputKind;
        const auto shots = temp_.filePath(QStringLiteral("named-shots"));
        const auto videos = temp_.filePath(QStringLiteral("named-recordings"));
        QVERIFY(QDir().mkpath(shots) && QDir().mkpath(videos));
        CapturePreferences prefs;
        prefs.output(Kind::Screenshot) = {shots, QStringLiteral("截图_{{YYYY-MM-DD}}_{{HH-mm-ss}}.PNG"), 7};
        prefs.output(Kind::Recording) = {videos, QStringLiteral("项目_{{YYYYMMDD}}"), 30};
        QVERIFY(prefs.save());
        QCOMPARE(CapturePreferences::load().fileOutput, prefs.fileOutput);
        const QDateTime time(QDate(2026, 12, 2), QTime(8, 7, 5));
        const auto shot = CaptureOutput::suggestedPath(Kind::Screenshot, prefs.output(Kind::Screenshot), QStringLiteral("png"), time);
        QCOMPARE(shot, QDir(shots).filePath(QStringLiteral("截图_2026-12-02_08-07-05.png")));
        QCOMPARE(CaptureOutput::suggestedPath(Kind::Recording, prefs.output(Kind::Recording), QStringLiteral("gif"), time),
                 QDir(videos).filePath(QStringLiteral("项目_20261202.gif")));
        QFile existing(shot);
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(CaptureOutput::suggestedPath(Kind::Screenshot, prefs.output(Kind::Screenshot), QStringLiteral("png"), time),
                 QDir(shots).filePath(QStringLiteral("截图_2026-12-02_08-07-05-2.png")));
        QCOMPARE(CaptureOutput::fileName(Kind::Screenshot, QStringLiteral("../工作/图:1"), QStringLiteral("png"), time),
                 QStringLiteral(".._工作_图_1.png"));
        QCOMPARE(screenshotDirectory(), shots);
    }
    void expiresEachOutputHistoryWithoutDeletingFiles()
    {
        using Kind = CaptureOutputKind;
        const auto shot = temp_.filePath(QStringLiteral("expired-shot.png"));
        const auto video = temp_.filePath(QStringLiteral("older-recording.mp4"));
        const auto added = QDateTime::currentDateTimeUtc().addDays(-10);
        for (const auto& path : {shot, video}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QVERIFY(setCaptureHistoryTags(shot, {"expired"}));
        QVERIFY(setCaptureHistoryTags(video, {"retained"}));
        QSettings entries;
        entries.setValue(QStringLiteral("history/files/old"), QVariantMap{{QStringLiteral("path"), shot},
                                                                          {QStringLiteral("savedAt"), added}});
        entries.setValue(QStringLiteral("history/recordings/old"), QVariantMap{{QStringLiteral("path"), video},
                                                                               {QStringLiteral("savedAt"), added}});
        recordSavedCapture(temp_.filePath(QStringLiteral("today.png")), QSize(10, 10), true);
        CapturePreferences prefs;
        prefs.output(Kind::Screenshot).retentionDays = 7;
        prefs.output(Kind::Recording).retentionDays = 30;
        QVERIFY(prefs.save());
        QVERIFY(!entries.contains(QStringLiteral("history/files/old")));
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(savedCaptures({}, Kind::Recording).size(), 1);
        QCOMPARE(savedCaptures({}, Kind::Recording).first().tags, QStringList{"retained"});
        recordSavedCapture(shot, QSize(10, 10), true);
        QVERIFY(savedCaptures({.fileName = "expired-shot"}).first().tags.isEmpty());
        prefs.output(Kind::Recording).retentionDays = 3;
        QVERIFY(prefs.save());
        QVERIFY(savedCaptures({}, Kind::Recording).isEmpty());
        QVERIFY(QFile::exists(shot) && QFile::exists(video));
    }
    void evictingHistoryAlsoDropsTags()
    {
        const auto path = temp_.filePath("evicted.png");
        QSettings settings;
        settings.setValue("history/files/old", QVariantMap{{"path", path}, {"savedAt", QDateTime::currentDateTimeUtc().addDays(-1)}});
        QVERIFY(setCaptureHistoryTags(path, {"expired"}));
        for (int i = 0; i < 100; ++i) recordSavedCapture(temp_.filePath(QString::number(i)), {}, true);
        QCOMPARE(savedCaptures().size(), 100);
        settings.beginGroup("history/tags");
        QVERIFY(settings.childKeys().isEmpty());
    }

    void classifiesClipboardLinksColorsAndImageFiles()
    {
        ClipboardHistoryEntry entry{.text = QStringLiteral(" #3C8 ")};
        QCOMPARE(entry.color(), QColor("#33cc88"));
        QCOMPARE(entry.typeLabel(), QStringLiteral("色值"));
        entry.text = QStringLiteral("#00FF0080");
        QCOMPARE(entry.color(), QColor(0, 255, 0, 128));
        entry.text = QStringLiteral("rgba(12, 34, 56, 0.5)");
        QCOMPARE(entry.color(), QColor(12, 34, 56, 128));
        entry.text = QStringLiteral("rgb(255, 1, 0)");
        QCOMPARE(entry.color(), QColor(255, 1, 0));
        for (const auto& value : {QStringLiteral("#nothex"), QStringLiteral("rgb(0, 256, 0)"),
                                  QStringLiteral("rgba(0, 1, 2, NaN)"), QStringLiteral("rgba(0, 1, 2, 0.5, 1)")}) {
            entry.text = value;
            QVERIFY(!entry.color().isValid());
            QCOMPARE(entry.typeLabel(), QStringLiteral("文字"));
        }
        entry.text = QStringLiteral(" https://example.org/test?q=hi ");
        QCOMPARE(entry.webUrl(), QUrl(QStringLiteral("https://example.org/test?q=hi")));
        QCOMPARE(entry.typeLabel(), QStringLiteral("链接"));
        for (const auto& value : {QStringLiteral("file:///tmp/example"), QStringLiteral("javascript:alert(1)"),
                                  QStringLiteral("https://example.org@other.example/"), QStringLiteral("https://example.org/ other")}) {
            entry.text = value;
            QVERIFY(entry.webUrl().isEmpty());
        }
        entry = {.files = {QStringLiteral("/photos/first.PNG"), QStringLiteral("/photos/second.jpg")}};
        QVERIFY(entry.hasImageFiles());
        QCOMPARE(entry.typeLabel(), QStringLiteral("图片文件"));
        entry.files.append(QStringLiteral("/photos/notes.txt"));
        QVERIFY(!entry.hasImageFiles());
        QCOMPARE(entry.typeLabel(), QStringLiteral("文件"));
    }
    void persistsAndDeduplicatesClipboardHistory()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard"));
        const auto text = QStringLiteral(" 第一行 Alpha\n第二行\n");
        QImage image(18, 20, QImage::Format_ARGB32);
        image.fill(QColor(15, 100, 25, 190));
        {
            ClipboardHistory history(directory);
            history.recordText(text);
            history.recordImage(image);
            history.recordImage(image.convertToFormat(QImage::Format_RGBA8888));
            QCOMPARE(history.entries().size(), 2);
            QVERIFY(history.entries().first().isImage());
            history.recordText(text);
            QCOMPARE(history.entries().first().text, text);
            QCOMPARE(history.entries().size(), 2);
            QCOMPARE(history.entries({.keyword = QStringLiteral("  alpHa ")}).size(), 1);
            QVERIFY(history.entries({.keyword = QStringLiteral("未匹配")}).isEmpty());
        }
        ClipboardHistory restored(directory);
        QCOMPARE(restored.entries().size(), 2);
        QCOMPARE(restored.entries({.keyword = QStringLiteral("第二行")}).first().text, text);
        const auto photos = restored.entries({.keyword = QStringLiteral("图片")});
        QCOMPARE(photos.size(), 1);
        QVERIFY(restored.restore(photos.first()));
        QCOMPARE(QGuiApplication::clipboard()->image().convertToFormat(image.format()), image);
    }

    void clipboardQuickPreferencesPersistAndReset()
    {
        auto preferences = CapturePreferences::load();
        preferences.clipboardPreviewLines = 4;
        preferences.clipboardTransparency = 20;
        preferences.clipboardPopupPosition = CapturePreferences::ClipboardPopupPosition::LastPosition;
        preferences.clipboardMovePastedToTop = true;
        QVERIFY(preferences.save());
        const QPoint position(-580, 120);
        CapturePreferences::setLastClipboardPopupPosition(position);
        QCOMPARE(CapturePreferences::lastClipboardPopupPosition(), std::optional(position));

        auto restored = CapturePreferences::load();
        QCOMPARE(restored.clipboardPreviewLines, 4);
        QCOMPARE(restored.clipboardTransparency, 20);
        QCOMPARE(restored.clipboardPopupPosition, CapturePreferences::ClipboardPopupPosition::LastPosition);
        QVERIFY(restored.clipboardMovePastedToTop);
        restored.reset(CapturePreferences::Section::Clipboard);
        QCOMPARE(restored.clipboardPreviewLines, 1);
        QCOMPARE(restored.clipboardTransparency, 0);
        QCOMPARE(restored.clipboardPopupPosition, CapturePreferences::ClipboardPopupPosition::Cursor);
        QVERIFY(!restored.clipboardMovePastedToTop);
    }

    void clipboardReusePersistsAndCleanupRechecksProtectedEntries()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-usage"));
        {
            ClipboardHistory seed(directory);
            seed.recordText(QStringLiteral("legacy"));
            QVERIFY(QFile::remove(seed.entries().first().path + QStringLiteral(".usage")));
        }
        ClipboardHistory history(directory);
        const auto legacy = history.entries().first();
        QVERIFY(history.unusedEntryPaths().isEmpty());
        history.recordText(QStringLiteral("used"));
        history.recordText(QStringLiteral("favorite"));
        history.recordText(QStringLiteral("unused"));
        const auto used = history.entries({.keyword = QStringLiteral("used")}).last();
        QCOMPARE(used.text, QStringLiteral("used"));
        const auto favorite = history.entries({.keyword = QStringLiteral("favorite")}).first();
        const auto unused = history.entries({.keyword = QStringLiteral("unused")}).first();
        const auto candidates = history.unusedEntryPaths();
        QCOMPARE(candidates.size(), 3);
        QVERIFY(history.setFavorite(favorite.path, true));
        QVERIFY(history.restore(used, ClipboardHistory::RestoreMode::QuickPaste));
        history.captureClipboard();
        QCOMPARE(history.entries().first().path, unused.path);
        QCOMPARE(history.entries({.includePasteOrder = true}).first().path, unused.path);

        history.promotePastedEntry(used.path);
        QCOMPARE(history.entries({.includePasteOrder = true}).first().path, used.path);
        QVERIFY(history.removeUnusedEntries(candidates));
        QVERIFY(!QFileInfo::exists(unused.path));
        QVERIFY(!QFileInfo::exists(unused.path + QStringLiteral(".usage")));

        ClipboardHistory reopened(directory);
        QCOMPARE(reopened.entries().size(), 3);
        QCOMPARE(reopened.entries({.type = ClipboardHistoryFilter::Type::Favorites}).first().path, favorite.path);
        const auto promoted = reopened.entries({.includePasteOrder = true}).first();
        QCOMPARE(promoted.path, used.path);
        QCOMPARE(promoted.copiedAt, used.copiedAt);
        QVERIFY(QFileInfo::exists(legacy.path));
        QVERIFY(reopened.unusedEntryPaths().isEmpty());
    }
    void persistsFileClipboardBatchesAndRestoresFileUrls()
    {
        QTemporaryDir sources(temp_.filePath(QStringLiteral("file-sources-XXXXXX")));
        QVERIFY(sources.isValid());
        const QStringList files{sources.filePath(QStringLiteral("预算 Report #1.txt")),
                                sources.filePath(QStringLiteral("参考图.png"))};
        for (const auto& path : files) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("fixture"), 7);
        }
        auto* clipboard = QGuiApplication::clipboard();
        const QList<QUrl> urls{QUrl::fromLocalFile(files.first()), QUrl::fromLocalFile(files.last())};
        const auto directory = temp_.filePath(QStringLiteral("file-clipboard"));
        {
            ClipboardHistory history(directory);
            const auto publish = [&](const QList<QUrl>& paths) {
                auto* mime = new QMimeData;
                mime->setUrls(paths);
                mime->setText(QStringLiteral("file label"));
                mime->setImageData(QImage(4, 4, QImage::Format_RGB32));
                clipboard->setMimeData(mime);
                history.captureClipboard();
            };
            publish({urls.first()});
            QCOMPARE(history.entries().size(), 1);
            QCOMPARE(history.entries().first().files, QStringList{files.first()});
            QVERIFY(!history.entries().first().isImage());
            publish(urls);
            QCOMPARE(history.entries({.keyword = QStringLiteral("report")}).size(), 2);
            QCOMPARE(history.entries({.keyword = QStringLiteral("参考图.PNG")}).first().files, files);
            QVERIFY(history.entries({.keyword = QStringLiteral("file-sources")}).isEmpty());
            QVERIFY(history.entries({.keyword = QStringLiteral("file label")}).isEmpty());

            auto* link = new QMimeData;
            link->setUrls({QUrl(QStringLiteral("https://example.com/path"))});
            clipboard->setMimeData(link);
            history.captureClipboard();
            QCOMPARE(history.entries().first().text, QStringLiteral("https://example.com/path"));
            publish({urls.last(), urls.first()});
            QCOMPARE(history.entries().size(), 3);
            QCOMPARE(history.entries().first().files, files);
        }

        ClipboardHistory restored(directory);
        QCOMPARE(restored.entries().size(), 3);
        const auto batch = restored.entries({.keyword = QStringLiteral("参考图")}).first();
        QCOMPARE(batch.files, files);
        QVERIFY(restored.restore(batch));
        QCOMPARE(clipboard->mimeData()->urls(), urls);
        QVERIFY(QFile::remove(files.last()));
        clipboard->setText(TestSupport::kClipboardBeforeExport);
        QVERIFY(!restored.restore(batch));
        QCOMPARE(clipboard->text(), TestSupport::kClipboardBeforeExport);
    }
    void combinesClipboardHistoryDatesTagsAndKeyword()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-tags"));
        const QDate day(2026, 11, 12);
        ClipboardHistory seed(directory);
        const QStringList content{QStringLiteral("预算 Alpha"), QStringLiteral("预算 yesterday"),
                                  QStringLiteral("预算 other tag"), QStringLiteral("会议记录")};
        const QStringList work{QStringLiteral("Work")};
        for (int index = 0; index < content.size(); ++index) {
            seed.recordText(content.at(index));
            const auto path = seed.entries().first().path;
            QVERIFY(seed.setTags(path, index == 2 ? QStringList{QStringLiteral("私人")} : work));
            QFile record(path);
            QVERIFY(record.open(QIODevice::ReadWrite));
            QVERIFY(record.setFileTime(QDateTime(index == 1 ? day.addDays(-1) : day, QTime(23, 59)),
                                       QFileDevice::FileModificationTime));
        }
        ClipboardHistory history(directory);
        const ClipboardHistoryFilter filter{.keyword = QStringLiteral(" 预算 "), .tag = QStringLiteral("work"),
                                            .from = day, .through = day};
        const auto matches = history.entries(filter);
        QCOMPARE(matches.size(), 1);
        QCOMPARE(matches.first().text, content.first());
        QCOMPARE(history.entries({.keyword = QStringLiteral("WORK")}).size(), 3);
        const auto selected = matches.first();
        const QStringList tags{QStringLiteral("项目 Alpha"), QStringLiteral("Work")};
        QVERIFY(history.setTags(selected.path, {QStringLiteral(" 项目 Alpha "), QStringLiteral("Work"),
                                                QStringLiteral("work"), QStringLiteral(" ")}));
        QCOMPARE(history.entries(filter).first().copiedAt, selected.copiedAt);
        QCOMPARE(history.entries(filter).first().tags, tags);
        ClipboardHistory reopened(directory);
        QCOMPARE(reopened.entries({.tag = QStringLiteral("项目 alpha")}).first().tags, tags);
        QCOMPARE(reopened.entries(filter).first().copiedAt, selected.copiedAt);
        reopened.recordText(selected.text);
        QCOMPARE(reopened.entries().first().tags, tags);
        QVERIFY(reopened.setTags(selected.path, {}));
        QVERIFY(reopened.entries({.keyword = QStringLiteral("项目 Alpha")}).isEmpty());
        QVERIFY(ClipboardHistory(directory).entries({.keyword = selected.text}).first().tags.isEmpty());
    }
    void deletesClipboardHistoryPayloadsAndKeepsSourceFiles()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-deletion"));
        ClipboardHistory history(directory);
        history.recordText(QStringLiteral("待清空文字"));
        QImage image(18, 12, QImage::Format_RGB32);
        image.fill(Qt::green);
        history.recordImage(image);
        const auto imagePath = history.entries().first().path;
        const auto thumbnailPath = imagePath + QStringLiteral(".thumb");
        const auto tagsPath = imagePath + QStringLiteral(".tags");
        QVERIFY(history.setTags(imagePath, {QStringLiteral("测试标签")}));
        QVERIFY(QFileInfo::exists(tagsPath));
        QVERIFY(QFileInfo::exists(thumbnailPath));
        const auto textPath = history.entries().last().path;

        const auto original = QDir(directory).filePath(QStringLiteral("原文件.txt"));
        QVERIFY(QFile::copy(textPath, original));
        auto* mime = new QMimeData;
        const QList<QUrl> urls{QUrl::fromLocalFile(original)};
        mime->setUrls(urls);
        auto* clipboard = QGuiApplication::clipboard();
        clipboard->setMimeData(mime);
        history.captureClipboard();
        QCOMPARE(history.entries().size(), 3);

        QVERIFY(history.removeEntry(imagePath));
        QVERIFY(!QFileInfo::exists(imagePath) && !QFileInfo::exists(thumbnailPath));
        QVERIFY(!QFileInfo::exists(tagsPath));
        QCOMPARE(ClipboardHistory(directory).entries().size(), 2);
        QCOMPARE(clipboard->mimeData()->urls(), urls);

        history.recordImage(image);
        QVERIFY(history.entries().first().tags.isEmpty());
        QVERIFY(history.setTags(imagePath, {QStringLiteral("待清空标签")}));
        QVERIFY(QFileInfo::exists(thumbnailPath));
        const auto unindexed = QDir(directory).filePath(QString(64, QLatin1Char('a')) + QStringLiteral(".txt"));
        QVERIFY(QFile::copy(textPath, unindexed));
        QVERIFY(history.clearHistory());
        QVERIFY(history.isEmpty() && ClipboardHistory(directory).isEmpty());
        QVERIFY(!QFileInfo::exists(unindexed) && !QFileInfo::exists(thumbnailPath));
        QVERIFY(!QFileInfo::exists(tagsPath));
        QVERIFY(QFileInfo::exists(original));
        QCOMPARE(clipboard->mimeData()->urls(), urls);
    }
    void filtersCaptureHistoryByFileNameAndLocalDate()
    {
        const QDate date(2026, 12, 2);
        QSettings settings;
        settings.beginGroup(QStringLiteral("history/files"));
        const auto add = [&](const QString& key, const QString& path, QDate day, QTime time) {
            settings.setValue(key, QVariantMap{{QStringLiteral("path"), path},
                {QStringLiteral("savedAt"), QDateTime(day, time).toUTC()}});
        };
        add(QStringLiteral("early"), QStringLiteral("/shots/Work-early.png"), date, QTime(0, 0));
        add(QStringLiteral("late"), QStringLiteral("/shots/work-late.png"), date, QTime(23, 59));
        add(QStringLiteral("past"), QStringLiteral("/work/older.png"), date.addDays(-1), QTime(23, 59));
        QCOMPARE(savedCaptures().size(), 3);
        const auto matches = savedCaptures({QStringLiteral(" WORK "), date, date});
        QCOMPARE(matches.size(), 2);
        QCOMPARE(matches.first().path, QStringLiteral("/shots/work-late.png"));
        QCOMPARE(matches.last().path, QStringLiteral("/shots/Work-early.png"));
        QCOMPARE(savedCaptures({QStringLiteral("work"), {}, {}}).size(), 2);
        QVERIFY(savedCaptures({{}, date.addDays(1), {}}).isEmpty());
    }
    void filtersHistoryTagsAndRefusesToTrashDirectories()
    {
        const auto root = temp_.filePath(QStringLiteral("history-output"));
        const auto nested = QDir(root).filePath(QStringLiteral("sub"));
        QVERIFY(QDir().mkpath(nested));
        const auto indexed = QDir(nested).filePath(QStringLiteral("indexed.png"));
        QFile file(indexed);
        QVERIFY(file.open(QIODevice::WriteOnly));
        recordSavedCapture(indexed, QSize(12, 9), true);
        QVERIFY(setCaptureHistoryTags(indexed, {QStringLiteral(" Project "), QStringLiteral("project")}));
        const auto captures = savedCaptures();
        QCOMPARE(captures.size(), 1);
        QCOMPARE(captures.first().tags, QStringList{QStringLiteral("Project")});
        const CaptureHistoryFilter filter{.fileName = QStringLiteral("project"), .tag = QStringLiteral("PROJECT")};
        QVERIFY(filter.matches(captures.first()));
        QVERIFY(!trashCaptureHistoryFile(nested));
        QVERIFY(QFileInfo::exists(indexed));
    }
    void cachesPreferencesInMemoryAndRefreshesOnSaveOrInvalidate()
    {
        CapturePreferences prefs;
        prefs.pinBorder = true;
        prefs.pinBorderRadius = 15;
        prefs.shortcutTips = false;
        prefs.output(CaptureOutputKind::Screenshot).nameTemplate = QStringLiteral("shot_{{YYYYMMDD}}");
        QVERIFY(prefs.save());
        QCOMPARE(CapturePreferences::current(), prefs);
        QCOMPARE(CapturePreferences::currentOutput(CaptureOutputKind::Screenshot).nameTemplate,
                 QStringLiteral("shot_{{YYYYMMDD}}"));

        // Direct external QSettings edits are not seen by cached current() until invalidateCache() or load().
        QSettings().setValue(QStringLiteral("pin/borderRadius"), 22);
        QCOMPARE(CapturePreferences::current().pinBorderRadius, 15);
        CapturePreferences::invalidateCache();
        QCOMPARE(CapturePreferences::current().pinBorderRadius, 22);

        const CapturePreferences::ScreenshotShadow shadow{true, QColor(10, 20, 30, 80)};
        CapturePreferences::saveScreenshotShadow(shadow);
        QCOMPARE(CapturePreferences::currentScreenshotShadow(), shadow);
        QSettings().setValue(QStringLiteral("capture/screenshotShadow"), QVariantMap{
            {QStringLiteral("version"), 2},
            {QStringLiteral("enabled"), false},
        });
        QCOMPARE(CapturePreferences::currentScreenshotShadow(), shadow);
        CapturePreferences::invalidateCache();
        QVERIFY(!CapturePreferences::currentScreenshotShadow().enabled);
    }
    void trashesMultipleHistoryFilesInOneBatch()
    {
        const auto first = temp_.filePath(QStringLiteral("batch-1.png"));
        const auto second = temp_.filePath(QStringLiteral("batch-2.png"));
        const auto keep = temp_.filePath(QStringLiteral("batch-keep.png"));
        const auto blockerDir = temp_.filePath(QStringLiteral("batch-dir"));
        QVERIFY(QDir().mkpath(blockerDir));
        recordSavedCapture(first, QSize(10, 10), true);
        recordSavedCapture(second, QSize(10, 10), true);
        recordSavedCapture(keep, QSize(10, 10), true);
        QVERIFY(setCaptureHistoryTags(first, {QStringLiteral("alpha")}));
        QVERIFY(setCaptureHistoryTags(keep, {QStringLiteral("beta")}));

        QVERIFY(trashCaptureHistoryFiles({first, second}));
        const auto remaining = savedCaptures();
        QCOMPARE(remaining.size(), 1);
        QCOMPARE(remaining.first().path, keep);
        QCOMPARE(remaining.first().tags, QStringList{QStringLiteral("beta")});
        // A directory in the batch fails cleanly without discarding unrelated entries.
        QVERIFY(!trashCaptureHistoryFiles({blockerDir}));
        QCOMPARE(savedCaptures().size(), 1);
    }
    void clipboardFavoritesSurviveReopenAndTakePriorityOverOrdinaryEntries()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-favorites"));
        {
            ClipboardHistory history(directory);
            history.recordText(QStringLiteral("favorite text"));
            const auto path = history.entries().first().path;
            QVERIFY(history.setFavorite(path, true));
            for (int i = 0; i < 101; ++i) history.recordText(QStringLiteral("ordinary %1").arg(i));
            QCOMPARE(history.entries().size(), 100);
            QCOMPARE(history.entries({.type = ClipboardHistoryFilter::Type::Favorites}).size(), 1);
        }
        ClipboardHistory reopened(directory);
        const auto favorites = reopened.entries({.type = ClipboardHistoryFilter::Type::Favorites});
        QCOMPARE(favorites.size(), 1);
        QCOMPARE(favorites.first().text, QStringLiteral("favorite text"));
        QVERIFY(reopened.setFavorite(favorites.first().path, false));
        QVERIFY(reopened.entries({.type = ClipboardHistoryFilter::Type::Favorites}).isEmpty());
        reopened.setLimits(20, ClipboardHistory::kDefaultDiskByteBudget);
        QCOMPARE(reopened.entries().size(), 20);
        ClipboardHistory restricted(directory, 10);
        QCOMPARE(restricted.entries().size(), 10);
        QVERIFY(reopened.entries({.type = ClipboardHistoryFilter::Type::Image}).isEmpty());
    }

    void pendingImagesRetainCopyOrderAcrossRestart()
    {
        const auto directory = temp_.filePath("copy-order");
        ClipboardHistory history(directory);
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(Qt::red);
        history.recordImageAsync(image);
        image.fill(Qt::blue);
        history.recordImageAsync(image);
        history.recordText("latest");
        QTRY_COMPARE(history.entries().size(), 3);
        const auto entries = history.entries({.includePasteOrder = true});
        QCOMPARE(entries.first().text, QString("latest"));
        QCOMPARE(ImageIO::read(entries.at(1).path).pixelColor(0, 0), QColor(Qt::blue));
        ClipboardHistory reopened(directory);
        QCOMPARE(reopened.entries().first().text, QString("latest"));
        QCOMPARE(reopened.entries().at(1).path, entries.at(1).path);
    }

    void clipboardBudgetTracksMetadataAndRemoval()
    {
        const auto directory = temp_.filePath("incremental-budget");
        ClipboardHistory history(directory);
        history.recordText("first");
        const auto first = history.entries().first().path;
        history.recordText("second");
        QVERIFY(history.setTags(first, {"tag"}));
        history.promotePastedEntry(first);
        QCOMPARE(history.totalStoredBytes(), ClipboardHistory(directory).totalStoredBytes());
        QVERIFY(history.removeEntry(first));
        QCOMPARE(history.totalStoredBytes(), ClipboardHistory(directory).totalStoredBytes());
        QVERIFY(history.clearHistory());
        QCOMPARE(history.totalStoredBytes(), 0);
    }

    void clipboardImageQueueKeepsOnlyTheNewestWaitingImage()
    {
        ClipboardHistory history(temp_.filePath(QStringLiteral("bounded-clipboard-queue")));
        for (const auto color : {Qt::red, Qt::green, Qt::blue}) {
            QImage image(64, 48, QImage::Format_ARGB32);
            image.fill(color);
            history.recordImageAsync(image);
        }
        QTRY_COMPARE(history.entries().size(), 2);
        QVERIFY(history.restore(history.entries().first()));
        QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(0, 0), QColor(Qt::blue));
        QVERIFY(history.restore(history.entries().last()));
        QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(0, 0), QColor(Qt::red));
    }

    void recordsClipboardImagesAsynchronouslyAndRestoresPixels()
    {
        const auto directory = temp_.filePath(QStringLiteral("async-clipboard"));
        ClipboardHistory history(directory);
        QImage image(64, 48, QImage::Format_ARGB32);
        image.fill(QColor(30, 140, 210, 255));
        QSignalSpy spy(&history, &ClipboardHistory::changed);

        history.recordImageAsync(image);
        QTRY_COMPARE(spy.count(), 1);
        QCOMPARE(history.entries().size(), 1);
        const auto saved = history.entries().first();
        QVERIFY(saved.isImage());
        QVERIFY(QFileInfo::exists(saved.path));
        QVERIFY(QFileInfo::exists(saved.path + QStringLiteral(".thumb")));
        QVERIFY(history.restore(saved));
        QCOMPARE(QGuiApplication::clipboard()->image().convertToFormat(image.format()), image);
    }
    void enforcesSingleInstanceAndReleasesLockOnDestroy()
    {
        const auto lockDir = temp_.filePath(QStringLiteral("single-instance"));
        const QString key = QStringLiteral("io.github.zhang1253778.zisnap.test.instance");
        {
            SingleInstanceGuard primary(key, lockDir);
            QVERIFY(primary.tryAcquire());
            QVERIFY(primary.isPrimary());

            SingleInstanceGuard secondary(key, lockDir);
            QVERIFY(!secondary.tryAcquire(QByteArrayLiteral("activate")));
            QVERIFY(!secondary.isPrimary());
        }
        // Once primary exits, a subsequent instance acquires the lock cleanly.
        SingleInstanceGuard nextPrimary(key, lockDir);
        QVERIFY(nextPrimary.tryAcquire());
        QVERIFY(nextPrimary.isPrimary());
    }
    void writesRollingSanitizedLogsAndExportsDiagnostics()
    {
        const QString sanitized = AppLogger::sanitizeMessage(
            QStringLiteral("Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.secret123 sk-test1234567890abcdef api_key=mySecretToken99"));
        QVERIFY(!sanitized.contains(QStringLiteral("secret123")));
        QVERIFY(!sanitized.contains(QStringLiteral("sk-test1234567890abcdef")));
        QVERIFY(!sanitized.contains(QStringLiteral("mySecretToken99")));

        const QString logDir = temp_.filePath(QStringLiteral("logs"));
        AppLogger::install(logDir, 1024, 2);
        const auto guard = qScopeGuard([] { AppLogger::uninstall(); });
        QVERIFY(AppLogger::isInstalled());

        for (int i = 0; i < 30; ++i) {
            qCInfo(logApp) << "Diagnostic log entry" << i << "Bearer supersecrettoken99999999" << QString(64, u'x');
        }
        QVERIFY(QFileInfo::exists(AppLogger::currentLogPath()));
        QVERIFY(QFileInfo::exists(AppLogger::currentLogPath() + QStringLiteral(".1")));

        const QString reportPath = temp_.filePath(QStringLiteral("diag.txt"));
        QString err;
        QVERIFY2(AppLogger::exportDiagnostics(reportPath, &err), qPrintable(err));
        QFile report(reportPath);
        QVERIFY(report.open(QIODevice::ReadOnly));
        const QString content = QString::fromUtf8(report.readAll());
        QVERIFY(content.contains(QStringLiteral("Zi-Snap Diagnostics Report")));
        QVERIFY(content.contains(QStringLiteral("Diagnostic log entry")));
        QVERIFY(!content.contains(QStringLiteral("supersecrettoken99999999")));
    }
    void enforcesClipboardDiskBudgetCleansOrphansAndSkipsConcealedFormats()
    {
        const auto dir = temp_.filePath(QStringLiteral("clipboard-budget"));
        QVERIFY(QDir().mkpath(dir));
        // Place orphaned sidecars and verify constructor removes them.
        const QString orphanStem = QString(64, u'b') + QStringLiteral(".txt");
        const QString orphanTags = QDir(dir).filePath(orphanStem + QStringLiteral(".tags"));
        {
            QFile f(orphanTags);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[\"stale\"]");
        }
        ClipboardHistory history(dir);
        QVERIFY(!QFileInfo::exists(orphanTags));

        // Concealed Windows/Linux password-manager formats must be ignored.
        auto* clipboard = QGuiApplication::clipboard();
        {
            auto* mime = new QMimeData;
            mime->setText(QStringLiteral("top-secret-password-1"));
            QByteArray zero(4, '\0');
            mime->setData(QStringLiteral("application/x-qt-windows-mime;value=\"CanIncludeInClipboardHistory\""), zero);
            clipboard->setMimeData(mime);
            history.captureClipboard();
            QVERIFY(history.isEmpty());
        }
        {
            auto* mime = new QMimeData;
            mime->setText(QStringLiteral("top-secret-password-2"));
            mime->setData(QStringLiteral("x-kde-passwordManagerHint"), QByteArrayLiteral("secret"));
            clipboard->setMimeData(mime);
            history.captureClipboard();
            QVERIFY(history.isEmpty());
        }

        // Disk byte budget evicts oldest entries while keeping at least the newest entry.
        history.setDiskByteBudget(400);
        history.recordText(QString(250, u'a'));
        QTest::qWait(10);
        history.recordText(QString(250, u'b'));
        QTest::qWait(10);
        history.recordText(QString(250, u'c'));
        QCOMPARE(history.entries().size(), 1);
        QCOMPARE(history.entries().first().text, QString(250, u'c'));
    }

    void keepsBoundedTextPreviewInMemoryAndHashesImagesAcrossFormats()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-memory-bounded"));
        QString largeText(ClipboardHistory::kInMemoryTextLimit - 1, u'A');
        largeText += QStringLiteral("🚀"); // Surrogate pair crossing the exact preview boundary.
        largeText += QString(12'000, u'B');
        largeText += QStringLiteral("TAIL_NEEDLE_98765");

        {
            ClipboardHistory history(directory);
            history.recordText(largeText);
            QCOMPARE(history.entries().size(), 1);
            const auto entry = history.entries().first();
            QVERIFY(entry.textTruncated);
            QVERIFY(entry.text.size() <= ClipboardHistory::kInMemoryTextLimit);
            QVERIFY(!entry.text.back().isHighSurrogate());
            QCOMPARE(ClipboardHistory::fullText(entry), largeText);

            // Keyword past the in-memory preview is still matched via on-demand disk read.
            const auto found = history.entries({.keyword = QStringLiteral("TAIL_NEEDLE_98765")});
            QCOMPARE(found.size(), 1);
            QCOMPARE(found.first().path, entry.path);

            // Restoring copies the complete text rather than the truncated preview.
            QVERIFY(history.restore(entry));
            QCOMPARE(QGuiApplication::clipboard()->text(), largeText);

            // Identical image pixels in different QImage formats hash to the same entry.
            QImage argb(32, 24, QImage::Format_ARGB32);
            argb.fill(QColor(18, 120, 210, 255));
            QImage rgba = argb.convertToFormat(QImage::Format_RGBA8888);
            history.recordImage(argb);
            history.recordImage(rgba);
            QCOMPARE(history.entries({.type = ClipboardHistoryFilter::Type::Image}).size(), 1);
        }

        ClipboardHistory reopened(directory);
        const auto reopenedText = reopened.entries({.type = ClipboardHistoryFilter::Type::Text});
        QCOMPARE(reopenedText.size(), 1);
        QVERIFY(reopenedText.first().textTruncated);
        QVERIFY(reopenedText.first().text.size() <= ClipboardHistory::kInMemoryTextLimit);
        QVERIFY(!reopenedText.first().text.back().isHighSurrogate());
        QCOMPARE(ClipboardHistory::fullText(reopenedText.first()), largeText);
    }

    void pinsEntriesInOrderReordersPersistsAndProtectsFromCleanup()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-pinned-order"));
        QString firstPath;
        QString secondPath;
        QString thirdPath;
        {
            ClipboardHistory history(directory);
            history.recordText(QStringLiteral("first"));
            history.recordText(QStringLiteral("second"));
            history.recordText(QStringLiteral("third"));
            firstPath = history.entries({.keyword = QStringLiteral("first")}).first().path;
            secondPath = history.entries({.keyword = QStringLiteral("second")}).first().path;
            thirdPath = history.entries({.keyword = QStringLiteral("third")}).first().path;

            // Newly pinned entry always lands at position #1.
            QVERIFY(history.setPinned(firstPath, true));
            QVERIFY(history.setPinned(secondPath, true));
            history.recordText(QStringLiteral("fourth"));

            auto ordered = history.entries({.includePasteOrder = true, .pinnedFirst = true});
            QCOMPARE(ordered.size(), 4);
            QCOMPARE(ordered.at(0).text, QStringLiteral("second"));
            QCOMPARE(ordered.at(1).text, QStringLiteral("first"));
            QCOMPARE(ordered.at(2).text, QStringLiteral("fourth"));
            QCOMPARE(ordered.at(3).text, QStringLiteral("third"));

            // Pasting an unpinned entry moves it to the top of the unpinned section, below pinned items.
            history.promotePastedEntry(thirdPath);
            ordered = history.entries({.includePasteOrder = true, .pinnedFirst = true});
            QCOMPARE(ordered.at(0).text, QStringLiteral("second"));
            QCOMPARE(ordered.at(1).text, QStringLiteral("first"));
            QCOMPARE(ordered.at(2).text, QStringLiteral("third"));

            // Reorder pinned entries via move down / move to top.
            QVERIFY(history.movePinnedEntry(secondPath, 1));
            ordered = history.entries({.includePasteOrder = true, .pinnedFirst = true});
            QCOMPARE(ordered.at(0).text, QStringLiteral("first"));
            QCOMPARE(ordered.at(1).text, QStringLiteral("second"));
            QVERIFY(!history.movePinnedEntry(secondPath, 1)); // Already last pinned.

            QVERIFY(history.movePinnedEntryToTop(secondPath));
            ordered = history.entries({.includePasteOrder = true, .pinnedFirst = true});
            QCOMPARE(ordered.at(0).text, QStringLiteral("second"));
            QCOMPARE(ordered.at(1).text, QStringLiteral("first"));

            // Pinned entries are excluded from unused cleanup and survive eviction ahead of unpinned items.
            const auto unused = history.unusedEntryPaths();
            QVERIFY(!unused.contains(firstPath));
            QVERIFY(!unused.contains(secondPath));

            history.setLimits(2, ClipboardHistory::kDefaultDiskByteBudget);
            QCOMPARE(history.entries().size(), 2);
            QCOMPARE(history.totalStoredBytes(), ClipboardHistory(directory).totalStoredBytes());
        }

        ClipboardHistory reopened(directory);
        auto ordered = reopened.entries({.includePasteOrder = true, .pinnedFirst = true});
        QCOMPARE(ordered.size(), 2);
        QCOMPARE(ordered.at(0).text, QStringLiteral("second"));
        QCOMPARE(ordered.at(1).text, QStringLiteral("first"));
        QVERIFY(ordered.at(0).isPinned());
        QVERIFY(ordered.at(1).isPinned());

        // Unpinning removes sidecar and returns entry to normal order.
        QVERIFY(reopened.setPinned(secondPath, false));
        QVERIFY(!QFileInfo::exists(secondPath + QStringLiteral(".pinned")));
        ordered = reopened.entries({.includePasteOrder = true, .pinnedFirst = true});
        QCOMPARE(ordered.at(0).text, QStringLiteral("first"));
        QVERIFY(ordered.at(0).isPinned());
        QVERIFY(!ordered.at(1).isPinned());
    }

    void loadsThousandClipboardEntriesAndCleansOrphanSidecars()
    {
        const auto directory = temp_.filePath(QStringLiteral("clipboard-1000"));
        QVERIFY(QDir().mkpath(directory));
        constexpr int kEntries = 1000;
        {
            ClipboardHistory seed(directory, kEntries, 64LL * 1024 * 1024);
            for (int i = 0; i < kEntries; ++i) {
                seed.recordText(QStringLiteral("item-%1-payload").arg(i, 4, 10, QLatin1Char('0')));
            }
            const auto entries = seed.entries();
            QCOMPARE(entries.size(), kEntries);
            QVERIFY(seed.setFavorite(entries.first().path, true));
            QVERIFY(seed.setTags(entries.first().path, {QStringLiteral("perf")}));
            QVERIFY(seed.setPinned(entries.at(1).path, true));
        }

        // Plant an orphan sidecar for a nonexistent 64-hex entry.
        const QString orphanBase = QDir(directory).filePath(QString(64, QLatin1Char('a')) + QStringLiteral(".txt"));
        QFile orphanTags(orphanBase + QStringLiteral(".tags"));
        QVERIFY(orphanTags.open(QIODevice::WriteOnly));
        orphanTags.write("[\"stale\"]");
        orphanTags.close();

        ClipboardHistory reloaded(directory, kEntries, 64LL * 1024 * 1024);
        const auto entries = reloaded.entries();
        QCOMPARE(entries.size(), kEntries);
        QVERIFY(!QFileInfo::exists(orphanBase + QStringLiteral(".tags")));
        QVERIFY(reloaded.totalStoredBytes() > 0);
        const auto tagged = reloaded.entries({.tag = QStringLiteral("perf")});
        QCOMPARE(tagged.size(), 1);
        QVERIFY(tagged.first().favorite);
        const auto pinned = reloaded.entries({.pinnedFirst = true});
        QVERIFY(pinned.first().isPinned());
    }
};

} // namespace

QTEST_MAIN(CoreConfigHistoryTests)
#include "config_history_tests.moc"
