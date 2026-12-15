#include "capture_history_page.h"

#include "capture/capture_media.h"
#include "common/ui_helpers.h"
#include "config/capture_preferences.h"
#include "config/history_tags.h"
#include "editor/image_workspace.h"
#include "history_entry_card.h"
#include "history_preview_popup.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "settings/settings_controls.h"
#include "theme/theme_manager.h"

#include <QDateEdit>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGridLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <array>
#include <utility>

namespace {

constexpr int gap = 10;
constexpr int minimumCardWidth = 190;
enum HistoryRange { All, Today, Week, Month, Custom };

} // namespace

CaptureHistoryPage::CaptureHistoryPage(ThemeManager& themes, ClipboardHistory& clipboard, Category category, QWidget* parent)
    : QWidget(parent), themes_(themes), clipboard_(clipboard), category_(category)
{
    static const std::array names{QStringLiteral("allHistory"), QStringLiteral("screenshotHistory"),
                                  QStringLiteral("recordingHistory"), QStringLiteral("otherHistory"),
                                  QStringLiteral("clipboardHistory")};
    setObjectName(names.at(int(category_)));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto* filters = new QHBoxLayout;
    fileName_ = new QLineEdit;
    fileName_->setObjectName(QStringLiteral("historyFilter"));
    auto placeholder = QStringLiteral("搜索文件名或标签");
    if (category_ == Category::All) placeholder = QStringLiteral("搜索历史记录");
    if (category_ == Category::Clipboard) placeholder = QStringLiteral("搜索内容、文件名或标签");
    fileName_->setPlaceholderText(placeholder);
    fileName_->setAccessibleName(fileName_->placeholderText());
    fileName_->setClearButtonEnabled(true);
    filters->addWidget(fileName_, 1);
    time_ = new SettingsComboBox;
    time_->setObjectName(QStringLiteral("historyTimeFilter"));
    time_->setAccessibleName(QStringLiteral("日期范围"));
    time_->addItems({QStringLiteral("全部时间"), QStringLiteral("今天"), QStringLiteral("最近 7 天"),
                     QStringLiteral("最近 30 天"), QStringLiteral("自选日期")});
    time_->setFixedWidth(128);
    filters->addWidget(time_);
    tagFilter_ = new SettingsComboBox;
    tagFilter_->setObjectName(QStringLiteral("historyTagFilter"));
    tagFilter_->setAccessibleName(QStringLiteral("标签筛选"));
    tagFilter_->setFixedWidth(126);
    filters->addWidget(tagFilter_);
    layout->addLayout(filters);

    auto* dates = new QWidget;
    dates->setObjectName(QStringLiteral("historyDateRange"));
    auto* range = new QHBoxLayout(dates);
    range->setContentsMargins(0, 0, 0, 0);
    const auto today = QDate::currentDate();
    from_ = new SettingsDateEdit(today.addDays(-6));
    from_->setObjectName(QStringLiteral("historyDateFrom"));
    from_->setAccessibleName(QStringLiteral("起始日期"));
    through_ = new SettingsDateEdit(today);
    through_->setObjectName(QStringLiteral("historyDateThrough"));
    through_->setAccessibleName(QStringLiteral("结束日期"));
    range->addWidget(from_);
    range->addWidget(HistoryMedia::secondaryLabel(QStringLiteral("至")));
    range->addWidget(through_);
    range->addStretch();
    dates->hide();
    layout->addWidget(dates);

    body_ = new QStackedWidget;
    scroll_ = new QScrollArea;
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("captureHistoryGrid"));
    content->setAccessibleName(QStringLiteral("历史记录缩略图"));
    auto* rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 0, 0);
    grid_ = new QGridLayout;
    grid_->setSpacing(gap);
    rows->addLayout(grid_);
    rows->addStretch();
    scroll_->setWidget(content);
    body_->addWidget(scroll_);
    empty_ = HistoryMedia::secondaryLabel();
    empty_->setObjectName(QStringLiteral("historyEmpty"));
    empty_->setAlignment(Qt::AlignCenter);
    body_->addWidget(empty_);
    layout->addWidget(body_, 1);
    status_ = HistoryMedia::secondaryLabel();
    status_->setWordWrap(true);
    status_->hide();
    auto* footer = new QHBoxLayout;
    footer->addWidget(status_, 1);
    clear_ = new QPushButton(QStringLiteral("清空历史"));
    clear_->setObjectName(QStringLiteral("historyClear"));
    clear_->setProperty("buttonVariant", QStringLiteral("destructive"));
    clear_->setMinimumHeight(32);
    footer->addWidget(clear_, 0, Qt::AlignRight);
    layout->addLayout(footer);
    connect(clear_, &QPushButton::clicked, this, &CaptureHistoryPage::clearHistory);

    preview_ = new HistoryPreviewPopup(this);

    layoutTimer_.setSingleShot(true);
    connect(&layoutTimer_, &QTimer::timeout, this, [this] { arrangeCards(); loadThumbnail(); });
    searchTimer_.setSingleShot(true);
    searchTimer_.setInterval(120);
    connect(&searchTimer_, &QTimer::timeout, this, &CaptureHistoryPage::refresh);
    fileName_->installEventFilter(this);

    for (auto& worker : thumbnailWorkers_) {
        worker.watcher = new QFutureWatcher<QImage>(this);
        connect(worker.watcher, &QFutureWatcher<QImage>::finished, this, [this, &worker] {
            const auto image = worker.watcher->result();
            if (!image.isNull() && !worker.cacheKey.isEmpty()) cacheThumbnail(worker.cacheKey, image);
            if (worker.target) {
                inFlightThumbnails_.remove(worker.target.data());
                worker.target->setThumbnail(image);
            }
            worker.target.clear();
            worker.cacheKey.clear();
            worker.busy = false;
            loadThumbnail();
        });
    }
    connect(fileName_, &QLineEdit::textChanged, this, [this] {
        if (std::exchange(debounceSearch_, false)) {
            searchTimer_.start();
        } else {
            searchTimer_.stop();
            refresh();
        }
    });
    connect(time_, &QComboBox::currentIndexChanged, this, [this, dates](int index) {
        dates->setVisible(index == Custom);
        refresh();
    });
    connect(from_, &QDateEdit::dateChanged, this, &CaptureHistoryPage::refresh);
    connect(through_, &QDateEdit::dateChanged, this, &CaptureHistoryPage::refresh);
    connect(tagFilter_, &QComboBox::currentIndexChanged, this, &CaptureHistoryPage::refresh);
    connect(&directoryScan_, &QFutureWatcher<QList<SavedCapture>>::finished, this, [this] {
        if (std::exchange(rescanPending_, false)) {
            directoryScan_.setFuture(QtConcurrent::run(otherCaptures));
            return;
        }
        other_ = directoryScan_.result();
        refreshTags();
        refresh();
    });
    if (category_ == Category::All || category_ == Category::Clipboard) {
        connect(&clipboard_, &ClipboardHistory::changed, this, [this] {
            if (!isVisible()) return;
            refreshTags();
            refresh();
        });
    }
    connect(scroll_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { clearPreview(); loadThumbnail(); });
    scroll_->viewport()->installEventFilter(this);
}

void CaptureHistoryPage::reload()
{
    indexed_.clear();
    if (category_ == Category::All || category_ == Category::Screenshot) indexed_ = savedCaptures();
    if (category_ == Category::All || category_ == Category::Recording) {
        indexed_.append(savedCaptures({}, CaptureOutputKind::Recording));
    }
    if (category_ == Category::All || category_ == Category::Other) {
        if (directoryScan_.isRunning()) rescanPending_ = true;
        else directoryScan_.setFuture(QtConcurrent::run(otherCaptures));
    }
    refreshTags();
    refresh();
}

void CaptureHistoryPage::refreshTags()
{
    QStringList tags;
    for (const auto& item : indexed_) tags.append(item.tags);
    for (const auto& item : other_) tags.append(item.tags);
    if (category_ == Category::All || category_ == Category::Clipboard) tags.append(clipboard_.availableTags());
    tags = normalizedHistoryTags(tags);
    tags.sort(Qt::CaseInsensitive);
    const auto selected = tagFilter_->currentData().toString();
    const QSignalBlocker guard(tagFilter_);
    tagFilter_->hidePopup();
    tagFilter_->clear();
    tagFilter_->addItem(QStringLiteral("全部标签"));
    for (const auto& tag : tags) {
        tagFilter_->addItem(tag, tag);
        if (tag.compare(selected, Qt::CaseInsensitive) == 0) tagFilter_->setCurrentIndex(tagFilter_->count() - 1);
    }
    tagFilter_->setToolTip(tagFilter_->currentText());
    tagFilter_->setEnabled(!tags.isEmpty());
}

void CaptureHistoryPage::refresh()
{
    CaptureHistoryFilter filter{.fileName = fileName_->text(), .tag = tagFilter_->currentData().toString()};
    const auto today = QDate::currentDate();
    const int range = time_->currentIndex();
    if (range == Today) filter.from = filter.through = today;
    if (range == Week || range == Month) {
        filter.from = today.addDays(range == Week ? -6 : -29);
        filter.through = today;
    }
    if (range == Custom) {
        filter.from = from_->date();
        filter.through = through_->date();
    }
    const bool valid = range != Custom || filter.from <= filter.through;
    const bool taggedOverview = category_ == Category::All && !filter.tag.isEmpty();
    QList<Entry> records;
    if (valid) {
        for (const auto& item : indexed_) {
            if (filter.matches(item)) records.append({item});
        }
        if (category_ == Category::Other || taggedOverview) {
            for (const auto& item : other_) {
                if (filter.matches(item)) records.append({item});
            }
        }
        if (category_ == Category::Clipboard || taggedOverview) {
            for (const auto& clip : clipboard_.entries({filter.fileName, filter.tag, filter.from, filter.through})) {
                records.append({{.path = clip.path, .savedAt = clip.copiedAt, .tags = clip.tags}, clip});
            }
        }
        std::ranges::stable_sort(records, std::greater{}, [](const auto& entry) { return entry.media.savedAt; });
    }
    clear_->setEnabled(!indexed_.isEmpty() || (category_ == Category::Other && !other_.isEmpty())
                       || ((category_ == Category::All || category_ == Category::Clipboard) && !clipboard_.isEmpty()));
    auto message = QStringLiteral("未找到符合筛选条件的记录。");
    if (!valid) message = QStringLiteral("起始日期不能晚于结束日期。");
    else if (filter.fileName.trimmed().isEmpty() && filter.tag.isEmpty() && range == All) {
        message = category_ == Category::Other ? QStringLiteral("已设置的输出目录中没有其他图片或视频。")
                                                : QStringLiteral("还没有已保存的历史记录。");
        if (category_ == Category::Other && configuredCaptureDirectories().isEmpty()) {
            message = QStringLiteral("在「功能设置 → 文件输出」设置保存目录后，可在此浏览目录中的其他图片或视频。");
        }
        if (category_ == Category::Clipboard) message = QStringLiteral("复制的文字、图片和文件会显示在这里。");
    }
    empty_->setText(message);
    body_->setCurrentWidget(records.isEmpty() ? static_cast<QWidget*>(empty_) : scroll_);
    if (records == records_) return;

    clearPreview();
    status_->hide();
    inFlightThumbnails_.clear();
    for (auto& worker : thumbnailWorkers_) worker.target.clear();
    while (auto* item = grid_->takeAt(0)) delete item;
    qDeleteAll(cards_);
    cards_.clear();
    records_ = records;
    for (const auto& record : records_) cards_.append(new Card(*this, record));
    arrangeCards();
    scroll_->verticalScrollBar()->setValue(0);
    layoutTimer_.start();
}

void CaptureHistoryPage::arrangeCards()
{
    const int columns = qMax(1, (scroll_->viewport()->width() + gap) / (minimumCardWidth + gap));
    if (columns == columns_ && grid_->count() == cards_.size()) return;
    while (auto* item = grid_->takeAt(0)) delete item;
    for (int column = 0; column < qMax(columns_, columns); ++column) grid_->setColumnStretch(column, column < columns);
    columns_ = columns;
    for (int index = 0; index < cards_.size(); ++index) {
        grid_->addWidget(cards_.at(index), index / columns, index % columns);
    }
}

void CaptureHistoryPage::cacheThumbnail(const QString& key, const QImage& image)
{
    if (thumbnailCache_.contains(key)) {
        thumbnailCache_.insert(key, image);
        return;
    }
    if (thumbnailCacheOrder_.size() >= kMaxThumbnailCache) {
        thumbnailCache_.remove(thumbnailCacheOrder_.takeFirst());
    }
    thumbnailCache_.insert(key, image);
    thumbnailCacheOrder_.append(key);
}

void CaptureHistoryPage::loadThumbnail()
{
    if (!scroll_->isVisible()) return;
    auto* viewport = scroll_->viewport();
    for (auto* card : cards_) {
        if (card->hasThumbnail() || inFlightThumbnails_.contains(card)) continue;
        const QRect bounds(card->mapTo(viewport, QPoint()), card->size());
        if (!viewport->rect().intersects(bounds)) continue;
        const auto dpr = card->devicePixelRatioF();
        const auto& entry = card->entry();
        const QString cacheKey = QStringLiteral("%1|%2|%3|%4")
            .arg(int(entry.media.kind)).arg(entry.media.path)
            .arg(entry.media.savedAt.toMSecsSinceEpoch()).arg(qRound(dpr * 100));
        if (const auto cached = thumbnailCache_.constFind(cacheKey); cached != thumbnailCache_.constEnd()) {
            card->setThumbnail(*cached);
            continue;
        }
        auto slot = std::ranges::find_if(thumbnailWorkers_, [](const auto& worker) { return !worker.busy; });
        if (slot == thumbnailWorkers_.end()) return;
        slot->busy = true;
        slot->target = card;
        slot->cacheKey = cacheKey;
        inFlightThumbnails_.insert(card);
        slot->watcher->setFuture(entry.clipboard
            ? QtConcurrent::run(HistoryMedia::readClipboardImage, *entry.clipboard, HistoryMedia::kThumbnailLimit, dpr, true)
            : QtConcurrent::run(HistoryMedia::readForDisplay, entry.media.kind, entry.media.path, HistoryMedia::kThumbnailLimit, dpr));
    }
}

void CaptureHistoryPage::startPreview(Card& card)
{
    preview_->schedule(card, card.entry().media, card.entry().clipboard);
}

void CaptureHistoryPage::leavePreview(const Card& card)
{
    preview_->cancelIfAnchor(card);
}

void CaptureHistoryPage::clearPreview()
{
    preview_->clear();
}

void CaptureHistoryPage::runAction(const Entry& entry, Action action, QWidget& anchor)
{
    clearPreview();
    const auto& record = entry.media;
    if (entry.clipboard) {
        const auto& clip = *entry.clipboard;
        if (action == Action::Preview) {
            showClipboardDetailsDialog(*this, clip);
        } else if (action == Action::Folder) {
            QStringList directories;
            for (const auto& path : clip.files) directories.append(QFileInfo(path).absolutePath());
            openDirectories(directories, anchor);
        } else if (action == Action::Open) {
            const auto url = clip.webUrl();
            if (!url.isEmpty() && !QDesktopServices::openUrl(url)) {
                status_->setText(QStringLiteral("系统无法打开此链接。"));
                status_->show();
            }
        } else if (action == Action::Remove) {
            const bool removed = clipboard_.removeEntry(record.path);
            status_->setText(removed ? QString{} : QStringLiteral("无法删除这条剪贴板记录"));
            status_->setVisible(!removed);
        } else {
            const bool copied = clipboard_.restore(clip);
            status_->setText(copied ? QStringLiteral("已复制到剪贴板") : QStringLiteral("无法读取这条剪贴板记录"));
            status_->show();
        }
        return;
    }
    if (action == Action::Remove) {
        confirmRemoval(QStringLiteral("将「%1」移到废纸篓？").arg(QFileInfo(record.path).fileName()),
                       [path = record.path] { return trashCaptureHistoryFile(path); });
        return;
    }
    const QFileInfo info(record.path);
    if (action == Action::Folder) {
        openDirectory(info.absolutePath());
        return;
    }

    const bool recording = record.kind == CaptureOutputKind::Recording;
    QString message;
    if (!info.isFile()) {
        message = recording ? QStringLiteral("录屏文件已移动或删除。") : QStringLiteral("截图文件已移动或删除。");
    } else if (action == Action::Open) {
        const auto suffix = info.suffix();
        const bool supported = recording ? recordingFormatForSuffix(suffix).has_value() : ImageIO::supportsFileSuffix(suffix);
        if (!supported) {
            message = QStringLiteral("请在所在目录中查看此文件。");
        } else if (!QDesktopServices::openUrl(QUrl::fromLocalFile(record.path))) {
            message = recording ? QStringLiteral("系统无法打开此视频。") : QStringLiteral("系统无法打开此图片。");
        }
    } else {
        auto image = ImageIO::read(record.path);
        if (image.isNull()) {
            message = QStringLiteral("无法读取这张截图。");
        } else if (action == Action::Copy) {
            ExportService::copyImage(std::move(image));
            message = QStringLiteral("已复制图片");
        } else {
            QRectF position(QPointF(), image.deviceIndependentSize());
            position.moveCenter(UiHelpers::screenWorkAreaFor(this).center());
            showPinnedImage(std::move(image), position);
        }
    }
    status_->setText(message);
    status_->setVisible(!message.isEmpty());
}

void CaptureHistoryPage::confirmRemoval(const QString& question, std::function<bool()> remove)
{
    auto* confirm = new QMessageBox(QMessageBox::Question, QStringLiteral("历史记录"), question, QMessageBox::NoButton, this);
    confirm->setObjectName(QStringLiteral("confirmMediaHistoryRemoval"));
    confirm->setTextFormat(Qt::PlainText);
    confirm->setAttribute(Qt::WA_DeleteOnClose);
    auto* cancel = confirm->addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    auto* erase = confirm->addButton(QStringLiteral("确认"), QMessageBox::DestructiveRole);
    confirm->setDefaultButton(cancel);
    confirm->setEscapeButton(cancel);
    connect(confirm, &QMessageBox::finished, this, [this, confirm, erase, remove = std::move(remove)] {
        if (confirm->clickedButton() != erase) return;
        const bool removed = remove();
        thumbnailCache_.clear();
        thumbnailCacheOrder_.clear();
        other_.removeIf([](const auto& item) { return !QFileInfo::exists(item.path); });
        reload();
        status_->setText(removed ? QStringLiteral("历史记录已更新") : QStringLiteral("有记录未能删除，请检查文件权限"));
        status_->show();
    });
    confirm->open();
}

void CaptureHistoryPage::clearHistory()
{
    auto question = QStringLiteral("清空此分类的历史？对应文件会移到废纸篓。");
    if (category_ == Category::All) question = QStringLiteral("清空截图、录屏和剪贴板历史？截图和录屏文件会移到废纸篓。");
    if (category_ == Category::Clipboard) question = QStringLiteral("确定删除所有剪贴板历史记录和图片缓存吗？");
    const auto media = category_ == Category::Other ? other_ : indexed_;
    confirmRemoval(question, [this, media] {
        QStringList paths;
        paths.reserve(media.size());
        for (const auto& item : media) paths.append(item.path);
        bool removed = trashCaptureHistoryFiles(paths);
        if ((category_ == Category::All || category_ == Category::Clipboard) && !clipboard_.clearHistory()) removed = false;
        return removed;
    });
}

void CaptureHistoryPage::openOutputDirectory(QWidget& anchor)
{
    QStringList directories;
    if (category_ == Category::Other) {
        directories = configuredCaptureDirectories();
    } else {
        for (const auto kind : CaptureOutput::kinds) {
            if (category_ == Category::Screenshot && kind != CaptureOutputKind::Screenshot) continue;
            if (category_ == Category::Recording && kind != CaptureOutputKind::Recording) continue;
            directories.append(captureDirectory(kind, CapturePreferences::currentOutput(kind)));
        }
    }
    openDirectories(directories, anchor);
}

void CaptureHistoryPage::openDirectories(QStringList directories, QWidget& anchor)
{
    directories.removeDuplicates();
    if (directories.size() == 1) {
        openDirectory(directories.first());
    } else if (!directories.isEmpty()) {
        auto* menu = new QMenu(&anchor);
        for (const auto& path : directories) {
            menu->addAction(QString(path).replace(u'&', QStringLiteral("&&")), this, [this, path] { openDirectory(path); });
        }
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->popup(anchor.mapToGlobal(anchor.rect().bottomLeft()));
    } else {
        status_->setText(QStringLiteral("请在「功能设置 → 文件输出」设置保存目录。"));
        status_->show();
    }
}

void CaptureHistoryPage::openDirectory(const QString& path)
{
    const bool opened = QFileInfo(path).isDir() && QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    status_->setText(opened ? QString{} : QStringLiteral("系统无法打开此目录。"));
    status_->setVisible(!opened);
}

bool CaptureHistoryPage::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == fileName_) {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::InputMethod) debounceSearch_ = true;
        else if (event->type() == QEvent::KeyRelease || event->type() == QEvent::FocusOut) debounceSearch_ = false;
    }
    if (watched == scroll_->viewport() && event->type() == QEvent::Resize) {
        clearPreview();
        layoutTimer_.start();
    }
    if (watched == window() && event->type() == QEvent::WindowDeactivate) clearPreview();
    if (watched == window() && event->type() == QEvent::WindowActivate) reload();
    return QWidget::eventFilter(watched, event);
}

void CaptureHistoryPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    window()->installEventFilter(this);
    reload();
    layoutTimer_.start();
}

void CaptureHistoryPage::hideEvent(QHideEvent* event)
{
    window()->removeEventFilter(this);
    clearPreview();
    QWidget::hideEvent(event);
}
