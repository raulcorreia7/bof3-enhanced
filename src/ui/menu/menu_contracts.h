#pragma once

#include <functional>
#include <string_view>

namespace ui
{

class PageRegistry;
struct MenuContext;

// Narrow host callbacks used by menu pages and contributors without exposing OverlayState.
class IMenuHost
{
public:
    virtual ~IMenuHost() = default;

    virtual void Navigate(std::string_view page_id, std::string_view focus_row = {}) = 0;
    virtual void Back() = 0;
    virtual void Close() = 0;
    virtual void Toast(std::string_view message, bool error = false) = 0;
    virtual void Confirm(std::string_view text, std::function<void()> on_confirm) = 0;
    virtual void ApplySetting(std::string_view setting_id) = 0;
    virtual void MarkModified(std::string_view setting_id, bool modified) = 0;
    virtual void ShowRestartNotice(std::string_view setting_id) = 0;
    virtual void Search(std::string_view query) = 0;
};

// Pure extension contract for features and screens that contribute pages to a menu host.
class IMenuContributor
{
public:
    virtual ~IMenuContributor() = default;

    [[nodiscard]] virtual std::string_view ID() const noexcept = 0;
    virtual void Contribute(MenuContext& context, PageRegistry& registry) = 0;
};

} // namespace ui
