#pragma once

#include "vision/qrcode_service.h"

#include <QFrame>

#include <optional>

class QComboBox;
class QPainterPath;
class QPushButton;

class QrResultCard final : public QFrame
{
public:
    enum class Presentation { Inline, Bubble };

    explicit QrResultCard(QWidget* parent, Presentation presentation = Presentation::Inline);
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
    void selectResult(int index);
    void placeAt(const QRect& anchor);
    void refreshIcons();
    QPainterPath bubblePath() const;

    Presentation presentation_;
    QList<QrCodeResult> results_;
    QComboBox* selector_;
    TextView* text_;
    QPushButton* copy_;
    QPushButton* open_;
    std::optional<QPointF> linkPress_;
    int tipX_ = 0;
    bool tipBelow_ = true;
};
