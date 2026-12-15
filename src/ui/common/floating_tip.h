#pragma once

#include <QHash>
#include <QPointer>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <functional>

class FloatingTip final : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kDefaultDelayMs = 450;
    static constexpr int kGap = 6;
    static constexpr int kRadius = 6;

    static QPoint computePosition(const QRect& workArea, const QRect& anchor,
                                  const QSize& tipSize, int gap = kGap);

    explicit FloatingTip(QWidget* ownerWindow = nullptr);

    void setDelayMs(int delayMs);
    void setSuppressed(std::function<bool()> suppressed);

    void bind(QWidget* target, const QString& text);
    void bind(QWidget* target, std::function<QString()> textProvider);
    void unbind(QWidget* target);

    void showAbove(QWidget* anchor, const QString& text);
    void showAt(QWidget* owner, QPoint globalAnchor, const QString& text);
    void hideFor(QWidget* owner = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void scheduleShow(QWidget* owner, const QRect& globalRect, const QString& text);
    void showNow();
    QSize measureSize(const QString& text) const;

    QTimer delayTimer_;
    QHash<QWidget*, std::function<QString()>> bindings_;
    std::function<bool()> suppressed_;
    QPointer<QWidget> activeOwner_;
    QRect anchorRect_;
    QString text_;
    int delayMs_ = kDefaultDelayMs;
};
