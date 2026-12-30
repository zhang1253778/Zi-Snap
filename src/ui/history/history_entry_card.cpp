#include "history_entry_card.h"

#include "config/history_tags.h"
#include "imaging/image_io.h"
#include "recording_thumbnail.h"
#include "theme/theme_manager.h"

#include <QContextMenuEvent>
#include <QDate>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <mutex>
#include <utility>

namespace {

QPushButton* historyTagButton(const QStringList& tags, int textWidth)
{
    auto* edit = new QPushButton;
    edit->setObjectName(QStringLiteral("historyEditTags"));
    edit->setFixedHeight(22);
    const auto summary = tags.join(QStringLiteral(" · "));
    auto caption = edit->fontMetrics().elidedText(summary, Qt::ElideRight, textWidth);
    edit->setText(tags.isEmpty() ? QStringLiteral("＋ 标签") : caption.replace(u'&', QStringLiteral("&&")));
    edit->setAccessibleName(QStringLiteral("编辑标签"));
    edit->setAccessibleDescription(summary);
    edit->setToolTip(QStringLiteral("添加或删除标签"));
    return edit;
}

void editHistoryTags(QWidget& owner, const QStringList& initial, std::function<bool(const QStringList&)> persist)
{
    auto* dialog = new QDialog(&owner);
    dialog->setObjectName(QStringLiteral("historyTagEditor"));
    dialog->setWindowTitle(QStringLiteral("编辑标签"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->resize(360, 280);
    auto* layout = new QVBoxLayout(dialog);
    auto* field = new QHBoxLayout;
    auto* input = new QLineEdit;
    input->setObjectName(QStringLiteral("historyNewTag"));
    input->setPlaceholderText(QStringLiteral("输入新标签"));
    input->setAccessibleName(input->placeholderText());
    field->addWidget(input, 1);
    auto* add = new QPushButton(QStringLiteral("添加"));
    field->addWidget(add);
    layout->addLayout(field);

    auto* tags = new QListWidget;
    tags->setObjectName(QStringLiteral("historyDraftTags"));
    tags->setAccessibleName(QStringLiteral("当前标签"));
    tags->addItems(initial);
    layout->addWidget(tags, 1);
    auto* buttons = new QDialogButtonBox;
    auto* remove = buttons->addButton(QStringLiteral("删除选中标签"), QDialogButtonBox::ActionRole);
    remove->setObjectName(QStringLiteral("historyRemoveTag"));
    auto* cancel = buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    auto* save = buttons->addButton(QStringLiteral("保存"), QDialogButtonBox::AcceptRole);
    save->setObjectName(QStringLiteral("historySaveTags"));
    for (auto* button : {add, remove, cancel, save}) button->setAutoDefault(false);
    remove->setEnabled(false);
    layout->addWidget(buttons);
    auto* error = new QLabel(QStringLiteral("无法保存标签"));
    error->hide();
    layout->addWidget(error);

    const auto addTag = [input, tags] {
        const auto tag = input->text().trimmed();
        if (!tag.isEmpty() && tags->findItems(tag, Qt::MatchFixedString).isEmpty()) tags->addItem(tag);
        input->clear();
        input->setFocus();
    };
    QObject::connect(add, &QPushButton::clicked, dialog, addTag);
    QObject::connect(input, &QLineEdit::returnPressed, dialog, addTag);
    QObject::connect(tags, &QListWidget::currentRowChanged, dialog, [remove](int row) { remove->setEnabled(row >= 0); });
    QObject::connect(remove, &QPushButton::clicked, dialog, [tags] { delete tags->takeItem(tags->currentRow()); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, [dialog, tags, addTag, error, persist = std::move(persist)] {
        addTag();
        QStringList draft;
        for (int row = 0; row < tags->count(); ++row) draft.append(tags->item(row)->text());
        if (persist(draft)) dialog->accept();
        else error->show();
    });
    dialog->open();
    add->setDefault(true);
    input->setFocus();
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

} // namespace

namespace HistoryMedia {

namespace {
std::mutex& decodeHookMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::function<void(const QString&)>& decodeHookStorage()
{
    static std::function<void(const QString&)> hook;
    return hook;
}

void invokeDecodeHook(const QString& path)
{
    std::function<void(const QString&)> hook;
    {
        std::lock_guard<std::mutex> lock(decodeHookMutex());
        hook = decodeHookStorage();
    }
    if (hook) hook(path);
}
} // namespace

void setThumbnailDecodeHookForTesting(std::function<void(const QString& path)> hook)
{
    std::lock_guard<std::mutex> lock(decodeHookMutex());
    decodeHookStorage() = std::move(hook);
}

QImage readForDisplay(CaptureOutputKind kind, const QString& path, QSize bounds, qreal dpr)
{
    invokeDecodeHook(path);
    auto image = kind == CaptureOutputKind::Recording ? RecordingThumbnail::read(path, bounds * dpr)
                                                      : ImageIO::read(path, bounds * dpr);
    image.setDevicePixelRatio(dpr);
    return image;
}

QImage readClipboardImage(const ClipboardHistoryEntry& entry, QSize bounds, qreal dpr, bool thumbnail)
{
    if (entry.isImage()) {
        if (thumbnail) {
            invokeDecodeHook(entry.path);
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
    return entry.hasFiles() ? entry.files.join(u'\n') : ClipboardHistory::fullText(entry);
}

QLabel* secondaryLabel(const QString& text)
{
    auto* label = new QLabel(text);
    label->setObjectName(QStringLiteral("secondary"));
    label->setTextFormat(Qt::PlainText);
    return label;
}

} // namespace HistoryMedia

CaptureHistoryPage::Card::Card(CaptureHistoryPage& page, Entry entry)
    : page_(page), entry_(std::move(entry)),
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
        auto* kind = HistoryMedia::secondaryLabel(fileName_);
        kind->setObjectName(QStringLiteral("clipboardCardType"));
        heading->addWidget(kind);
        auto* timestamp = HistoryMedia::secondaryLabel(date.toString(date.date() == QDate::currentDate() ? QStringLiteral("HH:mm")
                                                                                                         : QStringLiteral("MM-dd")));
        timestamp->setToolTip(stamp);
        heading->addWidget(timestamp);
        if (entry_.clipboard->isPinned()) {
            auto* pinned = HistoryMedia::secondaryLabel(QStringLiteral("已置顶"));
            pinned->setObjectName(QStringLiteral("clipboardCardPinned"));
            heading->addWidget(pinned);
        }
        if (entry_.clipboard->favorite) {
            auto* favorite = HistoryMedia::secondaryLabel(QStringLiteral("已收藏"));
            favorite->setObjectName(QStringLiteral("clipboardCardFavorite"));
            heading->addWidget(favorite);
        }
        heading->addStretch();
        auto* copy = addButton(*heading, Action::Copy, QStringLiteral("复制到剪贴板"), "historyRestoreClipboard", 0);
        copy->setText(QStringLiteral("复制"));
        copy->setToolButtonStyle(Qt::ToolButtonTextOnly);
        copy->setFixedSize(43, 23);
        layout->addLayout(heading);
        setAccessibleDescription(QStringLiteral("双击查看详情"));
    }

    const auto color = entry_.clipboard ? entry_.clipboard->color() : QColor{};
    image_ = color.isValid() ? static_cast<QLabel*>(new ColorSwatch(color, entry_.clipboard->text)) : new QLabel;
    if (!color.isValid()) image_->setObjectName(QStringLiteral("historyThumbnail"));
    image_->setAlignment(Qt::AlignCenter);
    image_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    image_->setFixedHeight(HistoryMedia::kThumbnailLimit.height());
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
        layout->addWidget(HistoryMedia::secondaryLabel(stamp));
        addMediaActions(*layout);
    }
    auto* tagRow = new QHBoxLayout;
    tagRow->setSpacing(3);
    auto* edit = historyTagButton(entry_.media.tags, entry_.clipboard ? 64 : 132);
    tagRow->addWidget(edit);
    tagRow->addStretch();
    if (entry_.clipboard) {
        if (entry_.clipboard->hasFiles()) {
            addButton(*tagRow, Action::Folder, QStringLiteral("打开所在目录"), "historyOpenClipboardFolder", SnowAirIcon::Folder);
        } else if (!entry_.clipboard->webUrl().isEmpty()) {
            addButton(*tagRow, Action::Open, QStringLiteral("打开链接"), "historyOpenLink", SnowAirIcon::ClipLink);
        }
        addButton(*tagRow, Action::Preview, QStringLiteral("查看详情"), "historyClipboardDetails", SnowAirIcon::ImageBackground);
    }
    addButton(*tagRow, Action::Remove, QStringLiteral("删除记录"), "historyRemove", SnowAirIcon::Remove);
    layout->addLayout(tagRow);
    connect(edit, &QPushButton::clicked, &page_, [&page, path = entry_.media.path,
                                                 tags = entry_.media.tags, clip = entry_.clipboard.has_value()] {
        page.clearPreview();
        editHistoryTags(page, tags, [&page, path, clip](const QStringList& updated) {
            if (clip) return page.clipboard_.setTags(path, updated);
            if (!setCaptureHistoryTags(path, updated)) return false;
            const auto normalized = normalizedHistoryTags(updated);
            for (auto& record : page.indexed_) {
                if (record.path == path) record.tags = normalized;
            }
            page.refreshTags();
            page.refresh();
            return true;
        });
    });
}

bool CaptureHistoryPage::Card::supportsThumbnail() const
{
    return !entry_.clipboard || entry_.clipboard->isImage() || entry_.clipboard->hasImageFiles();
}

void CaptureHistoryPage::Card::setThumbnail(const QImage& image)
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

void CaptureHistoryPage::Card::releaseThumbnail()
{
    if (!loaded_ || !supportsThumbnail()) return;
    loaded_ = false;
    thumb_ = {};
    image_->clear();
}

void CaptureHistoryPage::Card::resizeEvent(QResizeEvent* event)
{
    QFrame::resizeEvent(event);
    if (name_) name_->setText(name_->fontMetrics().elidedText(fileName_, Qt::ElideMiddle, width() - 18));
    if (!fallback_.isEmpty() && loaded_ && thumb_.isNull()) setExcerpt(fallback_);
    fitThumbnail();
}

void CaptureHistoryPage::Card::enterEvent(QEnterEvent*)
{
    page_.startPreview(*this);
}

void CaptureHistoryPage::Card::leaveEvent(QEvent*)
{
    page_.leavePreview(*this);
}

void CaptureHistoryPage::Card::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) page_.runAction(entry_, entry_.clipboard ? Action::Preview : Action::Open, *this);
    else QFrame::mouseDoubleClickEvent(event);
}

void CaptureHistoryPage::Card::contextMenuEvent(QContextMenuEvent* event)
{
    page_.clearPreview();
    auto* menu = new QMenu(this);
    if (entry_.clipboard) {
        menu->addAction(QStringLiteral("查看详情"), this, [this] { page_.runAction(entry_, Action::Preview, *this); });
        menu->addAction(QStringLiteral("复制到剪贴板"), this, [this] { page_.runAction(entry_, Action::Copy, *this); });
        auto* pin = menu->addAction(entry_.clipboard->isPinned() ? QStringLiteral("取消置顶") : QStringLiteral("置顶"));
        connect(pin, &QAction::triggered, this, [this] { page_.runAction(entry_, Action::Pin, *this); },
                Qt::QueuedConnection);
        auto* favorite = menu->addAction(entry_.clipboard->favorite ? QStringLiteral("取消收藏") : QStringLiteral("收藏"));
        connect(favorite, &QAction::triggered, this, [this] { page_.runAction(entry_, Action::Favorite, *this); },
                Qt::QueuedConnection);
    } else {
        menu->addAction(QStringLiteral("打开所在目录"), this, [this] { page_.runAction(entry_, Action::Folder, *this); });
    }
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(event->globalPos());
}

QToolButton* CaptureHistoryPage::Card::addButton(QHBoxLayout& controls, Action action, const QString& title, const char* object, wchar_t glyph)
{
    auto* button = new QToolButton(this);
    button->setObjectName(QString::fromLatin1(object));
    button->setAccessibleName(title);
    button->setToolTip(title);
    button->setFixedSize(27, 27);
    button->setIconSize(QSize(17, 17));
    if (glyph != 0) page_.themes_.bindIcon(button, glyph, 17, ThemeManager::IconRole::Secondary);
    controls.addWidget(button);
    const auto delivery = action == Action::Remove && entry_.clipboard ? Qt::QueuedConnection : Qt::AutoConnection;
    connect(button, &QToolButton::clicked, this, [this, action, button] { page_.runAction(entry_, action, *button); }, delivery);
    return button;
}

void CaptureHistoryPage::Card::addMediaActions(QVBoxLayout& layout)
{
    auto* footer = new QHBoxLayout;
    footer->setSpacing(3);
    const bool recording = entry_.media.kind == CaptureOutputKind::Recording;
    if (recording) {
        footer->addWidget(HistoryMedia::secondaryLabel(QFileInfo(entry_.media.path).suffix().toUpper()));
    } else if (entry_.media.size.isValid()) {
        footer->addWidget(HistoryMedia::secondaryLabel(QStringLiteral("%1 × %2").arg(entry_.media.size.width()).arg(entry_.media.size.height())));
    }
    footer->addStretch();
    if (recording) {
        addButton(*footer, Action::Open, QStringLiteral("打开视频"), "historyOpenRecording", SnowAirIcon::Play);
        addButton(*footer, Action::Folder, QStringLiteral("打开所在目录"), "historyOpenRecordingFolder", SnowAirIcon::Folder);
    } else {
        addButton(*footer, Action::Copy, QStringLiteral("复制图片"), "historyCopy", SnowAirIcon::Copy);
        addButton(*footer, Action::Pin, QStringLiteral("贴图"), "historyPin", SnowAirIcon::Pin);
        addButton(*footer, Action::Open, QStringLiteral("打开图片"), "historyOpen", SnowAirIcon::ImageBackground);
    }
    layout.addLayout(footer);
}

void CaptureHistoryPage::Card::setExcerpt(const QString& value)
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

void CaptureHistoryPage::Card::fitThumbnail()
{
    if (thumb_.isNull()) return;
    const auto limit = (image_->size() * thumb_.devicePixelRatio()).boundedTo(thumb_.size());
    if (limit == thumb_.size()) {
        image_->setPixmap(thumb_);
        return;
    }
    image_->setPixmap(thumb_.scaled(limit, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}
