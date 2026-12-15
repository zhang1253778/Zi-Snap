#include "document_merge_workspace.h"

#include "editor_chrome.h"
#include "editor_image_files.h"
#include "imaging/export_service.h"
#include "common/reorderable_image_list.h"
#include "settings/settings_controls.h"

#include <QDropEvent>
#include <QFileInfo>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QtConcurrentRun>

#include <utility>

namespace {
constexpr QSize previewSize(112, 108);

QLabel* section(const QString& title, QVBoxLayout& layout)
{
    auto* heading = new QLabel(title);
    heading->setProperty("editorSection", true);
    layout.addWidget(heading);
    return heading;
}
}

DocumentMergeWorkspace::DocumentMergeWorkspace(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("documentMergePage"));
    setAcceptDrops(true);
    auto* columns = EditorChrome::columns(*this);
    auto* canvas = new QFrame;
    canvas->setObjectName(QStringLiteral("editorCanvas"));
    columns->addWidget(canvas, 1);
    auto* body = new QVBoxLayout(canvas);
    body->setContentsMargins(10, 10, 10, 10);
    auto* bar = new QFrame;
    auto* tools = EditorChrome::toolbar(*bar);
    add_ = new QPushButton(QStringLiteral("添加图片…"));
    add_->setObjectName(QStringLiteral("documentMergeAdd"));
    EditorChrome::icon(*add_, SnowAirIcon::Add, 18);
    tools->addWidget(add_);
    remove_ = new QPushButton(QStringLiteral("移除所选"));
    remove_->setObjectName(QStringLiteral("documentMergeRemove"));
    tools->addWidget(remove_);
    body->addWidget(bar, 0, Qt::AlignLeft);

    views_ = new QStackedWidget;
    body->addWidget(views_, 1);
    auto* empty = new QWidget;
    auto* emptyLayout = new QVBoxLayout(empty);
    emptyLayout->addStretch();
    auto* title = new QLabel(QStringLiteral("将图片拖到这里"));
    title->setProperty("editorEmptyTitle", true);
    emptyLayout->addWidget(title, 0, Qt::AlignHCenter);
    auto* hint = new QLabel(QStringLiteral("每张图片生成一页，拖动缩略图可调整页序。"));
    hint->setProperty("editorStatus", true);
    hint->setWordWrap(true);
    hint->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(hint);
    emptyLayout->addStretch();
    views_->addWidget(empty);

    pages_ = new ReorderableImageList([this](int from, int to) {
        document_.move(from, to);
        pages_->insertItem(to, pages_->takeItem(from));
        pages_->setCurrentRow(to);
        updatePreviews();
    });
    pages_->setObjectName(QStringLiteral("documentMergePages"));
    pages_->setAccessibleName(QStringLiteral("文档页序"));
    pages_->setViewMode(QListView::IconMode);
    pages_->setMovement(QListView::Static);
    pages_->setResizeMode(QListView::Adjust);
    pages_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    pages_->setSelectionRectVisible(true);
    pages_->setIconSize(previewSize);
    pages_->setGridSize(QSize(142, 151));
    pages_->setTextElideMode(Qt::ElideMiddle);
    pages_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    views_->addWidget(pages_);

    auto* right = EditorChrome::inspector(*columns);
    section(QStringLiteral("页面尺寸"), *right);
    width_ = EditorChrome::number("documentMergeWidth", 0, DocumentMerge::maximumPageDimension);
    height_ = EditorChrome::number("documentMergeHeight", 0, DocumentMerge::maximumPageDimension);
    auto* dimensions = new QHBoxLayout;
    dimensions->setSpacing(5);
    for (const auto& [box, name] : {std::pair{width_, QStringLiteral("宽")}, {height_, QStringLiteral("高")}}) {
        box->setAccessibleName(name == QStringLiteral("宽") ? QStringLiteral("页面宽度") : QStringLiteral("页面高度"));
        box->setPrefix(name + u' ');
        box->setSpecialValueText(name + QStringLiteral(" 自动"));
        box->setToolTip(QStringLiteral("0 表示使用原图尺寸"));
        dimensions->addWidget(box, 1);
    }
    right->addLayout(dimensions);
    auto* marginLabel = section(QStringLiteral("外边距"), *right);
    margin_ = EditorChrome::number("documentMergeMargin", 0, DocumentMerge::maximumMargin);
    marginLabel->setBuddy(margin_);
    right->addWidget(margin_);
    section(QStringLiteral("页面背景"), *right);
    background_ = new SettingsColorButton(QStringLiteral("页面背景"));
    background_->setObjectName(QStringLiteral("documentMergeBackground"));
    background_->setColor(Qt::white);
    right->addWidget(background_);
    auto* qualityLabel = section(QStringLiteral("图片质量"), *right);
    quality_ = EditorChrome::number("documentMergeQuality", 1, 100, QStringLiteral(" %"));
    qualityLabel->setBuddy(quality_);
    quality_->setValue(100);
    right->addWidget(quality_);
    auto* formatLabel = section(QStringLiteral("文件格式"), *right);
    format_ = new SettingsComboBox;
    format_->setObjectName(QStringLiteral("documentMergeFormat"));
    formatLabel->setBuddy(format_);
    for (const auto& entry : DocumentExporter::formats()) format_->addItem(entry.label, int(entry.id));
    right->addWidget(format_);
    auto* formatHint = new QLabel;
    formatHint->setProperty("editorStatus", true);
    formatHint->setWordWrap(true);
    right->addWidget(formatHint);
    const auto updateFormatHint = [this, formatHint] {
        const auto format = DocumentExporter::Format(format_->currentData().toInt());
        formatHint->setText(format == DocumentExporter::Format::Pdf ? QStringLiteral("每页保留各自的尺寸。")
            : QStringLiteral("以首页比例为准，其余页等比居中。"));
    };
    connect(format_, &QComboBox::currentIndexChanged, this, updateFormatHint);
    updateFormatHint();
    count_ = new QLabel;
    count_->setProperty("editorStatus", true);
    right->addWidget(count_);
    right->addStretch();
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("documentMergeStatus"));
    status_->setProperty("editorStatus", true);
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    right->addWidget(status_);
    auto* actions = new QHBoxLayout;
    auto* close = new QPushButton(QStringLiteral("关闭"));
    close->setMinimumHeight(32);
    actions->addWidget(close);
    save_ = new QPushButton(QStringLiteral("导出"));
    save_->setObjectName(QStringLiteral("documentMergeSave"));
    save_->setProperty("editorPrimary", true);
    save_->setMinimumHeight(32);
    actions->addWidget(save_);
    right->addLayout(actions);

    connect(add_, &QPushButton::clicked, this, [this] {
        EditorImageFiles::choose(*this, [this](const QStringList& paths) { importFiles(paths); });
    });
    connect(remove_, &QPushButton::clicked, this, &DocumentMergeWorkspace::removeSelection);
    connect(close, &QPushButton::clicked, this, &DocumentMergeWorkspace::closeRequested);
    connect(save_, &QPushButton::clicked, this, &DocumentMergeWorkspace::save);
    for (const auto key : {Qt::Key_Delete, Qt::Key_Backspace}) {
        new QShortcut(QKeySequence(key), pages_, [this] { removeSelection(); }, Qt::WidgetWithChildrenShortcut);
    }
    for (auto* control : {width_, height_, margin_}) {
        connect(control, &QSpinBox::valueChanged, this, &DocumentMergeWorkspace::updatePreviews);
    }
    connect(background_, &SettingsColorButton::colorChanged, this, &DocumentMergeWorkspace::updatePreviews);
    connect(pages_, &QListWidget::itemSelectionChanged, this, &DocumentMergeWorkspace::updateActions);
    connect(&importer_, &QFutureWatcher<QList<ImageIO::FileImage>>::finished, this, [this] {
        auto incoming = importer_.result();
        const auto added = incoming.size();
        const auto failed = std::exchange(attempted_, 0) - added;
        document_.append(std::move(incoming));
        refresh();
        if (added) pages_->scrollToBottom();
        status_->setText(failed ? QStringLiteral("已添加 %1 张，%2 张无法读取。").arg(added).arg(failed)
                                : QString{});
    });
    connect(&exporter_, &QFutureWatcher<QString>::finished, this, [this] {
        exporting_ = false;
        const auto error = exporter_.result();
        status_->setText(error.isEmpty() ? QStringLiteral("文档已导出。") : error);
        updateActions();
    });
    refresh();
}

void DocumentMergeWorkspace::dragEnterEvent(QDragEnterEvent* event)
{
    if (!busy() && !EditorImageFiles::localPaths(*event->mimeData()).isEmpty()) event->acceptProposedAction();
}

void DocumentMergeWorkspace::dropEvent(QDropEvent* event)
{
    const auto paths = EditorImageFiles::localPaths(*event->mimeData());
    if (busy() || paths.isEmpty()) return;
    importFiles(paths);
    event->acceptProposedAction();
}

void DocumentMergeWorkspace::importFiles(const QStringList& paths)
{
    if (busy() || paths.isEmpty()) return;
    attempted_ = paths.size();
    status_->setText(QStringLiteral("正在读取图片…"));
    updateActions();
    importer_.setFuture(QtConcurrent::run([paths] { return ImageIO::readFiles(paths, QSize(256, 256)); }));
}

void DocumentMergeWorkspace::removeSelection()
{
    if (busy()) return;
    QList<int> rows;
    for (auto* item : pages_->selectedItems()) rows.append(pages_->row(item));
    document_.remove(std::move(rows));
    refresh();
}

void DocumentMergeWorkspace::refresh()
{
    const QSignalBlocker blocked(pages_);
    pages_->clear();
    for (const auto& page : document_.pages()) {
        auto* item = new QListWidgetItem(pages_);
        item->setSizeHint(QSize(132, 139));
        item->setData(Qt::UserRole, page.path);
    }
    count_->setText(QStringLiteral("共 %1 页").arg(document_.pages().size()));
    views_->setCurrentIndex(document_.pages().isEmpty() ? 0 : 1);
    updatePreviews();
    updateActions();
}

DocumentMerge::Options DocumentMergeWorkspace::options() const
{
    return {{width_->value(), height_->value()}, margin_->value(), background_->color(), quality_->value()};
}

void DocumentMergeWorkspace::updatePreviews()
{
    const auto settings = options();
    for (int row = 0; row < pages_->count(); ++row) {
        const auto& page = document_.pages().at(row);
        const auto name = QFileInfo(page.path).fileName();
        const auto size = DocumentMerge::pageSize(page.sourceSize, settings);
        auto* item = pages_->item(row);
        item->setText(QStringLiteral("%1 · %2").arg(row + 1).arg(name));
        item->setToolTip(QStringLiteral("第 %1 页 · %2\n%3 × %4 px").arg(row + 1).arg(name).arg(size.width()).arg(size.height()));
        const auto preview = DocumentMerge::renderPage(page.image, page.sourceSize, settings, previewSize * 2);
        QPixmap tile(previewSize * 2);
        tile.fill(Qt::transparent);
        QPainter painter(&tile);
        painter.drawImage(tile.rect().center() - preview.rect().center(), preview);
        painter.end();
        tile.setDevicePixelRatio(2);
        QIcon icon(tile);
        icon.addPixmap(tile, QIcon::Selected);
        item->setIcon(icon);
    }
}

void DocumentMergeWorkspace::updateActions()
{
    add_->setEnabled(!busy());
    remove_->setEnabled(!busy() && !pages_->selectedItems().isEmpty());
    save_->setEnabled(!busy() && !document_.pages().isEmpty());
    pages_->setEnabled(!busy());
}

void DocumentMergeWorkspace::save()
{
    if (!save_->isEnabled()) return;
    const auto& entry = DocumentExporter::formats().at(format_->currentIndex());
    const auto filter = QStringLiteral("%1 (*.%2)").arg(entry.label, entry.suffix);
    EditorImageFiles::chooseDestination(*this, QStringLiteral("导出文档"), filter, entry.suffix, [this, entry](const QString& path) {
        if (QFileInfo(path).suffix().compare(entry.suffix, Qt::CaseInsensitive) != 0) {
            status_->setText(QStringLiteral("请选择 .%1 扩展名。").arg(entry.suffix));
            return;
        }
        exporting_ = true;
        status_->setText(QStringLiteral("正在导出文档…"));
        updateActions();
        exporter_.setFuture(QtConcurrent::run([path, format = entry.id, document = document_, settings = options()] {
            return ExportService::saveDocument(path, format, document, settings);
        }));
    });
}
