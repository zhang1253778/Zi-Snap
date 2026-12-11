#pragma once

#include "theme/snowair_icons.h"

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
            : QObject(&button), button_(button), glyph_(glyph), size_(size), action_(action)
        {
            button_.installEventFilter(this);
            button_.setIconSize(QSize(size_, size_));
            if (action_) {
                QObject::connect(action_, &QAction::toggled, this, [this](bool) { refresh(); });
            } else {
                QObject::connect(&button_, &QAbstractButton::toggled, this, [this](bool) { refresh(); });
            }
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
            const QColor col = active ? QColor("#34c759") : button_.palette().color(QPalette::WindowText);
            const auto image = snowAirIcon(glyph_, size_, col);
            if (action_) action_->setIcon(image);
            else button_.setIcon(image);
        }
        QAbstractButton& button_;
        wchar_t glyph_;
        int size_;
        QAction* action_;
    };
    new Binding(button, glyph, size, action);
}

} // namespace EditorChrome
