#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QRectF>
#include <QSet>
#include <QString>

#include <array>
#include <optional>

class QPainter;

class CollageDocument
{
public:
    enum class Layout { Free, Grid, Horizontal, Vertical };
    struct LayoutOption { Layout id; QString name; };
    struct Asset {
        QString name;
        QImage image;
        bool operator==(const Asset&) const = default;
    };
    struct Layer {
        quint64 id;
        Asset asset;
        QRectF bounds;
        bool operator==(const Layer&) const = default;
    };
    struct Properties {
        QSize size{0, 0}; // Zero lets that axis follow the content.
        int margin = 24;
        int gap = 12;
        int radius = 0;
        int gridRows = 0; // Zero lets rows compute automatically.
        int gridCols = 0; // Zero lets columns compute automatically.
        bool layoutLocked = false;
        QColor background = Qt::white;
        bool operator==(const Properties&) const = default;
    };

    static constexpr int kDefaultHistoryLimit = 50;
    static constexpr qint64 kDefaultHistoryMemoryBudget = 384LL * 1024 * 1024;
    static constexpr qint64 kMaxRenderPixels = 70'000'000;

    static const std::array<LayoutOption, 4>& layouts();
    const Properties& properties() const { return state_.properties; }
    Layout layout() const { return state_.layout; }
    const QList<Layer>& layers() const { return state_.layers; }
    const Layer& layer(quint64 id) const;
    std::optional<quint64> layerAt(QPointF point) const;
    QSet<quint64> layersIn(QRectF area) const;
    QRect canvasRect() const;

    quint64 add(QList<Asset> images, std::optional<QPointF> drop = {});
    bool replace(quint64 id, Asset image);
    std::optional<quint64> splitLayer(quint64 id, bool horizontal);
    void remove(const QSet<quint64>& ids);
    void setLayout(Layout layout, const QSet<quint64>& selection = {});
    void setProperties(const Properties& properties);
    void setLayerBounds(quint64 id, QRectF bounds);
    void reorder(const QList<quint64>& order);
    void beginMove();
    void previewMove(const QSet<quint64>& selection, QPointF delta);
    void finishMove();
    bool canUndo() const { return !undo_.isEmpty(); }
    bool canRedo() const { return !redo_.isEmpty(); }
    qsizetype historyCount() const { return undo_.size(); }
    qint64 historyBytes() const;
    void setHistoryMemoryBudget(qint64 bytes);
    bool undo();
    bool redo();

    void paint(QPainter& painter) const;
    QImage render() const;
    const QImage& annotationBase() const { return annotationBase_; }
    void prepareAnnotationBase();

private:
    struct State {
        QList<Layer> layers; // Frontmost first, and in reading order for arranged layouts.
        Properties properties;
        Layout layout = Layout::Grid;
        bool operator==(const State&) const = default;
    };

    void arrange(Layout layout, const QSet<quint64>& selection = {});
    QRectF fitInCanvas(QRectF bounds) const;
    void remember(State before);
    void trimHistory();

    State state_;
    QImage annotationBase_;
    QList<State> undo_;
    QList<State> redo_;
    std::optional<State> beforeMove_;
    qint64 historyMemoryBudget_ = kDefaultHistoryMemoryBudget;
    quint64 nextId_ = 1;
};
