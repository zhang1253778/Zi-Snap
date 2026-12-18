#pragma once

#include "text/translation_service.h"

#include <QWidget>

#include <functional>

class QCheckBox;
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
    QuickTranslationPage(ThemeManager& themes, std::function<void()> openSettings,
                         std::function<void(bool)> onAutoNewSessionChanged, QWidget* parent);
    void focusInput();
    void setInput(const QString& text);

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Bubble { QLabel* text; QPushButton* copy; };

    void clearSession();
    void refreshOptions();
    void saveLanguages();
    void submit();
    Bubble appendBubble(const QString& text, bool original);
    void updateSend();
    void scrollToEnd();

    ThemeManager& themes_;
    TranslationService translation_;
    std::function<void(bool)> onAutoNewSessionChanged_;
    QComboBox* source_;
    QComboBox* target_;
    QPushButton* swap_;
    QCheckBox* autoNewSession_;
    QPushButton* newSession_;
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
