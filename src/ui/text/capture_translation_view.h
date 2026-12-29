#pragma once

#include "text/translation_service.h"

#include <QScrollArea>
#include <QPointer>
#include <QTransform>

#include <memory>
#include <optional>

namespace CaptureTextHelpers { class BusySpinner; class CopyFeedback; class ScanOverlay; }
class QComboBox;
class DictPopover;
class QLabel;
class QPushButton;
class ThemeManager;

class CaptureTranslationView final : public QScrollArea
{
public:
    CaptureTranslationView(QWidget& overlay, ThemeManager& themes, QRect selection, QImage image, QRect region,
                           QTransform imageToView, OcrEngine engine, std::function<void()> openSettings,
                           const TextRecognition* cached = nullptr);
    ~CaptureTranslationView() override;
    void start();
    void clearSelection();
    void dismiss();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setBusy(bool active);
    void showResult(TranslationService::ScreenshotResult result);
    void placeControls();

    ThemeManager& themes_;
    QRect selection_;
    QImage image_;
    QRect region_;
    QTransform imageToView_;
    OcrEngine engine_;
    std::unique_ptr<TranslationService> service_;
    std::optional<TextRecognition> recognition_;
    QPointer<CaptureTextHelpers::ScanOverlay> busyOverlay_;
    QPointer<QFrame> controls_;
    CaptureTextHelpers::BusySpinner* spinner_ = nullptr;
    QLabel* status_;
    QPushButton* settings_;
    QPushButton* retry_;
    QPushButton* compare_;
    QPushButton* copy_;
    QComboBox* sourceLanguage_;
    QPointer<DictPopover> dictPopover_;
    CaptureTextHelpers::CopyFeedback* copyFeedback_ = nullptr;
    QString text_;
};
