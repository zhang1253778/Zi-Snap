#pragma once

#include "config/capture_history.h"
#include "config/clipboard_history.h"

#include <QFutureWatcher>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include <array>
#include <functional>
#include <optional>

class HistoryPreviewPopup;
class QComboBox;
class QDateEdit;
class QGridLayout;
class QLabel;
class QLineEdit;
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

    static constexpr int kMaxThumbnailWorkers = 4;
    static constexpr int kMaxThumbnailCache = 160;
    struct ThumbnailWorker
    {
        QFutureWatcher<QImage>* watcher = nullptr;
        QPointer<Card> target;
        QString cacheKey;
        bool busy = false;
    };

    void refresh();
    void refreshTags();
    void arrangeCards();
    void loadThumbnail();
    void cacheThumbnail(const QString& key, const QImage& image);
    void startPreview(Card& card);
    void leavePreview(const Card& card);
    void clearPreview();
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
    HistoryPreviewPopup* preview_;
    QList<SavedCapture> indexed_;
    QList<SavedCapture> other_;
    QList<Entry> records_;
    QList<Card*> cards_;
    int columns_ = 0;
    QTimer layoutTimer_;
    QTimer searchTimer_;
    bool debounceSearch_ = false;
    std::array<ThumbnailWorker, kMaxThumbnailWorkers> thumbnailWorkers_{};
    QSet<const Card*> inFlightThumbnails_;
    QHash<QString, QImage> thumbnailCache_;
    QList<QString> thumbnailCacheOrder_;
    QFutureWatcher<QList<SavedCapture>> directoryScan_;
    bool rescanPending_ = false;
};
