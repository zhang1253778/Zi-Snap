#pragma once

#include <QListWidget>
#include <QTimer>

#include <functional>

class ReorderableImageList final : public QListWidget
{
public:
    explicit ReorderableImageList(std::function<void(int, int)> move);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    int insertionAt(QPoint point) const;
    void updateInsertion();
    std::function<void(int, int)> move_;
    QPoint press_;
    QPoint pointer_;
    QTimer scroll_;
    int source_ = -1;
    int before_ = -1;
    bool dragging_ = false;
};
