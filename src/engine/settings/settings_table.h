#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

struct CheatSettings;
struct SettingConditionContext;
struct Settings;

enum class SettingType : std::uint8_t
{
    Bool,
    Choice,
    IntRange,
    FloatRange,
    String,
    StringList,
    Path,
};

enum class SettingPage : std::uint8_t
{
    None,
    Game,
    Display,
    Sound,
    Controls,
    Developer,
};

enum class SettingTier : std::uint8_t
{
    Basic,
    Advanced,
};

enum class ApplyMode : std::uint8_t
{
    Immediate,
    Restart,
    OnQuit,
};

struct ChoiceOption
{
    std::string_view config_name{};
    std::string_view label{};
    int value = 0;
};

struct DynamicChoice
{
    std::string config_name;
    std::string label;
};

using DynamicChoicesProvider = std::vector<DynamicChoice> (*)();

inline constexpr float kDefaultFloatStep = 0.05F;

struct SettingSpec
{
    std::string_view id{};
    SettingType type = SettingType::Bool;
    std::string_view section{};
    std::string_view key{};
    std::string_view config_section{};
    std::string_view config_key{};
    std::string_view cli_flag{};
    std::string_view cli_usage{};
    std::string_view cli_group{};
    SettingPage menu_page = SettingPage::None;
    SettingTier menu_tier = SettingTier::Basic;
    std::string_view label{};
    ApplyMode apply_mode = ApplyMode::Immediate;
    bool vanilla_off = false;
    bool save_in_bulk = true;
    bool config_as_int = false;
    std::string_view help{};
    std::string_view menu_help{};

    std::string_view menu_group{};
    std::string_view menu_section{};
    int menu_order = 0;
    std::string_view visible_when{};
    std::string_view enabled_when{};
    std::string_view parent_id{};
    bool (*is_visible)(const Settings&, const SettingConditionContext&) noexcept = nullptr;
    bool (*is_enabled)(const Settings&, const SettingConditionContext&) noexcept = nullptr;
    std::string_view disabled_reason{};
    bool advanced = false;
    bool restart_required = false;
    bool accessibility = false;
    bool cheat = false;
    bool hardcore_locked = false;
    bool experimental = false;
    std::string_view search_synonyms{};
    std::string_view preset_tags{};

    bool default_bool = false;
    int default_int = 0;
    float default_float = 0.0F;
    std::string_view default_string{};
    bool has_dynamic_choices = false;
    int int_min = 0;
    int int_max = 0;
    int int_step = 1;
    bool has_hard_int_bounds = false;
    std::int64_t hard_int_min = 0;
    std::int64_t hard_int_max = 0;
    float float_min = 0.0F;
    float float_max = 1.0F;
    float float_step = kDefaultFloatStep;
    std::string_view unit{};
    std::span<const ChoiceOption> choices{};

    bool (*get_bool)(const Settings&) = nullptr;
    void (*set_bool)(Settings&, bool) = nullptr;
    int (*get_int)(const Settings&) = nullptr;
    void (*set_int)(Settings&, int) = nullptr;
    float (*get_float)(const Settings&) = nullptr;
    void (*set_float)(Settings&, float) = nullptr;
    std::string (*get_string)(const Settings&) = nullptr;
    void (*set_string)(Settings&, std::string_view) = nullptr;
    std::vector<std::string> (*get_string_list)(const Settings&) = nullptr;
    void (*set_string_list)(Settings&, std::vector<std::string>) = nullptr;
    int (*normalize_int)(std::int64_t) = nullptr;
};

[[nodiscard]] constexpr std::int64_t SettingHardIntMin(const SettingSpec& spec) noexcept
{
    return spec.has_hard_int_bounds ? spec.hard_int_min : static_cast<std::int64_t>(spec.int_min);
}

[[nodiscard]] constexpr std::int64_t SettingHardIntMax(const SettingSpec& spec) noexcept
{
    return spec.has_hard_int_bounds ? spec.hard_int_max : static_cast<std::int64_t>(spec.int_max);
}

[[nodiscard]] std::span<const SettingSpec> SettingsTable() noexcept;

[[nodiscard]] const SettingSpec* FindSetting(std::string_view id) noexcept;

[[nodiscard]] const SettingSpec* FindSettingByKey(std::string_view section,
                                                  std::string_view key) noexcept;

[[nodiscard]] const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept;

[[nodiscard]] std::string_view SettingConfigSection(const SettingSpec& spec) noexcept;
[[nodiscard]] std::string_view SettingConfigKey(const SettingSpec& spec) noexcept;

enum class LookPreset : std::uint8_t
{
    Vanilla = 0,
    Enhanced = 1,
    Smooth = 2,
    SteamDeck = 3,
    ModernHd = 4,
    Custom = 5,
};

enum class GameplayPreset : std::uint8_t
{
    Off = 0,
    Balanced = 1,
    Dynamic = 2,
    Challenge = 3,
    Overdrive = 4,
    Custom = 5,
};

enum class AudioPreset : std::uint8_t
{
    Vanilla = 0,
    ModernStudio = 1,
    WarmAnalog = 2,
    WideCinema = 3,
    HeadphonesNight = 4,
    Custom = 5,
};

enum class FeedbackPreset : std::uint8_t
{
    VanillaOff = 0,
    SubtleTactile = 1,
    ModernImpact = 2,
    ArcadeHeavy = 3,
    HapticsOnly = 4,
    Custom = 5,
};

struct HardwareProfile
{
    int logical_cpus = 0;
    int system_ram_mib = 0;
    bool software_renderer = false;
    bool steam_deck = false;
};

[[nodiscard]] int RecommendedRewindMemoryMb(int system_ram_mib) noexcept;

[[nodiscard]] std::uint64_t RecommendedTextureScaleCacheBudgetBytes(int system_ram_mib) noexcept;

void ApplyHardwareDefaultSettings(Settings& settings, const HardwareProfile& hw) noexcept;

void ApplyLookPreset(Settings& settings, int preset) noexcept;

[[nodiscard]] int DetectLookPreset(const Settings& settings) noexcept;

void ApplyGameplayPreset(Settings& settings, int preset) noexcept;

[[nodiscard]] int DetectGameplayPreset(const Settings& settings) noexcept;

void ApplyScalingCurveDefaults(CheatSettings& cheats, int curve) noexcept;

void ApplyAudioPreset(Settings& settings, int preset) noexcept;

[[nodiscard]] int DetectAudioPreset(const Settings& settings) noexcept;

void ApplyFeedbackPreset(Settings& settings, int preset) noexcept;

[[nodiscard]] int DetectFeedbackPreset(const Settings& settings) noexcept;

bool LoadPresetToml(std::string_view toml_text, std::string_view preset_name, Settings& settings,
                    std::string* error_out = nullptr);

using ProfileSettingFilter = bool (*)(const SettingSpec&) noexcept;

[[nodiscard]] bool ApplyProfileToml(std::string_view toml_text, Settings& settings,
                                    ProfileSettingFilter allow_setting = nullptr,
                                    bool allow_glow_colors = true);

bool LoadPresetFile(const std::filesystem::path& file, Settings& settings,
                    std::string* error_out = nullptr);

bool LoadPresetFromDirectory(const std::filesystem::path& presets_dir, std::string_view name,
                             Settings& settings, std::string* error_out = nullptr);

[[nodiscard]] std::vector<std::string> ListCustomPresets(const std::filesystem::path& presets_dir);

void ApplyVanillaSettings(Settings& settings) noexcept;

[[nodiscard]] int ChoiceIndexForValue(const SettingSpec& spec, int value) noexcept;

[[nodiscard]] int ChoiceValueForIndex(const SettingSpec& spec, int index) noexcept;

[[nodiscard]] std::string_view ChoiceConfigName(const SettingSpec& spec, int value) noexcept;

class DynamicChoicesRegistry
{
public:
    void Register(std::string_view setting_id, DynamicChoicesProvider provider);
    [[nodiscard]] std::vector<DynamicChoice> Resolve(const SettingSpec& spec) const;

    void Clear() noexcept { m_providers.clear(); }

private:
    struct Slot
    {
        std::string id;
        DynamicChoicesProvider provider = nullptr;
    };

    std::vector<Slot> m_providers;
};

}
