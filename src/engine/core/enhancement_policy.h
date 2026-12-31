#pragma once

namespace core
{

struct EnhancementPolicy
{
    bool vanilla = false;
    bool assists_locked = false;
    bool allow_mods = true;
    bool allow_rmlui_overlay = true;
    bool allow_visual_enhancements = true;

    [[nodiscard]] static constexpr EnhancementPolicy FromVanilla(bool vanilla,
                                                                 bool hardcore = false) noexcept
    {
        return EnhancementPolicy{
            .vanilla = vanilla,
            .assists_locked = vanilla || hardcore,
            .allow_mods = !vanilla && !hardcore,
            .allow_rmlui_overlay = !vanilla,
            .allow_visual_enhancements = !vanilla,
        };
    }

    constexpr bool operator==(const EnhancementPolicy&) const noexcept = default;
};

} // namespace core
