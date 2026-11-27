#pragma once

#include <QKeySequence>

#include <functional>
#include <memory>

class GlobalShortcut final
{
public:
    enum class Result { Applied, Unsupported, Unavailable };

    explicit GlobalShortcut(std::function<void()> activated);
    ~GlobalShortcut();

    Result setSequence(const QKeySequence& sequence);
    const QKeySequence& sequence() const { return sequence_; }

private:
    struct Native;
    std::unique_ptr<Native> native_;
    QKeySequence sequence_;
};
