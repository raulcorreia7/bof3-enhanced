#pragma once

#include "ui/menu/ui_registry.h"

#include <string_view>

namespace runtime
{
}

namespace runtime
{
struct OverlayState;
} // namespace runtime

namespace ui
{

/// Translates manifest and Luau menu declarations for installed mods into registry pages,
/// searchable entries and contributions on allowed player pages.
class ModMenuContributor final : public IMenuContributor
{
public:
    explicit ModMenuContributor(runtime::OverlayState& overlay) noexcept : m_overlay(&overlay) {}

    [[nodiscard]] std::string_view ID() const noexcept override { return "mods"; }

    void Contribute(MenuContext& context, PageRegistry& registry) override;

private:
    runtime::OverlayState* m_overlay;
};

} // namespace engine::ui
