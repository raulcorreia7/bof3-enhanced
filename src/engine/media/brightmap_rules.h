#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

inline constexpr float kFullCircleDeg = 360.0F;

struct BrightmapHueRange
{
    float min_deg = 0.0F;
    float max_deg = kFullCircleDeg;
};

struct BrightmapRuleFileRef
{
    std::string id;
    std::string file;
};

struct BrightmapRule
{
    std::string id;
    std::string name;
    std::string profile;
    std::vector<std::string> keywords;
    std::vector<BrightmapHueRange> hue_ranges;
    float min_saturation = 0.35F;
    float min_luma = 0.35F;
    std::uint8_t min_alpha = 64U;
    float gain = 1.0F;
    float softness = 0.35F;
    std::uint32_t tint_rgb = 0xFFFFFFU;
    bool auto_spectral = false;
};

struct BrightmapProtection
{
    std::uint8_t alpha_cutoff = 64U;
    float ui_flat_white_luma = 0.85F;
    float ui_flat_white_max_sat = 0.14F;
    float ui_neutral_region_sat = 0.12F;
    float ui_neutral_coverage = 0.90F;
    float ui_bright_neutral_coverage = 0.15F;
    float hdr_gain_min = 0.0F;
    float hdr_gain_max = 4.0F;
    float default_hdr_gain = 1.0F;
    std::vector<std::string> excluded_keywords;
};

struct BrightmapRuleSet
{
    int schema = 1;
    std::string name;
    std::string description;
    std::string mapping_path;
    BrightmapProtection protection{};
    std::vector<BrightmapRuleFileRef> rule_files;
    std::vector<BrightmapRule> rules;
    std::vector<std::string> excluded_ui_elements;
    std::vector<std::string> excluded_spells;
};

[[nodiscard]] std::optional<std::vector<BrightmapRuleFileRef>>
ExtractBrightmapRuleFiles(std::string_view manifest_toml);

[[nodiscard]] std::optional<BrightmapRuleSet>
ParseBrightmapRules(std::string_view manifest_toml,
                    const std::map<std::string, std::string>& rule_files,
                    std::string_view mapping_toml = {});

[[nodiscard]] bool ValidateBrightmapRules(std::string_view manifest_toml,
                                          const std::map<std::string, std::string>& rule_files = {},
                                          std::string_view mapping_toml = {});

// Empty manifest_toml resets active brightmap rules cleanly.
[[nodiscard]] bool ApplyBrightmapRules(std::string_view manifest_toml,
                                       const std::map<std::string, std::string>& rule_files = {},
                                       std::string_view mapping_toml = {});

[[nodiscard]] std::shared_ptr<const BrightmapRuleSet> ActiveBrightmapRules();
[[nodiscard]] bool HasSpectralBrightmapRules() noexcept;
[[nodiscard]] bool IsSpectralTextureExcluded(std::string_view texture_id) noexcept;

[[nodiscard]] float EvaluateSpectralBrightmap(const BrightmapRuleSet& rules, std::uint8_t r,
                                              std::uint8_t g, std::uint8_t b,
                                              std::uint8_t a) noexcept;

[[nodiscard]] std::uint8_t EvaluateSpectralBrightmap(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                                     std::uint8_t a) noexcept;

} // namespace runtime
