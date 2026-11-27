#pragma once

#include "snowair_icons.h"

#include <QObject>

class QApplication;

class ThemeManager final : public QObject
{
    Q_OBJECT

public:
    enum class IconRole { Toolbar, Secondary, Confirm, Cancel };

    ThemeManager(QApplication& app, Qt::ColorScheme preference);
    void setPreference(Qt::ColorScheme preference);
    Qt::ColorScheme effectiveScheme() const { return effective_; }

    template <typename Control>
    void bindIcon(Control* control, wchar_t glyph, int size, IconRole role = IconRole::Toolbar)
    {
        const auto refresh = [this, control, glyph, size, role] {
            control->setIcon(snowAirIcon(glyph, size, iconColor(role)));
        };
        connect(this, &ThemeManager::themeChanged, control, refresh);
        refresh();
    }

signals:
    void themeChanged();

private:
    QColor iconColor(IconRole role) const;
    void apply();

    QApplication& app_;
    Qt::ColorScheme preference_;
    Qt::ColorScheme system_;
    Qt::ColorScheme effective_ = Qt::ColorScheme::Unknown;
};
