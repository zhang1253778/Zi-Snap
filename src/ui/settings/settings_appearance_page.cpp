#include "settings/settings_page_helpers.h"

#include "common/popup_menu.h"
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
    explicit PinAppearancePreview(std::function<CapturePreferences()> preferences)
        : preferences_(std::move(preferences))
    {
        setObjectName(QStringLiteral("pinAppearancePreview"));
        setMinimumHeight(144);
        setAccessibleName(QStringLiteral("贴图边框预览"));
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPixmap sample(240, 96);
        sample.fill(palette().color(QPalette::Base));
        QPainter content(&sample);
        content.setPen(palette().color(QPalette::Text));
        content.drawText(sample.rect(), Qt::AlignCenter, QStringLiteral("Zi-Snap\n贴图边框预览"));
        content.end();
        QPainter painter(this);
        const auto prefs = preferences_();
        const auto shadow = CapturePreferences::loadScreenshotShadow();
        const QColor shadowColor = shadow.enabled ? shadow.color : QColor(0, 0, 0, 96);
        const QRectF previewRect((width() - 240) / 2.0, 20, 240, 96);
        ExportService::paintSelectionShadow(painter, previewRect, prefs.pinBorder ? prefs.pinBorderRadius : 0, shadowColor);
        paintPinnedImage(painter, previewRect, sample, prefs);
    }
private:
    std::function<CapturePreferences()> preferences_;
};
}

void SettingsWindow::buildAppearance(ThemeManager& themes)
{
    auto* page = new QWidget;
    pages_->addWidget(page);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    layout->setSpacing(16);
    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    appearanceTabs_ = settingsTabs(QStringLiteral("appearanceTabs"), QStringLiteral("外观设置页签"));
    appearanceTabs_->addTab(QStringLiteral("工具栏外观"));
    appearanceTabs_->addTab(QStringLiteral("软件外观"));
    auto* segmentedAppearance = static_cast<SegmentedTabBar*>(appearanceTabs_);
    segmentedAppearance->setTabDropdown(0, true);
    header->addWidget(appearanceTabs_, 1);
    resetToolbar_ = new QPushButton(QStringLiteral("恢复默认"));
    resetToolbar_->setObjectName(QStringLiteral("resetToolbarLayout"));
    resetToolbar_->setToolTip(QStringLiteral("仅恢复当前外观页签的默认设置"));
    resetToolbar_->setMinimumHeight(32);
    header->addWidget(resetToolbar_);
    auto* initialPropsBtn = new QPushButton(QStringLiteral("初始属性"));
    initialPropsBtn->setObjectName(QStringLiteral("toolbarInitialProps"));
    initialPropsBtn->setCheckable(true);
    initialPropsBtn->setMinimumHeight(32);
    header->addWidget(initialPropsBtn);
    auto* preview = new QPushButton(QStringLiteral("预览效果"));
    preview->setObjectName(QStringLiteral("previewToolbarAppearance"));
    preview->setMinimumHeight(32);
    header->addWidget(preview);
    layout->addLayout(header);
    auto* content = new QStackedWidget;
    layout->addWidget(content, 1);
    auto* toolbarPage = addScrollPage(*content, {});
    toolbarAppearance_ = new ToolbarAppearance(themes, [this](CaptureToolbar::Layout items) {
        auto next = preferences_;
        next.toolbarLayout(toolbarKind_) = std::move(items);
        if (toolbarKind_ == CaptureToolbar::Kind::Screenshot) {
            next.toolbarLayouts[0] = next.captureToolbar;
        }
        apply(next);
    });
    toolbarPage->addWidget(toolbarAppearance_);

    // Initial tool properties panel (toggled by 「初始属性」 button)
    auto* initialPanel = new QFrame;
    initialPanel->setObjectName(QStringLiteral("initialPropsPanel"));
    auto* initialLayout = new QVBoxLayout(initialPanel);
    initialLayout->setContentsMargins(0, 4, 0, 4);
    initialLayout->setSpacing(8);
    auto* initGrid = optionGrid(*initialLayout, QStringLiteral("工具初始形态与默认粗细"));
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
    toolbarPage->addWidget(initialPanel);
    connect(initialPropsBtn, &QPushButton::toggled, this, [this, initialPanel](bool shown) {
        initialPanel->setVisible(shown);
        toolbarAppearance_->setVisible(!shown);
    });

    connect(segmentedAppearance, &SegmentedTabBar::dropdownRequested, this, [this, segmentedAppearance](int) {
        QList<PopupMenu::Item> items;
        for (int k = 0; k < int(CaptureToolbar::Kind::Count); ++k) {
            const auto kind = CaptureToolbar::Kind(k);
            items.append({
                .text = CaptureToolbar::kindName(kind),
                .checkable = true,
                .checked = (toolbarKind_ == kind),
                .action = [this, kind, segmentedAppearance] {
                    toolbarKind_ = kind;
                    segmentedAppearance->setTabText(0, CaptureToolbar::kindName(kind));
                    toolbarAppearance_->setItems(preferences_.toolbarLayout(toolbarKind_));
                },
            });
        }
        const QPoint below = segmentedAppearance->mapToGlobal(segmentedAppearance->tabRect(0).bottomLeft() + QPoint(0, 4));
        PopupMenu::popup(std::move(items), below, this);
    });

    auto* size = new SettingsComboBox;
    size->setObjectName(QStringLiteral("toolbarSize"));
    size->addItems({QStringLiteral("小"), QStringLiteral("中"), QStringLiteral("大")});
    toolbarPage->addWidget(settingsOption(QStringLiteral("工具栏尺寸"), size));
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
    toolbarPage->addWidget(themeCard);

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
            const auto& style = preferences_.toolbarAppearance;
            const bool dark = index == 2 || (index == 0 && themes_.effectiveScheme() == Qt::ColorScheme::Dark);
            const QColor bg = index == 3 ? style.background : QColor(dark ? "#1e1e1f" : "#ffffff");
            const QColor hov = index == 3
                ? (bg.lightness() < 128 ? bg.lighter(145) : bg.darker(108))
                : QColor(dark ? "#333333" : "#e5e5e5");
            const QColor fg = index == 3 ? style.foreground : QColor(dark ? "#e0e0e5" : "#515151");
            const QColor acc = index == 3 ? style.accent : QColor("#34c759");
            const QList<QColor> colors{bg, hov, fg, acc, QColor("#34c759")};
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
            // SnowAir circular radio indicator next to swatches
            const QRectF ring(94, 2, 16, 16);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(checked ? QColor("#34c759") : themes_.tokens().faint, checked ? 2.0 : 1.2));
            painter.drawEllipse(ring);
            if (checked) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor("#34c759"));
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
    toolbarPage->addWidget(custom);
    refreshPreferences_.append([this, custom] { custom->setVisible(preferences_.toolbarAppearance.theme == CaptureToolbar::Theme::Custom); });
    toolbarPage->addStretch();

    auto* software = addScrollPage(*content, {});
    auto* general = optionGrid(*software, QStringLiteral("软件外观"));
    theme_ = new SettingsComboBox;
    theme_->setObjectName(QStringLiteral("appearanceTheme"));
    theme_->addItem(QStringLiteral("跟随系统"), int(Qt::ColorScheme::Unknown));
    theme_->addItem(QStringLiteral("浅色"), int(Qt::ColorScheme::Light));
    theme_->addItem(QStringLiteral("深色"), int(Qt::ColorScheme::Dark));
    option(*general, QStringLiteral("主题"), theme_);
    auto* pin = optionGrid(*software, QStringLiteral("贴图边框"));
    option(*pin, QStringLiteral("显示边框"), preferenceToggle(themes, "pinBorder", &CapturePreferences::pinBorder));
    auto* pinColor = new SettingsColorButton(QStringLiteral("贴图边框颜色"));
    pinColor->setObjectName(QStringLiteral("pinBorderColor"));
    option(*pin, QStringLiteral("边框颜色"), pinColor);
    auto* width = preferenceNumber("pinBorderWidth", &CapturePreferences::pinBorderWidth, 0, 12);
    auto* radius = preferenceNumber("pinBorderRadius", &CapturePreferences::pinBorderRadius, 0, 32);
    option(*pin, QStringLiteral("边框宽度"), width);
    option(*pin, QStringLiteral("圆角半径"), radius);
    connect(pinColor, &SettingsColorButton::colorChanged, this, [this](QColor value) {
        auto next = preferences_;
        next.pinBorderColor = value;
        apply(next);
    });
    auto* pinPreview = new PinAppearancePreview([this] { return preferences_; });
    software->addWidget(pinPreview);
    refreshPreferences_.append([this, pinColor, width, radius, pinPreview] {
        pinColor->setColor(preferences_.pinBorderColor);
        for (auto* widget : QList<QWidget*>{pinColor, width, radius}) widget->setEnabled(preferences_.pinBorder);
        pinPreview->update();
    });
    software->addStretch();
    connect(appearanceTabs_, &QTabBar::currentChanged, this, [this, content, preview, initialPropsBtn](int index) {
        content->setCurrentIndex(index);
        preview->setVisible(index == 0);
        initialPropsBtn->setVisible(index == 0);
        updateResetButtons();
    });
    connect(resetToolbar_, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        next.reset(appearanceTabs_->currentIndex() == 0 ? CapturePreferences::Section::Toolbar : CapturePreferences::Section::Appearance);
        apply(next);
    });
    connect(preview, &QPushButton::clicked, toolbarAppearance_, &ToolbarAppearance::showPreview);
}
