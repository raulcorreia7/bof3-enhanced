#include "engine/settings/settings_table.h"

#include "engine/feature_flags.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_meta.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{
namespace
{

struct LookPresetSpec
{
    LookPreset preset;
    unsigned internal_res = 1U;
    std::optional<int> aspect_mode = kDefaultAspectMode;
    int aa_mode = 0;
    int texture_scale = 0;
    int texture_scale_algo = 0;
    int tex_3d_filter = 0;
    int present_shader = 1;
    int post_aa_mode = 0;
    int display_effect = 0;
    int dither_mode = 0;
    bool color_24bit = false;
    bool chroma_smooth = false;
    bool linear_filter = false;
    std::optional<int> widescreen_mode = std::nullopt;
    int texture_policy = 0;
    std::optional<bool> precise_geometry = std::nullopt;
    std::optional<int> motion_interpolation = std::nullopt;
    std::optional<int> vsync_mode = std::nullopt;
    std::optional<bool> rewind_enabled = std::nullopt;
};

constexpr std::array<LookPresetSpec, 11> kLookPresets = {{
    {LookPreset::Faithful, 1U, 4, 0, 0, 0, 0, 1, 0, 0, 0, false, false, false},
    {
        .preset = LookPreset::Performance,
        .internal_res = 1U,
        .aspect_mode = 0,
        .present_shader = 1,
        .widescreen_mode = 0,
        .precise_geometry = false,
        .motion_interpolation = 0,
        .rewind_enabled = false,
    },
    {LookPreset::Crisp, 4U, 0, 1, 0, 0, 3, 4, 0, 0, 1, true, true, false, std::nullopt, 3},
    {LookPreset::Smooth, 4U, 0, 0, 2, 2, 2, 5, 2, 0, 3, true, true, true, std::nullopt, 3},
    {LookPreset::Crt, 2U, 0, 0, 0, 0, 0, 0, 0, 2, 0, false, true, true},
    {
        .preset = LookPreset::HdLight,
        .internal_res = 2U,
        .aspect_mode = 0,
        .texture_scale = 2,
        .texture_scale_algo = 1,
        .tex_3d_filter = 2,
        .present_shader = 0,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 4,
        .texture_policy = 1,
        .motion_interpolation = 0,
        .vsync_mode = 1,
    },
    {
        .preset = LookPreset::ModernHd,
        .internal_res = 2U,
        .aspect_mode = 0,
        .texture_scale = 2,
        .texture_scale_algo = 4,
        .tex_3d_filter = 3,
        .present_shader = 0,
        .post_aa_mode = 1,
        .dither_mode = 3,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 4,
        .texture_policy = 3,
        .motion_interpolation = 1,
        .vsync_mode = 1,
    },
    {
        .preset = LookPreset::GlowHd,
        .internal_res = 4U,
        .aspect_mode = 0,
        .aa_mode = 1,
        .texture_scale = 2,
        .tex_3d_filter = 2,
        .present_shader = 4,
        .display_effect = 7,
        .dither_mode = 3,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 4,
        .texture_policy = 3,
        .motion_interpolation = 1,
        .vsync_mode = 1,
    },
    {
        .preset = LookPreset::Recommended,
        .internal_res = 0U,
        .aspect_mode = std::nullopt,
        .aa_mode = 1,
        .present_shader = 0,
        .color_24bit = true,
        .chroma_smooth = true,
        .texture_policy = 3,
    },
    {
        .preset = LookPreset::SteamDeck,
        .internal_res = 2U,
        .aspect_mode = 0,
        .present_shader = 0,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 1,
    },
    {
        .preset = LookPreset::VanillaPlus,
        .internal_res = 2U,
        .aspect_mode = std::nullopt,
        .present_shader = 0,
    },
}};

std::vector<SettingSpec> BuildCombinedSettingsTable()
{
    const std::array<std::span<const SettingSpec>, 6> groups = {
        settings_detail::DisplaySettings(),  settings_detail::SceneSettings(),
        settings_detail::AudioSettings(),    settings_detail::CheatsSettings(),
        settings_detail::GameplaySettings(), settings_detail::UpdatesSettings(),
    };
    std::size_t total = 0U;
    for (const auto group : groups)
    {
        total += group.size();
    }
    std::vector<SettingSpec> combined;
    combined.reserve(total);
    for (const auto group : groups)
    {
        combined.insert(combined.end(), group.begin(), group.end());
    }
    if constexpr (!kSaveStatesEnabled)
    {
        std::erase_if(combined,
                      [](const SettingSpec& spec)
                      {
                          return spec.id == "gameplay.rewind_enabled" ||
                                 spec.id == "gameplay.rewind_memory_mb" ||
                                 spec.id == "gameplay.suspend_on_quit" ||
                                 spec.id == "gameplay.crash_backup_minutes" ||
                                 spec.id == "gameplay.async_rewind" ||
                                 spec.id == "gameplay.auto_save_area";
                      });
    }
    ApplySettingMetadata(combined);
    return combined;
}

}

std::span<const SettingSpec> SettingsTable() noexcept
{
    static const std::vector<SettingSpec> s_combined = BuildCombinedSettingsTable();
    return s_combined;
}

namespace
{
template <typename Pred> const SettingSpec* FindSpec(Pred pred) noexcept
{
    const auto table = SettingsTable();
    const auto it = std::ranges::find_if(table, pred);
    return it == table.end() ? nullptr : &*it;
}
} // namespace

const SettingSpec* FindSetting(std::string_view id) noexcept
{
    if (const SettingSpec* exact = FindSpec([id](const SettingSpec& s) { return s.id == id; }))
    {
        return exact;
    }
    return FindSpec([id](const SettingSpec& s) { return !s.alias_id.empty() && s.alias_id == id; });
}

const SettingSpec* FindSettingByKey(std::string_view section, std::string_view key) noexcept
{
    if (const SettingSpec* exact = FindSpec([section, key](const SettingSpec& s)
                                            { return s.section == section && s.key == key; }))
    {
        return exact;
    }
    return FindSpec(
        [section, key](const SettingSpec& s)
        { return !s.alias_section.empty() && s.alias_section == section && s.alias_key == key; });
}

const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept
{
    return cli_flag.empty()
               ? nullptr
               : FindSpec([cli_flag](const SettingSpec& s) { return s.cli_flag == cli_flag; });
}

namespace
{
void ResetVanillaSetting(const SettingSpec& spec, Settings& settings) noexcept
{
    if (spec.type == SettingType::Bool)
    {
        spec.set_bool(settings, false);
        return;
    }
    if (spec.type == SettingType::IntRange || spec.type == SettingType::Choice)
    {
        const int off_val =
            (spec.type == SettingType::IntRange && spec.int_min == 0) ? 0 : spec.default_int;
        spec.set_int(settings, off_val);
        return;
    }
    if (spec.type == SettingType::FloatRange)
    {
        spec.set_float(settings, spec.default_float);
        return;
    }
    if (spec.type == SettingType::String)
    {
        spec.set_string(settings, spec.default_string);
        return;
    }
    if (spec.type == SettingType::StringList)
    {
        spec.set_string_list(settings, {});
    }
}
}

namespace
{
bool MatchesLookPreset(const Settings& s, const LookPresetSpec& p) noexcept
{
    const bool want_precise = p.precise_geometry.value_or(p.preset != LookPreset::Faithful);
    const bool timing_ok =
        s.precise_geometry == want_precise &&
        p.motion_interpolation.value_or(s.motion_interpolation) == s.motion_interpolation &&
        p.vsync_mode.value_or(s.vsync_mode) == s.vsync_mode &&
        p.rewind_enabled.value_or(s.rewind_enabled) == s.rewind_enabled;
    const bool scale_ok = s.texture_policy == p.texture_policy &&
                          s.texture_scale == p.texture_scale &&
                          (p.texture_scale == 0 || s.texture_scale_algo == p.texture_scale_algo);
    const bool aspect_ok = p.aspect_mode.value_or(s.aspect_mode) == s.aspect_mode &&
                           p.widescreen_mode.value_or(s.widescreen_mode) == s.widescreen_mode;
    const bool render_ok =
        s.internal_res == p.internal_res && aspect_ok && s.aa_mode == p.aa_mode && scale_ok;
    const bool sampling_ok =
        s.tex_3d_filter == p.tex_3d_filter && s.present_shader == p.present_shader;
    const bool effects_ok =
        s.post_aa_mode == p.post_aa_mode && s.display_effect == p.display_effect;
    const bool color_ok = s.dither_mode == p.dither_mode && s.color_24bit == p.color_24bit;
    return timing_ok && render_ok && sampling_ok && effects_ok && color_ok &&
           s.chroma_smooth == p.chroma_smooth && s.linear_filter == p.linear_filter;
}
}

void ApplyLookPreset(Settings& settings, int preset) noexcept
{
    const std::span presets(kLookPresets);
    const auto it =
        std::ranges::find(presets, static_cast<LookPreset>(preset), &LookPresetSpec::preset);
    if (it == presets.end())
    {
        return;
    }
    const LookPresetSpec& p = *it;
    settings.internal_res = p.internal_res;
    settings.aspect_mode = p.aspect_mode.value_or(settings.aspect_mode);
    settings.widescreen_mode = p.widescreen_mode.value_or(settings.widescreen_mode);
    settings.aa_mode = p.aa_mode;
    settings.texture_policy = p.texture_policy;
    settings.precise_geometry = p.precise_geometry.value_or(p.preset != LookPreset::Faithful);
    settings.motion_interpolation = p.motion_interpolation.value_or(settings.motion_interpolation);
    settings.vsync_mode = p.vsync_mode.value_or(settings.vsync_mode);
    settings.rewind_enabled = p.rewind_enabled.value_or(settings.rewind_enabled);
    settings.texture_scale = p.texture_scale;
    settings.texture_scale_algo = p.texture_scale_algo;
    settings.tex_3d_filter = p.tex_3d_filter;
    settings.present_shader = p.present_shader;
    settings.post_aa_mode = p.post_aa_mode;
    settings.display_effect = p.display_effect;
    settings.dither_mode = p.dither_mode;
    settings.color_24bit = p.color_24bit;
    settings.chroma_smooth = p.chroma_smooth;
    settings.linear_filter = p.linear_filter;
}

bool ShouldPreferPerformancePreset(const HardwareProfile& hw) noexcept
{
    constexpr int kLowEndCpuCutoff = 2;
    constexpr int kLowEndRamMib = 4096;
    if (hw.software_renderer)
    {
        return true;
    }
    if (hw.logical_cpus > 0 && hw.logical_cpus <= kLowEndCpuCutoff)
    {
        return true;
    }
    return hw.system_ram_mib > 0 && hw.system_ram_mib <= kLowEndRamMib;
}

int RecommendedRewindMemoryMb(int system_ram_mib) noexcept
{
    constexpr int kLowRamMib = 4096;
    constexpr int kMidRamMib = 8192;
    constexpr int kLowRewindMb = 8;
    constexpr int kMidRewindMb = 16;
    if (system_ram_mib <= 0)
    {
        return kDefaultRewindMemoryMb;
    }
    if (system_ram_mib <= kLowRamMib)
    {
        return kLowRewindMb;
    }
    if (system_ram_mib <= kMidRamMib)
    {
        return kMidRewindMb;
    }
    return kDefaultRewindMemoryMb;
}

std::uint64_t RecommendedTextureScaleCacheBudgetBytes(int system_ram_mib) noexcept
{
    constexpr int kVeryLowRamMib = 2048;
    constexpr int kLowRamMib = 4096;
    constexpr int kMidRamMib = 8192;
    constexpr std::uint64_t kBytesPerMiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t kTinyCacheMiB = 8ULL;
    constexpr std::uint64_t kLowCacheMiB = 16ULL;
    constexpr std::uint64_t kMidCacheMiB = 32ULL;
    constexpr std::uint64_t kDefaultCacheMiB = 64ULL;
    if (system_ram_mib <= 0)
    {
        return kDefaultCacheMiB * kBytesPerMiB;
    }
    if (system_ram_mib <= kVeryLowRamMib)
    {
        return kTinyCacheMiB * kBytesPerMiB;
    }
    if (system_ram_mib <= kLowRamMib)
    {
        return kLowCacheMiB * kBytesPerMiB;
    }
    if (system_ram_mib <= kMidRamMib)
    {
        return kMidCacheMiB * kBytesPerMiB;
    }
    return kDefaultCacheMiB * kBytesPerMiB;
}

void ApplyHardwareDefaultSettings(Settings& settings, const HardwareProfile& hw) noexcept
{
    settings.rewind_memory_mb = RecommendedRewindMemoryMb(hw.system_ram_mib);
    if (ShouldPreferPerformancePreset(hw))
    {
        ApplyLookPreset(settings, static_cast<int>(LookPreset::Performance));
    }
    else if (hw.steam_deck)
    {
        ApplyLookPreset(settings, static_cast<int>(LookPreset::SteamDeck));
    }
}

int DetectLookPreset(const Settings& settings) noexcept
{
    for (const LookPresetSpec& preset : kLookPresets)
    {
        if (MatchesLookPreset(settings, preset))
        {
            return static_cast<int>(preset.preset);
        }
    }
    return static_cast<int>(LookPreset::Custom);
}

void ApplyVanillaSettings(Settings& settings) noexcept
{
    constexpr int kVanillaAspectConsolePar = 4;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.vanilla_off)
        {
            ResetVanillaSetting(spec, settings);
        }
    }
    settings.internal_res = 1U;
    settings.aspect_mode = kVanillaAspectConsolePar;
    settings.widescreen_mode = 0;
    settings.texture_policy = 0;
}

int ChoiceIndexForValue(const SettingSpec& spec, int value) noexcept
{
    const auto it =
        std::ranges::find_if(spec.choices, [value](const auto& c) { return c.value == value; });
    return it == spec.choices.end() ? 0 : static_cast<int>(it - spec.choices.begin());
}

int ChoiceValueForIndex(const SettingSpec& spec, int index) noexcept
{
    if (spec.choices.empty())
    {
        return spec.default_int;
    }
    const auto idx = (index >= 0 && static_cast<std::size_t>(index) < spec.choices.size())
                         ? static_cast<std::size_t>(index)
                         : 0U;
    return spec.choices[idx].value;
}

std::string_view ChoiceConfigName(const SettingSpec& spec, int value) noexcept
{
    if (spec.choices.empty())
    {
        return {};
    }
    const int idx = ChoiceIndexForValue(spec, value);
    return spec.choices[static_cast<std::size_t>(idx)].config_name;
}

namespace
{
std::string FormatSettingDefault(const SettingSpec& spec)
{
    switch (spec.type)
    {
    case SettingType::Bool:
        return spec.default_bool ? "true" : "false";
    case SettingType::Choice:
        return spec.config_as_int ? std::to_string(spec.default_int)
                                  : std::format("\"{}\"", ChoiceConfigName(spec, spec.default_int));
    case SettingType::IntRange:
        return std::to_string(spec.default_int);
    case SettingType::FloatRange:
        return std::format("{:.1f}", spec.default_float);
    case SettingType::String:
    case SettingType::Path:
        return std::format("\"{}\"", spec.default_string);
    case SettingType::StringList:
        return "[]";
    }
    return {};
}
}

void DynamicChoicesRegistry::Register(std::string_view setting_id, DynamicChoicesProvider provider)
{
    for (Slot& slot : m_providers)
    {
        if (slot.id == setting_id)
        {
            slot.provider = provider;
            return;
        }
    }
    m_providers.push_back(Slot{.id = std::string(setting_id), .provider = provider});
}

std::vector<DynamicChoice> DynamicChoicesRegistry::Resolve(const SettingSpec& spec) const
{
    for (const Slot& slot : m_providers)
    {
        if (slot.id == spec.id && slot.provider != nullptr)
        {
            return slot.provider();
        }
    }
    return {};
}

std::string FormatSettingsTomlMarkdown()
{
    std::vector<std::string_view> sections;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (std::ranges::find(sections, spec.section) == sections.end())
        {
            sections.push_back(spec.section);
        }
    }
    std::string out = "```toml\n";
    bool first_section = true;
    for (const std::string_view section : sections)
    {
        if (!first_section)
        {
            out += '\n';
        }
        first_section = false;
        out += std::format("[{}]\n", section);
        for (const SettingSpec& spec : SettingsTable())
        {
            if (spec.section == section && spec.id != "qol.fast_story")
            {
                out +=
                    std::format("{} = {}  # {}\n", spec.key, FormatSettingDefault(spec), spec.help);
            }
        }
    }
    out += "```";
    return out;
}

}
