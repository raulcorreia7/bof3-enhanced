#include "engine/settings/settings_table.h"

#include "api/runtime/gameplay.h"
#include "api/runtime/scaling_constants.h"
#include "api/runtime/scaling_math.h"
#include "api/runtime/scaling_system.h"
#include "engine/feature_flags.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_meta.h"
#include "features/cheats/cheat_settings.h"
#include "platform/video/hdr_color.h"
#include "platform/video/video.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

struct LookPresetSpec
{
    LookPreset preset;
    unsigned internal_res = kDefaultInternalRes;
    int aspect_mode = kDefaultAspectMode;
    int aa_mode = static_cast<int>(platform::AntiAliasMode::Off);
    int texture_scale = static_cast<int>(platform::TextureScale::Off);
    int tex_3d_filter = static_cast<int>(platform::TextureFilter::Nearest);
    int pixel_art_smoothing = 0;
    int battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Off);
    int present_shader = static_cast<int>(platform::OutputFilter::Nearest);
    int post_aa_mode = static_cast<int>(platform::PostAaMode::None);
    int display_effect = static_cast<int>(platform::DisplayEffect::None);
    int dither_mode = static_cast<int>(platform::DitherMode::Auto);
    bool color_24bit = false;
    bool chroma_smooth = false;
    bool linear_filter = false;
    std::optional<int> widescreen_mode = std::nullopt;
    int texture_policy = kDefaultTexturePolicy;
    bool precise_geometry = false;
    int motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Off);
    bool decoupled_render = false;
};

constexpr std::array<LookPresetSpec, 5> kLookPresets = {{
    {
        .preset = LookPreset::Vanilla,
        .internal_res = kInternalRes1x,
        .aspect_mode = kDefaultAspectMode,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = kDefaultTexturePolicy,
        .precise_geometry = false,
        .motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Off),
        .decoupled_render = false,
    },
    {
        .preset = LookPreset::Enhanced,
        .internal_res = kAutoInternalRes,
        .aspect_mode = static_cast<int>(platform::AspectMode::FourThree),
        .aa_mode = static_cast<int>(platform::AntiAliasMode::Msaa2x),
        .texture_scale = static_cast<int>(platform::TextureScale::Scale2x),
        .pixel_art_smoothing = 1,
        .battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Translucent),
        .present_shader = static_cast<int>(platform::OutputFilter::PixelArtAA),
        .post_aa_mode = static_cast<int>(platform::PostAaMode::Cmaa2),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Standard),
        .decoupled_render = true,
    },
    {
        .preset = LookPreset::Smooth,
        .internal_res = kInternalRes4x,
        .aspect_mode = static_cast<int>(platform::AspectMode::FourThree),
        .aa_mode = static_cast<int>(platform::AntiAliasMode::Msaa2x),
        .texture_scale = static_cast<int>(platform::TextureScale::Scale4x),
        .tex_3d_filter = static_cast<int>(platform::TextureFilter::SharpBilinear),
        .pixel_art_smoothing = 2,
        .battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Translucent),
        .present_shader = static_cast<int>(platform::OutputFilter::Lanczos),
        .post_aa_mode = static_cast<int>(platform::PostAaMode::Smaa),
        .dither_mode = static_cast<int>(platform::DitherMode::Deband),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Standard),
        .decoupled_render = true,
    },
    {
        .preset = LookPreset::SteamDeck,
        .internal_res = kInternalRes2x,
        .aspect_mode = static_cast<int>(platform::AspectMode::FourThree),
        .aa_mode = static_cast<int>(platform::AntiAliasMode::Msaa2x),
        .texture_scale = static_cast<int>(platform::TextureScale::Scale2x),
        .battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Translucent),
        .present_shader = static_cast<int>(platform::OutputFilter::PixelArtAA),
        .post_aa_mode = static_cast<int>(platform::PostAaMode::Fxaa),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Standard),
        .decoupled_render = true,
    },
    {
        .preset = LookPreset::ModernHd,
        .internal_res = kInternalRes4x,
        .aspect_mode = static_cast<int>(platform::AspectMode::FourThree),
        .aa_mode = static_cast<int>(platform::AntiAliasMode::Msaa2x),
        .texture_scale = static_cast<int>(platform::TextureScale::Scale4x),
        .tex_3d_filter = static_cast<int>(platform::TextureFilter::PixelArtAA),
        .pixel_art_smoothing = 2,
        .battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Translucent),
        .present_shader = static_cast<int>(platform::OutputFilter::PixelArtAA),
        .post_aa_mode = static_cast<int>(platform::PostAaMode::Cmaa2),
        .dither_mode = static_cast<int>(platform::DitherMode::Deband),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Standard),
        .decoupled_render = true,
    },
}};

constexpr int kPresetMsgSpeedNormal = 1;
constexpr int kPresetMsgSpeedInstant = 0;
constexpr int kPresetMsgSpeedFast = 2;
constexpr int kPresetMsgSpeedTurbo = 4;
constexpr int kPresetMultiplier1x = 1;
constexpr int kPresetMultiplier2x = 2;
constexpr int kPresetMultiplier3x = 3;
constexpr int kPresetMultiplier5x = 5;
constexpr int kPresetMultiplier10x = 10;
constexpr int kPresetBenchExpModern = 25;
constexpr int kPresetShopMin = runtime::detail::kShopPricePercentMin;
constexpr int kPresetPercentOff = 0;
constexpr int kPresetPercentHalf = 50;
constexpr int kPresetPercentThreeQuarters = 75;
constexpr int kPresetPercentDefault = 100;
constexpr int kPresetPercentScalingModern = 125;
constexpr int kPresetFastRunSpeedModern = 125;
constexpr int kPresetVibrationModern = 75;
constexpr int kPresetPercentHigh = 150;
constexpr int kPresetPercentDouble = 200;
constexpr int kPresetRecoveryOff = runtime::kPostBattleRecoveryOff;
constexpr int kPresetRecoveryCleanse = runtime::kPostBattleRecoveryCleanse;
constexpr int kPresetRecoveryFull = runtime::kPostBattleRecoveryFull;
constexpr int kPresetFieldRegenOff = 0;
constexpr int kPresetFieldRegenLight = 1;
constexpr int kPresetFieldRegenStrong = 3;
constexpr int kPresetFieldRegenLightPercent = 50;
constexpr int kPresetFieldRegenStrongPercent = 200;
constexpr int kPresetMasterPenaltyRetail = 0;
constexpr int kPresetMasterPenaltyHalf = 1;
constexpr int kPresetMasterPenaltyNone = 2;
constexpr int kPresetLevelingBoost = 200;

struct GameplayPresetSpec
{
    GameplayPreset preset;
    runtime::RngMode rng_mode = runtime::RngMode::Original;
    int message_speed = kPresetMsgSpeedNormal;
    bool fast_cd_load = false;
    bool loading_turbo = false;
    bool fast_run = false;
    std::optional<int> fast_run_speed = std::nullopt;
    bool always_run = false;
    bool always_sort = false;
    int zenny_multiplier = kPresetMultiplier1x;
    int drop_rate_multiplier = kPresetMultiplier1x;
    int item_multiplier = kPresetMultiplier1x;
    int fish_multiplier = kPresetMultiplier1x;
    int bench_exp_percent = kPresetPercentOff;
    int encounter_rate = kPresetPercentDefault;
    bool no_random_encounters = false;
    int post_battle_recovery = kPresetRecoveryOff;
    int field_step_regen = kPresetFieldRegenOff;
    int field_step_regen_percent = kPresetPercentOff;
    int ap_cost_percent = kPresetPercentDefault;
    int dragon_ap_percent = kPresetPercentDefault;
    int shop_buy_percent = kPresetPercentDefault;
    int shop_sell_percent = kPresetPercentDefault;
    bool master_learn_all = false;
    int master_penalty_mode = kPresetMasterPenaltyRetail;
    bool free_skill_notes = false;
    int leveling_speed = runtime::detail::kLevelingSpeedNeutralPercent;
    int difficulty_scaling_mode = runtime::kDifficultyModeOff;
    int monster_level_scaling = runtime::kAreaScalingOff;
    int monster_level_offset = 0;
    int monster_level_target = 0;
    int world_tier = runtime::detail::kWorldTierNeutral;
    int dragon_trial_director = runtime::kDirectorOff;
    int learn_rate_mode = 0;
    int steal_rate_mode = 0;
    int escape_rate_mode = 0;
    int learn_rate_percent = kPresetPercentDefault;
    int steal_rate_percent = kPresetPercentDefault;
    int escape_rate_percent = kPresetPercentDefault;
    int scaling_curve = 0;
    bool overdrive_scaling = false;
    int enemy_pack_scaling = runtime::detail::kEnemyPackDefault;
    int boss_scaling_mode = runtime::detail::kBossScalingNative;
    int max_level = runtime::detail::kMaxLevelRetail;
    int magic_int_scaling = kPresetPercentOff;
    int battle_regen_percent = kPresetPercentOff;
    int healing_int_scaling = kPresetPercentOff;
    int skill_pwr_scaling = kPresetPercentOff;
    int crit_agi_scaling = kPresetPercentOff;
    int turn_speed_scaling = kPresetPercentOff;
    int spell_crit_percent = kPresetPercentOff;
    int party_change_anywhere = runtime::kPartyChangeOff;
    std::optional<int> vibration_strength = std::nullopt;
};

constexpr std::array<GameplayPresetSpec, 6> kGameplayPresets = {{
    {
        .preset = GameplayPreset::Vanilla,
        .vibration_strength = kPresetPercentOff,
    },
    {
        .preset = GameplayPreset::Modern,
        .rng_mode = runtime::RngMode::Modern,
        .message_speed = kPresetMsgSpeedFast,
        .fast_cd_load = true,
        .loading_turbo = true,
        .fast_run = true,
        .fast_run_speed = kPresetFastRunSpeedModern,
        .always_run = true,
        .always_sort = true,
        .zenny_multiplier = kPresetMultiplier2x,
        .drop_rate_multiplier = kPresetMultiplier3x,
        .item_multiplier = kPresetMultiplier2x,
        .fish_multiplier = kPresetMultiplier3x,
        .bench_exp_percent = kPresetBenchExpModern,
        .post_battle_recovery = kPresetRecoveryCleanse,
        .field_step_regen = kPresetFieldRegenLight,
        .field_step_regen_percent = kPresetFieldRegenLightPercent,
        .master_learn_all = true,
        .master_penalty_mode = kPresetMasterPenaltyHalf,
        .leveling_speed = kPresetPercentScalingModern,
        .monster_level_scaling = runtime::kAreaScalingOff,
        .monster_level_offset = 0,
        .learn_rate_mode = 1,
        .steal_rate_mode = 1,
        .escape_rate_mode = 3,
        .scaling_curve = 1,
        .boss_scaling_mode = runtime::detail::kBossScalingNative,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .magic_int_scaling = kPresetPercentScalingModern,
        .battle_regen_percent = kPresetPercentScalingModern,
        .healing_int_scaling = kPresetPercentScalingModern,
        .skill_pwr_scaling = kPresetPercentScalingModern,
        .crit_agi_scaling = kPresetPercentScalingModern,
        .turn_speed_scaling = kPresetPercentScalingModern,
        .spell_crit_percent = runtime::detail::kSpellCritDefaultModern,
        .party_change_anywhere = runtime::kPartyChangeJoined,
        .vibration_strength = kPresetVibrationModern,
    },
    {
        .preset = GameplayPreset::Story,
        .rng_mode = runtime::RngMode::Modern,
        .message_speed = kPresetMsgSpeedInstant,
        .fast_cd_load = true,
        .loading_turbo = true,
        .fast_run = true,
        .always_run = true,
        .bench_exp_percent = kPresetPercentDefault,
        .encounter_rate = kPresetPercentOff,
        .no_random_encounters = true,
        .post_battle_recovery = kPresetRecoveryFull,
        .field_step_regen = kPresetFieldRegenStrong,
        .field_step_regen_percent = kPresetFieldRegenStrongPercent,
        .ap_cost_percent = kPresetPercentOff,
        .dragon_ap_percent = kPresetPercentOff,
        .shop_buy_percent = kPresetPercentHalf,
        .shop_sell_percent = kPresetPercentHalf,
        .master_penalty_mode = kPresetMasterPenaltyNone,
        .free_skill_notes = true,
        .leveling_speed = kPresetLevelingBoost,
        .learn_rate_mode = 3,
        .steal_rate_mode = 4,
        .escape_rate_mode = 2,
        .scaling_curve = 1,
        .magic_int_scaling = kPresetPercentDefault,
        .battle_regen_percent = kPresetPercentDefault,
        .healing_int_scaling = kPresetPercentDefault,
        .skill_pwr_scaling = kPresetPercentDefault,
        .crit_agi_scaling = kPresetPercentDefault,
        .turn_speed_scaling = kPresetPercentDefault,
        .spell_crit_percent = runtime::detail::kSpellCritDefaultModern,
    },
    {
        .preset = GameplayPreset::FastGrind,
        .rng_mode = runtime::RngMode::Modern,
        .message_speed = kPresetMsgSpeedTurbo,
        .fast_cd_load = true,
        .loading_turbo = true,
        .fast_run = true,
        .always_run = true,
        .zenny_multiplier = kPresetMultiplier5x,
        .drop_rate_multiplier = kPresetMultiplier5x,
        .bench_exp_percent = kPresetPercentDefault,
        .encounter_rate = kPresetPercentDouble,
        .post_battle_recovery = kPresetRecoveryFull,
        .field_step_regen = kPresetFieldRegenStrong,
        .field_step_regen_percent = kPresetFieldRegenStrongPercent,
        .ap_cost_percent = kPresetPercentOff,
        .dragon_ap_percent = kPresetPercentOff,
        .master_penalty_mode = kPresetMasterPenaltyNone,
        .free_skill_notes = true,
        .leveling_speed = kPresetLevelingBoost,
        .monster_level_scaling = runtime::kAreaScalingOff,
        .learn_rate_mode = 4,
        .steal_rate_mode = 3,
        .escape_rate_mode = 2,
        .scaling_curve = 1,
        .boss_scaling_mode = runtime::detail::kBossScalingNative,
        .magic_int_scaling = kPresetPercentDefault,
        .battle_regen_percent = kPresetPercentDefault,
        .healing_int_scaling = kPresetPercentDefault,
        .skill_pwr_scaling = kPresetPercentDefault,
        .crit_agi_scaling = kPresetPercentDefault,
        .turn_speed_scaling = kPresetPercentDefault,
        .spell_crit_percent = runtime::detail::kSpellCritDefaultModern,
    },
    {
        .preset = GameplayPreset::Hardcore,
        .rng_mode = runtime::RngMode::RawModern,
        .loading_turbo = true,
        .encounter_rate = kPresetPercentHigh,
        .ap_cost_percent = kPresetPercentHigh,
        .dragon_ap_percent = kPresetPercentHigh,
        .shop_buy_percent = kPresetPercentHigh,
        .shop_sell_percent = kPresetPercentThreeQuarters,
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .monster_level_scaling = runtime::kAreaScalingOff,
        .monster_level_offset = 0,
        .world_tier = 3,
        .boss_scaling_mode = runtime::detail::kBossScalingNative,
    },
    {
        .preset = GameplayPreset::Sandbox,
        .rng_mode = runtime::RngMode::Lucky,
        .message_speed = kPresetMsgSpeedInstant,
        .fast_cd_load = true,
        .loading_turbo = true,
        .fast_run = true,
        .always_run = true,
        .zenny_multiplier = kPresetMultiplier10x,
        .drop_rate_multiplier = kPresetMultiplier10x,
        .bench_exp_percent = kPresetPercentDefault,
        .encounter_rate = kPresetPercentOff,
        .no_random_encounters = true,
        .post_battle_recovery = kPresetRecoveryFull,
        .field_step_regen = kPresetFieldRegenStrong,
        .field_step_regen_percent = kPresetFieldRegenStrongPercent,
        .ap_cost_percent = kPresetPercentOff,
        .dragon_ap_percent = kPresetPercentOff,
        .shop_buy_percent = kPresetShopMin,
        .shop_sell_percent = kPresetShopMin,
        .master_penalty_mode = kPresetMasterPenaltyNone,
        .free_skill_notes = true,
        .leveling_speed = kPresetLevelingBoost,
        .learn_rate_mode = 3,
        .steal_rate_mode = 4,
        .escape_rate_mode = 2,
        .scaling_curve = 4,
        .boss_scaling_mode = runtime::detail::kBossScalingTiered,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .magic_int_scaling = kPresetPercentDefault,
        .battle_regen_percent = kPresetPercentDefault,
        .healing_int_scaling = kPresetPercentDefault,
        .skill_pwr_scaling = kPresetPercentDefault,
        .crit_agi_scaling = kPresetPercentDefault,
        .turn_speed_scaling = kPresetPercentDefault,
        .spell_crit_percent = runtime::detail::kSpellCritDefaultModern,
    },
}};

using ConfigLocationPair = std::pair<std::string_view, std::string_view>;

ConfigLocationPair AudioConfigLocation(std::string_view id, std::string_view key)
{
    if (id == "audio.volume" || id == "audio.muted" || id == "audio.music_volume" ||
        id == "audio.sfx_volume")
    {
        return {"audio.volume", key};
    }
    if (id.starts_with("audio.mute_") || id == "audio.pause_on_focus_loss")
    {
        return {"audio.behavior", key};
    }
    return {"audio.output", key};
}

ConfigLocationPair QolConfigLocation(std::string_view id, std::string_view key)
{
    if (id == "qol.fast_forward_audio")
    {
        return {"audio.behavior", "fast_forward_audio"};
    }
    if (id == "qol.fast_forward_speed" || id == "qol.fast_forward_mode" ||
        id == "qol.battle_fast_forward" || id == "qol.fast_cd_load")
    {
        return {"gameplay.speed", key};
    }
    return {"gameplay.qol", key};
}

ConfigLocationPair VideoScreenLocation(std::string_view id, std::string_view key)
{
    if (id == "video.look_preset" || id == "video.vsync" || id == "video.frame_limit" ||
        id == "video.decoupled_render")
    {
        return {"display", key};
    }
    if (id == "video.fullscreen")
    {
        return {"display.window", key};
    }
    if (id == "video.internal_res" || id == "video.aspect" || id == "video.widescreen")
    {
        return {"display.resolution", key};
    }
    return {};
}

ConfigLocationPair VideoTextureLocation(std::string_view id, std::string_view key)
{
    if (id == "video.tex_3d_filter")
    {
        return {"display.rendering", "texture_filter"};
    }
    if (id == "video.aa_mode")
    {
        return {"display.rendering", "aa"};
    }
    if (id == "video.texture_scale" || id == "video.texture_policy" ||
        id == "video.precise_geometry" || id == "video.motion_interpolation")
    {
        return {"display.rendering", key};
    }
    if (id == "video.present_shader")
    {
        return {"display.filters", "output_filter"};
    }
    if (id == "video.post_aa" || id == "video.display_effect" || id == "video.cas_sharpness")
    {
        return {"display.filters", key};
    }
    return {};
}

ConfigLocationPair VideoColorHUDLocation(std::string_view id, std::string_view key)
{
    if (id == "video.dither" || id == "video.color_24bit" || id == "video.chroma_smooth" ||
        id == "video.hdr" || id == "video.hdr_peak_nits" || id == "video.hdr_paper_white_nits" ||
        id == "video.tonemap")
    {
        return {"display.color", key};
    }
    if (id == "video.metrics_hud_mode")
    {
        return {"display.hud", "metrics_hud"};
    }
    if (id == "video.hud_opacity" || id == "video.hud_corner" || id == "video.ui_font")
    {
        return {"display.hud", key};
    }
    if (id == "video.flash_reduction")
    {
        return {"display.accessibility", key};
    }
    return {};
}

ConfigLocationPair VideoRenderLocation(std::string_view id, std::string_view key)
{
    if (const auto texture = VideoTextureLocation(id, key); !texture.first.empty())
    {
        return texture;
    }
    return VideoColorHUDLocation(id, key);
}

ConfigLocationPair VideoConfigLocation(std::string_view id, std::string_view key)
{
    if (const auto screen = VideoScreenLocation(id, key); !screen.first.empty())
    {
        return screen;
    }
    if (const auto render = VideoRenderLocation(id, key); !render.first.empty())
    {
        return render;
    }
    if (id == "video.debug_vram")
    {
        return {"system.developer", key};
    }
    return {"display.atmosphere", key};
}

ConfigLocationPair
LookupConfigLocation(std::string_view id, std::string_view key,
                     std::span<const std::pair<std::string_view, std::string_view>> table)
{
    for (const auto& [entry_id, mapped_section] : table)
    {
        if (id == entry_id)
        {
            return {mapped_section, key};
        }
    }
    return {};
}

ConfigLocationPair GameplayConfigLocation(std::string_view id, std::string_view section,
                                          std::string_view key)
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 27> kMap{{
        {"gameplay.input_display", "display.hud"},
        {"gameplay.info_panel", "display.hud"},
        {"gameplay.glyph_style", "controls.prompts"},
        {"gameplay.vibration_strength", "controls.options"},
        {"gameplay.vibration_combat", "controls.options"},
        {"gameplay.vibration_field", "controls.options"},
        {"gameplay.vibration_ui", "controls.options"},
        {"gameplay.screen_shake", "controls.options"},
        {"gameplay.turbo_confirm", "controls.options"},
        {"gameplay.touch_opacity", "controls.touch"},
        {"gameplay.touch_scale", "controls.touch"},
        {"gameplay.touch_layout", "controls.touch"},
        {"gameplay.touch_stick_mode", "controls.touch"},
        {"gameplay.touch_haptics", "controls.touch"},
        {"gameplay.touch_auto_dim", "controls.touch"},
        {"gameplay.developer_mode", "system.developer"},
        {"gameplay.loading_turbo", "gameplay.speed"},
        {"gameplay.asset_cache", "gameplay.speed"},
        {"gameplay.async_texture_decode", "gameplay.speed"},
        {"gameplay.rewind_enabled", "gameplay.recovery"},
        {"gameplay.rewind_memory_mb", "gameplay.recovery"},
        {"gameplay.async_rewind", "gameplay.recovery"},
        {"gameplay.suspend_on_quit", "gameplay.recovery"},
        {"gameplay.crash_backup_minutes", "gameplay.recovery"},
        {"gameplay.auto_save_area", "gameplay.recovery"},
        {"gameplay.master_alert", "gameplay.qol"},
        {"gameplay.mode_preset", "gameplay.qol"},
    }};
    if (const auto mapped = LookupConfigLocation(id, key, kMap); !mapped.first.empty())
    {
        return mapped;
    }
    return {section, key};
}

ConfigLocationPair CheatsCombatLocation(std::string_view id, std::string_view key)
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 39> kMap{{
        {"cheats.leveling_speed", "cheats.rewards"},
        {"cheats.zenny_multiplier", "cheats.rewards"},
        {"cheats.drop_rate_multiplier", "cheats.rewards"},
        {"cheats.item_multiplier", "cheats.rewards"},
        {"cheats.bench_exp_percent", "cheats.rewards"},
        {"cheats.post_battle_recovery", "cheats.battle"},
        {"cheats.battle_regen_percent", "cheats.battle"},
        {"cheats.ap_cost_percent", "cheats.battle"},
        {"cheats.dragon_ap_percent", "cheats.battle"},
        {"cheats.uncapped_damage", "cheats.battle"},
        {"cheats.escape_rate_mode", "cheats.battle"},
        {"cheats.escape_rate_percent", "cheats.battle"},
        {"cheats.rng_mode", "cheats.battle"},
        {"cheats.scaling_curve", "cheats.scaling"},
        {"cheats.overdrive_scaling", "cheats.scaling"},
        {"cheats.enemy_pack_scaling", "cheats.scaling"},
        {"cheats.boss_scaling_mode", "cheats.scaling"},
        {"cheats.difficulty_scaling_mode", "cheats.scaling"},
        {"cheats.max_level", "cheats.scaling"},
        {"cheats.magic_int_scaling", "cheats.scaling"},
        {"cheats.healing_int_scaling", "cheats.scaling"},
        {"cheats.skill_pwr_scaling", "cheats.scaling"},
        {"cheats.crit_agi_scaling", "cheats.scaling"},
        {"cheats.turn_speed_scaling", "cheats.scaling"},
        {"cheats.spell_crit_percent", "cheats.scaling"},
        {"cheats.monster_level_scaling", "cheats.scaling"},
        {"cheats.monster_level_offset", "cheats.scaling"},
        {"cheats.monster_level_target", "cheats.scaling"},
        {"cheats.dragon_trial", "cheats.scaling"},
        {"cheats.dragon_trial_director", "cheats.scaling"},
        {"cheats.learn_rate_mode", "cheats.skills"},
        {"cheats.learn_rate_percent", "cheats.skills"},
        {"cheats.steal_rate_mode", "cheats.skills"},
        {"cheats.steal_rate_percent", "cheats.skills"},
        {"cheats.master_learn_all", "cheats.skills"},
        {"cheats.master_penalty_mode", "cheats.skills"},
        {"cheats.master_level_mode", "cheats.skills"},
        {"cheats.free_skill_notes", "cheats.skills"},
        {"cheats.level_lock", "cheats.level_lock"},
    }};
    return LookupConfigLocation(id, id == "cheats.rng_mode" ? "rng" : key, kMap);
}

ConfigLocationPair CheatsProgressLocation(std::string_view id, std::string_view key)
{
    if (id == "cheats.no_random_encounters" || id == "cheats.encounter_rate" ||
        id == "cheats.field_step_regen" || id == "cheats.field_step_regen_percent" ||
        id == "cheats.desert_water_mode" || id == "cheats.shop_buy_percent" ||
        id == "cheats.shop_sell_percent" || id == "cheats.party_change_anywhere")
    {
        return {"cheats.exploration", key};
    }
    if (id == "cheats.fish_multiplier" || id == "cheats.fishing_tension_mode" ||
        id == "cheats.keep_fishing_lure")
    {
        return {"cheats.minigames", key};
    }
    return {};
}

ConfigLocationPair CheatsConfigLocation(std::string_view id, std::string_view section,
                                        std::string_view key)
{
    if (const auto combat = CheatsCombatLocation(id, key); !combat.first.empty())
    {
        return combat;
    }
    if (const auto progress = CheatsProgressLocation(id, key); !progress.first.empty())
    {
        return progress;
    }
    return {section, key};
}

ConfigLocationPair ConfigLocation(std::string_view id, std::string_view section,
                                  std::string_view key)
{
    constexpr std::array<std::pair<std::string_view, std::string_view>, 8> kPrefixLocations{{
        {"saves.", "saves"},
        {"log.", "system.log"},
        {"updates.", "system.updates"},
        {"content.", "system.content"},
        {"mods.", "mods"},
        {"radial.", "controls.radial"},
        {"fixes.", "gameplay.fixes"},
        {"debug.", "system.developer"},
    }};
    for (const auto& [prefix, mapped] : kPrefixLocations)
    {
        if (id.starts_with(prefix))
        {
            return {mapped, key};
        }
    }
    if (id == "disc.path")
    {
        return {"disc", "path"};
    }
    if (id == "window.width" || id == "window.height")
    {
        return {"display.window", key};
    }
    if (id.starts_with("audio."))
    {
        return AudioConfigLocation(id, key);
    }
    if (id.starts_with("video."))
    {
        return VideoConfigLocation(id, key);
    }
    if (id.starts_with("qol."))
    {
        return QolConfigLocation(id, key);
    }
    if (id.starts_with("gameplay."))
    {
        return GameplayConfigLocation(id, section, key);
    }
    if (id.starts_with("cheats."))
    {
        return CheatsConfigLocation(id, section, key);
    }
    return {section, key};
}

constexpr auto kCanonicalConfigSections = std::to_array<std::string_view>({
    "display",
    "display.window",
    "display.resolution",
    "display.rendering",
    "display.filters",
    "display.color",
    "display.hud",
    "display.accessibility",
    "display.atmosphere",
    "audio.volume",
    "audio.output",
    "audio.behavior",
    "gameplay.speed",
    "gameplay.qol",
    "gameplay.fixes",
    "gameplay.recovery",
    "cheats.rewards",
    "cheats.battle",
    "cheats.scaling",
    "cheats.skills",
    "cheats.exploration",
    "cheats.minigames",
    "cheats.level_lock",
    "controls.options",
    "controls.prompts",
    "controls.radial",
    "controls.touch",
    "mods",
    "achievements",
    "system.updates",
    "system.content",
    "system.log",
    "system.developer",
    "saves",
    "disc",
});

std::vector<SettingSpec> BuildCombinedSettingsTable()
{
    const std::array<std::span<const SettingSpec>, 6> groups = {
        runtime::detail::DisplaySettings(),  runtime::detail::SceneSettings(),
        runtime::detail::AudioSettings(),    runtime::detail::CheatsSettings(),
        runtime::detail::GameplaySettings(), runtime::detail::UpdatesSettings(),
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
    for (SettingSpec& spec : combined)
    {
        const auto [config_section, config_key] = ConfigLocation(spec.id, spec.section, spec.key);
        spec.config_section = config_section;
        spec.config_key = config_key;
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
    return FindSpec([id](const SettingSpec& s) { return s.id == id; });
}

const SettingSpec* FindSettingByKey(std::string_view section, std::string_view key) noexcept
{
    return FindSpec([section, key](const SettingSpec& s)
                    { return SettingConfigSection(s) == section && SettingConfigKey(s) == key; });
}

const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept
{
    return cli_flag.empty()
               ? nullptr
               : FindSpec([cli_flag](const SettingSpec& s) { return s.cli_flag == cli_flag; });
}

std::string_view SettingConfigSection(const SettingSpec& spec) noexcept
{
    return spec.config_section.empty() ? spec.section : spec.config_section;
}

std::string_view SettingConfigKey(const SettingSpec& spec) noexcept
{
    return spec.config_key.empty() ? spec.key : spec.config_key;
}

std::span<const std::string_view> SettingConfigSectionOrder() noexcept
{
    return kCanonicalConfigSections;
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
        spec.set_int(settings, spec.default_int);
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
bool MatchesLookDisplay(const Settings& s, const LookPresetSpec& p) noexcept
{
    return s.internal_res == p.internal_res && s.aspect_mode == p.aspect_mode &&
           (!p.widescreen_mode || s.widescreen_mode == *p.widescreen_mode) &&
           s.aa_mode == p.aa_mode && s.texture_policy == p.texture_policy &&
           s.precise_geometry == p.precise_geometry &&
           s.battle_occlusion_reveal == p.battle_occlusion_reveal &&
           s.motion_interpolation == p.motion_interpolation &&
           s.decoupled_render == p.decoupled_render;
}

bool MatchesLookFilters(const Settings& s, const LookPresetSpec& p) noexcept
{
    return s.texture_scale == p.texture_scale && s.tex_3d_filter == p.tex_3d_filter &&
           s.pixel_art_smoothing == p.pixel_art_smoothing && s.present_shader == p.present_shader &&
           s.post_aa_mode == p.post_aa_mode && s.display_effect == p.display_effect &&
           s.dither_mode == p.dither_mode && s.color_24bit == p.color_24bit &&
           s.chroma_smooth == p.chroma_smooth && s.linear_filter == p.linear_filter;
}

bool MatchesLookPreset(const Settings& s, const LookPresetSpec& p) noexcept
{
    return MatchesLookDisplay(s, p) && MatchesLookFilters(s, p);
}

bool MatchesGameplayCore(const Settings& s, const GameplayPresetSpec& p) noexcept
{
    const CheatSettings& c = s.cheats;
    return s.rng_mode == p.rng_mode && s.message_speed == p.message_speed &&
           s.fast_cd_load == p.fast_cd_load && s.loading_turbo == p.loading_turbo &&
           c.fast_run == p.fast_run &&
           (!p.fast_run_speed || c.fast_run_speed == *p.fast_run_speed) &&
           c.always_run == p.always_run && c.always_sort == p.always_sort &&
           c.zenny_multiplier == p.zenny_multiplier &&
           c.drop_rate_multiplier == p.drop_rate_multiplier &&
           c.item_multiplier == p.item_multiplier && c.fish_multiplier == p.fish_multiplier &&
           c.bench_exp_percent == p.bench_exp_percent &&
           c.party_change_anywhere == p.party_change_anywhere;
}

bool MatchesGameplayEconomy(const CheatSettings& c, const GameplayPresetSpec& p) noexcept
{
    return c.encounter_rate == p.encounter_rate &&
           c.no_random_encounters == p.no_random_encounters &&
           c.post_battle_recovery == p.post_battle_recovery &&
           c.field_step_regen == p.field_step_regen &&
           c.field_step_regen_percent == p.field_step_regen_percent &&
           c.ap_cost_percent == p.ap_cost_percent && c.dragon_ap_percent == p.dragon_ap_percent &&
           c.shop_buy_percent == p.shop_buy_percent && c.shop_sell_percent == p.shop_sell_percent;
}

bool MatchesGameplayScaling(const CheatSettings& c, const GameplayPresetSpec& p) noexcept
{
    return c.leveling_speed == p.leveling_speed &&
           c.difficulty_scaling_mode == p.difficulty_scaling_mode &&
           c.monster_level_scaling == p.monster_level_scaling &&
           c.monster_level_offset == p.monster_level_offset &&
           c.monster_level_target == p.monster_level_target && c.world_tier == p.world_tier &&
           c.dragon_trial_director == p.dragon_trial_director &&
           c.master_learn_all == p.master_learn_all &&
           c.master_penalty_mode == p.master_penalty_mode &&
           c.free_skill_notes == p.free_skill_notes && c.learn_rate_mode == p.learn_rate_mode &&
           c.steal_rate_mode == p.steal_rate_mode && c.escape_rate_mode == p.escape_rate_mode &&
           c.learn_rate_percent == p.learn_rate_percent &&
           c.steal_rate_percent == p.steal_rate_percent &&
           c.escape_rate_percent == p.escape_rate_percent && c.scaling_curve == p.scaling_curve &&
           c.overdrive_scaling == p.overdrive_scaling &&
           c.enemy_pack_scaling == p.enemy_pack_scaling &&
           c.boss_scaling_mode == p.boss_scaling_mode && c.max_level == p.max_level &&
           c.magic_int_scaling == p.magic_int_scaling &&
           c.battle_regen_percent == p.battle_regen_percent &&
           c.healing_int_scaling == p.healing_int_scaling &&
           c.skill_pwr_scaling == p.skill_pwr_scaling && c.crit_agi_scaling == p.crit_agi_scaling &&
           c.turn_speed_scaling == p.turn_speed_scaling &&
           c.spell_crit_percent == p.spell_crit_percent;
}

bool MatchesGameplayPreset(const Settings& s, const GameplayPresetSpec& p) noexcept
{
    return MatchesGameplayCore(s, p) && MatchesGameplayEconomy(s.cheats, p) &&
           MatchesGameplayScaling(s.cheats, p);
}
}

void ClearSceneVisualEffects(Settings& settings) noexcept
{
    settings.radiance_cascades = 0;
    settings.radiance_all_lighting = false;
    settings.soft_shadows = 0;
    settings.ambient_occlusion = 0;
    settings.water_effects = 0;
    settings.scene_detail = 0;
    settings.environment_light = false;
    settings.area_atmospheres = false;
    settings.ambient_particles = 0;
    settings.day_night_cycle = 0;
    settings.weather = 0;
    settings.color_grade = 0;
    settings.mist = 0;
    settings.depth_fog = 0;
    settings.rim_lighting = 0;
    settings.light_shafts = 0;
    settings.surface_sheen = 0;
    settings.depth_of_field = 0;
    settings.bloom = 0;
    settings.contact_shadows = 0;
    settings.pbr_micro_relief = 0;
    settings.dynamic_caustics = 0;
    settings.spell_impact_fx = 0;
    settings.cinematic_vignette = 0;
    settings.sprite_lighting = 0;
    settings.spell_particles = 0;
    settings.spell_geometry_polish = 0;
    settings.gi_bounce = 0;
    settings.character_micro_fx = 0;
    settings.transition_polish = 0;
    settings.reactive_world_light = 0;
    settings.pbr_shading = 0;
    settings.shadow_maps = 0;
    settings.combat_particles = 0;
    settings.status_aura_fx = 0;
    settings.battle_modern_fx = 0;
    settings.experimental_pbr_mode = 0;
    settings.experimental_shadow_mode = 0;
    settings.experimental_spell_aura_mode = 0;
    settings.yoshikawa_style = 0;
    settings.footstep_particles = 0;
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
    settings.aspect_mode = p.aspect_mode;
    if (p.widescreen_mode)
    {
        settings.widescreen_mode = *p.widescreen_mode;
    }
    settings.aa_mode = p.aa_mode;
    settings.texture_policy = p.texture_policy;
    settings.precise_geometry = p.precise_geometry;
    settings.motion_interpolation = p.motion_interpolation;
    settings.decoupled_render = p.decoupled_render;
    settings.texture_scale = p.texture_scale;
    settings.tex_3d_filter = p.tex_3d_filter;
    settings.pixel_art_smoothing = p.pixel_art_smoothing;
    settings.battle_occlusion_reveal = p.battle_occlusion_reveal;
    settings.present_shader = p.present_shader;
    settings.post_aa_mode = p.post_aa_mode;
    settings.display_effect = p.display_effect;
    settings.dither_mode = p.dither_mode;
    settings.color_24bit = p.color_24bit;
    settings.chroma_smooth = p.chroma_smooth;
    settings.linear_filter = p.linear_filter;
    ClearSceneVisualEffects(settings);
}

namespace
{
void ApplyGameplayPresetScaling(CheatSettings& c, const GameplayPresetSpec& p) noexcept
{
    c.leveling_speed = p.leveling_speed;
    c.difficulty_scaling_mode = p.difficulty_scaling_mode;
    c.monster_level_scaling = p.monster_level_scaling;
    c.monster_level_offset = p.monster_level_offset;
    c.monster_level_target = p.monster_level_target;
    c.world_tier = p.world_tier;
    c.dragon_trial_director = p.dragon_trial_director;
    c.learn_rate_mode = p.learn_rate_mode;
    c.steal_rate_mode = p.steal_rate_mode;
    c.escape_rate_mode = p.escape_rate_mode;
    c.learn_rate_percent = p.learn_rate_percent;
    c.steal_rate_percent = p.steal_rate_percent;
    c.escape_rate_percent = p.escape_rate_percent;
    c.scaling_curve = p.scaling_curve;
    c.overdrive_scaling = p.overdrive_scaling;
    c.enemy_pack_scaling = p.enemy_pack_scaling;
    c.boss_scaling_mode = p.boss_scaling_mode;
    c.max_level = p.max_level;
    c.magic_int_scaling = p.magic_int_scaling;
    c.battle_regen_percent = p.battle_regen_percent;
    c.healing_int_scaling = p.healing_int_scaling;
    c.skill_pwr_scaling = p.skill_pwr_scaling;
    c.crit_agi_scaling = p.crit_agi_scaling;
    c.turn_speed_scaling = p.turn_speed_scaling;
    c.spell_crit_percent = p.spell_crit_percent;
}
} // namespace

void ApplyGameplayPreset(Settings& settings, int preset) noexcept
{
    const std::span presets(kGameplayPresets);
    const auto it = std::ranges::find(presets, static_cast<GameplayPreset>(preset),
                                      &GameplayPresetSpec::preset);
    if (it == presets.end())
    {
        return;
    }
    const GameplayPresetSpec& p = *it;
    CheatSettings& c = settings.cheats;
    settings.rng_mode = p.rng_mode;
    settings.message_speed = p.message_speed;
    settings.fast_cd_load = p.fast_cd_load;
    settings.loading_turbo = p.loading_turbo;
    if (p.vibration_strength.has_value())
    {
        settings.vibration_strength = *p.vibration_strength;
    }
    c.fast_run = p.fast_run;
    if (p.fast_run_speed)
    {
        c.fast_run_speed = *p.fast_run_speed;
    }
    c.always_run = p.always_run;
    c.always_sort = p.always_sort;
    c.zenny_multiplier = p.zenny_multiplier;
    c.drop_rate_multiplier = p.drop_rate_multiplier;
    c.item_multiplier = p.item_multiplier;
    c.fish_multiplier = p.fish_multiplier;
    c.bench_exp_percent = p.bench_exp_percent;
    c.encounter_rate = p.encounter_rate;
    c.no_random_encounters = p.no_random_encounters;
    c.post_battle_recovery = p.post_battle_recovery;
    c.field_step_regen = p.field_step_regen;
    c.field_step_regen_percent = p.field_step_regen_percent;
    c.ap_cost_percent = p.ap_cost_percent;
    c.dragon_ap_percent = p.dragon_ap_percent;
    c.shop_buy_percent = p.shop_buy_percent;
    c.shop_sell_percent = p.shop_sell_percent;
    c.master_learn_all = p.master_learn_all;
    c.master_penalty_mode = p.master_penalty_mode;
    c.free_skill_notes = p.free_skill_notes;
    c.party_change_anywhere = p.party_change_anywhere;
    ApplyGameplayPresetScaling(c, p);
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

int DetectGameplayPreset(const Settings& settings) noexcept
{
    for (const GameplayPresetSpec& preset : kGameplayPresets)
    {
        if (MatchesGameplayPreset(settings, preset))
        {
            return static_cast<int>(preset.preset);
        }
    }
    return static_cast<int>(GameplayPreset::Custom);
}

namespace
{

struct AudioPresetSpec
{
    AudioPreset preset;
    int mix_quality = 0;
    int voice_interpolation = 0;
    int character = 0;
    float stereo_width = 1.0F;
    bool low_pass = false;
    int latency_mode = 1;
};

constexpr std::array<AudioPresetSpec, 5> kAudioPresets = {{
    {AudioPreset::Vanilla, 0, 0, 0, 1.00F, false, 1},
    {AudioPreset::ModernStudio, 1, 2, 2, 1.10F, false, 0},
    {AudioPreset::WarmAnalog, 1, 1, 1, 1.00F, true, 1},
    {AudioPreset::WideCinema, 1, 2, 2, 1.35F, false, 1},
    {AudioPreset::HeadphonesNight, 1, 1, 1, 0.85F, true, 2},
}};

[[nodiscard]] bool MatchesAudioPreset(const Settings& s, const AudioPresetSpec& p) noexcept
{
    constexpr float kWidthEps = 0.005F;
    const float dw = s.audio_stereo_width - p.stereo_width;
    const float abs_dw = dw < 0.0F ? -dw : dw;
    return s.audio_mix_quality == p.mix_quality &&
           s.audio_voice_interpolation == p.voice_interpolation &&
           s.audio_character == p.character && abs_dw <= kWidthEps &&
           s.audio_low_pass == p.low_pass && s.audio_latency_mode == p.latency_mode;
}

struct FeedbackPresetSpec
{
    FeedbackPreset preset;
    int vibration_strength = 0;
    int screen_shake = 0;
    bool vibration_combat = false;
    bool vibration_field = false;
    bool vibration_ui = false;
    bool audio_ducking = false;
};

constexpr std::array<FeedbackPresetSpec, 5> kFeedbackPresets = {{
    {FeedbackPreset::VanillaOff, 0, 0, false, false, false, false},
    {FeedbackPreset::SubtleTactile, 40, 20, true, true, true, false},
    {FeedbackPreset::ModernImpact, 75, 50, true, true, true, true},
    {FeedbackPreset::ArcadeHeavy, 100, 90, true, true, true, true},
    {FeedbackPreset::HapticsOnly, 80, 0, true, true, true, false},
}};

[[nodiscard]] bool MatchesFeedbackPreset(const Settings& s, const FeedbackPresetSpec& p) noexcept
{
    return s.vibration_strength == p.vibration_strength && s.screen_shake == p.screen_shake &&
           s.vibration_combat == p.vibration_combat && s.vibration_field == p.vibration_field &&
           s.vibration_ui == p.vibration_ui && s.feedback_audio_ducking == p.audio_ducking;
}

} // namespace

void ApplyAudioPreset(Settings& settings, int preset) noexcept
{
    for (const AudioPresetSpec& spec : kAudioPresets)
    {
        if (static_cast<int>(spec.preset) == preset)
        {
            settings.audio_mix_quality = spec.mix_quality;
            settings.audio_voice_interpolation = spec.voice_interpolation;
            settings.audio_character = spec.character;
            settings.audio_stereo_width = spec.stereo_width;
            settings.audio_low_pass = spec.low_pass;
            settings.audio_latency_mode = spec.latency_mode;
            return;
        }
    }
}

int DetectAudioPreset(const Settings& settings) noexcept
{
    for (const AudioPresetSpec& spec : kAudioPresets)
    {
        if (MatchesAudioPreset(settings, spec))
        {
            return static_cast<int>(spec.preset);
        }
    }
    return static_cast<int>(AudioPreset::Custom);
}

void ApplyFeedbackPreset(Settings& settings, int preset) noexcept
{
    for (const FeedbackPresetSpec& spec : kFeedbackPresets)
    {
        if (static_cast<int>(spec.preset) == preset)
        {
            settings.vibration_strength = spec.vibration_strength;
            settings.screen_shake = spec.screen_shake;
            settings.vibration_combat = spec.vibration_combat;
            settings.vibration_field = spec.vibration_field;
            settings.vibration_ui = spec.vibration_ui;
            settings.feedback_audio_ducking = spec.audio_ducking;
            return;
        }
    }
}

int DetectFeedbackPreset(const Settings& settings) noexcept
{
    for (const FeedbackPresetSpec& spec : kFeedbackPresets)
    {
        if (MatchesFeedbackPreset(settings, spec))
        {
            return static_cast<int>(spec.preset);
        }
    }
    return static_cast<int>(FeedbackPreset::Custom);
}

void ApplyVanillaSettings(Settings& settings) noexcept
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.vanilla_off)
        {
            ResetVanillaSetting(spec, settings);
        }
    }
    settings.internal_res = kInternalRes1x;
    settings.aspect_mode = kDefaultAspectMode;
    settings.widescreen_mode = kDefaultWidescreenMode;
    settings.texture_policy = kDefaultTexturePolicy;
    settings.precise_geometry = false;
    settings.motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Off);
    settings.decoupled_render = false;
    settings.frame_limit = kFrameLimitFollowVsync;
    settings.texture_scale = static_cast<int>(platform::TextureScale::Off);
    settings.tex_3d_filter = static_cast<int>(platform::TextureFilter::Nearest);
    settings.pixel_art_smoothing = 0;
    settings.battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Off);
    settings.present_shader = static_cast<int>(platform::OutputFilter::Nearest);
    settings.post_aa_mode = static_cast<int>(platform::PostAaMode::None);
    settings.display_effect = static_cast<int>(platform::DisplayEffect::None);
    settings.aa_mode = static_cast<int>(platform::AntiAliasMode::Off);
    settings.dither_mode = static_cast<int>(platform::DitherMode::Auto);
    settings.color_24bit = false;
    settings.chroma_smooth = false;
    settings.hdr_mode = static_cast<int>(platform::HdrMode::Off);
    settings.tonemap_mode = static_cast<int>(platform::TonemapMode::None);
    settings.linear_filter = false;
    settings.cheats.leveling_speed = runtime::detail::kLevelingSpeedNeutralPercent;
    settings.cheats.monster_level_scaling = runtime::kAreaScalingOff;
    settings.cheats.monster_level_offset = 0;
    settings.cheats.monster_level_target = 0;
    settings.cheats.field_step_regen = runtime::kFieldStepRegenOff;
    settings.cheats.field_step_regen_percent = 0;
    settings.cheats.world_tier = runtime::detail::kWorldTierNeutral;
    settings.cheats.dragon_trial_director = runtime::kDirectorOff;
    settings.cheats.party_change_anywhere = runtime::kPartyChangeOff;
    settings.debug_noclip = false;
    settings.cheats.debug_noclip = false;
    settings.feedback_audio_ducking = false;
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

void AppendCanonicalSectionTOML(std::string& out, std::string_view section, bool& first_section)
{
    bool section_written = false;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (SettingConfigSection(spec) != section || spec.id == "qol.fast_story")
        {
            continue;
        }
        if (!section_written)
        {
            if (!first_section)
            {
                out += '\n';
            }
            first_section = false;
            out += std::format("[{}]\n", section);
            section_written = true;
        }
        out += std::format("{} = {}  # {}\n", SettingConfigKey(spec), FormatSettingDefault(spec),
                           spec.help);
    }
}

std::string FormatSettingsTOMLMarkdown()
{
    std::string out = "```toml\n";
    bool first_section = true;
    for (const std::string_view section : kCanonicalConfigSections)
    {
        AppendCanonicalSectionTOML(out, section, first_section);
    }
    out += "```";
    return out;
}

namespace
{
struct ScalingPresetSpec
{
    ScalingPreset preset = ScalingPreset::Classic;
    int scaling_curve = 0;
    bool overdrive_scaling = false;
    int difficulty_scaling_mode = runtime::kDifficultyModeOff;
    int world_tier = runtime::detail::kWorldTierNeutral;
    int dragon_trial_director = runtime::kDirectorOff;
    int magic_int_scaling = 0;
    int healing_int_scaling = 0;
    int skill_pwr_scaling = 0;
    int crit_agi_scaling = 0;
    int turn_speed_scaling = 0;
    int battle_regen_percent = 0;
    int spell_crit_percent = 0;
    int max_level = runtime::detail::kMaxLevelRetail;
    int boss_scaling_mode = runtime::detail::kBossScalingNative;
    int enemy_pack_scaling = runtime::detail::kEnemyPackOff;
    int ap_cost_percent = kPresetPercentDefault;
    int dragon_ap_percent = kPresetPercentDefault;
    runtime::RngMode rng_mode = runtime::RngMode::Original;
};

constexpr int kScalingPresetPct50 = 50;
constexpr int kScalingPresetPct75 = 75;
constexpr int kScalingPresetPct100 = 100;
constexpr int kScalingPresetPct125 = 125;
constexpr int kScalingPresetPct150 = 150;
constexpr int kScalingPresetPct175 = 175;
constexpr int kScalingPresetSpellCrit5 = 5;
constexpr int kScalingPresetSpellCrit10 = 10;
constexpr int kScalingPresetSpellCrit15 = 15;
constexpr int kScalingPresetTierChallenge = 4;
constexpr int kScalingPresetTierTactical = 3;
constexpr int kScalingPresetTierHardcore = 6;
constexpr int kScalingPresetTierOverdrive = 5;

constexpr std::array<ScalingPresetSpec, 6> kScalingPresets = {{
    {
        .preset = ScalingPreset::Classic,
        .scaling_curve = static_cast<int>(runtime::detail::ScaleCurve::Classic),
        .difficulty_scaling_mode = runtime::kDifficultyModeOff,
        .world_tier = runtime::detail::kWorldTierNeutral,
        .dragon_trial_director = runtime::kDirectorOff,
        .max_level = runtime::detail::kMaxLevelRetail,
        .boss_scaling_mode = runtime::detail::kBossScalingNative,
        .enemy_pack_scaling = runtime::detail::kEnemyPackOff,
        .ap_cost_percent = kScalingPresetPct100,
        .dragon_ap_percent = kScalingPresetPct100,
        .rng_mode = runtime::RngMode::Original,
    },
    {
        .preset = ScalingPreset::Modern,
        .scaling_curve = static_cast<int>(runtime::detail::ScaleCurve::Balanced),
        .difficulty_scaling_mode = runtime::kDifficultyModeOff,
        .world_tier = runtime::detail::kWorldTierNeutral,
        .dragon_trial_director = runtime::kDirectorOff,
        .magic_int_scaling = kScalingPresetPct125,
        .healing_int_scaling = kScalingPresetPct125,
        .skill_pwr_scaling = kScalingPresetPct125,
        .crit_agi_scaling = kScalingPresetPct125,
        .turn_speed_scaling = kScalingPresetPct125,
        .battle_regen_percent = kScalingPresetPct125,
        .spell_crit_percent = kScalingPresetSpellCrit10,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .boss_scaling_mode = runtime::detail::kBossScalingNative,
        .enemy_pack_scaling = runtime::detail::kEnemyPackOff,
        .ap_cost_percent = kScalingPresetPct100,
        .dragon_ap_percent = kScalingPresetPct100,
        .rng_mode = runtime::RngMode::Modern,
    },
    {
        .preset = ScalingPreset::ChallengePlus,
        .scaling_curve = static_cast<int>(runtime::detail::ScaleCurve::Dynamic),
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .world_tier = kScalingPresetTierChallenge,
        .dragon_trial_director = runtime::kDirectorStandard,
        .magic_int_scaling = kScalingPresetPct125,
        .healing_int_scaling = kScalingPresetPct125,
        .skill_pwr_scaling = kScalingPresetPct125,
        .crit_agi_scaling = kScalingPresetPct125,
        .turn_speed_scaling = kScalingPresetPct125,
        .battle_regen_percent = kScalingPresetPct100,
        .spell_crit_percent = kScalingPresetSpellCrit10,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .boss_scaling_mode = runtime::detail::kBossScalingTiered,
        .enemy_pack_scaling = runtime::detail::kEnemyPackSubtle,
        .ap_cost_percent = kScalingPresetPct100,
        .dragon_ap_percent = kScalingPresetPct100,
        .rng_mode = runtime::RngMode::Modern,
    },
    {
        .preset = ScalingPreset::Tactical,
        .scaling_curve = static_cast<int>(runtime::detail::ScaleCurve::Tactical),
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .world_tier = kScalingPresetTierTactical,
        .dragon_trial_director = runtime::kDirectorGentle,
        .magic_int_scaling = kScalingPresetPct150,
        .healing_int_scaling = kScalingPresetPct150,
        .skill_pwr_scaling = kScalingPresetPct150,
        .crit_agi_scaling = kScalingPresetPct150,
        .turn_speed_scaling = kScalingPresetPct150,
        .battle_regen_percent = kScalingPresetPct75,
        .spell_crit_percent = kScalingPresetSpellCrit10,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .boss_scaling_mode = runtime::detail::kBossScalingTiered,
        .enemy_pack_scaling = runtime::detail::kEnemyPackBalanced,
        .ap_cost_percent = kScalingPresetPct100,
        .dragon_ap_percent = kScalingPresetPct100,
        .rng_mode = runtime::RngMode::RawModern,
    },
    {
        .preset = ScalingPreset::Hardcore,
        .scaling_curve = static_cast<int>(runtime::detail::ScaleCurve::Tactical),
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .world_tier = kScalingPresetTierHardcore,
        .dragon_trial_director = runtime::kDirectorAggressive,
        .magic_int_scaling = kScalingPresetPct100,
        .healing_int_scaling = kScalingPresetPct100,
        .skill_pwr_scaling = kScalingPresetPct100,
        .crit_agi_scaling = kScalingPresetPct100,
        .turn_speed_scaling = kScalingPresetPct100,
        .battle_regen_percent = kScalingPresetPct50,
        .spell_crit_percent = kScalingPresetSpellCrit5,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .boss_scaling_mode = runtime::detail::kBossScalingTiered,
        .enemy_pack_scaling = runtime::detail::kEnemyPackAdaptive,
        .ap_cost_percent = kScalingPresetPct125,
        .dragon_ap_percent = kScalingPresetPct125,
        .rng_mode = runtime::RngMode::RawModern,
    },
    {
        .preset = ScalingPreset::Overdrive,
        .scaling_curve = static_cast<int>(runtime::detail::ScaleCurve::Overdrive),
        .overdrive_scaling = false,
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .world_tier = kScalingPresetTierOverdrive,
        .dragon_trial_director = runtime::kDirectorStandard,
        .magic_int_scaling = kScalingPresetPct175,
        .healing_int_scaling = kScalingPresetPct175,
        .skill_pwr_scaling = kScalingPresetPct175,
        .crit_agi_scaling = kScalingPresetPct175,
        .turn_speed_scaling = kScalingPresetPct175,
        .battle_regen_percent = kScalingPresetPct150,
        .spell_crit_percent = kScalingPresetSpellCrit15,
        .max_level = runtime::detail::kMaxLevelUnlocked,
        .boss_scaling_mode = runtime::detail::kBossScalingTiered,
        .enemy_pack_scaling = runtime::detail::kEnemyPackSwarm,
        .ap_cost_percent = kScalingPresetPct100,
        .dragon_ap_percent = kScalingPresetPct100,
        .rng_mode = runtime::RngMode::Lucky,
    },
}};

bool MatchesScalingCore(const Settings& s, const ScalingPresetSpec& p) noexcept
{
    const CheatSettings& c = s.cheats;
    return c.scaling_curve == p.scaling_curve && c.overdrive_scaling == p.overdrive_scaling &&
           c.difficulty_scaling_mode == p.difficulty_scaling_mode &&
           c.monster_level_scaling == runtime::kAreaScalingOff && c.world_tier == p.world_tier &&
           c.dragon_trial_director == p.dragon_trial_director && c.max_level == p.max_level &&
           c.boss_scaling_mode == p.boss_scaling_mode &&
           c.enemy_pack_scaling == p.enemy_pack_scaling;
}

bool MatchesScalingStats(const Settings& s, const ScalingPresetSpec& p) noexcept
{
    const CheatSettings& c = s.cheats;
    return c.magic_int_scaling == p.magic_int_scaling &&
           c.healing_int_scaling == p.healing_int_scaling &&
           c.skill_pwr_scaling == p.skill_pwr_scaling && c.crit_agi_scaling == p.crit_agi_scaling &&
           c.turn_speed_scaling == p.turn_speed_scaling &&
           c.battle_regen_percent == p.battle_regen_percent &&
           c.spell_crit_percent == p.spell_crit_percent && c.ap_cost_percent == p.ap_cost_percent &&
           c.dragon_ap_percent == p.dragon_ap_percent && s.rng_mode == p.rng_mode;
}
} // namespace

void ApplyScalingPreset(Settings& settings, int preset) noexcept
{
    const std::span presets(kScalingPresets);
    const auto it =
        std::ranges::find(presets, static_cast<ScalingPreset>(preset), &ScalingPresetSpec::preset);
    if (it == presets.end())
    {
        return;
    }
    const ScalingPresetSpec& p = *it;
    CheatSettings& c = settings.cheats;
    c.scaling_curve = p.scaling_curve;
    c.overdrive_scaling = p.overdrive_scaling;
    c.difficulty_scaling_mode = p.difficulty_scaling_mode;
    c.monster_level_scaling = runtime::kAreaScalingOff;
    c.monster_level_offset = 0;
    c.monster_level_target = 0;
    c.world_tier = p.world_tier;
    c.dragon_trial_director = p.dragon_trial_director;
    c.magic_int_scaling = p.magic_int_scaling;
    c.healing_int_scaling = p.healing_int_scaling;
    c.skill_pwr_scaling = p.skill_pwr_scaling;
    c.crit_agi_scaling = p.crit_agi_scaling;
    c.turn_speed_scaling = p.turn_speed_scaling;
    c.battle_regen_percent = p.battle_regen_percent;
    c.spell_crit_percent = p.spell_crit_percent;
    c.max_level = p.max_level;
    c.boss_scaling_mode = p.boss_scaling_mode;
    c.enemy_pack_scaling = p.enemy_pack_scaling;
    c.ap_cost_percent = p.ap_cost_percent;
    c.dragon_ap_percent = p.dragon_ap_percent;
    settings.rng_mode = p.rng_mode;
}

int DetectScalingPreset(const Settings& settings) noexcept
{
    for (const ScalingPresetSpec& preset : kScalingPresets)
    {
        if (MatchesScalingCore(settings, preset) && MatchesScalingStats(settings, preset))
        {
            return static_cast<int>(preset.preset);
        }
    }
    return static_cast<int>(ScalingPreset::Custom);
}

}
