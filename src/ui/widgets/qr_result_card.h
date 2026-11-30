#pragma once

#include "vision/qrcode_service.h"

#include <QFrame>

class QComboBox;
class QPlainTextEdit;
class QPushButton;

class QrResultCard final : public QFrame
{
public:
    explicit QrResultCard(QWidget* parent);
    void setResults(const QList<QrCodeResult>& results);

private:
    void selectResult(int index);

    QList<QrCodeResult> results_;
    QComboBox* selector_;
    QPlainTextEdit* text_;
    QPushButton* open_;
};
