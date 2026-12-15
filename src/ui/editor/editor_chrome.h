#pragma once

#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QAbstractButton>
#include <QAction>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QSpinBox>
#include <QVBoxLayout>

namespace EditorChrome {

inline constexpr int inspectorWidth = 206;
inline constexpr int modeHeight = 32;
inline constexpr int modeInset = 5;

inline QHBoxLayout* columns(QWidget& page)
{
    auto* layout = new QHBoxLayout(&page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(18);
    return layout;
}

inline QVBoxLayout* inspector(QHBoxLayout& columns)
{
    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("editorInspector"));
    panel->setFixedWidth(inspectorWidth);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, modeInset + modeHeight + 14, 0, 0);
    layout->setSpacing(10);
    columns.addWidget(panel);
    return layout;
}

inline QHBoxLayout* toolbar(QFrame& frame)
{
    frame.setObjectName(QStringLiteral("editorToolbar"));
    auto* layout = new QHBoxLayout(&frame);
    layout->setContentsMargins(5, 4, 5, 4);
    layout->setSpacing(3);
    return layout;
}

inline QSpinBox* number(const char* name, int minimum, int maximum, const QString& suffix = QStringLiteral(" px"))
{
    auto* box = new QSpinBox;
    box->setObjectName(QString::fromLatin1(name));
    box->setRange(minimum, maximum);
    box->setKeyboardTracking(false);
    box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    box->setAlignment(Qt::AlignCenter);
    box->setMinimumHeight(28);
    box->setSuffix(suffix);
    return box;
}

inline void icon(QAbstractButton& button, wchar_t glyph, int size = 20, QAction* action = nullptr)
{
    class Binding final : public QObject
    {
    public:
        Binding(QAbstractButton& button, wchar_t glyph, int size, QAction* action)
            : QObject(&button), button_(button), glyph_(glyph), size_(size), action_(nullptr)
        {
            setObjectName(QStringLiteral("__editorChromeIconBinding"));
            button_.installEventFilter(this);
            QObject::connect(&button_, &QAbstractButton::toggled, this, [this](bool) { refresh(); });
            if (auto* manager = ThemeManager::active()) {
                QObject::connect(manager, &ThemeManager::themeChanged, this, [this] { refresh(); });
            }
            update(glyph, size, action);
        }

        void update(wchar_t glyph, int size, QAction* action)
        {
            if (action_ != action) {
                if (action_) QObject::disconnect(action_, nullptr, this, nullptr);
                action_ = action;
                if (action_) {
                    QObject::connect(action_, &QAction::toggled, this, [this](bool) { refresh(); });
                }
            }
            glyph_ = glyph;
            size_ = size;
            button_.setIconSize(QSize(size_, size_));
            refresh();
        }
    private:
        bool eventFilter(QObject*, QEvent* event) override
        {
            if (event->type() == QEvent::PaletteChange) refresh();
            return false;
        }
        void refresh()
        {
            const bool active = action_ ? action_->isChecked() : button_.isChecked();
            const QColor activeColor = ThemeManager::active()
                ? ThemeManager::active()->iconColor(ThemeManager::IconRole::Active)
                : QColor("#34c759");
            const QColor col = active ? activeColor : button_.palette().color(QPalette::WindowText);
            const auto image = snowAirIcon(glyph_, size_, col);
            if (action_) action_->setIcon(image);
            else button_.setIcon(image);
        }
        QAbstractButton& button_;
        wchar_t glyph_;
        int size_;
        QAction* action_;
    };
    if (auto* existing = button.findChild<QObject*>(QStringLiteral("__editorChromeIconBinding"), Qt::FindDirectChildrenOnly)) {
        static_cast<Binding*>(existing)->update(glyph, size, action);
        return;
    }
    new Binding(button, glyph, size, action);
}

} // namespace EditorChrome
