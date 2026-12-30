#pragma once

#include "annotation/annotation_document.h"
#include "config/capture_preferences.h"
#include "platform/screen_capture.h"
#include "vision/qrcode_service.h"

#include <QColor>
#include <QFutureWatcher>
#include <QImage>
#include <QList>
#include <QPointer>
#include <QPolygonF>
#include <QTimer>
#include <QTransform>
#include <QWidget>

#include <functional>
#include <optional>
#include <utility>

class QScreen;
class QAction;
class QFrame;
class QHBoxLayout;
class QLabel;
class QToolButton;
class QPushButton;
class QSpinBox;
class QrResultCard;
class QFileDialog;
class QPropertyAnimation;
class ThemeManager;
class AnnotationCanvas;
class CaptureOcrView;
class CaptureTranslationView;
class ColorPopover;
class FloatingTip;
class NestedPropPopover;
class PixelMagnifier;
class PopoverBubble;
class PropSlider;
class ToolPickerPopover;
struct ExportContext;

enum class CaptureTool { Pin, Long, Record, Editor };

class RegionOverlay final : public QWidget
{
public:
    RegionOverlay(ThemeManager& themes, QScreen& screen, QImage image, QList<QRectF> windows,
                  const CapturePreferences& preferences, std::function<void()> finished,
                  ElementLookup findElement = {}, bool demo = false);
    ~RegionOverlay() override;
    void selectRegion(QRectF region);
    using ToolHandler = std::function<void(CaptureTool, QImage, QRectF)>;
    void enableTools(ToolHandler handler, std::function<void()> openTranslationSettings = {});
    void selectForTool(CaptureTool tool) { nextTool_ = tool; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    bool selectingNewRegion() const { return pressed_ && adjustmentStart_.isEmpty(); }
    QRectF dragSelection() const;
    QRectF windowAt(QPointF position) const;
    qsizetype windowIndexAt(QPointF position) const;
    QString selectionHint() const;
    void updateHover(QPointF position);
    void probeHoverElement();
    void applyHoverElement();
    QRect pixelBounds(QRectF selection) const;
    Qt::Edges edgesAt(QPointF position) const;
    void adjustSelection(QPointF position);
    void translateSelection(QPointF delta);
    QTransform pixelsToView() const;
    bool cancelAdjustment();
    void updateMagnifier();
    void confirmSelection();
    void buildSelectionInfo();
    void ensureSelectionInfo();
    void ensureToolbarBuilt();
    void addEnabledToolButtons();
    QrResultCard& ensureQrCard();
    ToolPickerPopover& ensureToolPicker();
    void updateShadowToggleTip();
    void openShadowColorPopover(bool hoverTriggered);
    void scheduleHideShadowColorPopover();
    bool dismissShadowColorPopover();
    void placeSelectionInfo();
    void setupCanvasAndPopovers();
    void setupToolbar();
    void setupShortcuts();
    QToolButton* addToolbarButton(CaptureToolbar::Item item, QAction* action = nullptr);
    void orderToolbar();
    void addToolbarChrome();
    QRect toolbarWorkArea() const;
    void moveToolbar(QPoint position, const QRect& workArea);
    void updateDemoAutoHide(bool hovered);
    void toggleToolbar();
    void hideToolbar();
    void placeToolbar();
    void placeAnnotationOptions(const QRect& workArea);
    void syncCanvasViewport();
    void invalidateQr();
    void scanQrSelection();
    void scanQrManually();
    void showQrResults(const QList<QrCodeResult>& results);
    void toggleQrCard(QPushButton* badge, const QrCodeResult& result);
    bool dismissQrCard();
    struct TextSelection {
        QRect view;
        QRect pixels;
        QTransform imageToView;
    };
    TextSelection textSelection() const;
    bool prepareTextLayer();
    void startOcr();
    bool dismissOcr();
    void startTranslation(const std::function<void()>& openSettings);
    bool dismissTranslation();
    void useTool(CaptureTool tool);
    QImage selectionImage() const;
    ExportContext exportContext() const;
    bool dismissTransientPopovers();
    void copySelection();
    void saveSelection();
    void writeSelection(const QString& path);

    ThemeManager& themes_;
    QImage screenImage_;
    AnnotationDocument annotations_;
    QList<QRectF> windows_;
    ElementLookup findElement_;
    std::function<void()> finished_;
    ToolHandler toolHandler_;
    std::function<void()> openTranslationSettings_;
    bool toolsEnabled_ = false;
    bool toolbarBuilt_ = false;
    bool enabledButtonsAdded_ = false;
    std::optional<CaptureTool> nextTool_;
    QTimer hoverTimer_;
    QFutureWatcher<QRectF> hoverProbe_;
    QPointF hoverPosition_;
    QPointF probePosition_;
    qsizetype hoverWindow_ = -1;
    qsizetype probeWindow_ = -1;
    QFrame* toolbar_;
    QHBoxLayout* toolbarLayout_;
    QHash<CaptureToolbar::Item, QWidget*> toolbarItems_;
    QFrame* annotationOptions_;
    QToolButton* collapseToolbar_ = nullptr;
    QToolButton* expandToolbar_ = nullptr;
    std::optional<QPoint> toolbarPosition_;
    bool toolbarCollapsed_ = false;
    QFrame* selectionInfo_ = nullptr;
    QLabel* selectionOrigin_ = nullptr;
    QLabel* selectionSize_ = nullptr;
    QToolButton* aspectLock_ = nullptr;
    QToolButton* cornerToggle_ = nullptr;
    QSpinBox* cornerSize_ = nullptr;
    PropSlider* cornerSlider_ = nullptr;
    QToolButton* shadowToggle_ = nullptr;
    ColorPopover* shadowColorPopover_ = nullptr;
    QTimer shadowPopoverHideTimer_;
    bool shadowPopoverHoverMode_ = false;
    CapturePreferences::ScreenshotShadow shadow_;
    AnnotationCanvas* canvas_;
    ToolPickerPopover* toolPicker_ = nullptr;
    FloatingTip* floatingTip_ = nullptr;
    PixelMagnifier* magnifier_ = nullptr;
    QrCodeService qrScanner_{this};
    QList<QPushButton*> qrBadges_;
    QPushButton* activeQrBadge_ = nullptr;
    QPolygonF activeQrCorners_;
    bool manualQrPending_ = false;
    QrResultCard* qrCard_ = nullptr;
    CaptureOcrView* ocr_ = nullptr;
    struct OcrCache { QRect pixels; TextRecognition result; std::optional<QString> draft; };
    std::optional<OcrCache> ocrCache_;
    CaptureTranslationView* translation_ = nullptr;
    CapturePreferences::ToolbarAlignment toolbarAlignment_;
    QPointer<QFileDialog> saveDialog_;
    CapturePreferences preferences_;
    int cornerRadius_ = 0;
    bool demo_;
    bool demoBoard_ = false;
    int demoBoardOpacity_ = 95;
    QToolButton* demoLaser_ = nullptr;
    QToolButton* demoThrough_ = nullptr;
    QToolButton* demoBoardButton_ = nullptr;
    QPointer<NestedPropPopover> demoBoardPopover_;
    QPropertyAnimation* demoEdgeAnim_ = nullptr;
    QPoint demoShownPos_;
    bool demoEdgeHidden_ = false;
    QPointF start_;
    QPointF end_;
    QRectF hovered_;
    QRectF confirmed_;
    QRectF adjustmentStart_;
    Qt::Edges activeEdges_;
    qreal wheelSteps_ = 0;
    bool pressed_ = false;
    bool dragging_ = false;
    quint64 perfRequest_ = 0;
    bool perfFirstPaintLogged_ = false;
    bool perfFirstPressLogged_ = false;
    bool perfToolbarLogged_ = false;
    bool perfToolbarPainted_ = false;
    bool perfFirstToolEffective_ = false;
};
