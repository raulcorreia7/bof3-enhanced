#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ui
{
inline constexpr float kReferenceAspect4x3 = 4.0F / 3.0F;

struct HUDLayoutProfile
{
    float aspect = 16.0F / 9.0F;
    float safe_inset_x = 0.02F;
    float safe_inset_y = 0.02F;
    float battle_anchor_margin_x = 0.03F;
    float battle_anchor_margin_y = 0.035F;
    float dialog_max_width = 0.72F;
    float dialog_bottom_margin = 0.04F;
    float menu_frame_width = 0.76F;
    float menu_frame_height = 0.80F;
    float title_frame_width = 0.68F;
    float save_frame_width = 0.74F;
};

struct ResolvedHUDLayout
{
    float aspect = kReferenceAspect4x3;
    float content_scale_x = 1.0F;
    float safe_inset_x = 0.02F;
    float safe_inset_y = 0.02F;
    float battle_anchor_margin_x = 0.03F;
    float battle_anchor_margin_y = 0.035F;
    float dialog_max_width = 0.72F;
    float dialog_bottom_margin = 0.04F;
    float menu_frame_width = 0.76F;
    float menu_frame_height = 0.80F;
    float title_frame_width = 0.68F;
    float save_frame_width = 0.74F;
};

// Pre-parsed widescreen HUD layout profiles with continuous Hor+ interpolation.
// ResolveForAspect performs zero heap allocations.
class WidescreenHUDLayout
{
public:
    [[nodiscard]] static WidescreenHUDLayout MakeDefault();
    [[nodiscard]] static std::optional<WidescreenHUDLayout> ParseTOML(std::string_view text);

    [[nodiscard]] ResolvedHUDLayout ResolveForAspect(float aspect) const noexcept;

    [[nodiscard]] std::span<const HUDLayoutProfile> Profiles() const noexcept { return m_profiles; }

    [[nodiscard]] bool Empty() const noexcept { return m_profiles.empty(); }

private:
    explicit WidescreenHUDLayout(std::vector<HUDLayoutProfile> profiles) noexcept
        : m_profiles(std::move(profiles))
    {
    }

    std::vector<HUDLayoutProfile> m_profiles;
};

[[nodiscard]] std::shared_ptr<const WidescreenHUDLayout> ActiveWidescreenHUDLayout();
} // namespace ui

namespace runtime
{
[[nodiscard]] bool ValidateWidescreenHUDLayout(std::string_view toml);
[[nodiscard]] bool ApplyWidescreenHUDLayout(std::string_view toml);
} // namespace runtime
