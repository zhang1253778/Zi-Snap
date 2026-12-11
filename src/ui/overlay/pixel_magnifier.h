#pragma once

#include <QImage>
#include <QTimer>
#include <QWidget>

class PixelMagnifier final : public QWidget
{
public:
    PixelMagnifier(QWidget& parent, const QImage& image);
    void sampleAt(QPointF cursor, QPointF focus);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString colorText() const;
    void describeSample();

    const QImage image_;
    QTimer copied_;
    QPoint pixel_;
    QString shortcutHint_;
    bool rgb_ = false;
};
