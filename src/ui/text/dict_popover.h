#pragma once

#include "common/popover_bubble.h"
#include "text/translation_service.h"

#include <QString>

#include <memory>

class QLabel;
class QPushButton;

class DictPopover final : public PopoverBubble
{
    Q_OBJECT

public:
    explicit DictPopover(QWidget* parent = nullptr);

    void lookup(const QString& term, const QRect& anchor, const QRect& workArea);
    QString currentTerm() const { return term_; }

private:
    QLabel* wordLabel_;
    QLabel* meaningLabel_;
    QPushButton* copyButton_;
    std::unique_ptr<TranslationService> service_ = std::make_unique<TranslationService>();
    QString term_;
    QString meaning_;
};
