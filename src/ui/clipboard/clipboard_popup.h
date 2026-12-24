#pragma once

#include "config/clipboard_history.h"

#include <QFrame>
#include <QPersistentModelIndex>
#include <QPointer>

#include <functional>
#include <optional>

class QFileDialog;
class HistoryPreviewPopup;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QShortcut;
class PopupMenu;
struct CapturePreferences;

class ClipboardPopup final : public QFrame
{
public:
    enum class CloseAction { ReleaseTarget, RestoreFocus, Paste };

    struct Actions
    {
        std::function<void(CloseAction, QString)> finished;
        std::function<void()> settings;
        std::function<void()> history;
        std::function<void(QString)> translate;
        std::function<void(QImage)> edit;
        std::function<bool(const CapturePreferences&)> applyPreferences;
        std::function<void()> prepareFocusHandoff;
        std::function<void()> discardPasteTarget;
    };

    ClipboardPopup(ClipboardHistory& history, Actions actions);
    void openAt(QPoint position);
    void dismiss();
    void dismissSilently();
    void dismissFromOutside();

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void refresh();
    void restore(bool paste);
    void restore(const ClipboardHistoryEntry& entry, bool paste);
    void closeWith(CloseAction action, QString path = {});
    void toggleFavorite();
    void togglePinned();
    void showMenu(QPoint position);
    void toggleQuickSettings(QPushButton& anchor);
    void applyQuickPreferences(const CapturePreferences& preferences);
    void applyTransparency(int transparency);
    void movePanelTo(QPoint topLeft, QPoint anchor);
    void removeEntry(const QString& path);

    ClipboardHistory& history_;
    Actions actions_;
    QList<ClipboardHistoryEntry> entries_;
    QLabel* title_;
    QLineEdit* search_;
    QListWidget* list_;
    QPushButton* fixed_;
    QLabel* status_;
    HistoryPreviewPopup* preview_;
    QPointer<QFileDialog> saveDialog_;
    QPointer<PopupMenu> quickMenu_;
    QPoint panelTopLeft_;
    std::optional<QPoint> dragOffset_;
    QPersistentModelIndex doubleClickedIndex_;
    CloseAction closeAction_ = CloseAction::ReleaseTarget;
    QString pastePath_;
    int hoveredRow_ = -1;
    bool imeComposing_ = false;
    QShortcut* escapeShortcut_ = nullptr;
};
