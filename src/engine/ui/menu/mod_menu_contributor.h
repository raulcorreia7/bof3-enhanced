#pragma once

#include "engine/ui/menu/ui_registry.h"

#include <string_view>

namespace ui
{
struct OverlayState;

/// Translates manifest and Luau menu declarations for installed mods into registry pages,
/// searchable entries and contributions on allowed player pages.
class ModMenuContributor final : public IMenuContributor
{
public:
    explicit ModMenuContributor(OverlayState& overlay) noexcept : m_overlay(&overlay) {}

    [[nodiscard]] std::string_view ID() const noexcept override { return "mods"; }

    void Contribute(MenuContext& context, PageRegistry& registry) override;

private:
    OverlayState* m_overlay;
};

} // namespace ui
