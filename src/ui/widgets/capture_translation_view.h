#pragma once

#include "text/translation_service.h"

#include <QScrollArea>
#include <QPointer>
#include <QTransform>

#include <memory>
#include <optional>

class QComboBox;
class DictPopover;
class FloatingTip;
class QLabel;
class QPushButton;
class QTimer;
class ThemeManager;

class CaptureTranslationView final : public QScrollArea
{
public:
    CaptureTranslationView(QWidget& overlay, ThemeManager& themes, QRect selection, QImage image, QRect region,
                           QTransform imageToView, OcrEngine engine, std::function<void()> openSettings);
    ~CaptureTranslationView() override;
    void start();
    void dismiss();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void showResult(TranslationService::ScreenshotResult result);
    void placeControls();
    void refreshCopyIcon();

    ThemeManager& themes_;
    QRect selection_;
    QImage image_;
    QRect region_;
    QTransform imageToView_;
    OcrEngine engine_;
    std::unique_ptr<TranslationService> service_;
    std::optional<TextRecognition> recognition_;
    QPointer<QFrame> controls_;
    QLabel* status_;
    QPushButton* settings_;
    QPushButton* retry_;
    QPushButton* compare_;
    QPushButton* copy_;
    QComboBox* sourceLanguage_;
    QPointer<DictPopover> dictPopover_;
    QPointer<FloatingTip> copyTip_;
    QTimer* copyResetTimer_ = nullptr;
    bool copyConfirmed_ = false;
    QString text_;
};
