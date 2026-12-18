#pragma once

#include "config/capture_preferences.h"
#include "imaging/image_edit_document.h"

#include <QList>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QTimer>
#include <QWidget>

#include <optional>

class AnnotationCanvas;
class CaptureOcrView;
class NestedPropPopover;
class QFrame;
class QHBoxLayout;
class QToolButton;
class QWheelEvent;
class WorkspacePicture;

class PinnedImageWindow final : public QWidget
{
public:
    static void open(QImage image, QRectF screenRegion);

    PinnedImageWindow(ImageEditDocument document, QRectF screenRegion);
    ~PinnedImageWindow() override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool handlePictureEvent(QEvent* event);
    Qt::Edges pinEdgeAt(QPointF pos) const;
    bool handlePinPress(const QMouseEvent& mouse);
    void updatePinHoverCursor(QPointF position);
    bool handlePinDrag(const QMouseEvent& mouse);
    void showPinPill(const QString& text);
    template <typename Op>
    void transformPin(Op operation);
    void setPinEditing(bool editing, bool commit);
    void rebuildPinEditBar();
    void placePinEditBars();
    void togglePinOpacityPopover(bool open);
    bool dismissPinOpacityPopover();
    void setPinOpacityPercent(int percent);
    void startPinOcr();
    bool dismissPinOcr();
    void placePin(QPoint position, QRect work);
    void toggleThumbnail(QPoint anchor);
    int shadowMargin() const;
    void setPinShadow(bool enabled);
    void setPinFocus(bool enabled);
    void leavePinFocus();
    void setPinOnTop(bool enabled);
    void setCropZoomMode(bool crop);
    bool zoomPin(const QWheelEvent& wheel);
    void refreshPin();
    QImage renderedImage();
    void copy();
    void save();

    ImageEditDocument document_;
    WorkspacePicture* picture_;
    AnnotationCanvas* canvas_ = nullptr;
    QSize baseSize_;
#ifdef Q_OS_WIN
    std::optional<QPoint> dragOffset_;
#else
    QPoint dragOffset_;
#endif
    qreal zoom_ = 1;
    qreal cropZoom_ = 1;
    std::optional<QRect> thumbnailRestore_;
    bool cropZoomMode_ = false;
    bool opacityWheel_ = false;
    CapturePreferences::ScreenshotShadow pinShadow_;
    bool pinEditing_ = false;
    Qt::Edges pinResizeEdges_;
    QPoint pinResizeOrigin_;
    qreal pinResizeStartZoom_ = 1.0;
    QTimer pinStatusTimer_;
    QPointer<QFrame> pinEditBar_;
    QHBoxLayout* pinEditBarLayout_ = nullptr;
    CaptureToolbar::Layout pinEditLayout_;
    QPointer<QFrame> pinEditOptions_;
    QPointer<QToolButton> pinEditShadow_;
    QPointer<QToolButton> pinEditOpacity_;
    QPointer<NestedPropPopover> pinOpacityPopover_;
    std::optional<QPoint> pinEditBarPos_;
    QPointer<CaptureOcrView> pinOcr_;
    inline static PinnedImageWindow* focusedPin_ = nullptr;
    QList<QPointer<QWidget>> hiddenPins_;
};
