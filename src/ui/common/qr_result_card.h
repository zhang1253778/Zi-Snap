#pragma once

#include "vision/qrcode_service.h"

#include <QFrame>

#include <optional>

class QPainterPath;
class QPushButton;

class QrResultCard final : public QFrame
{
public:
    explicit QrResultCard(QWidget* parent);
    void setResults(const QList<QrCodeResult>& results);
    void showAt(const QRect& anchor, const QrCodeResult& result);
    void showStatusAt(const QRect& anchor, const QString& status);
    bool copyContent(bool allowSelection = false) const;

protected:
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    class TextView;
    void openLink() const;
    void trackLinkGesture(QEvent* event);
    void placeAt(const QRect& anchor);
    void refreshIcons();
    QPainterPath bubblePath() const;

    QList<QrCodeResult> results_;
    TextView* text_;
    QPushButton* copy_;
    QPushButton* open_;
    std::optional<QPointF> linkPress_;
    int tipX_ = 0;
    bool tipBelow_ = true;
};
