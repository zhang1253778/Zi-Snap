#pragma once

#include <QString>
#include <QWidget>

class QLabel;

class PropSlider final : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kDefaultSliderWidth = 100;
    static constexpr int kDefaultHeight = 28;
    static constexpr int kValueWidth = 28;
    static constexpr int kValueGap = 8;

    PropSlider(int minimum, int maximum, int value, QWidget* parent = nullptr,
               bool showValue = true, const QString& suffix = {});

    int minimum() const { return minimum_; }
    int maximum() const { return maximum_; }
    int value() const { return value_; }
    int step() const { return step_; }

    void setRange(int minimum, int maximum);
    void setValue(int value);
    void setStep(int step);
    void setSliderWidth(int width);
    void setUseToolbarTheme(bool useToolbar);
    void setShowFill(bool showFill);

signals:
    void valueChanged(int value);
    void sliderMoved(int value);

private:
    class Track;
    void syncValueLabel();
    void applyValue(int next, bool fromUser);

    Track* track_;
    QLabel* valueLabel_ = nullptr;
    QString suffix_;
    int minimum_;
    int maximum_;
    int value_;
    int step_ = 1;
    bool useToolbarTheme_ = true;
    bool showFill_ = true;
};
