#include "settings/settings_page_helpers.h"

#include "config/capture_history.h"
#include "config/capture_output.h"
#include "theme/theme_manager.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>

using namespace SettingsUi;

void SettingsWindow::buildFileOutput(QVBoxLayout& page, ThemeManager& themes)
{
    page.addWidget(label(QStringLiteral("历史记录"), "secondary"));
    auto* retention = new QGridLayout;
    retention->setHorizontalSpacing(10);
    page.addLayout(retention);
    auto* expiry = label(QStringLiteral("每类最多保留 100 条。到期时移除历史条目，已保存文件仍留在原目录。"), "secondary");
    expiry->setWordWrap(true);
    page.addWidget(expiry);

    for (const auto kind : CaptureOutput::kinds) {
        const int index = int(kind);
        const bool screenshot = kind == CaptureOutputKind::Screenshot;
        const auto key = screenshot ? QStringLiteral("screenshotOutput") : QStringLiteral("recordingOutput");
        auto& fields = outputControls_[index];
        fields.retention = new SettingsComboBox;
        fields.retention->setObjectName(key + QStringLiteral("Retention"));
        for (const int days : CaptureOutput::retentionOptions) {
            fields.retention->addItem(days < 0 ? QStringLiteral("永久") : QStringLiteral("%1 天").arg(days), days);
        }
        retention->addWidget(featureField(screenshot ? QStringLiteral("截图历史保留") : QStringLiteral("录屏历史保留"),
                                          fields.retention), 0, index);
        retention->setColumnStretch(index, 1);
        connect(fields.retention, &QComboBox::currentIndexChanged, this, [this, kind, choice = fields.retention] {
            auto next = preferences_;
            next.output(kind).retentionDays = choice->currentData().toInt();
            apply(next);
        });

        page.addWidget(label(screenshot ? QStringLiteral("截图输出") : QStringLiteral("录屏输出"), "secondary"));
        auto* group = new QHBoxLayout;
        group->setSpacing(10);
        page.addLayout(group);
        auto* directory = new QWidget;
        auto* folderRow = new QHBoxLayout(directory);
        folderRow->setContentsMargins(0, 0, 0, 0);
        folderRow->setSpacing(6);
        fields.directory = new QLineEdit(directory);
        fields.directory->setObjectName(key + QStringLiteral("Directory"));
        fields.directory->setAccessibleName(screenshot ? QStringLiteral("截图保存目录") : QStringLiteral("录屏保存目录"));
        fields.directory->setMinimumHeight(32);
        folderRow->addWidget(fields.directory, 1);
        auto* browse = new QPushButton(QStringLiteral("选择…"), directory);
        browse->setAccessibleName(screenshot ? QStringLiteral("选择截图目录") : QStringLiteral("选择录屏目录"));
        browse->setMinimumHeight(32);
        folderRow->addWidget(browse);
        group->addWidget(featureField(QStringLiteral("保存目录"), directory), 1);

        fields.name = new QLineEdit;
        fields.name->setObjectName(key + QStringLiteral("Template"));
        fields.name->setPlaceholderText(CaptureOutput::defaultNameTemplate(kind));
        fields.name->setToolTip(QStringLiteral("用 {{YYYY-MM-DD_HH-mm-ss}} 插入日期和时间，扩展名由保存格式决定。"));
        auto* nameCard = featureField(QStringLiteral("命名模板"), fields.name);
        fields.preview = label({}, "secondary");
        fields.preview->setTextFormat(Qt::PlainText);
        fields.preview->setWordWrap(true);
        nameCard->layout()->addWidget(fields.preview);
        group->addWidget(nameCard, 1);

        const auto saveDirectory = [this, kind](QString value) {
            value = QDir::fromNativeSeparators(value.trimmed());
            if (!value.isEmpty()) {
                if (!QDir::isAbsolutePath(value) || !QFileInfo(value).isDir()) {
                    showMessage(QStringLiteral("请选择一个已存在的保存目录。"));
                    return;
                }
                value = QDir::cleanPath(value);
            }
            if (preferences_.output(kind).directory == value) return;
            auto next = preferences_;
            next.output(kind).directory = value;
            apply(next);
        };
        connect(fields.directory, &QLineEdit::editingFinished, this, [saveDirectory, edit = fields.directory] {
            saveDirectory(edit->text());
        });
        connect(browse, &QPushButton::clicked, this, [this, kind, saveDirectory] {
            auto* dialog = new QFileDialog(this, QStringLiteral("选择保存目录"), captureDirectory(kind, preferences_.output(kind)));
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setFileMode(QFileDialog::Directory);
            dialog->setOption(QFileDialog::ShowDirsOnly);
            connect(dialog, &QFileDialog::fileSelected, this, saveDirectory);
            dialog->open();
        });
        connect(fields.name, &QLineEdit::editingFinished, this, [this, kind, edit = fields.name] {
            const auto value = edit->text().trimmed();
            if (preferences_.output(kind).nameTemplate == value) return;
            auto next = preferences_;
            next.output(kind).nameTemplate = value;
            apply(next);
        });
        const auto previewName = [kind, preview = fields.preview](const QString& text) {
            const auto suffix = kind == CaptureOutputKind::Screenshot ? QStringLiteral("png") : QString{};
            preview->setText(QStringLiteral("示例  %1").arg(CaptureOutput::fileName(kind, text, suffix)));
        };
        previewName(fields.name->text());
        connect(fields.name, &QLineEdit::textChanged, fields.preview, previewName);
    }

    page.addWidget(label(QStringLiteral("截图选项"), "secondary"));
    copy_ = new SettingsToggle(themes);
    recordHistory_ = new SettingsToggle(themes);
    addRow(page, QStringLiteral("保存成功后同时复制图片"), copy_);
    addRow(page, QStringLiteral("记录已保存的截图"), recordHistory_);
    screenshotRadius_ = new SettingsSpinBox;
    screenshotRadius_->setFixedWidth(140);
    screenshotRadius_->setRange(0, 32);
    screenshotRadius_->setSuffix(QStringLiteral(" px"));
    addRow(page, QStringLiteral("截图导出圆角"), screenshotRadius_);
    addRow(page, QStringLiteral("截图导出阴影"),
           preferenceToggle(themes, "screenshotExportShadow", &CapturePreferences::screenshotExportShadow));
    const auto updateOutputToggles = [this] {
        auto next = preferences_;
        next.copyAutomatically = copy_->isChecked();
        next.recordHistory = recordHistory_->isChecked();
        next.screenshotCornerRadius = screenshotRadius_->value();
        apply(next);
    };
    connect(copy_, &QCheckBox::toggled, this, updateOutputToggles);
    connect(recordHistory_, &QCheckBox::toggled, this, updateOutputToggles);
    connect(screenshotRadius_, &QSpinBox::valueChanged, this, updateOutputToggles);
    refreshPreferences_.append([this] {
        const QSignalBlocker copyGuard(copy_);
        const QSignalBlocker historyGuard(recordHistory_);
        const QSignalBlocker radiusGuard(screenshotRadius_);
        copy_->setChecked(preferences_.copyAutomatically);
        recordHistory_->setChecked(preferences_.recordHistory);
        screenshotRadius_->setValue(preferences_.screenshotCornerRadius);
        refreshFileOutput();
    });
    page.addStretch();
}

void SettingsWindow::refreshFileOutput()
{
    for (const auto kind : CaptureOutput::kinds) {
        const auto& fields = outputControls_[int(kind)];
        const auto& output = preferences_.output(kind);
        const QSignalBlocker guard(fields.retention);
        fields.retention->setCurrentIndex(fields.retention->findData(output.retentionDays));
        fields.directory->setPlaceholderText(captureDirectory(kind, {}));
        fields.directory->setText(output.directory);
        fields.directory->setToolTip(captureDirectory(kind, output));
        fields.name->setText(output.nameTemplate);
    }
}
