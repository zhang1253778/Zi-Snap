#include "capture_history_page.h"

#include "capture/capture_media.h"
#include "config/capture_preferences.h"
#include "config/history_tags.h"
#include "editor/image_workspace.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "recording_thumbnail.h"
#include "settings/settings_controls.h"
#include "theme/theme_manager.h"

#include <QAbstractTextDocumentLayout>
#include <QContextMenuEvent>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtMath>
#include <QtConcurrentRun>

#include <algorithm>
#include <array>
#include <utility>

namespace {

constexpr int gap = 10;
constexpr int minimumCardWidth = 190;
constexpr QSize thumbnailLimit(246, 108);
constexpr int previewGap = 10;
constexpr int previewMargin = 7;
enum HistoryRange { All, Today, Week, Month, Custom };

QImage readForDisplay(CaptureOutputKind kind, const QString& path, QSize bounds, qreal dpr)
{
    auto image = kind == CaptureOutputKind::Recording ? RecordingThumbnail::read(path, bounds * dpr)
                                                      : ImageIO::read(path, bounds * dpr);
    image.setDevicePixelRatio(dpr);
    return image;
}

QImage readClipboardImage(const ClipboardHistoryEntry& entry, QSize bounds, qreal dpr, bool thumbnail = false)
{
    if (entry.isImage()) {
        if (thumbnail) {
            auto image = ClipboardHistory::thumbnail(entry);
            if (!image.isNull()) {
                image.setDevicePixelRatio(dpr);
                return image;
            }
        }
        return readForDisplay(CaptureOutputKind::Screenshot, entry.path, bounds, dpr);
    }
    for (const auto& path : entry.files) {
        auto image = readForDisplay(CaptureOutputKind::Screenshot, path, bounds, dpr);
        if (!image.isNull()) return image;
    }
    return {};
}

QString clipboardDetails(const ClipboardHistoryEntry& entry)
{
    return entry.hasFiles() ? entry.files.join(u'\n') : entry.text;
}

class ColorSwatch final : public QLabel
{
public:
    ColorSwatch(QColor color, const QString& value) : QLabel(value.trimmed()), color_(color)
    {
        setObjectName(QStringLiteral("clipboardColorSwatch"));
        setTextFormat(Qt::PlainText);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        auto color = color_;
        if (color.alpha() < 255) {
            const auto base = palette().color(QPalette::Base);
            const auto alpha = color.alphaF();
            color = QColor::fromRgbF(color.redF() * alpha + base.redF() * (1 - alpha),
                                     color.greenF() * alpha + base.greenF() * (1 - alpha),
                                     color.blueF() * alpha + base.blueF() * (1 - alpha));
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(color);
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(rect(), 7, 7);
        painter.setPen(qGray(color.rgb()) > 145 ? Qt::black : Qt::white);
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter, text());
    }

private:
    QColor color_;
};

QLabel* secondary(const QString& text = {})
{
    auto* label = new QLabel(text);
    label->setObjectName(QStringLiteral("secondary"));
    label->setTextFormat(Qt::PlainText);
    return label;
}

}

class CaptureHistoryPage::Card final : public QFrame
{
public:
    Card(CaptureHistoryPage& page, Entry entry) : page_(page), entry_(std::move(entry)),
        fileName_(entry_.clipboard ? entry_.clipboard->typeLabel() : QFileInfo(entry_.media.path).fileName())
    {
        setObjectName(QStringLiteral("captureHistoryCard"));
        setAccessibleName(fileName_);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 7);
        layout->setSpacing(4);

        const auto date = entry_.media.savedAt.toLocalTime();
        const auto stamp = date.isValid() ? date.toString(QStringLiteral("yyyy-MM-dd HH:mm")) : QStringLiteral("时间未知");
        if (entry_.clipboard) {
            auto* heading = new QHBoxLayout;
            auto* kind = secondary(fileName_);
            kind->setObjectName(QStringLiteral("clipboardCardType"));
            heading->addWidget(kind);
            auto* timestamp = secondary(date.toString(date.date() == QDate::currentDate() ? QStringLiteral("HH:mm")
                                                                                         : QStringLiteral("MM-dd")));
            timestamp->setToolTip(stamp);
            heading->addWidget(timestamp);
            heading->addStretch();
            auto* copy = addButton(*heading, Action::Copy, QStringLiteral("复制到剪贴板"), "historyRestoreClipboard", L'\ue647');
            copy->setText(QStringLiteral("复制"));
            copy->setToolButtonStyle(Qt::ToolButtonTextOnly);
            copy->setFixedSize(43, 23);
            layout->addLayout(heading);
            setAccessibleDescription(QStringLiteral("双击查看详情"));
        }

        const auto color = entry_.clipboard ? entry_.clipboard->color() : QColor{};
        image_ = color.isValid() ? new ColorSwatch(color, entry_.clipboard->text) : new QLabel;
        if (!color.isValid()) image_->setObjectName(QStringLiteral("historyThumbnail"));
        image_->setAlignment(Qt::AlignCenter);
        image_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        image_->setFixedHeight(thumbnailLimit.height());
        if (entry_.clipboard && !entry_.clipboard->isImage()) {
            const auto& clip = *entry_.clipboard;
            loaded_ = !clip.hasImageFiles();
            if (!color.isValid()) {
                image_->setObjectName(loaded_ ? QStringLiteral("clipboardCardText") : QStringLiteral("historyThumbnail"));
                image_->setTextFormat(Qt::PlainText);
                image_->setWordWrap(true);
                image_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
                image_->setContentsMargins(9, 4, 9, 4);
                if (clip.hasFiles()) {
                    const auto names = clip.fileNames();
                    fallback_ = names.mid(0, 3).join(u'\n');
                    if (names.size() > 3) fallback_ += QStringLiteral("\n另有 %1 个文件").arg(names.size() - 3);
                } else {
                    fallback_ = clip.text.simplified();
                }
                if (loaded_) setExcerpt(fallback_);
            }
        }
        layout->addWidget(image_);

        if (!entry_.clipboard) {
            name_ = new QLabel;
            name_->setObjectName(QStringLiteral("historyCardName"));
            name_->setTextFormat(Qt::PlainText);
            name_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            name_->setToolTip(fileName_);
            layout->addWidget(name_);
            layout->addWidget(secondary(stamp));
            addMediaActions(*layout);
        }
        auto* tagRow = new QHBoxLayout;
        tagRow->setSpacing(3);
        auto* edit = historyTagButton(entry_.media.tags, entry_.clipboard ? 64 : 132);
        tagRow->addWidget(edit);
        tagRow->addStretch();
        if (entry_.clipboard) {
            if (entry_.clipboard->hasFiles()) {
                addButton(*tagRow, Action::Folder, QStringLiteral("打开所在目录"), "historyOpenClipboardFolder", L'\ue61c');
            } else if (!entry_.clipboard->webUrl().isEmpty()) {
                addButton(*tagRow, Action::Open, QStringLiteral("打开链接"), "historyOpenLink", L'\ue67e');
            }
            addButton(*tagRow, Action::Preview, QStringLiteral("查看详情"), "historyClipboardDetails", L'\ue675');
        }
        addButton(*tagRow, Action::Remove, QStringLiteral("删除记录"), "historyRemove", L'\ue65b');
        layout->addLayout(tagRow);
        connect(edit, &QPushButton::clicked, &page_, [&page, path = entry_.media.path,
                                                     tags = entry_.media.tags, clip = entry_.clipboard.has_value()] {
            page.clearPreview();
            editHistoryTags(page, tags, [&page, path, clip](const QStringList& updated) {
                if (clip) return page.clipboard_.setTags(path, updated);
                if (!setCaptureHistoryTags(path, updated)) return false;
                const auto normalized = normalizedHistoryTags(updated);
                for (auto* records : {&page.indexed_, &page.other_}) {
                    for (auto& record : *records) {
                        if (record.path == path) record.tags = normalized;
                    }
                }
                if (page.directoryScan_.isRunning()) page.rescanPending_ = true;
                page.refreshTags();
                page.refresh();
                return true;
            });
        });
    }

    const Entry& entry() const { return entry_; }
    bool hasThumbnail() const { return loaded_; }

    void setThumbnail(const QImage& image)
    {
        loaded_ = true;
        thumb_ = QPixmap::fromImage(image);
        if (thumb_.isNull()) {
            if (!fallback_.isEmpty()) setExcerpt(fallback_);
            else image_->setText(entry_.media.kind == CaptureOutputKind::Recording ? QStringLiteral("封面不可用")
                                                                                    : QStringLiteral("图片不可用"));
            return;
        }
        image_->setAlignment(Qt::AlignCenter);
        image_->setContentsMargins(0, 0, 0, 0);
        fitThumbnail();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QFrame::resizeEvent(event);
        if (name_) name_->setText(name_->fontMetrics().elidedText(fileName_, Qt::ElideMiddle, width() - 18));
        if (!fallback_.isEmpty() && loaded_ && thumb_.isNull()) setExcerpt(fallback_);
        fitThumbnail();
    }

    void enterEvent(QEnterEvent*) override { page_.startPreview(*this); }
    void leaveEvent(QEvent*) override
    {
        if (page_.hovered_.data() == this) page_.clearPreview();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) page_.runAction(entry_, entry_.clipboard ? Action::Preview : Action::Open, *this);
        else QFrame::mouseDoubleClickEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent* event) override
    {
        page_.clearPreview();
        auto* menu = new QMenu(this);
        if (entry_.clipboard) {
            menu->addAction(QStringLiteral("查看详情"), this, [this] { page_.runAction(entry_, Action::Preview, *this); });
            menu->addAction(QStringLiteral("复制到剪贴板"), this, [this] { page_.runAction(entry_, Action::Copy, *this); });
        } else {
            menu->addAction(QStringLiteral("打开所在目录"), this, [this] { page_.runAction(entry_, Action::Folder, *this); });
        }
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->popup(event->globalPos());
    }

private:
    QToolButton* addButton(QHBoxLayout& controls, Action action, const QString& title, const char* object, wchar_t glyph)
    {
        auto* button = new QToolButton(this);
        button->setObjectName(QString::fromLatin1(object));
        button->setAccessibleName(title);
        button->setToolTip(title);
        button->setFixedSize(27, 27);
        button->setIconSize(QSize(17, 17));
        page_.themes_.bindIcon(button, glyph, 17, ThemeManager::IconRole::Secondary);
        controls.addWidget(button);
        const auto delivery = action == Action::Remove && entry_.clipboard ? Qt::QueuedConnection : Qt::AutoConnection;
        connect(button, &QToolButton::clicked, this, [this, action, button] { page_.runAction(entry_, action, *button); }, delivery);
        return button;
    }

    void addMediaActions(QVBoxLayout& layout)
    {
        auto* footer = new QHBoxLayout;
        footer->setSpacing(3);
        const bool recording = entry_.media.kind == CaptureOutputKind::Recording;
        if (recording) {
            footer->addWidget(secondary(QFileInfo(entry_.media.path).suffix().toUpper()));
        } else if (page_.category_ == Category::All) {
            footer->addWidget(secondary(QStringLiteral("图片")));
        } else if (entry_.media.size.isValid()) {
            footer->addWidget(secondary(QStringLiteral("%1 × %2").arg(entry_.media.size.width()).arg(entry_.media.size.height())));
        }
        footer->addStretch();
        if (recording) {
            addButton(*footer, Action::Open, QStringLiteral("打开视频"), "historyOpenRecording", L'\ue646');
            addButton(*footer, Action::Folder, QStringLiteral("打开所在目录"), "historyOpenRecordingFolder", L'\ue61c');
        } else {
            addButton(*footer, Action::Copy, QStringLiteral("复制图片"), "historyCopy", L'\ue647');
            addButton(*footer, Action::Pin, QStringLiteral("贴图"), "historyPin", L'\ue612');
            addButton(*footer, Action::Open, QStringLiteral("打开图片"), "historyOpen", L'\ue675');
        }
        layout.addLayout(footer);
    }

    void setExcerpt(const QString& value)
    {
        const auto metrics = image_->fontMetrics();
        const int width = qMax(40, this->width() - 36);
        if (entry_.clipboard->hasFiles()) {
            auto lines = value.split(u'\n');
            for (auto& line : lines) line = metrics.elidedText(line, Qt::ElideMiddle, width);
            image_->setText(lines.join(u'\n'));
        } else {
            image_->setText(metrics.elidedText(value.left(256), Qt::ElideRight, 4 * width));
        }
    }

    void fitThumbnail()
    {
        if (thumb_.isNull()) return;
        const auto limit = (image_->size() * thumb_.devicePixelRatio()).boundedTo(thumb_.size());
        image_->setPixmap(thumb_.scaled(limit, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }

    CaptureHistoryPage& page_;
    Entry entry_;
    QString fileName_;
    QString fallback_;
    QLabel* image_;
    QLabel* name_ = nullptr;
    QPixmap thumb_;
    bool loaded_ = false;
};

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
    range->addWidget(secondary(QStringLiteral("至")));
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
    empty_ = secondary();
    empty_->setObjectName(QStringLiteral("historyEmpty"));
    empty_->setAlignment(Qt::AlignCenter);
    body_->addWidget(empty_);
    layout->addWidget(body_, 1);
    status_ = secondary();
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

    preview_ = new QFrame(this, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput);
    preview_->setObjectName(QStringLiteral("historyPreview"));
    preview_->setAttribute(Qt::WA_ShowWithoutActivating);
    auto* previewLayout = new QVBoxLayout(preview_);
    previewLayout->setContentsMargins(previewMargin, previewMargin, previewMargin, previewMargin);
    previewImage_ = new QLabel(preview_);
    previewImage_->setObjectName(QStringLiteral("historyPreviewImage"));
    previewLayout->addWidget(previewImage_);
    previewText_ = new QPlainTextEdit(preview_);
    previewText_->setObjectName(QStringLiteral("historyPreviewText"));
    previewText_->setReadOnly(true);
    previewText_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    previewText_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    previewText_->setFocusPolicy(Qt::NoFocus);
    previewText_->hide();
    previewLayout->addWidget(previewText_);

    layoutTimer_.setSingleShot(true);
    connect(&layoutTimer_, &QTimer::timeout, this, [this] { arrangeCards(); loadThumbnail(); });
    previewTimer_.setSingleShot(true);
    previewTimer_.setInterval(150);
    connect(&previewTimer_, &QTimer::timeout, this, &CaptureHistoryPage::loadPreview);
    connect(&thumbnail_, &QFutureWatcher<QImage>::finished, this, [this] {
        if (thumbnailTarget_) thumbnailTarget_->setThumbnail(thumbnail_.result());
        loadingThumbnail_ = false;
        loadThumbnail();
    });
    connect(fileName_, &QLineEdit::textChanged, this, &CaptureHistoryPage::refresh);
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

void CaptureHistoryPage::loadThumbnail()
{
    if (loadingThumbnail_ || !scroll_->isVisible()) return;
    auto* viewport = scroll_->viewport();
    for (auto* card : cards_) {
        if (card->hasThumbnail()) continue;
        const QRect bounds(card->mapTo(viewport, QPoint()), card->size());
        if (!viewport->rect().intersects(bounds)) continue;
        thumbnailTarget_ = card;
        loadingThumbnail_ = true;
        const auto dpr = card->devicePixelRatioF();
        const auto& entry = card->entry();
        thumbnail_.setFuture(entry.clipboard ? QtConcurrent::run(readClipboardImage, *entry.clipboard, thumbnailLimit, dpr, true)
                                            : QtConcurrent::run(readForDisplay, entry.media.kind, entry.media.path, thumbnailLimit, dpr));
        return;
    }
}

void CaptureHistoryPage::startPreview(Card& card)
{
    if (!CapturePreferences::load().historyHoverPreview) return;
    if (card.entry().media.kind == CaptureOutputKind::Recording) return;
    clearPreview();
    hovered_ = &card;
    previewTimer_.start();
}

void CaptureHistoryPage::clearPreview()
{
    ++previewRequest_;
    previewTimer_.stop();
    hovered_.clear();
    preview_->hide();
    previewText_->clear();
    previewImage_->clear();
}

void CaptureHistoryPage::loadPreview()
{
    const auto card = hovered_;
    const auto request = previewRequest_;
    const auto area = card->screen()->availableGeometry();
    const QSize limit = QSize(460, 340).boundedTo(area.size() - QSize(32, 32));
    const auto& entry = card->entry();
    const auto clip = entry.clipboard;
    const auto showText = [this, clip, area, limit](const Card& target) {
        previewImage_->hide();
        const auto text = clipboardDetails(*clip);
        previewText_->setPlainText(text);
        const auto metrics = previewText_->fontMetrics();
        const auto widestLine = metrics.horizontalAdvance(text.left(130));
        const int width = qMin(limit.width(), qBound(182, widestLine + 28, 410));
        previewText_->document()->setTextWidth(width - 12);
        const auto lines = previewText_->document()->documentLayout()->documentSize().height();
        const int height = qBound(48, qCeil(lines + 1) * metrics.lineSpacing() + 14, qMax(48, limit.height()));
        previewText_->setFixedSize(width, height);
        previewText_->show();
        placePreview(target, area);
    };
    if (clip && !clip->isImage() && !clip->hasImageFiles()) {
        showText(*card);
        return;
    }
    auto* reader = new QFutureWatcher<QImage>(this);
    connect(reader, &QFutureWatcher<QImage>::finished, this, [this, reader, card, request, area, clip, showText] {
        const auto image = reader->result();
        reader->deleteLater();
        if (!card || request != previewRequest_) return;
        if (image.isNull()) {
            if (clip && clip->hasFiles()) showText(*card);
            return;
        }
        previewText_->hide();
        previewImage_->setPixmap(QPixmap::fromImage(image));
        previewImage_->show();
        placePreview(*card, area);
    });
    const auto dpr = card->devicePixelRatioF();
    reader->setFuture(clip ? QtConcurrent::run(readClipboardImage, *clip, limit, dpr, false)
                           : QtConcurrent::run(readForDisplay, entry.media.kind, entry.media.path, limit, dpr));
}

void CaptureHistoryPage::placePreview(const Card& card, const QRect& area)
{
    preview_->adjustSize();
    const QRect anchor(card.mapToGlobal(QPoint()), card.size());
    const int right = anchor.right() + previewGap;
    const int left = anchor.left() - previewGap - preview_->width();
    const int x = right + preview_->width() <= area.right() ? right : left;
    const int y = anchor.center().y() - preview_->height() / 2;
    preview_->move(qBound(area.left(), x, qMax(area.left(), area.right() - preview_->width())),
                   qBound(area.top(), y, qMax(area.top(), area.bottom() - preview_->height())));
    preview_->show();
}

void CaptureHistoryPage::showClipboardDetails(const ClipboardHistoryEntry& entry)
{
    auto* dialog = new QDialog(this);
    dialog->setObjectName(QStringLiteral("clipboardDetails"));
    dialog->setWindowTitle(QStringLiteral("剪贴板 · %1").arg(entry.typeLabel()));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(dialog);
    if (entry.isImage()) {
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto* picture = new QLabel(QStringLiteral("正在加载…"));
        picture->setAlignment(Qt::AlignCenter);
        scroll->setWidget(picture);
        layout->addWidget(scroll);
        auto* reader = new QFutureWatcher<QImage>(dialog);
        connect(reader, &QFutureWatcher<QImage>::finished, dialog, [reader, picture] {
            const auto image = reader->result();
            if (image.isNull()) picture->setText(QStringLiteral("图片不可用"));
            else picture->setPixmap(QPixmap::fromImage(image));
            reader->deleteLater();
        });
        reader->setFuture(QtConcurrent::run(readClipboardImage, entry, QSize(1100, 800), devicePixelRatioF(), false));
    } else {
        auto* text = new QPlainTextEdit(clipboardDetails(entry));
        text->setReadOnly(true);
        text->setObjectName(QStringLiteral("clipboardDetailText"));
        layout->addWidget(text);
    }
    dialog->resize(520, 360);
    dialog->open();
}

void CaptureHistoryPage::runAction(const Entry& entry, Action action, QWidget& anchor)
{
    clearPreview();
    const auto& record = entry.media;
    if (entry.clipboard) {
        const auto& clip = *entry.clipboard;
        if (action == Action::Preview) {
            showClipboardDetails(clip);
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
            position.moveCenter(screen()->availableGeometry().center());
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
        bool removed = true;
        for (const auto& item : media) {
            if (!trashCaptureHistoryFile(item.path)) removed = false;
        }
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
            directories.append(captureDirectory(kind, CapturePreferences::loadOutput(kind)));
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
