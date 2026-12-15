#pragma once

#include "actions/capture_toolbar.h"

#include <QWidget>

#include <functional>

class QHBoxLayout;
class QDialog;
class QPushButton;
class ThemeManager;

class ToolbarAppearance final : public QWidget
{
public:
    ToolbarAppearance(ThemeManager& themes, std::function<void(CaptureToolbar::Layout)> apply, QWidget* parent = nullptr);
    void setItems(const CaptureToolbar::Layout& items, CaptureToolbar::Kind kind = CaptureToolbar::Kind::Screenshot);
    void showPreview();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    class ToolGrid;
    QColor accentColor() const;
    void dragTool(CaptureToolbar::Item item, QPoint global, bool finished);
    void fitPreview();
    void updateActions();

    ThemeManager& themes_;
    std::function<void(CaptureToolbar::Layout)> apply_;
    CaptureToolbar::Kind kind_ = CaptureToolbar::Kind::Screenshot;
    CaptureToolbar::Layout items_;
    QDialog* previewDialog_;
    QHBoxLayout* preview_;
    ToolGrid* visible_;
    ToolGrid* hidden_;
    QPushButton* hideTool_;
    QPushButton* showTool_;
};
