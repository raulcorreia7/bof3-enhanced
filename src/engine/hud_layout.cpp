#include "engine/hud_layout.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace
{
std::mutex s_layout_mutex;
std::shared_ptr<const runtime::WidescreenHUDLayout> s_active_layout;
} // namespace

namespace runtime
{
namespace
{
constexpr float kMaxMargin = 0.45F;
constexpr float kMinFrame = 0.1F;
constexpr float kMaxFrame = 1.0F;
constexpr float kAspectEpsilon = 1.0e-4F;

constexpr std::array<std::string_view, 11> kProfileKeys{
    "aspect",
    "safe_inset_x",
    "safe_inset_y",
    "battle_anchor_margin_x",
    "battle_anchor_margin_y",
    "dialog_max_width",
    "dialog_bottom_margin",
    "menu_frame_width",
    "menu_frame_height",
    "title_frame_width",
    "save_frame_width",
};

constexpr std::array<std::string_view, 3> kRootKeys{
    "schema",
    "defaults",
    "profiles",
};

struct NamedAspect
{
    std::string_view name;
    float aspect;
};

constexpr std::array<NamedAspect, 6> kNamedAspects{{
    {"4:3", 4.0F / 3.0F},
    {"16:10", 16.0F / 10.0F},
    {"16:9", 16.0F / 9.0F},
    {"18:9", 18.0F / 9.0F},
    {"21:9", 21.0F / 9.0F},
    {"32:9", 32.0F / 9.0F},
}};

constexpr float kAspect4x3 = 4.0F / 3.0F;
constexpr float kAspect16x10 = 16.0F / 10.0F;
constexpr float kAspect16x9 = 16.0F / 9.0F;
constexpr float kAspect18x9 = 18.0F / 9.0F;
constexpr float kAspect21x9 = 21.0F / 9.0F;
constexpr float kAspect32x9 = 32.0F / 9.0F;

constexpr float kHud020 = 0.02F;
constexpr float kHud025 = 0.025F;
constexpr float kHud030 = 0.03F;
constexpr float kHud035 = 0.035F;
constexpr float kHud040 = 0.04F;
constexpr float kHud045 = 0.045F;
constexpr float kHud055 = 0.055F;
constexpr float kHud060 = 0.06F;
constexpr float kHud080 = 0.08F;
constexpr float kHud090 = 0.09F;
constexpr float kHud400 = 0.40F;
constexpr float kHud420 = 0.42F;
constexpr float kHud440 = 0.44F;
constexpr float kHud460 = 0.46F;
constexpr float kHud520 = 0.52F;
constexpr float kHud560 = 0.56F;
constexpr float kHud580 = 0.58F;
constexpr float kHud600 = 0.60F;
constexpr float kHud640 = 0.64F;
constexpr float kHud660 = 0.66F;
constexpr float kHud680 = 0.68F;
constexpr float kHud700 = 0.70F;
constexpr float kHud720 = 0.72F;
constexpr float kHud740 = 0.74F;
constexpr float kHud780 = 0.78F;
constexpr float kHud800 = 0.80F;
constexpr float kHud820 = 0.82F;
constexpr float kHud840 = 0.84F;
constexpr float kHud860 = 0.86F;
constexpr float kHud880 = 0.88F;

constexpr std::array<HUDLayoutProfile, 6> kDefaultProfiles{{
    {kAspect4x3, kHud020, kHud020, kHud020, kHud030, kHud880, kHud035, kHud880, kHud840, kHud800,
     kHud860},
    {kAspect16x10, kHud025, kHud025, kHud030, kHud035, kHud780, kHud040, kHud800, kHud820, kHud720,
     kHud780},
    {kAspect16x9, kHud030, kHud025, kHud035, kHud035, kHud700, kHud040, kHud740, kHud800, kHud660,
     kHud720},
    {kAspect18x9, kHud040, kHud025, kHud045, kHud035, kHud640, kHud040, kHud680, kHud800, kHud600,
     kHud660},
    {kAspect21x9, kHud055, kHud030, kHud060, kHud040, kHud560, kHud045, kHud600, kHud780, kHud520,
     kHud580},
    {kAspect32x9, kHud080, kHud030, kHud090, kHud040, kHud420, kHud045, kHud460, kHud780, kHud400,
     kHud440},
}};

float Lerp(float a, float b, float t) noexcept
{
    return a + ((b - a) * t);
}

ResolvedHUDLayout FromProfile(const HUDLayoutProfile& p, float aspect) noexcept
{
    const float safe_aspect =
        (std::isfinite(aspect) && aspect > 0.0F) ? aspect : kReferenceAspect4x3;
    return {
        .aspect = safe_aspect,
        .content_scale_x = std::max(1.0F, safe_aspect / kReferenceAspect4x3),
        .safe_inset_x = p.safe_inset_x,
        .safe_inset_y = p.safe_inset_y,
        .battle_anchor_margin_x = p.battle_anchor_margin_x,
        .battle_anchor_margin_y = p.battle_anchor_margin_y,
        .dialog_max_width = p.dialog_max_width,
        .dialog_bottom_margin = p.dialog_bottom_margin,
        .menu_frame_width = p.menu_frame_width,
        .menu_frame_height = p.menu_frame_height,
        .title_frame_width = p.title_frame_width,
        .save_frame_width = p.save_frame_width,
    };
}

ResolvedHUDLayout InterpolateProfiles(const HUDLayoutProfile& a, const HUDLayoutProfile& b,
                                      float aspect) noexcept
{
    const float span = b.aspect - a.aspect;
    const float t = span > 0.0F ? std::clamp((aspect - a.aspect) / span, 0.0F, 1.0F) : 0.0F;
    const HUDLayoutProfile blended{
        .aspect = aspect,
        .safe_inset_x = Lerp(a.safe_inset_x, b.safe_inset_x, t),
        .safe_inset_y = Lerp(a.safe_inset_y, b.safe_inset_y, t),
        .battle_anchor_margin_x = Lerp(a.battle_anchor_margin_x, b.battle_anchor_margin_x, t),
        .battle_anchor_margin_y = Lerp(a.battle_anchor_margin_y, b.battle_anchor_margin_y, t),
        .dialog_max_width = Lerp(a.dialog_max_width, b.dialog_max_width, t),
        .dialog_bottom_margin = Lerp(a.dialog_bottom_margin, b.dialog_bottom_margin, t),
        .menu_frame_width = Lerp(a.menu_frame_width, b.menu_frame_width, t),
        .menu_frame_height = Lerp(a.menu_frame_height, b.menu_frame_height, t),
        .title_frame_width = Lerp(a.title_frame_width, b.title_frame_width, t),
        .save_frame_width = Lerp(a.save_frame_width, b.save_frame_width, t),
    };
    return FromProfile(blended, aspect);
}

bool ParsePositiveFloatToken(std::string_view token, float& out) noexcept
{
    constexpr std::size_t kMaxTokenLen = 63U;
    if (token.empty() || token.size() > kMaxTokenLen ||
        std::isspace(static_cast<unsigned char>(token.front())) != 0)
    {
        return false;
    }
    std::array<char, kMaxTokenLen + 1U> buf{};
    std::memcpy(buf.data(), token.data(), token.size());
    buf[token.size()] = '\0';
    char* end = nullptr;
    errno = 0;
    const float val = std::strtof(buf.data(), &end);
    if (errno == ERANGE || end != buf.data() + token.size() || !std::isfinite(val) || val <= 0.0F)
    {
        return false;
    }
    out = val;
    return true;
}

std::optional<float> ParseRatioString(std::string_view name) noexcept
{
    const std::span aspects(kNamedAspects);
    const auto found = std::ranges::find(aspects, name, &NamedAspect::name);
    if (found != aspects.end())
    {
        return found->aspect;
    }
    const std::size_t colon = name.find(':');
    if (colon == std::string_view::npos || colon == 0U || colon + 1U >= name.size())
    {
        return std::nullopt;
    }
    float w = 0.0F;
    float h = 0.0F;
    if (!ParsePositiveFloatToken(name.substr(0U, colon), w) ||
        !ParsePositiveFloatToken(name.substr(colon + 1U), h))
    {
        return std::nullopt;
    }
    const float ratio = w / h;
    return (std::isfinite(ratio) && ratio > 0.0F) ? std::optional{ratio} : std::nullopt;
}

bool ReadBoundedFloat(const toml::table& tbl, std::string_view key, float min_val, float max_val,
                      float& out) noexcept
{
    if (!tbl.contains(key))
    {
        return true;
    }
    const auto val = tbl[key].value<double>();
    if (!val || !std::isfinite(*val))
    {
        return false;
    }
    const auto f = static_cast<float>(*val);
    if (!std::isfinite(f) || f < min_val || f > max_val)
    {
        return false;
    }
    out = f;
    return true;
}

bool ReadAspectField(const toml::table& tbl, float& out) noexcept
{
    if (!tbl.contains("aspect"))
    {
        return true;
    }
    const auto aspect = tbl["aspect"].value<double>();
    if (!aspect || !std::isfinite(*aspect) || *aspect <= 0.0)
    {
        return false;
    }
    const auto f = static_cast<float>(*aspect);
    if (!std::isfinite(f) || f <= 0.0F)
    {
        return false;
    }
    out = f;
    return true;
}

bool HasOnlyProfileKeys(const toml::table& tbl, bool allow_aspect) noexcept
{
    return std::ranges::all_of(tbl,
                               [allow_aspect](const auto& kv) noexcept
                               {
                                   const std::string_view key = kv.first.str();
                                   return std::ranges::contains(kProfileKeys, key) &&
                                          (allow_aspect || key != "aspect");
                               });
}

bool ReadProfileFields(const toml::table& tbl, HUDLayoutProfile& out, bool allow_aspect) noexcept
{
    if (!HasOnlyProfileKeys(tbl, allow_aspect) ||
        (allow_aspect && !ReadAspectField(tbl, out.aspect)))
    {
        return false;
    }
    return ReadBoundedFloat(tbl, "safe_inset_x", 0.0F, kMaxMargin, out.safe_inset_x) &&
           ReadBoundedFloat(tbl, "safe_inset_y", 0.0F, kMaxMargin, out.safe_inset_y) &&
           ReadBoundedFloat(tbl, "battle_anchor_margin_x", 0.0F, kMaxMargin,
                            out.battle_anchor_margin_x) &&
           ReadBoundedFloat(tbl, "battle_anchor_margin_y", 0.0F, kMaxMargin,
                            out.battle_anchor_margin_y) &&
           ReadBoundedFloat(tbl, "dialog_max_width", kMinFrame, kMaxFrame, out.dialog_max_width) &&
           ReadBoundedFloat(tbl, "dialog_bottom_margin", 0.0F, kMaxMargin,
                            out.dialog_bottom_margin) &&
           ReadBoundedFloat(tbl, "menu_frame_width", kMinFrame, kMaxFrame, out.menu_frame_width) &&
           ReadBoundedFloat(tbl, "menu_frame_height", kMinFrame, kMaxFrame,
                            out.menu_frame_height) &&
           ReadBoundedFloat(tbl, "title_frame_width", kMinFrame, kMaxFrame,
                            out.title_frame_width) &&
           ReadBoundedFloat(tbl, "save_frame_width", kMinFrame, kMaxFrame, out.save_frame_width);
}

bool ReadProfileEntry(std::string_view name, const toml::node& node,
                      const HUDLayoutProfile& defaults, HUDLayoutProfile& out) noexcept
{
    const auto* entry = node.as_table();
    if (entry == nullptr)
    {
        return false;
    }
    out = defaults;
    if (!entry->contains("aspect"))
    {
        const auto named = ParseRatioString(name);
        if (!named)
        {
            return false;
        }
        out.aspect = *named;
    }
    return ReadProfileFields(*entry, out, true);
}

bool ReadProfilesTable(const toml::table& root, const HUDLayoutProfile& defaults,
                       std::vector<HUDLayoutProfile>& out)
{
    if (!root.contains("profiles"))
    {
        return true;
    }
    const auto* prof_tbl = root["profiles"].as_table();
    if (prof_tbl == nullptr)
    {
        return false;
    }
    out.reserve(prof_tbl->size());
    for (const auto& [name, node] : *prof_tbl)
    {
        HUDLayoutProfile p;
        if (!ReadProfileEntry(name.str(), node, defaults, p))
        {
            return false;
        }
        out.push_back(p);
    }
    return true;
}

bool BuildFallbackProfiles(const toml::table& root, std::vector<HUDLayoutProfile>& out)
{
    out.assign(kDefaultProfiles.begin(), kDefaultProfiles.end());
    if (!root.contains("defaults"))
    {
        return true;
    }
    const auto* def_tbl = root["defaults"].as_table();
    return def_tbl != nullptr &&
           std::ranges::all_of(out, [def_tbl](HUDLayoutProfile& p) noexcept
                               { return ReadProfileFields(*def_tbl, p, false); });
}

bool SortAndCheckUniqueAspects(std::vector<HUDLayoutProfile>& profiles) noexcept
{
    std::ranges::sort(profiles, {}, &HUDLayoutProfile::aspect);
    for (std::size_t i = 1U; i < profiles.size(); ++i)
    {
        if (std::fabs(profiles[i].aspect - profiles[i - 1U].aspect) <= kAspectEpsilon)
        {
            return false;
        }
    }
    return true;
}
} // namespace

WidescreenHUDLayout WidescreenHUDLayout::MakeDefault()
{
    return WidescreenHUDLayout({kDefaultProfiles.begin(), kDefaultProfiles.end()});
}

std::optional<WidescreenHUDLayout> WidescreenHUDLayout::ParseTOML(std::string_view text)
{
    const auto parsed = text.empty() ? toml::parse_result{} : toml::parse(text);
    if (text.empty() || !parsed)
    {
        return std::nullopt;
    }
    const toml::table& root = parsed.table();
    const auto schema = root["schema"].value_exact<std::int64_t>();
    if (!schema || *schema != 1 ||
        !std::ranges::all_of(root, [](const auto& kv)
                             { return std::ranges::contains(kRootKeys, kv.first.str()); }))
    {
        return std::nullopt;
    }
    HUDLayoutProfile defaults;
    if (const auto* def = root["defaults"].as_table();
        root.contains("defaults") && (def == nullptr || !ReadProfileFields(*def, defaults, false)))
    {
        return std::nullopt;
    }
    std::vector<HUDLayoutProfile> profiles;
    if (!ReadProfilesTable(root, defaults, profiles) ||
        (profiles.empty() && !BuildFallbackProfiles(root, profiles)) ||
        !SortAndCheckUniqueAspects(profiles))
    {
        return std::nullopt;
    }
    return WidescreenHUDLayout(std::move(profiles));
}

ResolvedHUDLayout WidescreenHUDLayout::ResolveForAspect(float aspect) const noexcept
{
    const float safe_aspect =
        (std::isfinite(aspect) && aspect > 0.0F) ? aspect : kReferenceAspect4x3;
    if (m_profiles.empty())
    {
        return FromProfile(HUDLayoutProfile{}, safe_aspect);
    }
    if (safe_aspect <= m_profiles.front().aspect)
    {
        return FromProfile(m_profiles.front(), safe_aspect);
    }
    if (safe_aspect >= m_profiles.back().aspect)
    {
        return FromProfile(m_profiles.back(), safe_aspect);
    }
    for (std::size_t i = 1U; i < m_profiles.size(); ++i)
    {
        if (safe_aspect <= m_profiles[i].aspect)
        {
            return InterpolateProfiles(m_profiles[i - 1U], m_profiles[i], safe_aspect);
        }
    }
    return FromProfile(m_profiles.back(), safe_aspect);
}

std::shared_ptr<const WidescreenHUDLayout> ActiveWidescreenHUDLayout()
{
    const std::scoped_lock lock(s_layout_mutex);
    return s_active_layout;
}

bool ValidateWidescreenHUDLayout(std::string_view toml)
{
    return WidescreenHUDLayout::ParseTOML(toml).has_value();
}

bool ApplyWidescreenHUDLayout(std::string_view toml)
{
    std::shared_ptr<const WidescreenHUDLayout> next;
    if (!toml.empty())
    {
        auto parsed = WidescreenHUDLayout::ParseTOML(toml);
        if (!parsed)
        {
            return false;
        }
        next = std::make_shared<const WidescreenHUDLayout>(std::move(*parsed));
    }
    const std::scoped_lock lock(s_layout_mutex);
    s_active_layout.swap(next);
    return true;
}
} // namespace runtime
