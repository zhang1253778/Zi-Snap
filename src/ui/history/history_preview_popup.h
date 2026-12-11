#pragma once

#include "config/capture_history.h"
#include "config/clipboard_history.h"

#include <QFrame>
#include <QPointer>
#include <QTimer>

#include <optional>

class QLabel;
class QPlainTextEdit;
class QWidget;

class HistoryPreviewPopup final : public QFrame
{
public:
    explicit HistoryPreviewPopup(QWidget* parent);

    void schedule(QWidget& anchor, SavedCapture media, std::optional<ClipboardHistoryEntry> clipboard);
    void cancelIfAnchor(const QWidget& anchor);
    void clear();

private:
    void load();
    void place(const QWidget& anchor, const QRect& area);

    QLabel* image_;
    QPlainTextEdit* text_;
    QTimer timer_;
    QPointer<QWidget> hovered_;
    SavedCapture media_;
    std::optional<ClipboardHistoryEntry> clipboard_;
    quint64 request_ = 0;
};

void showClipboardDetailsDialog(QWidget& parent, const ClipboardHistoryEntry& entry);
