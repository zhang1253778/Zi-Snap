#pragma once

#include <functional>
#include <memory>

class QIcon;
class QMenu;

class MacMenuBarIcon final
{
public:
    MacMenuBarIcon(const QIcon& icon, QMenu& menu, std::function<void()> capture);
    ~MacMenuBarIcon();

    bool isAvailable() const;

private:
    struct Native;
    std::unique_ptr<Native> native_;
};
