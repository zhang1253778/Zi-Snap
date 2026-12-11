#pragma once

#include "text/translation_service.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class ThemeManager;
class QVBoxLayout;

class QuickTranslationPage final : public QWidget
{
public:
    QuickTranslationPage(ThemeManager& themes, std::function<void()> openSettings, QWidget* parent);
    void focusInput();

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Bubble { QLabel* text; QPushButton* copy; };

    void refreshOptions();
    void saveLanguages();
    void submit();
    Bubble appendBubble(const QString& text, bool original);
    void updateSend();
    void scrollToEnd();

    ThemeManager& themes_;
    TranslationService translation_;
    QComboBox* source_;
    QComboBox* target_;
    QPushButton* swap_;
    QScrollArea* scroll_;
    QStackedWidget* content_;
    QVBoxLayout* messages_;
    QPlainTextEdit* input_;
    QLabel* provider_;
    QLabel* inputStatus_;
    QPushButton* send_;
    QList<QLabel*> bubbles_;
    bool busy_ = false;
};
