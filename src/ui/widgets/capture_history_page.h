#pragma once

#include "config/capture_history.h"
#include "config/clipboard_history.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <optional>

class QComboBox;
class QDateEdit;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class ThemeManager;

class CaptureHistoryPage final : public QWidget
{
public:
    enum class Category { All, Screenshot, Recording, Other, Clipboard };
    CaptureHistoryPage(ThemeManager& themes, ClipboardHistory& clipboard, Category category, QWidget* parent = nullptr);
    void reload();
    void openOutputDirectory(QWidget& anchor);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    class Card;
    struct Entry
    {
        SavedCapture media;
        std::optional<ClipboardHistoryEntry> clipboard;
        bool operator==(const Entry&) const = default;
    };
    enum class Action { Copy, Pin, Open, Folder, Remove, Preview };

    void refresh();
    void refreshTags();
    void arrangeCards();
    void loadThumbnail();
    void startPreview(Card& card);
    void clearPreview();
    void loadPreview();
    void placePreview(const Card& card, const QRect& area);
    void showClipboardDetails(const ClipboardHistoryEntry& entry);
    void runAction(const Entry& entry, Action action, QWidget& anchor);
    void openDirectory(const QString& path);
    void openDirectories(QStringList directories, QWidget& anchor);
    void confirmRemoval(const QString& question, std::function<bool()> remove);
    void clearHistory();

    ThemeManager& themes_;
    ClipboardHistory& clipboard_;
    const Category category_;
    QLineEdit* fileName_;
    QComboBox* time_;
    QComboBox* tagFilter_;
    QDateEdit* from_;
    QDateEdit* through_;
    QStackedWidget* body_;
    QScrollArea* scroll_;
    QGridLayout* grid_;
    QLabel* empty_;
    QLabel* status_;
    QPushButton* clear_;
    QFrame* preview_;
    QLabel* previewImage_;
    QPlainTextEdit* previewText_;
    QList<SavedCapture> indexed_;
    QList<SavedCapture> other_;
    QList<Entry> records_;
    QList<Card*> cards_;
    int columns_ = 0;
    QTimer layoutTimer_;
    QTimer previewTimer_;
    QFutureWatcher<QImage> thumbnail_;
    QFutureWatcher<QList<SavedCapture>> directoryScan_;
    QPointer<Card> thumbnailTarget_;
    QPointer<Card> hovered_;
    quint64 previewRequest_ = 0;
    bool loadingThumbnail_ = false;
    bool rescanPending_ = false;
};
