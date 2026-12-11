#pragma once

#include <QLabel>
#include <QRectF>
#include <QString>

class AnnotationCanvas;

class WorkspacePicture final : public QLabel
{
public:
    enum class PinHover { None, Lock, Shadow, Edit, Close };

    explicit WorkspacePicture(QWidget* parent = nullptr);

    AnnotationCanvas* canvas = nullptr;
    bool pinBorder = false;
    bool pinShadowEnabled = false;
    bool pinChromeVisible = false;
    bool pinLocked = false;
    PinHover pinHover = PinHover::None;
    QString pinPillText;

    static constexpr int kPinBtnSize = 32;
    static constexpr int kPinBtnInset = 10;
    static constexpr int kPinBtnGap = 8;

    QRectF pinLockRect() const { return QRectF(kPinBtnInset, kPinBtnInset, kPinBtnSize, kPinBtnSize); }
    QRectF pinCloseRect() const { return QRectF(width() - kPinBtnInset - kPinBtnSize, kPinBtnInset, kPinBtnSize, kPinBtnSize); }
    QRectF pinEditRect() const { return QRectF(width() - kPinBtnInset - kPinBtnSize * 2 - kPinBtnGap, kPinBtnInset, kPinBtnSize, kPinBtnSize); }
    QRectF pinShadowRect() const { return QRectF(width() - kPinBtnInset - kPinBtnSize * 3 - kPinBtnGap * 2, kPinBtnInset, kPinBtnSize, kPinBtnSize); }

    PinHover hitPinButton(QPointF pos) const;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void paintPinChrome(QPainter& painter) const;
};
