#include "engine/media/brightmap_rules.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr int kBrightmapSchemaVersion = 1;
constexpr std::int64_t kMaxChannelByte = 255;
constexpr std::size_t kHexRgbLength = 7U;
constexpr float kMinSoftness = 0.01F;
constexpr float kMinRampSpan = 0.02F;
constexpr float kLumaRed = 0.2126F;
constexpr float kLumaGreen = 0.7152F;
constexpr float kLumaBlue = 0.0722F;
constexpr float kMinChromaDelta = 1e-5F;
constexpr float kHueWrapSectors = 6.0F;
constexpr float kHueGreenOffset = 2.0F;
constexpr float kHueBlueOffset = 4.0F;
constexpr float kMaxHueDeg = kFullCircleDeg;
constexpr float kMaxHdrGainCeiling = 4.0F;
constexpr float kSubtleSpectralGainCap = 1.5F;

std::mutex s_brightmap_mutex;
std::shared_ptr<const BrightmapRuleSet> s_active_rules;

[[nodiscard]] float ReadNumber(const toml::table& tbl, std::string_view key,
                               float fallback) noexcept
{
    if (const auto v = tbl[key].value<double>())
    {
        return static_cast<float>(*v);
    }
    if (const auto iv = tbl[key].value<std::int64_t>())
    {
        return static_cast<float>(*iv);
    }
    return fallback;
}

[[nodiscard]] std::uint8_t ReadByte(const toml::table& tbl, std::string_view key,
                                    std::uint8_t fallback) noexcept
{
    if (const auto iv = tbl[key].value<std::int64_t>())
    {
        return static_cast<std::uint8_t>(std::clamp<std::int64_t>(*iv, 0, kMaxChannelByte));
    }
    return fallback;
}

[[nodiscard]] bool ReadStringArray(const toml::table& tbl, std::string_view key,
                                   std::vector<std::string>& out)
{
    if (!tbl.contains(key))
    {
        return true;
    }
    const auto* arr = tbl[key].as_array();
    if (arr == nullptr)
    {
        return false;
    }
    for (const auto& elem : *arr)
    {
        const auto s = elem.value<std::string_view>();
        if (!s || s->empty())
        {
            return false;
        }
        out.emplace_back(*s);
    }
    return true;
}

[[nodiscard]] bool ParseHexRgb(std::string_view text, std::uint32_t& out_rgb) noexcept
{
    if (text.size() != kHexRgbLength || text.front() != '#')
    {
        return false;
    }
    std::uint32_t parsed = 0U;
    const auto res = std::from_chars(text.data() + 1, text.data() + text.size(), parsed, 16);
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size())
    {
        return false;
    }
    out_rgb = parsed;
    return true;
}

[[nodiscard]] bool ParseHueRanges(const toml::table& tbl, std::vector<BrightmapHueRange>& out)
{
    if (!tbl.contains("hue_ranges"))
    {
        return true;
    }
    const auto* arr = tbl["hue_ranges"].as_array();
    if (arr == nullptr)
    {
        return false;
    }
    for (const auto& item : *arr)
    {
        const auto* pair = item.as_array();
        if (pair == nullptr || pair->size() != 2U)
        {
            return false;
        }
        const auto lo = (*pair)[0].value<double>();
        const auto hi = (*pair)[1].value<double>();
        if (!lo || !hi || *lo < 0.0 || *hi > static_cast<double>(kMaxHueDeg) || *lo > *hi)
        {
            return false;
        }
        out.push_back({static_cast<float>(*lo), static_cast<float>(*hi)});
    }
    return true;
}

[[nodiscard]] bool ParseProtection(const toml::table& root, BrightmapProtection& out)
{
    if (!root.contains("protection"))
    {
        return true;
    }
    const auto* tbl = root["protection"].as_table();
    if (tbl == nullptr)
    {
        return false;
    }
    out.alpha_cutoff = ReadByte(*tbl, "alpha_cutoff", out.alpha_cutoff);
    out.ui_flat_white_luma =
        std::clamp(ReadNumber(*tbl, "ui_flat_white_luma", out.ui_flat_white_luma), 0.0F, 1.0F);
    out.ui_flat_white_max_sat = std::clamp(
        ReadNumber(*tbl, "ui_flat_white_max_sat", out.ui_flat_white_max_sat), 0.0F, 1.0F);
    out.ui_neutral_region_sat = std::clamp(
        ReadNumber(*tbl, "ui_neutral_region_sat", out.ui_neutral_region_sat), 0.0F, 1.0F);
    out.ui_neutral_coverage =
        std::clamp(ReadNumber(*tbl, "ui_neutral_coverage", out.ui_neutral_coverage), 0.0F, 1.0F);
    out.ui_bright_neutral_coverage = std::clamp(
        ReadNumber(*tbl, "ui_bright_neutral_coverage", out.ui_bright_neutral_coverage), 0.0F, 1.0F);
    out.hdr_gain_min =
        std::clamp(ReadNumber(*tbl, "hdr_gain_min", out.hdr_gain_min), 0.0F, kMaxHdrGainCeiling);
    out.hdr_gain_max = std::clamp(ReadNumber(*tbl, "hdr_gain_max", out.hdr_gain_max),
                                  out.hdr_gain_min, kMaxHdrGainCeiling);
    out.default_hdr_gain = std::clamp(ReadNumber(*tbl, "default_hdr_gain", out.default_hdr_gain),
                                      out.hdr_gain_min, out.hdr_gain_max);
    return ReadStringArray(*tbl, "excluded_keywords", out.excluded_keywords);
}

[[nodiscard]] bool ParseRuleEntry(const toml::table& tbl, const BrightmapProtection& prot,
                                  BrightmapRule& rule)
{
    const auto id = tbl["id"].value<std::string_view>();
    if (!id || id->empty())
    {
        return false;
    }
    rule.id = std::string(*id);
    if (const auto name = tbl["name"].value<std::string_view>())
    {
        rule.name = std::string(*name);
    }
    if (const auto profile = tbl["profile"].value<std::string_view>())
    {
        rule.profile = std::string(*profile);
    }
    if (!ReadStringArray(tbl, "keywords", rule.keywords) || !ParseHueRanges(tbl, rule.hue_ranges))
    {
        return false;
    }
    rule.min_saturation =
        std::clamp(ReadNumber(tbl, "min_saturation", rule.min_saturation), 0.0F, 1.0F);
    rule.min_luma = std::clamp(ReadNumber(tbl, "min_luma", rule.min_luma), 0.0F, 1.0F);
    rule.min_alpha = ReadByte(tbl, "min_alpha", rule.min_alpha);
    rule.gain = std::clamp(ReadNumber(tbl, "gain", prot.default_hdr_gain), prot.hdr_gain_min,
                           prot.hdr_gain_max);
    rule.softness = std::clamp(ReadNumber(tbl, "softness", rule.softness), kMinSoftness, 1.0F);
    rule.auto_spectral = tbl["auto_spectral"].value<bool>().value_or(false);
    if (const auto tint = tbl["tint_rgb"].value<std::string_view>())
    {
        if (!ParseHexRgb(*tint, rule.tint_rgb))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool ParseRulesArray(const toml::array* rules_arr, BrightmapRuleSet& out)
{
    if (rules_arr == nullptr)
    {
        return true;
    }
    for (const auto& node : *rules_arr)
    {
        const auto* tbl = node.as_table();
        BrightmapRule rule;
        if (tbl == nullptr || !ParseRuleEntry(*tbl, out.protection, rule))
        {
            return false;
        }
        out.rules.push_back(std::move(rule));
    }
    return true;
}

[[nodiscard]] bool ParseExclusionsArray(const toml::array* ex_arr, BrightmapRuleSet& out)
{
    if (ex_arr == nullptr)
    {
        return true;
    }
    for (const auto& node : *ex_arr)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr || !ReadStringArray(*tbl, "ui_elements", out.excluded_ui_elements) ||
            !ReadStringArray(*tbl, "spells", out.excluded_spells))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool ParseRuleFileDocument(std::string_view toml_text, BrightmapRuleSet& out)
{
    const toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    if (root["schema"].value<std::int64_t>() != kBrightmapSchemaVersion)
    {
        return false;
    }
    return ParseRulesArray(root["rules"].as_array(), out) &&
           ParseExclusionsArray(root["exclusions"].as_array(), out);
}

[[nodiscard]] bool ParseRuleFileRefs(const toml::table& root,
                                     std::vector<BrightmapRuleFileRef>& out)
{
    if (!root.contains("rule_files"))
    {
        return true;
    }
    const auto* arr = root["rule_files"].as_array();
    if (arr == nullptr)
    {
        return false;
    }
    for (const auto& node : *arr)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            return false;
        }
        const auto id = (*tbl)["id"].value<std::string_view>();
        const auto file = (*tbl)["file"].value<std::string_view>();
        if (!id || id->empty() || !file || file->empty())
        {
            return false;
        }
        out.push_back({std::string(*id), std::string(*file)});
    }
    return true;
}

[[nodiscard]] float ChannelToUnit(std::uint8_t c) noexcept
{
    constexpr float kMaxByte = 255.0F;
    return static_cast<float>(c) / kMaxByte;
}

void ComputeHsvAndLuma(std::uint8_t r, std::uint8_t g, std::uint8_t b, float& out_hue,
                       float& out_sat, float& out_luma) noexcept
{
    constexpr float kHueSector = 60.0F;
    const float rf = ChannelToUnit(r);
    const float gf = ChannelToUnit(g);
    const float bf = ChannelToUnit(b);
    out_luma = (kLumaRed * rf) + (kLumaGreen * gf) + (kLumaBlue * bf);
    const float cmax = std::max({rf, gf, bf});
    const float cmin = std::min({rf, gf, bf});
    const float delta = cmax - cmin;
    out_sat = cmax > 0.0F ? (delta / cmax) : 0.0F;
    if (delta <= kMinChromaDelta)
    {
        out_hue = 0.0F;
        return;
    }
    if (cmax == rf)
    {
        out_hue = kHueSector * std::fmod(((gf - bf) / delta) + kHueWrapSectors, kHueWrapSectors);
    }
    else if (cmax == gf)
    {
        out_hue = kHueSector * (((bf - rf) / delta) + kHueGreenOffset);
    }
    else
    {
        out_hue = kHueSector * (((rf - gf) / delta) + kHueBlueOffset);
    }
    if (out_hue < 0.0F)
    {
        out_hue += kMaxHueDeg;
    }
}

[[nodiscard]] bool HueMatchesRanges(std::span<const BrightmapHueRange> ranges, float hue) noexcept
{
    if (ranges.empty())
    {
        return true;
    }
    return std::ranges::any_of(ranges, [hue](const BrightmapHueRange& range) noexcept
                               { return hue >= range.min_deg && hue <= range.max_deg; });
}

[[nodiscard]] float SoftRamp(float value, float threshold, float softness) noexcept
{
    if (value < threshold)
    {
        return 0.0F;
    }
    return std::clamp((value - threshold) / std::max(kMinRampSpan, softness), 0.0F, 1.0F);
}

[[nodiscard]] bool MatchesAsciiIgnoreCaseAt(std::string_view haystack, std::size_t offset,
                                            std::string_view needle) noexcept
{
    const auto lower = [](char ch) noexcept
    { return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch; };
    for (std::size_t j = 0U; j < needle.size(); ++j)
    {
        if (lower(haystack[offset + j]) != lower(needle[j]))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool ContainsAsciiIgnoreCase(std::string_view haystack,
                                           std::string_view needle) noexcept
{
    if (needle.empty() || needle.size() > haystack.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i + needle.size() <= haystack.size(); ++i)
    {
        if (MatchesAsciiIgnoreCaseAt(haystack, i, needle))
        {
            return true;
        }
    }
    return false;
}

void PopulateManifestMetadata(const toml::table& root, BrightmapRuleSet& out)
{
    if (const auto name = root["name"].value<std::string_view>())
    {
        out.name = std::string(*name);
    }
    if (const auto desc = root["description"].value<std::string_view>())
    {
        out.description = std::string(*desc);
    }
    if (const auto mapping = root["mapping"].value<std::string_view>())
    {
        out.mapping_path = std::string(*mapping);
    }
}

[[nodiscard]] bool ParseReferencedRuleFiles(const std::vector<BrightmapRuleFileRef>& refs,
                                            const std::map<std::string, std::string>& rule_files,
                                            BrightmapRuleSet& out)
{
    for (const BrightmapRuleFileRef& ref : refs)
    {
        const auto it = rule_files.find(ref.file);
        if (it != rule_files.end() && !ParseRuleFileDocument(it->second, out))
        {
            return false;
        }
    }
    return true;
}
} // namespace

std::optional<std::vector<BrightmapRuleFileRef>>
ExtractBrightmapRuleFiles(std::string_view manifest_toml)
{
    if (manifest_toml.empty())
    {
        return std::nullopt;
    }
    const toml::parse_result parsed = toml::parse(manifest_toml);
    if (!parsed)
    {
        return std::nullopt;
    }
    const toml::table& root = parsed.table();
    if (root["schema"].value<std::int64_t>() != kBrightmapSchemaVersion)
    {
        return std::nullopt;
    }
    std::vector<BrightmapRuleFileRef> refs;
    if (!ParseRuleFileRefs(root, refs))
    {
        return std::nullopt;
    }
    return refs;
}

std::optional<BrightmapRuleSet>
ParseBrightmapRules(std::string_view manifest_toml,
                    const std::map<std::string, std::string>& rule_files,
                    std::string_view mapping_toml)
{
    if (manifest_toml.empty())
    {
        return std::nullopt;
    }
    const toml::parse_result parsed = toml::parse(manifest_toml);
    if (!parsed)
    {
        return std::nullopt;
    }
    const toml::table& root = parsed.table();
    if (root["schema"].value<std::int64_t>() != kBrightmapSchemaVersion)
    {
        return std::nullopt;
    }
    BrightmapRuleSet out;
    out.schema = kBrightmapSchemaVersion;
    PopulateManifestMetadata(root, out);
    if (!ParseProtection(root, out.protection) || !ParseRuleFileRefs(root, out.rule_files))
    {
        return std::nullopt;
    }
    if (!mapping_toml.empty() && !toml::parse(mapping_toml))
    {
        return std::nullopt;
    }
    if (!ParseReferencedRuleFiles(out.rule_files, rule_files, out))
    {
        return std::nullopt;
    }
    return out;
}

bool ValidateBrightmapRules(std::string_view manifest_toml,
                            const std::map<std::string, std::string>& rule_files,
                            std::string_view mapping_toml)
{
    return ParseBrightmapRules(manifest_toml, rule_files, mapping_toml).has_value();
}

bool ApplyBrightmapRules(std::string_view manifest_toml,
                         const std::map<std::string, std::string>& rule_files,
                         std::string_view mapping_toml)
{
    if (manifest_toml.empty())
    {
        std::lock_guard lock(s_brightmap_mutex);
        s_active_rules.reset();
        return true;
    }
    auto parsed = ParseBrightmapRules(manifest_toml, rule_files, mapping_toml);
    if (!parsed)
    {
        return false;
    }
    std::lock_guard lock(s_brightmap_mutex);
    s_active_rules = std::make_shared<const BrightmapRuleSet>(std::move(*parsed));
    return true;
}

std::shared_ptr<const BrightmapRuleSet> ActiveBrightmapRules()
{
    std::lock_guard lock(s_brightmap_mutex);
    return s_active_rules;
}

bool HasSpectralBrightmapRules() noexcept
{
    const auto active = ActiveBrightmapRules();
    return active != nullptr && !active->rules.empty();
}

bool IsSpectralTextureExcluded(std::string_view texture_id) noexcept
{
    const auto active = ActiveBrightmapRules();
    if (active == nullptr || active->rules.empty())
    {
        return true;
    }
    return std::ranges::any_of(active->protection.excluded_keywords,
                               [texture_id](const std::string& keyword) noexcept
                               { return ContainsAsciiIgnoreCase(texture_id, keyword); });
}

float EvaluateSpectralBrightmap(const BrightmapRuleSet& rules, std::uint8_t r, std::uint8_t g,
                                std::uint8_t b, std::uint8_t a) noexcept
{
    if (rules.rules.empty() || a < rules.protection.alpha_cutoff)
    {
        return 0.0F;
    }
    float hue = 0.0F;
    float sat = 0.0F;
    float luma = 0.0F;
    ComputeHsvAndLuma(r, g, b, hue, sat, luma);
    if (luma >= rules.protection.ui_flat_white_luma &&
        sat <= rules.protection.ui_flat_white_max_sat)
    {
        return 0.0F;
    }
    const float max_gain = std::min(rules.protection.hdr_gain_max, kSubtleSpectralGainCap);
    float best = 0.0F;
    for (const BrightmapRule& rule : rules.rules)
    {
        if (!rule.auto_spectral || a < rule.min_alpha || !HueMatchesRanges(rule.hue_ranges, hue))
        {
            continue;
        }
        const float weight = SoftRamp(sat, rule.min_saturation, rule.softness) *
                             SoftRamp(luma, rule.min_luma, rule.softness);
        if (weight <= 0.0F)
        {
            continue;
        }
        const float clamped_gain = std::clamp(rule.gain, rules.protection.hdr_gain_min, max_gain);
        best = std::max(best, weight * clamped_gain);
    }
    return std::clamp(best, 0.0F, max_gain);
}

std::uint8_t EvaluateSpectralBrightmap(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                       std::uint8_t a) noexcept
{
    const auto active = ActiveBrightmapRules();
    if (active == nullptr)
    {
        return 0U;
    }
    const float gain = EvaluateSpectralBrightmap(*active, r, g, b, a);
    constexpr float kByteMax = 255.0F;
    return static_cast<std::uint8_t>(std::lround(std::clamp(gain, 0.0F, 1.0F) * kByteMax));
}

} // namespace runtime
