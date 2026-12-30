#pragma once

#include "snowair_icons.h"
#include "actions/capture_toolbar.h"

#include <QList>
#include <QObject>
#include <QPointer>

class QApplication;
class QWidget;

class ThemeManager final : public QObject
{
    Q_OBJECT

public:
    enum class IconRole { Toolbar, Secondary, Confirm, Cancel, OnAccent, Active, Primary };
    enum class StyleScope { Settings, Editor, History };

    struct Tokens
    {
        QColor canvas;
        QColor card;
        QColor surface;
        QColor border;
        QColor sidebarBorder;
        QColor foreground;
        QColor secondary;
        QColor faint;
        QColor hover;
        QColor outlineHover;
        QColor popoverBg;
        QColor popoverSelected;
        QColor primary;
        QColor primaryHover;
        QColor primaryForeground;
        QColor accent;
        QColor destructive;
        QColor destructiveHover;
        QColor successBg;
        QColor successBorder;
        QColor successFg;

        QColor toolbarBg;
        QColor toolbarBorder;
        QColor toolbarHover;
        QColor toolbarForeground;
        QColor toolbarAccent;
        QColor infoHudBg;
        QColor infoHudFg;
        QColor infoHudMuted;
        QColor sliderTrack;
        QColor sliderFill;
        QColor sliderThumb;

        QColor editorGridLine;
        QColor editorSnapGuide;
        QColor editorBoardHint;
        QColor editorBoardEdge;
        QColor editorFloatBg;
        QColor editorCardLine;
        QColor editorTrackBg;
        QColor editorInputBg;
        QColor editorSliderThumb;

        QColor menuBg;
        QColor menuBorder;
        QColor menuForeground;
        QColor menuHoverBg;
        QColor menuHoverForeground;
        QColor menuSeparator;

        QColor tipBg;
        QColor tipBorder;
        QColor tipForeground;
        QColor hoverTipBg;
        QColor hoverTipFg;
    };

    ThemeManager(QApplication& app, Qt::ColorScheme preference);
    ~ThemeManager() override;
    static ThemeManager* active();
    static Tokens tokensFor(Qt::ColorScheme scheme, const CaptureToolbar::Appearance& toolbar = {});
    static Tokens resolvedTokens(const QWidget& widget);

    void setPreference(Qt::ColorScheme preference);
    void setToolbarAppearance(const CaptureToolbar::Appearance& appearance);
    void attachScope(QWidget& target, StyleScope scope);
    void notifyToolbarLayoutsChanged() { emit toolbarLayoutsChanged(); }
    const CaptureToolbar::Appearance& toolbarAppearance() const { return toolbarAppearance_; }
    const Tokens& tokens() const { return tokens_; }
    int toolbarButtonSize() const { return 28 + toolbarAppearance_.size * 6; }
    int toolbarIconSize() const { return 20 + toolbarAppearance_.size * 4; }
    Qt::ColorScheme effectiveScheme() const { return effective_; }
    QColor settingToggleTrack(bool checked) const;
    QColor iconColor(IconRole role) const;

    template <typename Control>
    void bindIcon(Control* control, wchar_t glyph, int size, IconRole role = IconRole::Toolbar)
    {
        const auto refresh = [this, control, glyph, size, role] {
            control->setIcon(snowAirIcon(glyph, size, iconColor(role)));
        };
        connect(this, &ThemeManager::themeChanged, control, refresh);
        refresh();
    }

    template <typename Control>
    void bindToggleIcon(Control* control, wchar_t glyph, int size,
                        IconRole inactiveRole = IconRole::Toolbar,
                        IconRole activeRole = IconRole::Active)
    {
        const auto refresh = [this, control, glyph, size, inactiveRole, activeRole] {
            control->setIcon(snowAirIcon(glyph, size, iconColor(control->isChecked() ? activeRole : inactiveRole)));
        };
        connect(control, &Control::toggled, control, [refresh](bool) { refresh(); });
        connect(this, &ThemeManager::themeChanged, control, refresh);
        refresh();
    }

signals:
    void themeChanged();
    void toolbarLayoutsChanged();

private:
    struct ScopedTarget
    {
        QPointer<QWidget> widget;
        StyleScope scope;
    };

    void apply(bool force = false);
    QString scopedStyleSheet(StyleScope scope, bool dark) const;

    QApplication& app_;
    Qt::ColorScheme preference_;
    Qt::ColorScheme system_;
    Qt::ColorScheme effective_ = Qt::ColorScheme::Unknown;
    CaptureToolbar::Appearance toolbarAppearance_;
    Tokens tokens_;
    QList<ScopedTarget> scopedTargets_;
    ThemeManager* previousActive_ = nullptr;
};
