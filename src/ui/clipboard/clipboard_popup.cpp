#include "clipboard_popup.h"

#ifdef Q_OS_MACOS
#include "clipboard_panel.h"
#endif
#include "common/floating_tip.h"
#include "common/popup_menu.h"
#include "common/ui_helpers.h"
#include "config/capture_preferences.h"
#include "editor/editor_image_files.h"
#include "editor/image_workspace.h"
#include "history/history_entry_card.h"
#include "history/history_preview_popup.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "text/text_tools.h"
#include "theme/theme_manager.h"

#include <QCache>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>
#include <QtMath>

#include <utility>

namespace {

constexpr QSize thumbnailSize(32, 22);
constexpr int rowHeight = 28;
constexpr int textInset = 40;
constexpr int pinIndicatorWidth = 18;
constexpr int previewLinesRole = Qt::UserRole + 1;
constexpr int pinnedRole = Qt::UserRole + 2;
constexpr int pinnedBoundaryRole = Qt::UserRole + 3;

void layoutPreview(QTextLayout& layout, int width, int lines)
{
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    layout.beginLayout();
    qreal top = 0;
    for (int i = 0; i < lines; ++i) {
        auto line = layout.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(qMax(1, width));
        line.setPosition(QPointF(0, top));
        top += line.height();
    }
    layout.endLayout();
}

class ClipboardDelegate final : public QStyledItemDelegate
{
public:
    ClipboardDelegate(QListWidget& list, const QList<ClipboardHistoryEntry>& entries)
        : QStyledItemDelegate(&list), list_(list), entries_(entries)
    {}
    void clear()
    {
        ++generation_;
        icons_.clear();
        pendingPath_.clear();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const int lines = index.data(previewLinesRole).toInt();
        if (lines <= 1) return QSize(0, rowHeight);
        const int inset = textInset + (index.data(pinnedRole).toBool() ? pinIndicatorWidth : 0);
        QTextLayout layout(index.data(Qt::DisplayRole).toString(), option.font);
        layoutPreview(layout, list_.viewport()->width() - inset, lines);
        const int height = layout.lineCount() ? qCeil(layout.boundingRect().height()) + 8 : rowHeight;
        return QSize(0, qMax(rowHeight, height));
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto row = option;
        initStyleOption(&row, index);
        const auto title = std::exchange(row.text, {});
        const auto icon = index.data(Qt::UserRole).toBool() ? thumbnailFor(entries_.at(index.row())) : QIcon{};
        row.state &= ~QStyle::State_HasFocus;
        list_.style()->drawControl(QStyle::CE_ItemViewItem, &row, painter, &list_);

        painter->save();
        const auto area = row.rect.adjusted(5, 0, -7, 0);
        const bool pinned = index.data(pinnedRole).toBool();
        const bool pinnedBoundary = index.data(pinnedBoundaryRole).toBool();
        painter->setClipRect(area, Qt::IntersectClip);
        painter->setFont(row.font);
        const auto pinColor = ThemeManager::active()
            ? ThemeManager::active()->iconColor(ThemeManager::IconRole::Primary)
            : row.palette.color(QPalette::Highlight);
        painter->setPen(pinned ? pinColor : row.palette.color(QPalette::PlaceholderText));
        painter->drawText(QRect(area.topLeft(), QSize(21, area.height())), Qt::AlignRight | Qt::AlignVCenter,
                          QString::number(index.row() + 1));

        auto content = area.adjusted(28, 0, pinned ? -pinIndicatorWidth : 0, 0);
        if (!icon.isNull()) {
            icon.paint(painter, QRect(content.x(), content.center().y() - thumbnailSize.height() / 2,
                                      thumbnailSize.width(), thumbnailSize.height()));
            content.adjust(thumbnailSize.width() + 6, 0, 0, 0);
        }
        painter->setPen(row.palette.color(row.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text));
        const int lines = index.data(previewLinesRole).toInt();
        if (lines <= 1) {
            painter->drawText(content, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                              row.fontMetrics.elidedText(title, Qt::ElideRight, content.width()));
        } else {
            QTextLayout layout(title, row.font);
            layoutPreview(layout, content.width(), lines);
            const QPointF origin(content.left(), content.top() + qMax<qreal>(0, (content.height() - layout.boundingRect().height()) / 2));
            for (int i = 0; i < layout.lineCount(); ++i) {
                const auto line = layout.lineAt(i);
                if (i == lines - 1 && line.textStart() + line.textLength() < title.size()) {
                    auto remaining = title.mid(line.textStart());
                    if (const auto newline = remaining.indexOf(QChar::LineSeparator); newline >= 0) remaining.truncate(newline);
                    painter->drawText(origin + line.position() + QPointF(0, line.ascent()),
                                      row.fontMetrics.elidedText(remaining.trimmed() + QChar(0x2026), Qt::ElideRight, content.width()));
                } else {
                    line.draw(painter, origin);
                }
            }
        }
        if (pinned) {
            constexpr int pinSize = 12;
            const QIcon badge = snowAirIcon(SnowAirIcon::Pin, pinSize, pinColor);
            const QRect pinRect(area.right() - pinSize + 1, area.center().y() - pinSize / 2, pinSize, pinSize);
            badge.paint(painter, pinRect);
        }
        painter->restore();
        if (pinnedBoundary) {
            painter->save();
            QColor divider = row.palette.color(QPalette::Mid);
            divider.setAlpha(110);
            painter->setPen(divider);
            painter->drawLine(row.rect.bottomLeft() + QPoint(8, 0), row.rect.bottomRight() - QPoint(8, 0));
            painter->restore();
        }
    }

private:
    QIcon thumbnailFor(const ClipboardHistoryEntry& entry) const
    {
        if (const auto* icon = icons_.object(entry.path)) return *icon;
        if (pendingPath_.isEmpty() && list_.isVisible()) {
            pendingPath_ = entry.path;
            const QPointer<ClipboardDelegate> self(const_cast<ClipboardDelegate*>(this));
            const quint64 generation = generation_;
            const QString path = entry.path;
            const qreal dpr = list_.devicePixelRatioF();
            QThreadPool::globalInstance()->start([self, generation, entry, path, dpr] {
                QImage image = HistoryMedia::readClipboardImage(entry, thumbnailSize, dpr, true);
                auto* app = QCoreApplication::instance();
                if (!app) return;
                QMetaObject::invokeMethod(app, [self, generation, path, image = std::move(image)]() mutable {
                    if (!self || generation != self->generation_) return;
                    if (self->pendingPath_ != path) return;
                    self->pendingPath_.clear();
                    if (!self->list_.isVisible() || path.isEmpty()) return;
                    const int cost = qMax(1, int(qMin<qint64>(image.sizeInBytes(), 6LL * 1024 * 1024)));
                    self->icons_.insert(path, new QIcon(image.isNull() ? QIcon{} : QIcon(QPixmap::fromImage(image))), cost);
                    self->list_.viewport()->update();
                }, Qt::QueuedConnection);
            });
        }
        return {};
    }

    QListWidget& list_;
    const QList<ClipboardHistoryEntry>& entries_;
    mutable quint64 generation_ = 0;
    mutable QString pendingPath_;
    mutable QCache<QString, QIcon> icons_{6 * 1024 * 1024};
};

QString excerpt(const ClipboardHistoryEntry& entry, int lines)
{
    if (entry.isImage()) {
        const auto dimensions = QFileInfo(entry.path).completeBaseName().section(u'-', -1).replace(u'x', QStringLiteral(" × "));
        return QStringLiteral("图片 %1").arg(dimensions);
    }
    if (entry.hasFiles()) {
        const auto names = entry.fileNames();
        return names.size() == 1 ? names.first() : QStringLiteral("%1 等 %2 个文件").arg(names.first()).arg(names.size());
    }
    if (lines == 1) return entry.text.left(180).simplified();
    return entry.text.trimmed().left(900).replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
        .replace(u'\r', QChar::LineSeparator).replace(u'\n', QChar::LineSeparator);
}

QPoint pointerPosition(const QMouseEvent& event)
{
    if (QGuiApplication::platformName() == QLatin1String("cocoa")) return QCursor::pos();
    return event.globalPosition().toPoint();
}

} // namespace

ClipboardPopup::ClipboardPopup(ClipboardHistory& history, Actions actions)
    : history_(history), actions_(std::move(actions)), title_(new QLabel(QStringLiteral("剪贴板"), this)),
      search_(new QLineEdit(this)), list_(new QListWidget(this)), fixed_(new QPushButton(this)),
      status_(new QLabel(this)), preview_(new HistoryPreviewPopup(this))
{
    setObjectName(QStringLiteral("clipboardPopup"));
    if (auto* themes = ThemeManager::active()) themes->attachScope(*this, ThemeManager::StyleScope::History);
    setWindowTitle(QStringLiteral("快捷剪贴板"));
    UiHelpers::configureFloatingToolWindow(*this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(6);
    auto* header = new QHBoxLayout;
    title_->setObjectName(QStringLiteral("clipboardQuickTitle"));
    title_->setAccessibleName(QStringLiteral("拖动移动剪贴板"));
    title_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    title_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    title_->setCursor(Qt::SizeAllCursor);
    header->addWidget(title_, 1);
    auto* settings = new QPushButton(this);
    auto* closeButton = new QPushButton(this);
    fixed_->setObjectName(QStringLiteral("clipboardQuickPin"));
    settings->setObjectName(QStringLiteral("clipboardQuickSettings"));
    closeButton->setObjectName(QStringLiteral("clipboardQuickClose"));
    fixed_->setAccessibleName(QStringLiteral("固定剪贴板"));
    settings->setAccessibleName(QStringLiteral("快速设置"));
    closeButton->setAccessibleName(QStringLiteral("关闭剪贴板"));
    fixed_->setCheckable(true);
    constexpr int iconSize = 16;
    if (auto* themes = ThemeManager::active()) {
        using Role = ThemeManager::IconRole;
        themes->bindToggleIcon(fixed_, SnowAirIcon::Pin, iconSize, Role::Secondary, Role::Primary);
        themes->bindIcon(settings, SnowAirIcon::More, iconSize, Role::Secondary);
        themes->bindIcon(closeButton, SnowAirIcon::Cancel, iconSize, Role::Secondary);
    }
    auto* headerTip = new FloatingTip(this, FloatingTip::Placement::InsideParent);
    headerTip->setSuppressed([this] { return dragOffset_.has_value() || (quickMenu_ && quickMenu_->isVisible()); });
    headerTip->bind(fixed_, [button = fixed_] {
        return button->isChecked() ? QStringLiteral("取消固定，点击面板外时自动收起")
                                   : QStringLiteral("固定面板，点击面板外仍保持打开");
    });
    headerTip->bind(settings, settings->accessibleName());
    headerTip->bind(closeButton, closeButton->accessibleName());
    for (auto* button : {fixed_, settings, closeButton}) {
        button->setFixedSize(28, 28);
        button->setIconSize(QSize(iconSize, iconSize));
        button->setFocusPolicy(Qt::TabFocus);
        button->setCursor(Qt::PointingHandCursor);
        header->addWidget(button);
    }
    layout->addLayout(header);
    search_->setObjectName(QStringLiteral("clipboardQuickSearch"));
    search_->setPlaceholderText(QStringLiteral("搜索剪贴板"));
    search_->setClearButtonEnabled(true);
    layout->addWidget(search_);
    list_->setObjectName(QStringLiteral("clipboardQuickList"));
    list_->setAlternatingRowColors(true);
    list_->setUniformItemSizes(true);
    list_->setResizeMode(QListView::Adjust);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setMouseTracking(true);
    list_->setItemDelegate(new ClipboardDelegate(*list_, entries_));
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(list_, 1);
    status_->setObjectName(QStringLiteral("clipboardQuickStatus"));
    layout->addWidget(status_);

    title_->installEventFilter(this);
    search_->installEventFilter(this);
    list_->installEventFilter(this);
    list_->viewport()->installEventFilter(this);
    connect(search_, &QLineEdit::textChanged, this, &ClipboardPopup::refresh);
    connect(list_, &QListWidget::doubleClicked, this, [this](const QModelIndex& index) {
        doubleClickedIndex_ = index;
    });
    connect(list_, &QListWidget::customContextMenuRequested, this, &ClipboardPopup::showMenu);
    connect(list_, &QListWidget::itemEntered, this, [this](const QListWidgetItem* item) {
        const int row = list_->row(item);
        if (hoveredRow_ == row) return;
        hoveredRow_ = row;
        if ((!quickMenu_ || !quickMenu_->isVisible()) && CapturePreferences::current().clipboardHoverPreview) {
            preview_->schedule(*list_, {}, entries_.at(row));
        }
    });
    connect(&history_, &ClipboardHistory::changed, this, [this] { if (isVisible()) refresh(); });
    connect(settings, &QPushButton::clicked, this, [this, settings] { toggleQuickSettings(*settings); });
    connect(closeButton, &QPushButton::clicked, this, &ClipboardPopup::dismiss);
    const auto shortcut = [this](QKeySequence key, auto action) {
        return new QShortcut(key, this, action);
    };
    escapeShortcut_ = shortcut(QKeySequence(Qt::Key_Escape), [this] { dismiss(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_P), [this] { togglePinned(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_D), [this] { toggleFavorite(); });
    for (int i = 0; i < 9; ++i) {
        shortcut(QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_1 + i)), [this, i] {
            if (i >= list_->count()) return;
            list_->setCurrentRow(i);
            restore(true);
        });
    }
}

void ClipboardPopup::openAt(QPoint position)
{
    using Position = CapturePreferences::ClipboardPopupPosition;
    const auto preferences = CapturePreferences::current();
    auto requested = position + QPoint(8, 8);
    if (preferences.clipboardPopupPosition == Position::LastPosition) {
        if (const auto last = CapturePreferences::lastClipboardPopupPosition(); last && QGuiApplication::screenAt(*last)) {
            position = requested = *last;
        }
    }
    const auto work = UiHelpers::screenWorkAreaFor(position);
    const auto size = QSize(420, 380).boundedTo(work.size());
    if (preferences.clipboardPopupPosition == Position::ScreenCenter) requested = work.center() - QPoint(size.width() / 2, size.height() / 2);
    panelTopLeft_ = QPoint(qBound(work.left(), requested.x(), work.right() - size.width() + 1),
                           qBound(work.top(), requested.y(), work.bottom() - size.height() + 1));
    const QRect bounds(panelTopLeft_, size);
    const QSignalBlocker searchSignals(search_);
    search_->clear();
    imeComposing_ = false;
    if (escapeShortcut_) escapeShortcut_->setEnabled(true);
    refresh();
#ifdef Q_OS_MACOS
    if (showClipboardPanel(*this, bounds, [this] { dismissFromOutside(); })) {
        applyTransparency(preferences.clipboardTransparency);
        search_->setFocus(Qt::ActiveWindowFocusReason);
        return;
    }
#endif
    setGeometry(bounds);
    applyTransparency(preferences.clipboardTransparency);
    show();
    raise();
    activateWindow();
    search_->setFocus();
}

bool ClipboardPopup::event(QEvent* event)
{
    if (event->type() == QEvent::WindowDeactivate && isVisible()) {
        QTimer::singleShot(0, this, [this] {
            const auto* active = QApplication::activeWindow();
            if (quickMenu_ && quickMenu_->containsWidget(active)) return;
            if (active != this && !isAncestorOf(active) && !QApplication::activePopupWidget()) dismissFromOutside();
        });
    }
    return QFrame::event(event);
}

bool ClipboardPopup::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == title_) {
        if (event->type() == QEvent::MouseButtonPress) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                if (quickMenu_) quickMenu_->closeTree();
                preview_->clear();
                dragOffset_ = pointerPosition(*mouse) - panelTopLeft_;
                return true;
            }
        } else if (event->type() == QEvent::MouseMove && dragOffset_) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->buttons().testFlag(Qt::LeftButton)) {
                const auto pointer = pointerPosition(*mouse);
                movePanelTo(pointer - *dragOffset_, pointer);
                return true;
            }
            dragOffset_.reset();
        } else if (event->type() == QEvent::MouseButtonRelease && dragOffset_) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                dragOffset_.reset();
                CapturePreferences::setLastClipboardPopupPosition(panelTopLeft_);
                return true;
            }
        }
        return QFrame::eventFilter(watched, event);
    }
    if (watched == list_->viewport()) {
        if (event->type() == QEvent::Leave) {
            hoveredRow_ = -1;
            preview_->clear();
        } else if (event->type() == QEvent::MouseButtonRelease && doubleClickedIndex_.isValid()) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                const auto index = std::exchange(doubleClickedIndex_, {});
                if (index == list_->indexAt(mouse->position().toPoint())) {
                    // The native panel must stay up until the second click has finished.
                    QTimer::singleShot(0, this, [this, index] {
                        if (index.isValid()) restore(ClipboardHistoryEntry(entries_.at(index.row())), true);
                    });
                }
            }
        }
    }
    if (watched == search_ && event->type() == QEvent::InputMethod) {
        const auto* im = static_cast<QInputMethodEvent*>(event);
        imeComposing_ = !im->preeditString().isEmpty();
        if (escapeShortcut_) escapeShortcut_->setEnabled(!imeComposing_);
        return QFrame::eventFilter(watched, event);
    }
    if (event->type() != QEvent::KeyPress) return QFrame::eventFilter(watched, event);
    if (watched == search_ && imeComposing_) return QFrame::eventFilter(watched, event);
    const auto* key = static_cast<QKeyEvent*>(event);
    if (key->matches(QKeySequence::Copy) && (watched != search_ || !search_->hasSelectedText())) {
        restore(false);
        return true;
    }
    if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
        restore(true);
        return true;
    }
    if (watched == search_ && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
        if (list_->count()) {
            const int row = qBound(0, list_->currentRow() + (key->key() == Qt::Key_Up ? -1 : 1), list_->count() - 1);
            list_->setCurrentRow(row);
            list_->scrollToItem(list_->currentItem());
        }
        return true;
    }
    return QFrame::eventFilter(watched, event);
}

void ClipboardPopup::hideEvent(QHideEvent* event)
{
    dragOffset_.reset();
    imeComposing_ = false;
    if (escapeShortcut_) escapeShortcut_->setEnabled(true);
    if (quickMenu_) quickMenu_->closeTree();
#ifdef Q_OS_MACOS
    hideClipboardPanel(*this);
#endif
    preview_->clear();
    hoveredRow_ = -1;
    list_->clear();
    static_cast<ClipboardDelegate*>(list_->itemDelegate())->clear();
    entries_.clear();
    QFrame::hideEvent(event);
    actions_.finished(std::exchange(closeAction_, CloseAction::ReleaseTarget), std::exchange(pastePath_, {}));
}

void ClipboardPopup::refresh()
{
    const int previous = list_->currentRow();
    const auto path = previous < 0 ? QString{} : entries_.at(previous).path;
    preview_->clear();
    hoveredRow_ = -1;
    list_->clear();
    const auto preferences = CapturePreferences::current();
    list_->setUniformItemSizes(preferences.clipboardPreviewLines == 1);
    entries_ = history_.entries({.keyword = search_->text(), .includePasteOrder = true, .pinnedFirst = true});
    int pinnedCount = 0;
    for (const auto& entry : entries_) {
        if (entry.isPinned()) ++pinnedCount;
        else break;
    }
    int selected = 0;
    int row = 0;
    for (const auto& entry : entries_) {
        const int lines = entry.text.isEmpty() ? 1 : preferences.clipboardPreviewLines;
        auto* item = new QListWidgetItem((entry.favorite ? QStringLiteral("★ ") : QString{}) + excerpt(entry, lines));
        item->setData(previewLinesRole, lines);
        item->setData(Qt::UserRole, entry.isImage() || entry.hasImageFiles());
        item->setData(pinnedRole, entry.isPinned());
        item->setData(pinnedBoundaryRole, entry.isPinned() && row + 1 == pinnedCount && pinnedCount < entries_.size());
        list_->addItem(item);
        if (entry.path == path) selected = row;
        ++row;
    }
    if (row) list_->setCurrentRow(selected);
    auto hint = row ? (preferences.clipboardAutoPaste ? QStringLiteral("↑↓ 选择　↵ 粘贴　Esc 关闭")
                                                     : QStringLiteral("↑↓ 选择　↵ 复制　Esc 关闭"))
                    : (search_->text().trimmed().isEmpty() ? QStringLiteral("暂无剪贴板记录")
                                                         : QStringLiteral("没有符合条件的记录"));
    if (!preferences.clipboardHistoryEnabled) hint.prepend(QStringLiteral("记录已暂停　"));
    status_->setText(hint);
}

void ClipboardPopup::restore(bool paste)
{
    if (list_->currentRow() < 0) return;
    restore(ClipboardHistoryEntry(entries_.at(list_->currentRow())), paste);
}

void ClipboardPopup::dismiss()
{
    closeWith(CloseAction::RestoreFocus);
}

void ClipboardPopup::dismissSilently()
{
    if (quickMenu_) quickMenu_->closeTree();
    if (auto* popup = QApplication::activePopupWidget()) {
        const auto* owner = popup->parentWidget();
        if (owner == this || isAncestorOf(owner)) popup->close();
    }
    if (!isVisible()) return;
    closeWith(CloseAction::ReleaseTarget);
}

void ClipboardPopup::dismissFromOutside()
{
    if (quickMenu_) quickMenu_->closeTree();
    if (!isVisible() || saveDialog_) return;
    if (fixed_->isChecked()) {
        if (actions_.discardPasteTarget) actions_.discardPasteTarget();
        return;
    }
    dismissSilently();
}

void ClipboardPopup::restore(const ClipboardHistoryEntry& entry, bool paste)
{
    if (!history_.restore(entry, ClipboardHistory::RestoreMode::QuickPaste)) {
        status_->setText(QStringLiteral("无法恢复这条记录，文件可能已移动或删除"));
        return;
    }
    if (paste && CapturePreferences::current().clipboardAutoPaste) closeWith(CloseAction::Paste, entry.path);
    else dismiss();
}

void ClipboardPopup::closeWith(CloseAction action, QString path)
{
    closeAction_ = action;
    pastePath_ = std::move(path);
    if (action != CloseAction::ReleaseTarget && actions_.prepareFocusHandoff) actions_.prepareFocusHandoff();
    hide();
}

void ClipboardPopup::toggleFavorite()
{
    if (list_->currentRow() < 0) return;
    const auto entry = entries_.at(list_->currentRow());
    if (!history_.setFavorite(entry.path, !entry.favorite)) status_->setText(QStringLiteral("无法更新收藏"));
}

void ClipboardPopup::togglePinned()
{
    if (list_->currentRow() < 0) return;
    const auto entry = entries_.at(list_->currentRow());
    if (!history_.setPinned(entry.path, !entry.isPinned())) status_->setText(QStringLiteral("无法更新置顶"));
}

void ClipboardPopup::applyTransparency(int transparency)
{
    const qreal opacity = (100 - transparency) / 100.0;
#ifdef Q_OS_MACOS
    if (setClipboardPanelOpacity(*this, opacity)) return;
#endif
    setWindowOpacity(opacity);
}

void ClipboardPopup::movePanelTo(QPoint topLeft, QPoint anchor)
{
    const auto work = UiHelpers::screenWorkAreaFor(anchor);
    panelTopLeft_ = QPoint(qBound(work.left(), topLeft.x(), qMax(work.left(), work.right() - width() + 1)),
                           qBound(work.top(), topLeft.y(), qMax(work.top(), work.bottom() - height() + 1)));
#ifdef Q_OS_MACOS
    if (moveClipboardPanel(*this, panelTopLeft_)) return;
#endif
    move(panelTopLeft_);
}

void ClipboardPopup::applyQuickPreferences(const CapturePreferences& preferences)
{
    const auto before = CapturePreferences::current();
    if (!actions_.applyPreferences(preferences)) {
        status_->setText(QStringLiteral("无法保存快速设置"));
        return;
    }
    if (preferences.clipboardPopupPosition == CapturePreferences::ClipboardPopupPosition::LastPosition
        && before.clipboardPopupPosition != preferences.clipboardPopupPosition) {
        CapturePreferences::setLastClipboardPopupPosition(panelTopLeft_);
    }
    if (before.clipboardTransparency != preferences.clipboardTransparency) applyTransparency(preferences.clipboardTransparency);
    if (before.clipboardPreviewLines != preferences.clipboardPreviewLines) refresh();
}

void ClipboardPopup::removeEntry(const QString& path)
{
    if (!history_.removeEntry(path)) status_->setText(QStringLiteral("无法删除记录"));
}

void ClipboardPopup::toggleQuickSettings(QPushButton& anchor)
{
    if (quickMenu_ && quickMenu_->isVisible()) {
        quickMenu_->closeTree();
        return;
    }
    preview_->clear();
    hoveredRow_ = -1;
    const auto preferences = CapturePreferences::current();
    const auto option = [this, &preferences]<typename T>(QString label, T CapturePreferences::*field, T value) -> PopupMenu::Item {
        return {.text = std::move(label), .checkable = true, .checked = preferences.*field == value,
            .action = [this, field, value] {
                auto next = CapturePreferences::current();
                next.*field = value;
                applyQuickPreferences(next);
            }};
    };
    QList<PopupMenu::Item> lines;
    for (int n = 1; n <= 5; ++n) {
        lines.append(option(QStringLiteral("%1 行").arg(n), &CapturePreferences::clipboardPreviewLines, n));
    }
    QList<PopupMenu::Item> transparency;
    for (const int percent : {0, 10, 20, 30}) {
        transparency.append(option(percent ? QStringLiteral("%1%").arg(percent) : QStringLiteral("不透明"),
                                   &CapturePreferences::clipboardTransparency, percent));
    }
    using Position = CapturePreferences::ClipboardPopupPosition;
    QList<PopupMenu::Item> positioning{
        option(QStringLiteral("鼠标旁"), &CapturePreferences::clipboardPopupPosition, Position::Cursor),
        option(QStringLiteral("当前屏幕中央"), &CapturePreferences::clipboardPopupPosition, Position::ScreenCenter),
        option(QStringLiteral("上次位置"), &CapturePreferences::clipboardPopupPosition, Position::LastPosition),
    };
    const auto selected = list_->currentRow() >= 0 ? entries_.at(list_->currentRow()).path : QString{};
    const auto unused = history_.unusedEntryPaths();
    QList<PopupMenu::Item> items{
        {.text = QStringLiteral("设置"), .action = [this] { hide(); actions_.settings(); }},
        {.text = QStringLiteral("快速选项"), .submenu = {
            {.text = QStringLiteral("每剪贴项行数"), .submenu = std::move(lines)},
            {.text = QStringLiteral("透明度"), .submenu = std::move(transparency)},
            {.text = QStringLiteral("窗口弹出位置"), .submenu = std::move(positioning)},
        }},
        {.text = QStringLiteral("粘贴后移到顶部"), .checkable = true, .checked = preferences.clipboardMovePastedToTop,
         .action = [this] {
             auto next = CapturePreferences::current();
             next.clipboardMovePastedToTop = !next.clipboardMovePastedToTop;
             applyQuickPreferences(next);
         }},
        {.separator = true},
        {.text = QStringLiteral("删除选中的剪贴项"), .enabled = !selected.isEmpty(),
         .action = [this, selected] { removeEntry(selected); }},
        {.text = QStringLiteral("删除所有未使用的剪贴项…"), .enabled = !unused.isEmpty(), .submenu = {
            {.text = QStringLiteral("将删除 %1 条未使用的记录").arg(unused.size()), .enabled = false},
            {.text = QStringLiteral("确认删除"), .action = [this, unused] {
                if (!history_.removeUnusedEntries(unused)) status_->setText(QStringLiteral("有剪贴项未能删除"));
            }},
        }, .openOnHover = false},
    };
    quickMenu_ = PopupMenu::embed(std::move(items), *this, anchor, panelTopLeft_);
}

void ClipboardPopup::showMenu(QPoint position)
{
    auto* item = list_->itemAt(position);
    if (!item) return;
    list_->setCurrentItem(item);
    preview_->clear();
    const auto entry = entries_.at(list_->row(item));
    const auto pinShortcut = QKeySequence(Qt::CTRL | Qt::Key_P).toString(QKeySequence::NativeText);
    const auto favShortcut = QKeySequence(Qt::CTRL | Qt::Key_D).toString(QKeySequence::NativeText);
    QList<PopupMenu::Item> items{
        {.text = QStringLiteral("粘贴"), .action = [this, entry] { restore(entry, true); }},
        {.text = QStringLiteral("复制"), .action = [this, entry] { restore(entry, false); }},
        {.text = entry.isPinned() ? QStringLiteral("取消置顶") : QStringLiteral("置顶"),
         .shortcut = pinShortcut,
         .action = [this, entry] {
             if (!history_.setPinned(entry.path, !entry.isPinned())) status_->setText(QStringLiteral("无法更新置顶"));
         }},
    };
    if (entry.isPinned()) {
        int pinnedIndex = -1;
        int pinnedTotal = 0;
        for (const auto& candidate : history_.entries({.pinnedFirst = true})) {
            if (!candidate.isPinned()) break;
            if (candidate.path == entry.path) pinnedIndex = pinnedTotal;
            ++pinnedTotal;
        }
        if (pinnedTotal > 1 && pinnedIndex >= 0) {
            items.append({.text = QStringLiteral("移到最顶"), .enabled = pinnedIndex > 0,
                          .action = [this, entry] {
                              if (!history_.movePinnedEntryToTop(entry.path)) status_->setText(QStringLiteral("无法调整置顶顺序"));
                          }});
            items.append({.text = QStringLiteral("上移"), .enabled = pinnedIndex > 0,
                          .action = [this, entry] {
                              if (!history_.movePinnedEntry(entry.path, -1)) status_->setText(QStringLiteral("无法调整置顶顺序"));
                          }});
            items.append({.text = QStringLiteral("下移"), .enabled = pinnedIndex + 1 < pinnedTotal,
                          .action = [this, entry] {
                              if (!history_.movePinnedEntry(entry.path, 1)) status_->setText(QStringLiteral("无法调整置顶顺序"));
                          }});
        }
    }
    items.append({.text = entry.favorite ? QStringLiteral("取消收藏") : QStringLiteral("收藏"),
                  .shortcut = favShortcut,
                  .action = [this, entry] {
                      if (!history_.setFavorite(entry.path, !entry.favorite)) status_->setText(QStringLiteral("无法更新收藏"));
                  }});
    if (!entry.text.isEmpty()) {
        items.append({.text = QStringLiteral("翻译"), .action = [this, entry] { hide(); actions_.translate(ClipboardHistory::fullText(entry)); }});
        if (const auto url = entry.webUrl(); !url.isEmpty()) {
            items.append({.text = QStringLiteral("打开链接"), .action = [this, url] { hide(); QDesktopServices::openUrl(url); }});
        }
    } else if (entry.hasFiles()) {
        items.append({.text = QStringLiteral("复制路径"), .action = [this, entry] {
            ExportService::copyText(entry.files.join(u'\n'));
            dismiss();
        }});
        items.append({.text = QStringLiteral("打开所在目录"), .action = [this, entry] {
            hide();
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(entry.files.first()).absolutePath()));
        }});
    } else {
        items.append({.text = QStringLiteral("贴图"), .action = [this, entry] {
            const auto image = ImageIO::read(entry.path);
            if (image.isNull()) return;
            const QRectF region(mapToGlobal(QPoint()), image.deviceIndependentSize());
            hide();
            showPinnedImage(image, region);
        }});
        items.append({.text = QStringLiteral("识别文字"), .action = [this, entry] {
            const auto image = ImageIO::read(entry.path);
            if (image.isNull()) return;
            hide();
            showTextTools(image, false);
        }});
        items.append({.text = QStringLiteral("编辑图片"), .action = [this, entry] {
            auto image = ImageIO::read(entry.path);
            if (image.isNull()) return;
            hide();
            actions_.edit(std::move(image));
        }});
        items.append({.text = QStringLiteral("保存图片"), .action = [this, entry] {
            saveDialog_ = EditorImageFiles::saveImage(*this, [entry] { return ImageIO::read(entry.path); }, false, [this](bool saved) {
                status_->setText(saved ? QStringLiteral("图片已保存") : QStringLiteral("无法保存图片"));
            });
        }});
    }
    items.append({.separator = true});
    items.append({.text = QStringLiteral("删除记录"), .action = [this, entry] {
        removeEntry(entry.path);
    }});
    items.append({.text = QStringLiteral("管理历史"), .action = [this] { hide(); actions_.history(); }});
    PopupMenu::popup(std::move(items), list_->viewport()->mapToGlobal(position), this);
}
