#include "engine/settings/settings_table.h"

#include "engine/core/feature_flags.h"
#include "engine/platform/api/video_types.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_meta.h"
#include "scaling/formulas.h"
#include "sdk/runtime/gameplay.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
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
    int aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Off);
    int texture_scale = static_cast<int>(platform::gfx::TextureScale::Off);
    int tex_3d_filter = static_cast<int>(platform::gfx::TextureFilter::Nearest);
    int pixel_art_smoothing = 0;
    int battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::Off);
    int present_shader = static_cast<int>(platform::gfx::OutputFilter::Nearest);
    int post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::None);
    int display_effect = static_cast<int>(platform::gfx::DisplayEffect::None);
    int dither_mode = static_cast<int>(platform::gfx::DitherMode::Auto);
    bool color_24bit = false;
    bool chroma_smooth = false;
    bool linear_filter = false;
    std::optional<int> widescreen_mode = std::nullopt;
    int texture_policy = kDefaultTexturePolicy;
    bool precise_geometry = false;
    int motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Off);
    bool decoupled_render = false;
    int soft_shadows = 0;
    bool modern_shadows = false;
    int shadow_strength = kDefaultShadowStrength;
};

constexpr std::array<LookPresetSpec, 5> kLookPresets = {{
    {
        .preset = LookPreset::Vanilla,
        .internal_res = kInternalRes1x,
        .aspect_mode = static_cast<int>(platform::gfx::AspectMode::FitCrt),
        .widescreen_mode = static_cast<int>(WidescreenMode::Off),
        .texture_policy = kDefaultTexturePolicy,
        .precise_geometry = false,
        .motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Off),
        .decoupled_render = false,
    },
    {
        .preset = LookPreset::Enhanced,
        .internal_res = kAutoInternalRes,
        .aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit),
        .aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Off),
        .texture_scale = static_cast<int>(platform::gfx::TextureScale::Scale2x),
        .pixel_art_smoothing = 1,
        .battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim),
        .present_shader = static_cast<int>(platform::gfx::OutputFilter::PixelArtAA),
        .post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::Cmaa2),
        .dither_mode = static_cast<int>(platform::gfx::DitherMode::Deband),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::gfx::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
        .decoupled_render = true,
        .soft_shadows = 1,
        .modern_shadows = true,
        .shadow_strength = kDefaultShadowStrength,
    },
    {
        .preset = LookPreset::Smooth,
        .internal_res = kAutoInternalRes,
        .aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit),
        .aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Msaa4x),
        .texture_scale = static_cast<int>(platform::gfx::TextureScale::Scale4x),
        .tex_3d_filter = static_cast<int>(platform::gfx::TextureFilter::SharpBilinear),
        .pixel_art_smoothing = 2,
        .battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim),
        .present_shader = static_cast<int>(platform::gfx::OutputFilter::Lanczos),
        .post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::None),
        .dither_mode = static_cast<int>(platform::gfx::DitherMode::Deband),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::gfx::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
        .decoupled_render = true,
        .soft_shadows = 1,
        .modern_shadows = true,
        .shadow_strength = kDefaultShadowStrength,
    },
    {
        .preset = LookPreset::SteamDeck,
        .internal_res = kInternalRes2x,
        .aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit),
        .aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Off),
        .texture_scale = static_cast<int>(platform::gfx::TextureScale::Off),
        .battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim),
        .present_shader = static_cast<int>(platform::gfx::OutputFilter::PixelArtAA),
        .post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::None),
        .dither_mode = static_cast<int>(platform::gfx::DitherMode::Auto),
        .color_24bit = true,
        .chroma_smooth = false,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::gfx::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Standard),
        .decoupled_render = false,
    },
    {
        .preset = LookPreset::ModernHd,
        .internal_res = kAutoInternalRes,
        .aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit),
        .aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Off),
        .texture_scale = static_cast<int>(platform::gfx::TextureScale::Scale4x),
        .tex_3d_filter = static_cast<int>(platform::gfx::TextureFilter::PixelArtAA),
        .pixel_art_smoothing = 2,
        .battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim),
        .present_shader = static_cast<int>(platform::gfx::OutputFilter::PixelArtAA),
        .post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::Cmaa2),
        .dither_mode = static_cast<int>(platform::gfx::DitherMode::Deband),
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = kDefaultWidescreenMode,
        .texture_policy = static_cast<int>(platform::gfx::TexturePolicy::Smart),
        .precise_geometry = true,
        .motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
        .decoupled_render = true,
        .soft_shadows = 1,
        .modern_shadows = true,
        .shadow_strength = kDefaultShadowStrength,
    },
}};

constexpr int kPresetMsgSpeedNormal = 1;
constexpr int kPresetMsgSpeedFast = 2;
constexpr int kPresetMultiplier1x = 1;
constexpr int kPresetMultiplier2x = 2;
constexpr int kPresetMultiplier3x = 3;
constexpr int kPresetMultiplier5x = 5;
constexpr int kPresetBenchExpModern = 25;
constexpr int kPresetBenchExpOverdrive = 50;
constexpr int kPresetPercentOff = 0;
constexpr int kPresetPercentRegenChallenge = 50;
constexpr int kPresetPercentApOverdrive = 75;
constexpr int kPresetPercentDefault = 100;
constexpr int kPresetPercentScalingBalanced = 100;
constexpr int kPresetPercentScalingModern = 125;
constexpr int kPresetPercentApChallenge = 125;
constexpr int kPresetPercentScalingOverdrive = 150;
constexpr int kPresetFastRunSpeedModern = 125;
constexpr int kPresetSpellCritBalanced = scaling::kSpellCritDefaultModern;
constexpr int kPresetSpellCritDynamic = 10;
constexpr int kPresetSpellCritChallenge = scaling::kSpellCritDefaultModern;
constexpr int kPresetSpellCritOverdrive = 15;
constexpr int kPresetWorldTierDynamic = 2;
constexpr int kPresetWorldTierChallenge = 5;
constexpr int kPresetWorldTierOverdrive = 4;
constexpr int kPresetRecoveryOff = runtime::kPostBattleRecoveryOff;
constexpr int kPresetRecoveryCleanse = runtime::kPostBattleRecoveryCleanse;
constexpr int kPresetFieldRegenOff = 0;
constexpr int kPresetFieldRegenLight = 1;
constexpr int kPresetFieldRegenChallengePercent = 25;
constexpr int kPresetFieldRegenLightPercent = 50;
constexpr int kPresetMasterPenaltyRetail = 0;
constexpr int kPresetMasterPenaltyHalf = 1;
constexpr int kPresetMasterPenaltyNone = 2;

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
    int leveling_speed = scaling::kLevelingSpeedNeutralPercent;
    int difficulty_scaling_mode = runtime::kDifficultyModeOff;
    int monster_level_scaling = runtime::kAreaScalingOff;
    int monster_level_offset = 0;
    int monster_level_target = 0;
    int world_tier = scaling::kWorldTierNeutral;
    int dragon_trial_director = runtime::kDirectorOff;
    int learn_rate_mode = 0;
    int steal_rate_mode = 0;
    int escape_rate_mode = 0;
    int learn_rate_percent = kPresetPercentDefault;
    int steal_rate_percent = kPresetPercentDefault;
    int escape_rate_percent = kPresetPercentDefault;
    int scaling_curve = 0;
    int enemy_pack_scaling = scaling::kEnemyPackDefault;
    int boss_scaling_mode = scaling::kBossScalingNative;
    int max_level = scaling::kMaxLevelRetail;
    int magic_int_scaling = kPresetPercentOff;
    int battle_regen_percent = kPresetPercentOff;
    int healing_int_scaling = kPresetPercentOff;
    int skill_pwr_scaling = kPresetPercentOff;
    int crit_agi_scaling = kPresetPercentOff;
    int turn_speed_scaling = kPresetPercentOff;
    int spell_crit_percent = kPresetPercentOff;
    int party_change_anywhere = runtime::kPartyChangeOff;
};

constexpr std::array<GameplayPresetSpec, 5> kGameplayPresets = {{
    {
        .preset = GameplayPreset::Off,
    },
    {
        .preset = GameplayPreset::Balanced,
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
        .boss_scaling_mode = scaling::kBossScalingNative,
        .max_level = scaling::kMaxLevelUnlocked,
        .magic_int_scaling = kPresetPercentScalingBalanced,
        .battle_regen_percent = kPresetPercentScalingBalanced,
        .healing_int_scaling = kPresetPercentScalingBalanced,
        .skill_pwr_scaling = kPresetPercentScalingBalanced,
        .crit_agi_scaling = kPresetPercentScalingBalanced,
        .turn_speed_scaling = kPresetPercentScalingBalanced,
        .spell_crit_percent = kPresetSpellCritBalanced,
        .party_change_anywhere = runtime::kPartyChangeJoined,
    },
    {
        .preset = GameplayPreset::Dynamic,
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
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .monster_level_scaling = runtime::kAreaScalingOff,
        .monster_level_offset = 0,
        .world_tier = kPresetWorldTierDynamic,
        .dragon_trial_director = runtime::kDirectorStandard,
        .learn_rate_mode = 1,
        .steal_rate_mode = 1,
        .escape_rate_mode = 3,
        .scaling_curve = 2,
        .enemy_pack_scaling = scaling::kEnemyPackAdaptive,
        .boss_scaling_mode = scaling::kBossScalingTiered,
        .max_level = scaling::kMaxLevelUnlocked,
        .magic_int_scaling = kPresetPercentScalingModern,
        .battle_regen_percent = kPresetPercentScalingModern,
        .healing_int_scaling = kPresetPercentScalingModern,
        .skill_pwr_scaling = kPresetPercentScalingModern,
        .crit_agi_scaling = kPresetPercentScalingModern,
        .turn_speed_scaling = kPresetPercentScalingModern,
        .spell_crit_percent = kPresetSpellCritDynamic,
        .party_change_anywhere = runtime::kPartyChangeJoined,
    },
    {
        .preset = GameplayPreset::Challenge,
        .rng_mode = runtime::RngMode::RawModern,
        .message_speed = kPresetMsgSpeedFast,
        .fast_cd_load = true,
        .loading_turbo = true,
        .fast_run = true,
        .fast_run_speed = kPresetFastRunSpeedModern,
        .always_run = true,
        .always_sort = true,
        .bench_exp_percent = kPresetBenchExpModern,
        .field_step_regen = scaling::FieldRegenModeForPercent(kPresetFieldRegenChallengePercent),
        .field_step_regen_percent = kPresetFieldRegenChallengePercent,
        .ap_cost_percent = kPresetPercentApChallenge,
        .dragon_ap_percent = kPresetPercentApChallenge,
        .leveling_speed = scaling::kLevelingSpeedNeutralPercent,
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .monster_level_scaling = runtime::kAreaScalingOff,
        .monster_level_offset = 0,
        .world_tier = kPresetWorldTierChallenge,
        .dragon_trial_director = runtime::kDirectorAggressive,
        .scaling_curve = 3,
        .enemy_pack_scaling = scaling::kEnemyPackAdaptive,
        .boss_scaling_mode = scaling::kBossScalingTiered,
        .max_level = scaling::kMaxLevelUnlocked,
        .magic_int_scaling = kPresetPercentScalingModern,
        .battle_regen_percent = kPresetPercentRegenChallenge,
        .healing_int_scaling = kPresetPercentScalingModern,
        .skill_pwr_scaling = kPresetPercentScalingModern,
        .crit_agi_scaling = kPresetPercentScalingModern,
        .turn_speed_scaling = kPresetPercentScalingModern,
        .spell_crit_percent = kPresetSpellCritChallenge,
        .party_change_anywhere = runtime::kPartyChangeJoined,
    },
    {
        .preset = GameplayPreset::Overdrive,
        .rng_mode = runtime::RngMode::Modern,
        .message_speed = kPresetMsgSpeedFast,
        .fast_cd_load = true,
        .loading_turbo = true,
        .fast_run = true,
        .fast_run_speed = kPresetFastRunSpeedModern,
        .always_run = true,
        .always_sort = true,
        .zenny_multiplier = kPresetMultiplier3x,
        .drop_rate_multiplier = kPresetMultiplier5x,
        .item_multiplier = kPresetMultiplier3x,
        .fish_multiplier = kPresetMultiplier3x,
        .bench_exp_percent = kPresetBenchExpOverdrive,
        .post_battle_recovery = kPresetRecoveryCleanse,
        .field_step_regen = kPresetFieldRegenLight,
        .field_step_regen_percent = kPresetFieldRegenLightPercent,
        .ap_cost_percent = kPresetPercentApOverdrive,
        .dragon_ap_percent = kPresetPercentApOverdrive,
        .master_learn_all = true,
        .master_penalty_mode = kPresetMasterPenaltyNone,
        .leveling_speed = kPresetPercentScalingOverdrive,
        .difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial,
        .monster_level_scaling = runtime::kAreaScalingOff,
        .monster_level_offset = 0,
        .world_tier = kPresetWorldTierOverdrive,
        .dragon_trial_director = runtime::kDirectorStandard,
        .learn_rate_mode = 2,
        .steal_rate_mode = 2,
        .escape_rate_mode = 3,
        .scaling_curve = 4,
        .enemy_pack_scaling = scaling::kEnemyPackAdaptive,
        .boss_scaling_mode = scaling::kBossScalingTiered,
        .max_level = scaling::kMaxLevelUnlocked,
        .magic_int_scaling = kPresetPercentScalingOverdrive,
        .battle_regen_percent = kPresetPercentScalingOverdrive,
        .healing_int_scaling = kPresetPercentScalingOverdrive,
        .skill_pwr_scaling = kPresetPercentScalingOverdrive,
        .crit_agi_scaling = kPresetPercentScalingOverdrive,
        .turn_speed_scaling = kPresetPercentScalingOverdrive,
        .spell_crit_percent = kPresetSpellCritOverdrive,
        .party_change_anywhere = runtime::kPartyChangeJoined,
    },
}};

using ConfigLocationPair = std::pair<std::string_view, std::string_view>;

struct ConfigLocationRule
{
    std::string_view id;
    std::string_view section;
    std::string_view key = {};
};

constexpr auto kExactConfigLocations = std::to_array<ConfigLocationRule>({
    {"disc.path", "disc", "path"},
    {"window.width", "display.window"},
    {"window.height", "display.window"},
    {"audio.volume", "audio.volume"},
    {"audio.muted", "audio.volume"},
    {"audio.music_volume", "audio.volume"},
    {"audio.sfx_volume", "audio.volume"},
    {"audio.pause_on_focus_loss", "audio.behavior"},
    {"qol.fast_forward_audio", "audio.behavior", "fast_forward_audio"},
    {"qol.fast_forward_speed", "gameplay.speed"},
    {"qol.fast_forward_mode", "gameplay.speed"},
    {"qol.battle_fast_forward", "gameplay.speed"},
    {"qol.fast_cd_load", "gameplay.speed"},
    {"video.look_preset", "display"},
    {"video.vsync", "display"},
    {"video.frame_limit", "display"},
    {"video.decoupled_render", "display"},
    {"video.fullscreen", "display.window"},
    {"video.internal_res", "display.resolution"},
    {"video.aspect", "display.resolution"},
    {"video.widescreen", "display.resolution"},
    {"video.tex_3d_filter", "display.rendering", "texture_filter"},
    {"video.pixel_art_smoothing", "display.rendering"},
    {"video.sprite_contours", "display.rendering"},
    {"video.aa_mode", "display.rendering", "aa"},
    {"video.texture_scale", "display.rendering"},
    {"video.texture_policy", "display.rendering"},
    {"video.precise_geometry", "display.rendering"},
    {"video.motion_interpolation", "display.rendering"},
    {"video.present_shader", "display.filters", "output_filter"},
    {"video.post_aa", "display.filters"},
    {"video.display_effect", "display.filters"},
    {"video.cas_sharpness", "display.filters"},
    {"video.dither", "display.color"},
    {"video.color_24bit", "display.color"},
    {"video.chroma_smooth", "display.color"},
    {"video.hdr", "display.color"},
    {"video.hdr_peak_nits", "display.color"},
    {"video.hdr_paper_white_nits", "display.color"},
    {"video.tonemap", "display.color"},
    {"video.metrics_hud_mode", "display.hud", "metrics_hud"},
    {"video.hud_opacity", "display.hud"},
    {"video.hud_corner", "display.hud"},
    {"video.ui_font", "display.hud"},
    {"ui.layout_style", "display.hud"},
    {"ui.theme_style", "display.hud"},
    {"ui.motion_feel", "display.hud"},
    {"video.ui_scale", "display.hud"},
    {"video.ui_scale_x", "display.hud"},
    {"video.ui_scale_y", "display.hud"},
    {"video.ui_font_scale", "display.hud"},
    {"video.flash_reduction", "display.accessibility"},
    {"video.reduced_motion", "display.accessibility"},
    {"video.debug_vram", "system.developer"},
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
    {"cheats.rng_mode", "cheats.battle", "rng"},
    {"cheats.scaling_curve", "cheats.scaling"},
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
    {"cheats.no_random_encounters", "cheats.exploration"},
    {"cheats.encounter_rate", "cheats.exploration"},
    {"cheats.field_step_regen", "cheats.exploration"},
    {"cheats.field_step_regen_percent", "cheats.exploration"},
    {"cheats.desert_water_mode", "cheats.exploration"},
    {"cheats.shop_buy_percent", "cheats.exploration"},
    {"cheats.shop_sell_percent", "cheats.exploration"},
    {"cheats.party_change_anywhere", "cheats.exploration"},
    {"cheats.fish_multiplier", "cheats.minigames"},
    {"cheats.fishing_tension_mode", "cheats.minigames"},
    {"cheats.keep_fishing_lure", "cheats.minigames"},
});

constexpr auto kPrefixConfigLocations = std::to_array<ConfigLocationPair>({
    {"saves.", "saves"},
    {"log.", "system.log"},
    {"updates.", "system.updates"},
    {"content.", "system.content"},
    {"mods.", "mods"},
    {"radial.", "controls.radial"},
    {"fixes.", "gameplay.fixes"},
    {"debug.", "system.developer"},
    {"audio.mute_", "audio.behavior"},
    {"audio.", "audio.output"},
    {"qol.", "gameplay.qol"},
    {"video.", "display.atmosphere"},
});

ConfigLocationPair ConfigLocation(std::string_view id, std::string_view section,
                                  std::string_view key) noexcept
{
    for (const ConfigLocationRule& rule : kExactConfigLocations)
    {
        if (id == rule.id)
        {
            return {rule.section, rule.key.empty() ? key : rule.key};
        }
    }
    for (const auto& [prefix, mapped] : kPrefixConfigLocations)
    {
        if (id.starts_with(prefix))
        {
            return {mapped, key};
        }
    }
    return {section, key};
}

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
    if constexpr (!core::kSaveStatesEnabled)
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
        if (spec.config_section.empty())
        {
            spec.config_section = config_section;
        }
        if (spec.config_key.empty())
        {
            spec.config_key = config_key;
        }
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

struct ConfigKeyPairHash
{
    [[nodiscard]] std::uint64_t
    operator()(const std::pair<std::string_view, std::string_view>& key) const noexcept
    {
        const std::uint64_t h1 = ankerl::unordered_dense::hash<std::string_view>{}(key.first);
        const std::uint64_t h2 = ankerl::unordered_dense::hash<std::string_view>{}(key.second);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};

struct SettingsIndex
{
    ankerl::unordered_dense::map<std::string_view, const SettingSpec*> by_id;
    ankerl::unordered_dense::map<std::pair<std::string_view, std::string_view>, const SettingSpec*,
                                 ConfigKeyPairHash>
        by_key;
    ankerl::unordered_dense::map<std::string_view, const SettingSpec*> by_cli_flag;

    SettingsIndex()
    {
        const auto table = SettingsTable();
        by_id.reserve(table.size());
        by_key.reserve(table.size());
        by_cli_flag.reserve(table.size() / 4U + 8U);
        for (const SettingSpec& spec : table)
        {
            by_id.emplace(spec.id, &spec);
            by_key.emplace(std::pair{SettingConfigSection(spec), SettingConfigKey(spec)}, &spec);
            if (!spec.cli_flag.empty())
            {
                by_cli_flag.emplace(spec.cli_flag, &spec);
            }
        }
    }
};

const SettingsIndex& Index() noexcept
{
    static const SettingsIndex s_index;
    return s_index;
}

} // namespace

const SettingSpec* FindSetting(std::string_view id) noexcept
{
    const auto& map = Index().by_id;
    const auto it = map.find(id);
    return it == map.end() ? nullptr : it->second;
}

const SettingSpec* FindSettingByKey(std::string_view section, std::string_view key) noexcept
{
    const auto& map = Index().by_key;
    const auto it = map.find(std::pair{section, key});
    return it == map.end() ? nullptr : it->second;
}

const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept
{
    if (cli_flag.empty())
    {
        return nullptr;
    }
    const auto& map = Index().by_cli_flag;
    const auto it = map.find(cli_flag);
    return it == map.end() ? nullptr : it->second;
}

std::string_view SettingConfigSection(const SettingSpec& spec) noexcept
{
    return spec.config_section.empty() ? spec.section : spec.config_section;
}

std::string_view SettingConfigKey(const SettingSpec& spec) noexcept
{
    return spec.config_key.empty() ? spec.key : spec.config_key;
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

bool HasActiveNonShadowSceneVisualEffects(const Settings& s) noexcept
{
    return s.diorama_details || s.modern_lighting || s.radiance_cascades != 0 ||
           s.radiance_all_lighting || s.ambient_occlusion != 0 || s.water_effects != 0 ||
           s.scene_detail != 0 || s.ambient_particles != 0 || s.day_night_cycle != 0 ||
           s.weather != 0 || s.color_grade != 0 || s.depth_fog != 0 || s.rim_lighting != 0 ||
           s.surface_sheen != 0 || s.depth_of_field != 0 || s.bloom != 0 || s.sprite_contours ||
           s.contact_shadows != 0 || s.pbr_micro_relief != 0 || s.spell_impact_fx != 0 ||
           s.spell_particles != 0 || s.pbr_shading != 0 || s.combat_particles != 0 ||
           s.status_aura_fx != 0 || s.battle_modern_fx != 0 || s.experimental_pbr_mode != 0 ||
           s.experimental_shadow_mode != 0 || s.experimental_spell_aura_mode != 0;
}

bool MatchesLookPreset(const Settings& s, const LookPresetSpec& p) noexcept
{
    const bool same_shadows = s.soft_shadows == p.soft_shadows &&
                              s.modern_shadows == p.modern_shadows &&
                              (p.soft_shadows == 0 || s.shadow_strength == p.shadow_strength);
    return MatchesLookDisplay(s, p) && MatchesLookFilters(s, p) && same_shadows &&
           !HasActiveNonShadowSceneVisualEffects(s);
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
    settings.ui_font = p.preset == LookPreset::Vanilla ? kClassicUIFont : kModernUIFont;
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
    detail::ClearSceneVisualEffects(settings);
    settings.soft_shadows = p.soft_shadows;
    settings.modern_shadows = p.modern_shadows;
    settings.shadow_strength = p.shadow_strength;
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
    if (hw.steam_deck)
    {
        ApplyLookPreset(settings, static_cast<int>(LookPreset::SteamDeck));
    }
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

void ApplyScalingCurveDefaults(CheatSettings& cheats, int curve) noexcept
{
    constexpr int kCurveBalanced = 1;
    constexpr int kCurveDynamic = 2;
    constexpr int kCurveChallenge = 3;
    constexpr int kCurveOverdrive = 4;
    const int clamped = std::clamp(curve, 0, kCurveOverdrive);
    cheats.scaling_curve = clamped;
    int stat_pct = kPresetPercentOff;
    int regen_pct = kPresetPercentOff;
    int spell_crit = kPresetPercentOff;
    int ap_pct = kPresetPercentDefault;
    switch (clamped)
    {
    case kCurveBalanced:
        stat_pct = kPresetPercentScalingBalanced;
        regen_pct = kPresetPercentScalingBalanced;
        spell_crit = kPresetSpellCritBalanced;
        break;
    case kCurveDynamic:
        stat_pct = kPresetPercentScalingModern;
        regen_pct = kPresetPercentScalingModern;
        spell_crit = kPresetSpellCritDynamic;
        break;
    case kCurveChallenge:
        stat_pct = kPresetPercentScalingModern;
        regen_pct = kPresetPercentRegenChallenge;
        spell_crit = kPresetSpellCritChallenge;
        ap_pct = kPresetPercentApChallenge;
        break;
    case kCurveOverdrive:
        stat_pct = kPresetPercentScalingOverdrive;
        regen_pct = kPresetPercentScalingOverdrive;
        spell_crit = kPresetSpellCritOverdrive;
        ap_pct = kPresetPercentApOverdrive;
        break;
    default:
        break;
    }
    cheats.magic_int_scaling = stat_pct;
    cheats.healing_int_scaling = stat_pct;
    cheats.skill_pwr_scaling = stat_pct;
    cheats.crit_agi_scaling = stat_pct;
    cheats.turn_speed_scaling = stat_pct;
    cheats.battle_regen_percent = regen_pct;
    cheats.spell_crit_percent = spell_crit;
    cheats.ap_cost_percent = ap_pct;
    cheats.dragon_ap_percent = ap_pct;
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
    settings.ui_font = kClassicUIFont;
    settings.internal_res = kInternalRes1x;
    settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::FitCrt);
    settings.widescreen_mode = static_cast<int>(WidescreenMode::Off);
    settings.texture_policy = kDefaultTexturePolicy;
    settings.precise_geometry = false;
    settings.motion_interpolation = static_cast<int>(platform::gfx::MotionInterpolationMode::Off);
    settings.decoupled_render = false;
    settings.frame_limit = kFrameLimitFollowVsync;
    settings.texture_scale = static_cast<int>(platform::gfx::TextureScale::Off);
    settings.tex_3d_filter = static_cast<int>(platform::gfx::TextureFilter::Nearest);
    settings.pixel_art_smoothing = 0;
    settings.sprite_contours = false;
    settings.battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::Off);
    settings.present_shader = static_cast<int>(platform::gfx::OutputFilter::Nearest);
    settings.post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::None);
    settings.display_effect = static_cast<int>(platform::gfx::DisplayEffect::None);
    settings.aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Off);
    settings.dither_mode = static_cast<int>(platform::gfx::DitherMode::Auto);
    settings.color_24bit = false;
    settings.chroma_smooth = false;
    settings.hdr_mode = static_cast<int>(platform::gfx::HdrMode::Off);
    settings.tonemap_mode = static_cast<int>(platform::gfx::TonemapMode::None);
    settings.linear_filter = false;
    settings.cheats.leveling_speed = scaling::kLevelingSpeedNeutralPercent;
    settings.cheats.monster_level_scaling = runtime::kAreaScalingOff;
    settings.cheats.monster_level_offset = 0;
    settings.cheats.monster_level_target = 0;
    settings.cheats.field_step_regen = runtime::kFieldStepRegenOff;
    settings.cheats.field_step_regen_percent = 0;
    settings.cheats.world_tier = scaling::kWorldTierNeutral;
    settings.cheats.dragon_trial_director = runtime::kDirectorOff;
    settings.cheats.enemy_action_tickets = runtime::kEnemyTicketModeOff;
    settings.cheats.enemy_ticket_attackers = runtime::kEnemyTicketAttackersDefault;
    settings.cheats.enemy_ticket_aoe = runtime::kEnemyTicketAoeDefault;
    settings.cheats.enemy_ticket_support = runtime::kEnemyTicketSupportDefault;
    settings.cheats.enemy_ticket_defend = runtime::kEnemyTicketDefendDefault;
    settings.cheats.enemy_ticket_anti_dogpile = false;
    settings.cheats.enemy_ticket_allow_examine = false;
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

}
