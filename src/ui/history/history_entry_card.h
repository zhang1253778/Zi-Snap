#pragma once

#include "history/capture_history_page.h"

#include <QFrame>
#include <QImage>
#include <QPixmap>
#include <QSize>
#include <QString>

#include <functional>

class QHBoxLayout;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace HistoryMedia {

inline constexpr QSize kThumbnailLimit(246, 108);

QImage readForDisplay(CaptureOutputKind kind, const QString& path, QSize bounds, qreal dpr);
QImage readClipboardImage(const ClipboardHistoryEntry& entry, QSize bounds, qreal dpr, bool thumbnail = false);
void setThumbnailDecodeHookForTesting(std::function<void(const QString& path)> hook);
QString clipboardDetails(const ClipboardHistoryEntry& entry);
QLabel* secondaryLabel(const QString& text = {});

} // namespace HistoryMedia

class CaptureHistoryPage::Card final : public QFrame
{
public:
    Card(CaptureHistoryPage& page, Entry entry);

    const Entry& entry() const { return entry_; }
    bool hasThumbnail() const { return loaded_; }
    bool supportsThumbnail() const;
    void setThumbnail(const QImage& image);
    void releaseThumbnail();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    QToolButton* addButton(QHBoxLayout& controls, Action action, const QString& title, const char* object, wchar_t glyph);
    void addMediaActions(QVBoxLayout& layout);
    void setExcerpt(const QString& value);
    void fitThumbnail();

    CaptureHistoryPage& page_;
    Entry entry_;
    QString fileName_;
    QString fallback_;
    QLabel* image_;
    QLabel* name_ = nullptr;
    QPixmap thumb_;
    bool loaded_ = false;
};
