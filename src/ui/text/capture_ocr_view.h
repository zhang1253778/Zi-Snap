#pragma once

#include "platform/ocr_backend.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QTransform>
#include <QVariantAnimation>
#include <QWidget>

#include <compare>
#include <optional>

class DictPopover;
class FloatingTip;
class QFrame;
class QLabel;
class QPushButton;
class QTextEdit;
class QTimer;
class ThemeManager;

class CaptureOcrView final : public QWidget
{
    Q_OBJECT

public:
    CaptureOcrView(QWidget& overlay, ThemeManager& themes, QRect selection, QImage original,
                   QTransform imageToView, OcrEngine engine, const TextRecognition* cached = nullptr,
                   const std::optional<QString>& draft = {});
    bool copyText() const;
    std::optional<QString> draft() const;

signals:
    void recognitionReady(const TextRecognition& result);
    void finishRequested();
    void dismissRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    struct TextPoint {
        qsizetype block;
        int offset;
        auto operator<=>(const TextPoint&) const = default;
    };
    QTextEdit* makeEditor(const QString& text, const char* name, bool editable = false);
    bool placeParagraphs(const QList<OcrTextBlock>& paragraphs);
    TextPoint textPoint(QPoint global) const;
    void selectText(TextPoint from, TextPoint to);
    QString selectedText() const;
    void syncCopyAction();
    void showResult(const TextRecognition& result, const std::optional<QString>& draft = {});
    bool showingReflow() const;
    void setReflow(bool enabled);
    void placeControls();
    void setComparing(bool enabled);
    void showCopyFeedback(bool selectionOnly);
    void refreshCopyIcon();

    ThemeManager& themes_;
    QRect selection_;
    QImage original_;
    QTransform imageToView_;
    QWidget* result_;
    QFrame* controls_;
    QLabel* status_;
    QPushButton* mode_;
    QPushButton* compare_;
    QPushButton* copy_;
    QFutureWatcher<TextRecognition> recognition_;
    QVariantAnimation scanning_;
    QList<QTextEdit*> editors_;
    QTextEdit* reflow_ = nullptr;
    QPointer<QWidget> preview_;
    QPointer<DictPopover> dictPopover_;
    QPointer<FloatingTip> copyTip_;
    QTimer* copyResetTimer_ = nullptr;
    bool copyConfirmed_ = false;
    std::optional<TextPoint> dragStart_;
    bool syncingSelection_ = false;
    QString text_;
};
