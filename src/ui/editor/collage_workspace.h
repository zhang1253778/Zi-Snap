#pragma once

#include "annotation/annotation_document.h"
#include "imaging/collage_document.h"

#include <QFutureWatcher>
#include <QWidget>

class AnnotationCanvas;
class PropSlider;
class QButtonGroup;
class QFrame;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QVBoxLayout;
class SettingsColorButton;

class CollageWorkspace final : public QWidget
{
    Q_OBJECT

public:
    explicit CollageWorkspace(QWidget* parent = nullptr);
    bool hasImages() const { return !document_.layers().isEmpty(); }
    void addImage(QImage image, const QString& name = QStringLiteral("导入图片"));
    QImage renderedImage() const;
    AnnotationDocument& annotations() { return annotations_; }
    void showStatus(const QString& text);
    void undo();
    void redo();

signals:
    void copyRequested();
    void saveRequested();
    void closeRequested();

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    class Canvas;
    QFrame* buildTopToolbar(QPushButton*& toggleLayers);
    QFrame* buildLayersPanel();
    QFrame* buildBottomToolbar();
    void buildInspector(QVBoxLayout& panelLayout);
    void connectWorkspaceSignals();
    void chooseFiles();
    void importFiles(const QStringList& files, std::optional<QPointF> position = {}, std::optional<quint64> target = {});
    void finishImport();
    void refreshLayers();
    void select(QSet<quint64> ids);
    void moveSelection(int step);
    void moveLayer(int from, int to);
    void splitSelection();
    void deleteSelection();
    void applyProperty(QSpinBox* box);
    void applyLayerGeometry();
    void refreshControls();

    CollageDocument document_;
    AnnotationDocument annotations_;
    Canvas* canvas_;
    QFrame* annotationOptions_ = nullptr;
    AnnotationCanvas* annotationCanvas_ = nullptr;
    QListWidget* layers_;
    QButtonGroup* layouts_;
    QButtonGroup* swatches_;
    QLabel* layoutHeading_;
    QPushButton* add_;
    QPushButton* raise_;
    QPushButton* lower_;
    QPushButton* remove_;
    QPushButton* split_ = nullptr;
    QPushButton* lockLayout_ = nullptr;
    SettingsColorButton* background_;
    QPushButton* copy_;
    QPushButton* save_;
    QPushButton* undo_;
    QPushButton* redo_;
    QLabel* status_;
    QSpinBox* width_;
    QSpinBox* height_;
    QSpinBox* margin_;
    QSpinBox* gap_;
    QSpinBox* radius_;
    QSpinBox* gridRows_ = nullptr;
    QSpinBox* gridCols_ = nullptr;
    QWidget* gridDimsWrap_ = nullptr;
    PropSlider* marginSlider_;
    PropSlider* gapSlider_;
    PropSlider* radiusSlider_;
    QSpinBox* x_;
    QSpinBox* y_;
    QSpinBox* layerWidth_;
    QSet<quint64> selected_;
    std::optional<QPointF> importPosition_;
    std::optional<quint64> importTarget_;
    QFutureWatcher<QList<CollageDocument::Asset>> importer_;
    qsizetype attemptedCount_ = 0;
};
