#include "settings/settings_page_helpers.h"

#include "common/prop_slider.h"
#include "editor/image_workspace.h"
#include "imaging/export_service.h"
#include "settings/toolbar_appearance.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <utility>

using namespace SettingsUi;

namespace {
class PinAppearancePreview final : public QWidget
{
public:
    explicit PinAppearancePreview(ThemeManager& themes, std::function<CapturePreferences()> preferences)
        : themes_(themes), preferences_(std::move(preferences))
    {
        setObjectName(QStringLiteral("pinAppearancePreview"));
        setMinimumHeight(148);
        setAccessibleName(QStringLiteral("贴图边框预览"));
        connect(&themes_, &ThemeManager::themeChanged, this, QOverload<>::of(&QWidget::update));
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto& tokens = themes_.tokens();

        // Subtle rounded canvas stage with light grid dots so shadows and corners read clearly
        const QRectF stage = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(tokens.surface);
        painter.drawRoundedRect(stage, 10, 10);
        painter.save();
        QPainterPath clip;
        clip.addRoundedRect(stage, 10, 10);
        painter.setClipPath(clip);
        QColor dot = tokens.border;
        dot.setAlpha(120);
        painter.setBrush(dot);
        for (int y = 12; y < height(); y += 16) {
            for (int x = 12; x < width(); x += 16) {
                painter.drawEllipse(QPointF(x, y), 1.1, 1.1);
            }
        }
        painter.restore();

        const qreal dpr = snowAirIconDpr();
        QPixmap sample(qRound(240 * dpr), qRound(96 * dpr));
        sample.setDevicePixelRatio(dpr);
        sample.fill(tokens.card);
        QPainter content(&sample);
        content.setRenderHint(QPainter::Antialiasing);
        content.setPen(tokens.foreground);
        QFont titleFont = font();
        titleFont.setPixelSize(13);
        titleFont.setWeight(QFont::Medium);
        content.setFont(titleFont);
        content.drawText(QRectF(0, 24, 240, 24), Qt::AlignCenter, QStringLiteral("Zi-Snap 贴图"));
        QFont subFont = font();
        subFont.setPixelSize(11);
        content.setFont(subFont);
        content.setPen(tokens.secondary);
        content.drawText(QRectF(0, 50, 240, 20), Qt::AlignCenter, QStringLiteral("边框与阴影实时预览"));
        content.end();

        const auto prefs = preferences_();
        const auto shadow = CapturePreferences::currentScreenshotShadow();
        const QColor shadowColor = shadow.enabled ? shadow.color : QColor(0, 0, 0, 96);
        const QRectF previewRect((width() - 240) / 2.0, (height() - 96) / 2.0, 240, 96);
        ExportService::paintSelectionShadow(painter, previewRect, prefs.pinBorder ? prefs.pinBorderRadius : 0, shadowColor);
        paintPinnedImage(painter, previewRect, sample, prefs);
    }
private:
    ThemeManager& themes_;
    std::function<CapturePreferences()> preferences_;
};
}

QFrame* SettingsWindow::buildInitialToolPropsPanel(QPushButton& toggleButton)
{
    auto* initialPanel = new QFrame;
    initialPanel->setObjectName(QStringLiteral("initialPropsPanel"));
    auto* initialLayout = new QVBoxLayout(initialPanel);
    initialLayout->setContentsMargins(0, 0, 0, 4);
    initialLayout->setSpacing(10);
    auto* panelHeader = new QHBoxLayout;
    auto* panelTitle = new QLabel(QStringLiteral("工具初始形态与默认粗细"));
    panelTitle->setObjectName(QStringLiteral("featureFieldLabel"));
    panelHeader->addWidget(panelTitle);
    panelHeader->addStretch();
    auto* backToLayout = new QPushButton(QStringLiteral("返回工具排布"));
    backToLayout->setObjectName(QStringLiteral("backToToolbarLayout"));
    backToLayout->setProperty("buttonVariant", QStringLiteral("ghost"));
    backToLayout->setMinimumHeight(28);
    connect(backToLayout, &QPushButton::clicked, &toggleButton, [&toggleButton] { toggleButton.setChecked(false); });
    panelHeader->addWidget(backToLayout);
    initialLayout->addLayout(panelHeader);
    auto* initGrid = optionGrid(*initialLayout);
    const auto addInitChoice = [&](const char* name, const QString& title, const QStringList& opts,
                                   auto getter, auto setter) {
        auto* combo = new SettingsComboBox;
        combo->setObjectName(QString::fromLatin1(name));
        combo->addItems(opts);
        option(*initGrid, title, combo);
        refreshPreferences_.append([this, combo, getter] {
            const QSignalBlocker guard(combo);
            combo->setCurrentIndex(getter(preferences_.initialTools));
        });
        connect(combo, &QComboBox::currentIndexChanged, this, [this, setter](int idx) {
            auto next = preferences_;
            setter(next.initialTools, idx);
            apply(next);
        });
    };
    addInitChoice("initRectShape", QStringLiteral("矩形默认形态"),
                  {QStringLiteral("矩形"), QStringLiteral("椭圆"), QStringLiteral("多边形"), QStringLiteral("星形")},
                  [](const auto& d) { return int(d.rectShape); },
                  [](auto& d, int v) { d.rectShape = AnnotationShape(v); });
    addInitChoice("initArrowForm", QStringLiteral("箭头默认形态"),
                  {QStringLiteral("常规箭头"), QStringLiteral("大箭头"), QStringLiteral("趣味箭头"), QStringLiteral("双向箭头"), QStringLiteral("标注箭头")},
                  [](const auto& d) { return int(d.arrowForm); },
                  [](auto& d, int v) { d.arrowForm = ArrowForm(v); });
    addInitChoice("initPenForm", QStringLiteral("画笔默认形态"),
                  {QStringLiteral("常规画笔"), QStringLiteral("荧光笔"), QStringLiteral("软笔")},
                  [](const auto& d) { return int(d.penForm); },
                  [](auto& d, int v) { d.penForm = PenForm(v); });
    addInitChoice("initNumberForm", QStringLiteral("序号默认形态"),
                  {QStringLiteral("数字序号"), QStringLiteral("字母序号"), QStringLiteral("表情序号")},
                  [](const auto& d) { return int(d.numberForm); },
                  [](auto& d, int v) { d.numberForm = NumberForm(v); });

    const auto addInitSlider = [&](const char* name, const QString& title, int minV, int maxV,
                                   int CapturePreferences::InitialToolDefaults::* field) {
        auto* slider = new PropSlider(minV, maxV, preferences_.initialTools.*field, nullptr, true);
        slider->setObjectName(QString::fromLatin1(name));
        slider->setUseToolbarTheme(false);
        option(*initGrid, title, slider);
        refreshPreferences_.append([this, slider, field] {
            const QSignalBlocker guard(slider);
            slider->setValue(preferences_.initialTools.*field);
        });
        connect(slider, &PropSlider::valueChanged, this, [this, field](int v) {
            auto next = preferences_;
            next.initialTools.*field = v;
            apply(next);
        });
    };
    addInitSlider("initLineWidth", QStringLiteral("默认线宽"), 1, 32, &CapturePreferences::InitialToolDefaults::lineWidth);
    addInitSlider("initTextSize", QStringLiteral("默认字号"), 10, 96, &CapturePreferences::InitialToolDefaults::textSize);
    addInitSlider("initNumberSize", QStringLiteral("默认序号大小"), 14, 96, &CapturePreferences::InitialToolDefaults::numberSize);
    addInitSlider("initMosaicSize", QStringLiteral("默认马赛克块大小"), 4, 48, &CapturePreferences::InitialToolDefaults::mosaicSize);
    initialPanel->hide();
    return initialPanel;
}

void SettingsWindow::buildToolbarThemeSection(QVBoxLayout& toolbarPage)
{
    auto* size = new SettingsComboBox;
    size->setObjectName(QStringLiteral("toolbarSize"));
    size->addItems({QStringLiteral("小"), QStringLiteral("中"), QStringLiteral("大")});
    toolbarPage.addWidget(settingsOption(QStringLiteral("工具栏尺寸"), size));
    connect(size, &QComboBox::currentIndexChanged, this, [this](int index) {
        auto next = preferences_;
        next.toolbarAppearance.size = index;
        apply(next);
    });
    refreshPreferences_.append([this, size] {
        const QSignalBlocker guard(size);
        size->setCurrentIndex(preferences_.toolbarAppearance.size);
    });

    auto* themeCard = new QFrame;
    themeCard->setObjectName(QStringLiteral("settingsOption"));
    auto* themeCardLayout = new QVBoxLayout(themeCard);
    themeCardLayout->setContentsMargins(16, 14, 16, 14);
    themeCardLayout->setSpacing(10);
    themeCardLayout->addWidget(new QLabel(QStringLiteral("工具栏主题"), themeCard));
    auto* choices = new QGridLayout;
    choices->setSpacing(8);
    themeCardLayout->addLayout(choices);
    toolbarPage.addWidget(themeCard);

    const QStringList names{QStringLiteral("跟随软件"), QStringLiteral("浅色"), QStringLiteral("深色"), QStringLiteral("自定义")};
    for (int index = 0; index < names.size(); ++index) {
        auto* button = new QPushButton(names.at(index));
        button->setObjectName(QStringLiteral("toolbarThemeChoice"));
        button->setProperty("themeIndex", index);
        button->setCheckable(true);
        button->setMinimumHeight(40);
        choices->addWidget(button, index / 2, index % 2);
        connect(button, &QPushButton::clicked, this, [this, index] {
            auto next = preferences_;
            next.toolbarAppearance.theme = CaptureToolbar::Theme(index);
            apply(next);
        });
        refreshPreferences_.append([this, button, index] {
            const bool checked = int(preferences_.toolbarAppearance.theme) == index;
            button->setChecked(checked);
            auto candidate = preferences_.toolbarAppearance;
            candidate.theme = CaptureToolbar::Theme(index);
            const auto previewTokens = ThemeManager::tokensFor(themes_.effectiveScheme(), candidate);
            const QList<QColor> colors{
                previewTokens.toolbarBg, previewTokens.toolbarHover,
                previewTokens.toolbarForeground, previewTokens.toolbarAccent, themes_.tokens().accent,
            };
            const qreal dpr = snowAirIconDpr();
            constexpr int w = 112;
            constexpr int h = 20;
            QPixmap swatches(qRound(w * dpr), qRound(h * dpr));
            swatches.setDevicePixelRatio(dpr);
            swatches.fill(Qt::transparent);
            QPainter painter(&swatches);
            painter.setRenderHint(QPainter::Antialiasing);
            for (int i = 0; i < colors.size(); ++i) {
                painter.setPen(QPen(QColor(128, 128, 128, 70), 1.0));
                painter.setBrush(colors[i]);
                painter.drawEllipse(QRectF(i * 18 + 1, 3, 14, 14));
            }
            const QColor accent = themes_.tokens().accent;
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(checked ? accent : themes_.tokens().faint, checked ? 2.0 : 1.2));
            painter.drawEllipse(QRectF(94, 2, 16, 16));
            if (checked) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(accent);
                painter.drawEllipse(QRectF(99, 7, 6, 6));
            }
            button->setIcon(QIcon(swatches));
            button->setIconSize(QSize(w, h));
        });
    }

    auto* custom = new QWidget;
    custom->setObjectName(QStringLiteral("customToolbarColors"));
    auto* colorsLayout = new QVBoxLayout(custom);
    colorsLayout->setContentsMargins(0, 0, 0, 0);
    auto* colors = optionGrid(*colorsLayout);
    const auto color = [this, colors](const QString& name, const char* id, QColor CaptureToolbar::Appearance::* member) {
        auto* button = new SettingsColorButton(name);
        button->setObjectName(QString::fromLatin1(id));
        option(*colors, name, button);
        refreshPreferences_.append([this, button, member] { button->setColor(preferences_.toolbarAppearance.*member); });
        connect(button, &SettingsColorButton::colorChanged, this, [this, member](QColor value) {
            auto next = preferences_;
            next.toolbarAppearance.*member = value;
            apply(next);
        });
    };
    color(QStringLiteral("背景颜色"), "toolbarBackground", &CaptureToolbar::Appearance::background);
    color(QStringLiteral("图标颜色"), "toolbarForeground", &CaptureToolbar::Appearance::foreground);
    color(QStringLiteral("强调颜色"), "toolbarAccent", &CaptureToolbar::Appearance::accent);
    toolbarPage.addWidget(custom);
    refreshPreferences_.append([this, custom] { custom->setVisible(preferences_.toolbarAppearance.theme == CaptureToolbar::Theme::Custom); });
}

void SettingsWindow::buildSoftwareAppearanceTab(QVBoxLayout& software, ThemeManager& themes)
{
    auto* general = optionGrid(software, QStringLiteral("软件外观"));
    theme_ = new SettingsComboBox;
    theme_->setObjectName(QStringLiteral("appearanceTheme"));
    theme_->addItem(QStringLiteral("跟随系统"), int(Qt::ColorScheme::Unknown));
    theme_->addItem(QStringLiteral("浅色"), int(Qt::ColorScheme::Light));
    theme_->addItem(QStringLiteral("深色"), int(Qt::ColorScheme::Dark));
    option(*general, QStringLiteral("主题"), theme_);

    auto* pin = optionGrid(software, QStringLiteral("贴图边框"));
    option(*pin, QStringLiteral("显示边框"), preferenceToggle(themes, "pinBorder", &CapturePreferences::pinBorder));
    auto* pinColor = new SettingsColorButton(QStringLiteral("贴图边框颜色"));
    pinColor->setObjectName(QStringLiteral("pinBorderColor"));
    option(*pin, QStringLiteral("边框颜色"), pinColor);
    auto* width = preferenceNumber("pinBorderWidth", &CapturePreferences::pinBorderWidth, 0, 12);
    width->setSuffix(QStringLiteral(" px"));
    auto* radius = preferenceNumber("pinBorderRadius", &CapturePreferences::pinBorderRadius, 0, 32);
    radius->setSuffix(QStringLiteral(" px"));
    option(*pin, QStringLiteral("边框宽度"), width);
    option(*pin, QStringLiteral("圆角半径"), radius);
    connect(pinColor, &SettingsColorButton::colorChanged, this, [this](QColor value) {
        auto next = preferences_;
        next.pinBorderColor = value;
        apply(next);
    });

    auto* previewCard = new QFrame;
    previewCard->setObjectName(QStringLiteral("settingsOption"));
    auto* previewCardLayout = new QVBoxLayout(previewCard);
    previewCardLayout->setContentsMargins(16, 12, 16, 14);
    previewCardLayout->setSpacing(10);
    auto* previewHeader = new QHBoxLayout;
    auto* previewTitle = new QLabel(QStringLiteral("贴图效果预览"), previewCard);
    auto* previewStatus = new QLabel(previewCard);
    previewStatus->setObjectName(QStringLiteral("secondary"));
    previewHeader->addWidget(previewTitle);
    previewHeader->addStretch();
    previewHeader->addWidget(previewStatus);
    previewCardLayout->addLayout(previewHeader);
    auto* pinPreview = new PinAppearancePreview(themes, [this] { return preferences_; });
    previewCardLayout->addWidget(pinPreview);
    software.addWidget(previewCard);

    refreshPreferences_.append([this, pinColor, width, radius, pinPreview, previewStatus] {
        pinColor->setColor(preferences_.pinBorderColor);
        for (auto* widget : QList<QWidget*>{pinColor, width, radius}) widget->setEnabled(preferences_.pinBorder);
        previewStatus->setText(preferences_.pinBorder
            ? QStringLiteral("%1 px 边框 · %2 px 圆角").arg(preferences_.pinBorderWidth).arg(preferences_.pinBorderRadius)
            : QStringLiteral("无边框 · 立体悬浮阴影"));
        pinPreview->update();
    });
    software.addStretch();
}

void SettingsWindow::buildAppearance(QWidget* page)
{
    auto& themes = themes_;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    layout->setSpacing(16);

    // Top bar keeps fixed composition across both tabs so the segmented bar never jumps width
    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    appearanceTabs_ = settingsTabs(QStringLiteral("appearanceTabs"), QStringLiteral("外观设置页签"));
    appearanceTabs_->addTab(QStringLiteral("工具栏外观"));
    appearanceTabs_->addTab(QStringLiteral("软件外观"));
    header->addWidget(appearanceTabs_, 1);
    resetToolbar_ = new QPushButton(QStringLiteral("恢复默认"));
    resetToolbar_->setObjectName(QStringLiteral("resetToolbarLayout"));
    resetToolbar_->setToolTip(QStringLiteral("恢复当前页签的默认外观设置"));
    resetToolbar_->setMinimumHeight(32);
    header->addWidget(resetToolbar_);
    layout->addLayout(header);

    auto* content = new QStackedWidget;
    layout->addWidget(content, 1);
    auto* toolbarPage = addScrollPage(*content, {});

    // Sub-toolbar row inside Toolbar Appearance: dedicated 4-toolbar switcher + initial props toggle + preview
    auto* toolbarControls = new QHBoxLayout;
    toolbarControls->setSpacing(8);
    auto* kindPicker = new SettingsComboBox;
    kindPicker->setObjectName(QStringLiteral("toolbarKindPicker"));
    kindPicker->setAccessibleName(QStringLiteral("选择工具栏类型"));
    kindPicker->setFixedWidth(148);
    kindPicker->setMinimumHeight(32);
    for (int k = 0; k < int(CaptureToolbar::Kind::Count); ++k) {
        kindPicker->addItem(CaptureToolbar::kindName(CaptureToolbar::Kind(k)), k);
    }
    toolbarControls->addWidget(kindPicker);
    toolbarControls->addStretch();
    auto* initialPropsBtn = new QPushButton(QStringLiteral("初始属性"));
    initialPropsBtn->setObjectName(QStringLiteral("toolbarInitialProps"));
    initialPropsBtn->setProperty("buttonVariant", QStringLiteral("toggle"));
    initialPropsBtn->setToolTip(QStringLiteral("切换编辑标注工具的默认形态与粗细"));
    initialPropsBtn->setCheckable(true);
    initialPropsBtn->setMinimumHeight(32);
    toolbarControls->addWidget(initialPropsBtn);
    auto* preview = new QPushButton(QStringLiteral("预览效果"));
    preview->setObjectName(QStringLiteral("previewToolbarAppearance"));
    preview->setToolTip(QStringLiteral("打开当前工具栏的实时悬浮预览"));
    preview->setMinimumHeight(32);
    toolbarControls->addWidget(preview);
    toolbarPage->addLayout(toolbarControls);

    toolbarAppearance_ = new ToolbarAppearance(themes, [this](CaptureToolbar::Layout items) {
        auto next = preferences_;
        next.toolbarLayout(toolbarKind_) = std::move(items);
        if (toolbarKind_ == CaptureToolbar::Kind::Screenshot) {
            next.toolbarLayouts[0] = next.captureToolbar;
        }
        apply(next);
    });
    toolbarPage->addWidget(toolbarAppearance_);

    auto* initialPanel = buildInitialToolPropsPanel(*initialPropsBtn);
    toolbarPage->addWidget(initialPanel);
    connect(initialPropsBtn, &QPushButton::toggled, this, [this, initialPanel](bool shown) {
        initialPanel->setVisible(shown);
        toolbarAppearance_->setVisible(!shown);
    });
    connect(kindPicker, &QComboBox::currentIndexChanged, this, [this, kindPicker, initialPropsBtn](int index) {
        const auto kind = CaptureToolbar::Kind(kindPicker->itemData(index).toInt());
        toolbarKind_ = kind;
        if (initialPropsBtn->isChecked()) initialPropsBtn->setChecked(false);
        toolbarAppearance_->setItems(preferences_.toolbarLayout(toolbarKind_), toolbarKind_);
    });
    buildToolbarThemeSection(*toolbarPage);
    toolbarPage->addStretch();

    buildSoftwareAppearanceTab(*addScrollPage(*content, {}), themes);

    connect(theme_, &QComboBox::currentIndexChanged, this, [this] {
        auto next = preferences_;
        next.theme = static_cast<Qt::ColorScheme>(theme_->currentData().toInt());
        apply(next);
    });
    const auto refreshReset = [this] {
        resetToolbar_->setEnabled(!preferences_.atDefaults(appearanceTabs_->currentIndex() == 0
            ? CapturePreferences::Section::Toolbar : CapturePreferences::Section::Appearance));
    };
    refreshPreferences_.append([this, refreshReset] {
        const QSignalBlocker guard(theme_);
        theme_->setCurrentIndex(theme_->findData(int(preferences_.theme)));
        toolbarAppearance_->setItems(preferences_.toolbarLayout(toolbarKind_), toolbarKind_);
        refreshReset();
    });
    connect(appearanceTabs_, &QTabBar::currentChanged, this, [this, content, refreshReset](int index) {
        content->setCurrentIndex(index);
        resetToolbar_->setToolTip(index == 0
            ? QStringLiteral("恢复所有工具栏布局、初始属性与主题默认设置")
            : QStringLiteral("恢复软件主题与贴图边框默认设置"));
        refreshReset();
    });
    connect(resetToolbar_, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        next.reset(appearanceTabs_->currentIndex() == 0 ? CapturePreferences::Section::Toolbar : CapturePreferences::Section::Appearance);
        apply(next);
    });
    connect(preview, &QPushButton::clicked, toolbarAppearance_, &ToolbarAppearance::showPreview);
}
