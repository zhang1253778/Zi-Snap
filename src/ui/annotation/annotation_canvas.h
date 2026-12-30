#pragma once

#include "actions/capture_toolbar.h"
#include "annotation/annotation_document.h"
#include "config/capture_preferences.h"

#include <QCursor>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QTransform>

class ColorPopover;
class FloatingTip;
class NestedPropPopover;
class PropSlider;
class ToolPickerPopover;
class QAction;
class QActionGroup;
class QBoxLayout;
class QButtonGroup;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QSpinBox;
class QToolButton;
class QWidget;

class AnnotationCanvas final : public QObject
{
    Q_OBJECT

public:
    AnnotationCanvas(QWidget& surface, const QImage& baseImage, AnnotationDocument& document,
                     QFrame& options, bool screenshotTools = false,
                     const CapturePreferences::InitialToolDefaults* initialDefaults = nullptr);
    ~AnnotationCanvas() override;

    void addToolButtons(QBoxLayout& toolbar, Qt::ToolButtonStyle style = Qt::ToolButtonTextOnly,
                        const CaptureToolbar::Layout* customLayout = nullptr,
                        bool enablePopovers = false);
    QToolButton* addFloatingToolButton(QBoxLayout& toolbar, CaptureToolbar::Item item, bool enablePopovers = true);
    QAction* drawingAction(AnnotationTool tool) const { return actions_.value(tool); }
    QAction* undoAction() const { return undoAction_; }
    void setViewport(QRectF imageBounds, QRectF viewport, QRectF clip);
    void fitOptions(int availableWidth);
    void resetDefaults(const CapturePreferences::InitialToolDefaults* initialDefaults = nullptr);
    void setTool(std::optional<AnnotationTool> tool);
    std::optional<AnnotationTool> tool() const { return tool_; }
    bool hasOptions() const { return tool_.has_value() || selected_.size() > 1 || styleTarget().has_value(); }
    bool dismissPopovers();
    void setPopoversBorderless(bool borderless);
    bool canUndo() const { return document_.canUndo(); }
    bool dragging() const { return marquee_ || laserDrawing_ || document_.dragging(); }
    bool editingText() const { return editingIndex_ || document_.editingText(); }
    bool sizeControlHasFocus() const;
    QCursor cursor() const;
    std::optional<Qt::CursorShape> hoverLink(QPointF position);
    void clearLinkHint();
    void updateTextHover(std::optional<QPointF> position);

    bool press(QPointF position);
    bool pressExisting(QPointF position, bool additive, bool allowMarquee);
    std::optional<Qt::CursorShape> existingCursor(QPointF position) const;
    bool editTextAt(QPointF position);
    bool nudgeSelected(QPointF delta);
    bool deleteSelected();
    bool changeGroup(bool grouped);
    bool deselect();
    bool move(QPointF position, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    bool release(QPointF position, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    bool handleMouseEvent(QEvent* event);
    void finishText(bool commit = true);
    bool undo();
    bool redo();
    void clear();

    void paint(QPainter& painter) const;
    QImage render(QRectF region) const { return document_.render(baseImage_, viewToDocument_.mapRect(region)); }

signals:
    void changed();
    void toolChanged();
    void mosaicSamplingRequested();
    void selectionChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Grip {
        Qt::Edges edges;
        std::optional<bool> arrowEnd;
        bool rotate = false;
        bool isHandle() const { return edges || arrowEnd.has_value() || rotate; }
    };
    static bool supportsStyleEditing(AnnotationTool tool);
    Grip gripAt(QPointF position) const;
    QPolygonF groupOutline() const;
    QPointF rotationHandle(const QPolygonF& viewOutline) const;
    void selectMembers(const QList<qsizetype>& indices);
    std::optional<qsizetype> styleTarget() const;
    std::optional<qsizetype> textStrokeTarget() const;
    bool editingFreshMark() const;
    void syncOptions();
    void syncSizeControls(AnnotationTool tool, int size);
    void syncWatermark();
    void applyWatermark();
    NestedPropPopover* ensureNestedPopover();
    void rebuildToolForms();
    QToolButton* addFormButton(QHBoxLayout& row, const char* objectName, wchar_t glyph, const QString& tip,
                               bool active, std::function<void(QToolButton*)> onClick);
    void buildShapeForms(QHBoxLayout& row);
    void buildArrowForms(QHBoxLayout& row);
    void buildLineForms(QHBoxLayout& row);
    void buildPenForms(QHBoxLayout& row);
    void buildTextForms(QHBoxLayout& row);
    void buildNumberForms(QHBoxLayout& row);
    void buildMosaicForms(QHBoxLayout& row);
    void updateTextStrokeButton();
    QColor currentColor() const;
    void applyColor(const QColor& color);
    void updateColorButtons();
    void openTextEditor(QPointF position, const CaptureAnnotation& style, int size);
    void syncTextEditorAppearance();
    void updateTextEditorWidth();
    void updateTextEditorStyle(const QColor& color, int pixelSize, bool bold, bool italic);
    void paintSelection(QPainter& painter) const;
    void buildControls();
    void ensureOptionsBuilt();
    void buildToolActions();
    void buildColorControls(QWidget* optionsHost);
    void buildSizeControls(QWidget* optionsHost);
    void buildWatermarkControls(QWidget* optionsHost);
    void handleSizeChanged(int value);
    QRect popoverWorkArea() const;
    void refresh();

    QWidget& surface_;
    const QImage& baseImage_;
    QFrame* annotationOptions_;
    QBoxLayout* annotationOptionsLayout_ = nullptr;
    QWidget* formControls_ = nullptr;
    QToolButton* textStrokeButton_ = nullptr;
    QWidget* laserColors_ = nullptr;
    QButtonGroup* laserColorButtons_ = nullptr;
    QToolButton* colorButton_ = nullptr;
    QWidget* annotationSizeControls_ = nullptr;
    QSpinBox* annotationSize_ = nullptr;
    PropSlider* sizeSlider_ = nullptr;
    QToolButton* groupButton_ = nullptr;
    QLineEdit* textEditor_ = nullptr;
    QString textPreedit_;
    QWidget* watermarkOptions_ = nullptr;
    PropSlider* watermarkOpacity_ = nullptr;
    QLineEdit* watermarkText_ = nullptr;
    QSpinBox* watermarkAngle_ = nullptr;
    bool optionsBuilt_ = false;
    QColor watermarkColor_ = defaultAnnotationColor;
    QPointer<ColorPopover> colorPopover_;
    QPointer<NestedPropPopover> nestedPopover_;
    QPointer<ToolPickerPopover> toolPicker_;
    QPointer<FloatingTip> buttonTip_;
    bool popoversBorderless_ = false;
    LaserTrail laserTrail_;
    QTimer laserTimer_;
    bool laserDrawing_ = false;
    QActionGroup* drawingTools_;
    QHash<AnnotationTool, QAction*> actions_;
    QAction* undoAction_;
    std::optional<AnnotationTool> tool_;
    AnnotationDocument& document_;
    bool screenshotTools_;
    struct LinkHint {
        QPointF position;
        std::optional<qsizetype> remove;
        bool operator==(const LinkHint&) const = default;
    };
    std::optional<LinkHint> linkHint_;
    std::optional<qsizetype> hoveredText_;
    QList<qsizetype> selected_;
    bool selectionIsFresh_ = false;
    std::optional<qsizetype> recentStyleTarget_;
    std::optional<qsizetype> editingIndex_;
    QPolygonF groupOutline_;
    struct EditDrag { QPointF start; Grip grip; QPolygonF outline; };
    std::optional<EditDrag> editDrag_;
    struct Marquee { QPointF start; QPointF end; bool additive; };
    std::optional<Marquee> marquee_;
    QRectF clip_;
    QTransform documentToView_;
    QTransform viewToDocument_;
};
