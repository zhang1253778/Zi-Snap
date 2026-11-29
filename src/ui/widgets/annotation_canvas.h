#pragma once

#include "annotation/annotation_document.h"

#include <QObject>
#include <QTransform>

class QAction;
class QActionGroup;
class QBoxLayout;
class QFrame;
class QLabel;
class QLineEdit;
class QSpinBox;
class QToolButton;
class QWidget;
class ThemeManager;

class AnnotationCanvas final : public QObject
{
    Q_OBJECT

public:
    AnnotationCanvas(QWidget& surface, const QImage& baseImage, QBoxLayout& toolbar, QFrame& options,
                     ThemeManager* themes = nullptr);

    void setViewport(QRectF imageBounds, QRectF viewport, QRectF clip);
    void fitOptions(int availableWidth);
    void setTool(std::optional<AnnotationTool> tool);
    std::optional<AnnotationTool> tool() const { return tool_; }
    bool canUndo() const { return document_.canUndo(); }
    bool dragging() const { return document_.dragging(); }
    bool editingText() const { return document_.editingText(); }
    bool sizeControlHasFocus() const;
    Qt::CursorShape cursor() const;

    bool press(QPointF position);
    bool move(QPointF position);
    bool release(QPointF position);
    void finishText(bool commit = true);
    bool undo();
    void clear();

    void paint(QPainter& painter) const;
    QImage render() const { return document_.render(baseImage_); }
    QImage render(QRectF region) const { return document_.render(baseImage_, viewToDocument_.mapRect(region)); }

signals:
    void changed();
    void toolChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildControls(QBoxLayout& toolbar, ThemeManager* themes);
    void showAnnotationStyles();
    void refresh();

    QWidget& surface_;
    const QImage& baseImage_;
    QFrame* annotationOptions_;
    QBoxLayout* annotationOptionsLayout_;
    QWidget* annotationColors_;
    QWidget* annotationSizeControls_;
    QLabel* sizeLabel_;
    QSpinBox* annotationSize_;
    QToolButton* annotationStyleButton_;
    QLineEdit* textEditor_;
    QActionGroup* drawingTools_;
    QAction* undoAction_ = nullptr;
    std::optional<AnnotationTool> tool_;
    AnnotationDocument document_;
    QRectF clip_;
    QTransform documentToView_;
    QTransform viewToDocument_;
};
