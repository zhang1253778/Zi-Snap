#include "image_editor_window.h"

#include "editor/collage_workspace.h"
#include "editor/document_merge_workspace.h"
#include "editor/editor_chrome.h"
#include "editor/editor_image_files.h"
#include "imaging/export_service.h"
#include "settings/settings_controls.h"

#include <QGridLayout>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <utility>

ImageEditorWindow::ImageEditorWindow(QImage initialImage)
    : QWidget(nullptr, Qt::Window)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Zi-Snap · 图片编辑"));
    setObjectName(QStringLiteral("imageEditor"));
    if (auto* themes = ThemeManager::active()) themes->attachScope(*this, ThemeManager::StyleScope::Editor);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 16, 16, 16);

    auto* deck = new QGridLayout;
    deck->setContentsMargins(0, 0, 0, 0);
    outer->addLayout(deck, 1);
    pages_ = new QStackedWidget(this);
    deck->addWidget(pages_, 0, 0);

    auto* modes = new SegmentedTabBar(SegmentedTabBar::TrackStyle::Card, this);
    modes->setObjectName(QStringLiteral("imageEditorMode"));
    modes->setAccessibleName(QStringLiteral("图片编辑模式"));
    modes->setFixedSize(EditorChrome::inspectorWidth, EditorChrome::modeHeight);
    modes->addTab(QStringLiteral("拼图"));
    modes->addTab(QStringLiteral("合并文档"));

    collage_ = new CollageWorkspace(pages_);
    pages_->addWidget(collage_);
    merge_ = new DocumentMergeWorkspace(pages_);
    pages_->addWidget(merge_);
    if (!initialImage.isNull()) {
        collage_->addImage(std::move(initialImage), QStringLiteral("导入图片"));
    }

    connect(merge_, &DocumentMergeWorkspace::closeRequested, this, &QWidget::close);
    connect(collage_, &CollageWorkspace::copyRequested, this, &ImageEditorWindow::copy);
    connect(collage_, &CollageWorkspace::saveRequested, this, &ImageEditorWindow::saveCollage);
    connect(collage_, &CollageWorkspace::closeRequested, this, &QWidget::close);
    connect(modes, &QTabBar::currentChanged, this, [this](int index) {
        pages_->setCurrentIndex(index);
    });

    auto* modeRail = new QVBoxLayout;
    modeRail->setContentsMargins(0, EditorChrome::modeInset, 0, 0);
    modeRail->addWidget(modes, 0, Qt::AlignRight);
    deck->addLayout(modeRail, 0, 0, Qt::AlignTop | Qt::AlignRight);
    modes->raise();

    new QShortcut(QKeySequence::Undo, this, [this] {
        if (collageActive()) collage_->undo();
    }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence::Redo, collage_, [this] { collage_->redo(); }, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence::Copy, this, [this] { copy(); });
    new QShortcut(QKeySequence::Save, this, [this] {
        if (merge_ && pages_->currentWidget() == merge_) merge_->save();
        else saveCollage();
    });

    resize(1040, 720);
    setMinimumSize(920, 620);
}

bool ImageEditorWindow::isEmpty() const
{
    return (!collage_ || !collage_->hasImages())
        && (!merge_ || !merge_->hasPages());
}

bool ImageEditorWindow::collageActive() const
{
    return collage_ && pages_->currentWidget() == collage_;
}

void ImageEditorWindow::copy()
{
    if (collageActive() && ExportService::copyImage(collage_->renderedImage())) {
        collage_->showStatus(QStringLiteral("已复制拼图"));
    }
}

void ImageEditorWindow::saveCollage()
{
    if (!collageActive() || !collage_->hasImages()) return;
    EditorImageFiles::saveImage(
        *this,
        [this] { return collage_->renderedImage(); },
        false,
        [this](bool saved) {
            collage_->showStatus(saved ? QStringLiteral("图片已保存") : QStringLiteral("无法保存图片"));
        });
}
