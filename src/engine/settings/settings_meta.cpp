#include "engine/settings/settings_meta.h"

#include "base/strings.h"
#include "engine/settings/settings_table.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace runtime
{
namespace
{

constexpr SettingMetadata kMeta[] = {
    // Play
    {"disc.path", "play", "Session", 900, "never", "", "iso cue bin disc image", "", false, false,
     false, true},
    {"saves.card1", "play.memory_cards", "Cards", 900, "never", "", "memory card slot 1", "", false,
     false, false, false},
    {"saves.card2", "play.memory_cards", "Cards", 901, "never", "", "memory card slot 2", "", false,
     false, false, false},

    // Gameplay root and pages
    {"gameplay.mode_preset", "gameplay", "General", 5, "", "",
     "game mode preset vanilla modern hardcore custom", "gameplay", false, false, false, false},
    {"qol.message_speed", "gameplay", "General", 10, "", "", "text speed dialogue fast instant", "",
     false, true, false, false},
    {"qol.fast_forward_speed", "gameplay", "General", 20, "", "", "ff turbo speed multiplier", "",
     false, false, false, false},
    {"gameplay.master_alert", "gameplay", "Options", 30, "", "", "master lesson notification", "",
     false, false, false, false},
    {"audio.pause_on_focus_loss", "gameplay", "Options", 40, "", "", "unfocused pause background",
     "", false, false, false, false},
    {"qol.fast_story", "gameplay.speed", "Fast-Forward", 900, "never", "", "", "", false, false,
     false, false},
    {"qol.fast_forward_mode", "gameplay.speed", "Fast-Forward", 10, "", "", "hold toggle ff", "",
     false, false, false, false},
    {"qol.battle_fast_forward", "gameplay", "General", 25, "", "", "battle speed auto battle", "",
     false, false, false, false},
    {"qol.fast_cd_load", "gameplay.speed", "Loading", 30, "", "", "disc load fast cd", "", false,
     false, false, false},
    {"gameplay.loading_turbo", "gameplay.speed", "Loading", 40, "", "", "fast load turbo", "", true,
     false, false, false},
    {"gameplay.asset_cache", "gameplay.speed", "Loading", 50, "", "", "emi lru cache prefetch", "",
     true, false, false, false},
    {"gameplay.async_texture_decode", "gameplay.speed", "Loading", 60, "", "", "texture decode", "",
     true, false, false, false},
    {"qol.fast_run", "gameplay.qol", "Movement & World", 10, "", "", "run speed sprint", "", false,
     false, false, false},
    {"qol.fast_run_speed", "gameplay.qol", "Movement & World", 15, "", "",
     "fast run speed multiplier sprint percent", "", false, false, false, false},
    {"qol.always_run", "gameplay.qol", "Movement & World", 20, "", "", "auto run", "", false, false,
     false, false},
    {"qol.always_sort", "gameplay.qol", "Movement & World", 30, "", "", "inventory sort", "", false,
     false, false, false},
    {"qol.desert_compass", "gameplay.qol", "Movement & World", 40, "", "", "desert directions", "",
     false, false, false, false},
    {"qol.fairy_speed", "gameplay.qol", "Movement & World", 50, "", "", "fairy village", "", false,
     false, false, false},
    {"qol.skip_logo", "gameplay.qol", "Startup & Title", 60, "", "", "logo movie intro", "", false,
     false, false, false},
    {"qol.quick_title", "gameplay.qol", "Startup & Title", 70, "", "", "title load fast", "", false,
     false, false, false},
    {"qol.intro_fade", "gameplay.qol", "Startup & Title", 80, "", "", "fade boot", "", false, false,
     false, true},
    {"qol.title_settings_shortcut", "gameplay.qol", "Startup & Title", 90, "", "", "title shortcut",
     "", false, false, false, false},
    {"fixes.fix_desert_notes", "gameplay.fixes", "Fixes", 10, "", "", "desert directions typo", "",
     false, false, false, false},
    {"fixes.fix_item_rollback", "gameplay.fixes", "Fixes", 20, "", "", "unequipped gear rollback",
     "", false, false, false, false},
    {"gameplay.rewind_enabled", "gameplay.recovery", "Rewind", 10, "", "", "save state rewind", "",
     false, false, false, false},
    {"gameplay.rewind_memory_mb", "gameplay.recovery", "Rewind", 20, "", "", "rewind buffer size",
     "", false, false, false, false},
    {"gameplay.async_rewind", "gameplay.recovery", "Rewind", 30, "", "", "rewind compression", "",
     true, false, false, false},
    {"gameplay.suspend_on_quit", "gameplay.recovery", "Saves", 40, "", "", "suspend resume", "",
     false, false, false, false},
    {"gameplay.crash_backup_minutes", "gameplay.recovery", "Recovery", 50, "", "", "crash backup",
     "", false, false, false, false},
    {"gameplay.auto_save_area", "gameplay.recovery", "Recovery", 60, "", "", "autosave area", "",
     false, false, false, false},

    // Gameplay cheats and assists
    {"cheats.leveling_speed", "cheats.rewards", "", 15, "", "",
     "exp experience leveling level speed multiplier", "", false, false, false, false},
    {"cheats.zenny_multiplier", "cheats.rewards", "", 20, "", "", "zenny money gold multiplier", "",
     false, false, false, false},
    {"cheats.drop_rate_multiplier", "cheats.rewards", "", 30, "", "", "item drop rate", "", false,
     false, false, false},
    {"cheats.item_multiplier", "cheats.rewards", "", 40, "", "", "item quantity", "", false, false,
     false, false},
    {"cheats.bench_exp_percent", "cheats.rewards", "", 50, "", "", "bench party exp share", "",
     false, false, false, false},
    {"cheats.post_battle_recovery", "cheats.battle", "", 10, "", "", "heal hp ap survive", "",
     false, false, false, false},
    {"cheats.ap_cost_percent", "cheats.battle", "", 20, "", "", "ability ap cost", "", false, false,
     false, false},
    {"cheats.dragon_ap_percent", "cheats.battle", "", 30, "", "", "dragon transform ap", "", false,
     false, false, false},
    {"cheats.uncapped_damage", "cheats.battle", "", 40, "", "", "damage limit 9999 32767", "",
     false, false, false, false},
    {"cheats.escape_rate_mode", "cheats.battle", "", 60, "", "", "flee escape", "", false, false,
     false, false},
    {"cheats.escape_rate_percent", "cheats.battle", "", 65, "", "", "flee escape percent rate", "",
     false, false, false, false},
    {"cheats.rng_mode", "cheats.battle", "", 70, "", "",
     "random rng rolls original modern lucky unbiased fair", "", false, false, false, false},
    {"cheats.scaling_curve", "cheats.scaling", "", 5, "", "",
     "scaling curve classic revamped surge non-linear exponential quadratic", "", false, false,
     false, false},
    {"cheats.max_level", "cheats.scaling", "", 8, "", "",
     "max level cap unlock 99 255 extended growth", "", false, false, false, false},
    {"cheats.magic_int_scaling", "cheats.scaling", "", 15, "", "",
     "magic intelligence int damage negative positive scaling", "", false, false, false, false},
    {"cheats.healing_int_scaling", "cheats.scaling", "", 20, "", "",
     "healing heal intelligence int scaling", "", false, false, false, false},
    {"cheats.skill_pwr_scaling", "cheats.scaling", "", 30, "", "",
     "skill attack power agility pwr agi scaling", "", false, false, false, false},
    {"cheats.crit_agi_scaling", "cheats.scaling", "", 40, "", "",
     "crit critical reprisal agility agi scaling", "", false, false, false, false},
    {"cheats.turn_speed_scaling", "cheats.scaling", "", 50, "", "",
     "turn speed order agility agi scaling", "", false, false, false, false},
    {"cheats.battle_regen_percent", "cheats.scaling", "", 60, "", "", "combat regen hp ap turn", "",
     false, false, false, false},
    {"cheats.monster_level_scaling", "cheats.scaling", "", 70, "", "",
     "area monster enemy level scale scaling exp", "", false, false, false, false},
    {"cheats.monster_level_offset", "cheats.scaling", "", 75, "", "",
     "area monster enemy level offset relative custom negative positive", "", false, false, false,
     false},
    {"cheats.monster_level_target", "cheats.scaling", "", 80, "", "",
     "area monster enemy fixed exact target level custom", "", false, false, false, false},
    {"cheats.dragon_trial", "cheats.scaling", "", 85, "", "",
     "dragon trial whelp brood kaiser difficulty scaling negative positive", "", false, false,
     false, false},
    {"cheats.learn_rate_mode", "cheats.skills", "", 10, "", "", "skill learn enemy examine", "",
     false, false, false, false},
    {"cheats.learn_rate_percent", "cheats.skills", "", 15, "", "",
     "skill learn enemy examine percent multiplier", "", false, false, false, false},
    {"cheats.steal_rate_mode", "cheats.skills", "", 20, "", "", "steal item chance", "", false,
     false, false, false},
    {"cheats.steal_rate_percent", "cheats.skills", "", 25, "", "",
     "steal pilfer item chance percent multiplier", "", false, false, false, false},
    {"cheats.master_learn_all", "cheats.skills", "", 30, "", "", "master skills learn", "", false,
     false, false, false},
    {"cheats.master_penalty_mode", "cheats.skills", "", 40, "", "", "master penalty", "", false,
     false, false, false},
    {"cheats.master_level_mode", "cheats.skills", "", 50, "", "", "master lessons levels", "",
     false, false, false, false},
    {"cheats.free_skill_notes", "cheats.skills", "", 60, "", "", "skill ink notes", "", false,
     false, false, false},
    {"cheats.no_random_encounters", "cheats.exploration", "", 10, "", "", "encounters battles off",
     "", false, false, false, false},
    {"cheats.encounter_rate", "cheats.exploration", "", 20, "", "", "encounter battles rate", "",
     false, false, false, false},
    {"cheats.field_step_regen", "cheats.exploration", "", 30, "", "", "field healing regen", "",
     false, false, false, false},
    {"cheats.field_step_regen_percent", "cheats.exploration", "", 35, "", "",
     "field walking step hp ap regen drain percent custom", "", false, false, false, false},
    {"cheats.desert_water_mode", "cheats.exploration", "", 40, "", "", "desert water thirst", "",
     false, false, false, false},
    {"cheats.shop_buy_percent", "cheats.exploration", "", 50, "", "", "shop buy price", "", false,
     false, false, false},
    {"cheats.shop_sell_percent", "cheats.exploration", "", 60, "", "", "shop sell price", "", false,
     false, false, false},
    {"cheats.fish_multiplier", "cheats.minigames", "", 10, "", "", "fishing fish catch", "", false,
     false, false, false},
    {"cheats.fishing_tension_mode", "cheats.minigames", "", 20, "", "", "fishing line tension", "",
     false, false, false, false},
    {"cheats.keep_fishing_lure", "cheats.minigames", "", 30, "", "", "fishing lure snap", "", false,
     false, false, false},
    {"cheats.level_lock", "cheats.level_lock", "", 10, "never", "", "level lock exp", "", false,
     false, false, false},

    // Display
    {"video.look_preset", "display", "Look", 10, "", "", "graphics visual preset quality", "look",
     false, false, false, false},
    {"video.fullscreen", "display", "Window", 20, "", "", "borderless window full screen", "",
     false, false, false, false},
    {"video.internal_res", "display", "Resolution", 30, "", "", "render resolution upscale", "",
     false, false, false, false},
    {"video.aspect", "display", "Resolution", 40, "", "", "aspect ratio stretch integer", "", false,
     false, false, false},
    {"video.widescreen", "display", "Resolution", 50, "", "", "wide 16:9 21:9 32:9 ultrawide", "",
     false, false, false, false},
    {"video.vsync", "display", "Window", 60, "", "", "tearing vertical sync frames pacing", "",
     false, false, false, false},
    {"video.frame_limit", "display", "Window", 65, "", "",
     "frame limit fps cap limiter refresh rate unlimited", "", false, false, false, false},
    {"video.tex_3d_filter", "display.rendering", "", 10, "", "", "texture filter sampling", "",
     false, false, false, false},
    {"video.texture_scale", "display.rendering", "", 20, "", "", "upscale sprites textures", "",
     false, false, false, false},
    {"video.texture_policy", "display.rendering", "", 40, "", "", "texture smart hybrid", "", false,
     false, false, false},
    {"video.aa_mode", "display.rendering", "", 50, "", "", "anti aliasing msaa ssaa", "", true,
     false, false, false},
    {"video.precise_geometry", "display.rendering", "", 60, "", "", "precision vertices", "", false,
     false, false, false},
    {"video.motion_interpolation", "display.rendering", "Motion", 70, "", "",
     "frame interpolation smoothing", "", true, false, false, false},
    {"video.decoupled_render", "display.rendering", "Motion", 75, "", "",
     "decoupled render rate uncapped present refresh fps independent interpolation", "", true,
     false, false, false},
    {"display.battle_occlusion_reveal", "display.rendering", "Battle", 80, "!vanilla", "",
     "battle occlusion reveal silhouette translucent behind pillar tree", "", false, false, false,
     false},
    {"video.present_shader", "display.filters", "", 10, "", "", "output filter scaling shader", "",
     false, false, false, false},
    {"video.post_aa", "display.filters", "", 20, "", "", "anti aliasing fxaa smaa cmaa2", "", false,
     false, false, false},
    {"video.cas_sharpness", "display.filters", "", 25, "!vanilla", "",
     "cas sharpness sharpen contrast adaptive", "", false, false, false, false},
    {"video.display_effect", "display.filters", "", 30, "", "", "crt ntsc lcd glow screen", "",
     false, false, false, false},
    {"video.dither", "display.color", "Color", 10, "", "", "dithering banding", "", false, false,
     false, false},
    {"video.color_24bit", "display.color", "Color", 20, "", "", "color depth 24 bit rgb555", "",
     false, false, false, false},
    {"video.chroma_smooth", "display.color", "Color", 30, "", "", "fmv video smoothing", "", false,
     false, false, false},
    {"video.hdr", "display.color", "Color", 32, "!vanilla", "", "hdr scrgb pq hdr10 wide gamut", "",
     false, false, false, false},
    {"video.hdr_peak_nits", "display.color", "Color", 34, "!vanilla", "", "hdr peak nits luminance",
     "", false, false, false, false},
    {"video.hdr_paper_white_nits", "display.color", "Color", 36, "!vanilla", "",
     "hdr paper white nits ui luminance", "", false, false, false, false},
    {"video.tonemap", "display.color", "Color", 38, "!vanilla", "",
     "tonemap tone mapping reinhard aces agx khronos pbr neutral", "", false, false, false, false},
    {"display.opening_movie", "display.color", "Opening Movie", 40, "", "",
     "opening movie fmv intro 60fps 720 1080 1440", "", false, false, false, false},
    {"video.metrics_hud_mode", "display.hud", "Performance HUD", 10, "", "",
     "fps performance overlay", "", false, false, false, false},
    {"video.hud_opacity", "display.hud", "Performance HUD", 20, "", "", "hud transparency",
     "vision", false, true, false, false},
    {"video.hud_corner", "display.hud", "Performance HUD", 30, "", "", "hud position corner", "",
     false, false, false, false},
    {"video.ui_font", "display.hud", "Overlays", 35, "", "",
     "ui font pixel bof3 typeface modern hq smooth upscale ttf", "", false, false, false, false},
    {"gameplay.input_display", "display.hud", "Overlays", 40, "", "", "controller input overlay",
     "", false, false, false, false},
    {"gameplay.info_panel", "display.hud", "Overlays", 50, "", "", "enemy hp info panel", "", false,
     false, false, false},
    {"video.flash_reduction", "display.hud", "Accessibility", 60, "", "",
     "photosensitivity flashes", "vision", false, true, false, false},
    {"video.scene_preset", "display.atmosphere", "Scene", 5, "!vanilla", "", "lighting atmosphere",
     "", false, false, true, false},
    {"video.radiance_cascades", "display.atmosphere", "Lighting", 10, "!vanilla", "",
     "global illumination light", "", false, false, true, false},
    {"video.light_intensity", "display.atmosphere", "Lighting", 20, "!vanilla", "", "light bright",
     "", false, false, true, false},
    {"video.light_reach", "display.atmosphere", "Lighting", 30, "!vanilla", "", "light distance",
     "", false, false, true, false},
    {"video.rim_lighting", "display.atmosphere", "Lighting", 40, "!vanilla", "", "rim edge glow",
     "", false, false, true, false},
    {"video.light_shafts", "display.atmosphere", "Lighting", 50, "!vanilla", "", "god rays shafts",
     "", false, false, true, false},
    {"video.bloom", "display.atmosphere", "Lighting", 55, "!vanilla", "",
     "bloom glow karis kawase hdr", "", false, false, true, false},
    {"video.soft_shadows", "display.atmosphere", "Shadows", 60, "!vanilla", "", "soft shadow", "",
     false, false, true, false},
    {"video.shadow_strength", "display.atmosphere", "Shadows", 70, "!vanilla", "", "shadow dark",
     "", false, false, true, false},
    {"video.ambient_occlusion", "display.atmosphere", "Shadows", 80, "!vanilla", "", "ao occlusion",
     "", false, false, true, false},
    {"video.day_night_cycle", "display.atmosphere", "Time & Weather", 90, "!vanilla", "",
     "clock time of day", "", false, false, true, false},
    {"video.environment_light", "display.atmosphere", "Time & Weather", 100, "!vanilla", "",
     "cloud dappled light", "", false, false, true, false},
    {"video.weather", "display.atmosphere", "Time & Weather", 110, "!vanilla", "", "rain snow fog",
     "", false, false, true, false},
    {"video.mist", "display.atmosphere", "Time & Weather", 120, "!vanilla", "", "fog mist", "",
     false, false, true, false},
    {"video.depth_fog", "display.atmosphere", "Time & Weather", 125, "!vanilla", "",
     "depth fog atmosphere haze exponential", "", false, false, true, false},
    {"video.ambient_particles", "display.atmosphere", "Time & Weather", 130, "!vanilla", "",
     "leaves dust particles", "", false, false, true, false},
    {"video.color_grade", "display.atmosphere", "Color & Surfaces", 140, "!vanilla", "", "palette",
     "", false, false, true, false},
    {"video.scene_detail", "display.atmosphere", "Color & Surfaces", 150, "!vanilla", "",
     "surface detail texture", "", false, false, true, false},
    {"video.surface_sheen", "display.atmosphere", "Color & Surfaces", 155, "!vanilla", "",
     "surface sheen wet fresnel reflection", "", false, false, true, false},
    {"video.depth_of_field", "display.atmosphere", "Color & Surfaces", 158, "!vanilla", "",
     "depth of field dof bokeh tilt shift diorama", "", false, false, true, false},
    {"video.water_effects", "display.atmosphere", "Color & Surfaces", 160, "!vanilla", "",
     "water ripples reflections", "", false, false, true, false},
    {"video.footstep_particles", "display.atmosphere", "Color & Surfaces", 170, "!vanilla", "",
     "footstep dust", "", false, false, true, false},
    {"window.width", "display", "Window", 900, "never", "", "", "", false, false, false, true},
    {"window.height", "display", "Window", 901, "never", "", "", "", false, false, false, true},

    // Audio
    {"audio.volume", "audio", "Volume", 10, "", "", "loudness master sound", "", false, true, false,
     false},
    {"audio.muted", "audio", "Volume", 20, "", "", "silence mute sound", "hearing", false, true,
     false, false},
    {"audio.music_volume", "audio", "Volume", 30, "", "", "bgm soundtrack music", "hearing", false,
     true, false, false},
    {"audio.sfx_volume", "audio", "Volume", 40, "", "", "effects sfx sound", "hearing", false, true,
     false, false},
    {"audio.device", "audio", "Output", 50, "", "", "speaker headphones output device", "", false,
     false, false, false},
    {"audio.latency", "audio", "Output", 60, "", "", "audio delay lag buffer", "", true, false,
     false, false},
    {"audio.low_pass", "audio", "Output", 70, "", "", "filter muffled", "", false, false, false,
     false},
    {"audio.character", "audio", "Output", 80, "", "", "sound character warm clear", "", false,
     false, false, false},
    {"audio.voice_interpolation", "audio", "Output", 82, "", "",
     "voice interpolation resampling gaussian cubic hermite sinc8", "", false, false, false, false},
    {"audio.mix_quality", "audio", "Output", 84, "", "",
     "mix quality precision hardware16 studio float32 limiter dc blocker", "", false, false, false,
     false},
    {"audio.stereo_width", "audio", "Output", 86, "", "", "stereo width mid side mono wide imaging",
     "", false, false, false, false},
    {"qol.fast_forward_audio", "audio", "Behavior", 90, "", "", "fast forward audio pitch stretch",
     "", false, false, false, false},
    {"audio.mute_on_focus_loss", "audio", "Behavior", 100, "", "", "unfocused silence mute", "",
     false, false, false, false},

    // Controls
    {"gameplay.vibration_strength", "controls", "Options", 10, "", "",
     "rumble vibration haptic controller", "motor", false, false, false, false},
    {"gameplay.vibration_combat", "controls", "Options", 12, "", "",
     "rumble vibration haptic combat battle hit crit", "motor", false, false, false, false},
    {"gameplay.vibration_field", "controls", "Options", 14, "", "",
     "rumble vibration haptic field world fishing minigame", "motor", false, false, false, false},
    {"gameplay.vibration_ui", "controls", "Options", 16, "", "",
     "rumble vibration haptic menu ui cursor confirm", "motor", false, false, false, false},
    {"gameplay.screen_shake", "controls", "Options", 18, "", "",
     "shake micro-shake impact screen haptic", "vision", false, false, false, false},
    {"gameplay.turbo_confirm", "controls", "Options", 20, "", "", "repeat confirm button", "motor",
     false, false, false, false},
    {"gameplay.touch_opacity", "controls.touch", "", 10, "", "",
     "touch virtual pad overlay opacity alpha android mobile", "", false, false, false, false},
    {"gameplay.touch_scale", "controls.touch", "", 20, "", "",
     "touch virtual pad scale size android mobile", "", false, false, false, false},
    {"gameplay.touch_layout", "controls.touch", "", 30, "", "",
     "touch virtual pad layout compact standard spread position android mobile", "", false, false,
     false, false},
    {"gameplay.touch_stick_mode", "controls.touch", "", 40, "", "",
     "touch virtual pad analog stick dpad movement android mobile", "", false, false, false, false},
    {"gameplay.touch_haptics", "controls.touch", "", 50, "", "",
     "touch virtual pad vibration haptic pulse android mobile", "motor", false, false, false,
     false},
    {"gameplay.glyph_style", "controls.prompts", "", 10, "", "",
     "button icons prompts playstation xbox switch", "", false, false, false, false},
    {"radial.slot_1", "controls.radial", "", 10, "!vanilla", "", "quick wheel radial north", "",
     false, false, false, false},
    {"radial.slot_2", "controls.radial", "", 20, "!vanilla", "", "quick wheel radial north east",
     "", false, false, false, false},
    {"radial.slot_3", "controls.radial", "", 30, "!vanilla", "", "quick wheel radial south east",
     "", false, false, false, false},
    {"radial.slot_4", "controls.radial", "", 40, "!vanilla", "", "quick wheel radial south", "",
     false, false, false, false},
    {"radial.slot_5", "controls.radial", "", 50, "!vanilla", "", "quick wheel radial south west",
     "", false, false, false, false},
    {"radial.slot_6", "controls.radial", "", 60, "!vanilla", "", "quick wheel radial north west",
     "", false, false, false, false},

    // System
    {"gameplay.developer_mode", "system.diagnostics", "Developer", 10, "", "", "dev mode console",
     "", false, false, false, false},
    {"video.debug_vram", "system.developer", "Debug", 10, "developer", "", "vram memory viewer", "",
     false, false, false, false},
    {"audio.mute_output", "system.developer", "Audio", 20, "developer", "", "mute system audio", "",
     false, false, false, false},
    {"updates.check_automatically", "system.updates", "Updates", 10, "", "",
     "automatic update check github release before intro", "", false, false, false, false},
    {"updates.channel", "system.updates", "Updates", 20, "", "",
     "update channel stable prerelease release", "", false, false, false, true},
    {"updates.target", "system.updates", "Updates", 30, "", "",
     "update target platform triple linux macos windows", "", false, false, false, true},
    {"updates.repository", "system.updates", "Updates", 40, "", "",
     "update repository github owner feed", "", false, false, false, true},
    {"updates.feed_url", "system.updates", "Updates", 50, "", "",
     "update feed api url release json", "", false, false, false, true},
    {"updates.download_base", "system.updates", "Updates", 60, "", "",
     "update download base url prefix release assets", "", false, false, false, true},
    {"updates.allow_custom_source", "system.updates", "Updates", 70, "", "",
     "custom update source allow https opt in", "", false, false, false, true},
    {"updates.prompt_enabled", "system.updates", "Updates", 80, "", "",
     "show update prompt asking ask startup", "", false, false, false, false},
    {"updates.auto_apply", "system.updates", "Updates", 81, "", "",
     "auto apply update automatic install", "", false, false, false, false},
    {"updates.show_changelog", "system.updates", "Updates", 82, "", "", "changelog release notes",
     "", false, false, false, false},
    {"updates.prompt_timeout_seconds", "system.updates", "Updates", 83, "", "",
     "timeout countdown continue skip seconds", "", false, false, false, false},
    {"updates.check_frequency_hours", "system.updates", "Updates", 84, "", "",
     "check frequency interval schedule hours", "", false, false, false, false},
    {"content.enabled", "system.updates", "Updates", 85, "", "",
     "registered content update upstream packs download", "", false, false, false, false},
    {"content.manifest_url", "system.updates", "Updates", 86, "", "",
     "content registry manifest url feed", "", false, false, false, false},
    {"content.manifest_file", "system.updates", "Updates", 87, "", "",
     "content registry local manifest file", "", false, false, false, false},
    {"content.allow_custom_source", "system.updates", "Updates", 88, "", "",
     "custom content source allow custom https opt in", "", false, false, false, false},
    {"content.auto_update", "system.updates", "Updates", 89, "", "",
     "auto update registered content automatic", "", false, false, false, false},
    {"updates.skip_version", "system.updates", "Updates", 900, "never", "", "skip version update",
     "", false, false, false, false},
    {"achievements.enabled", "system.achievements", "RetroAchievements", 10, "", "",
     "retroachievements trophies achievements enable", "", false, false, false, false},
    {"achievements.hardcore", "system.achievements", "RetroAchievements", 20, "", "",
     "retroachievements hardcore integrity lock cheats rewind", "", false, false, false, false},
    {"achievements.notifications", "system.achievements", "RetroAchievements", 30, "", "",
     "retroachievements toast notifications popup unlock", "", false, false, false, false},
    {"achievements.username", "system.achievements", "RetroAchievements", 40, "", "",
     "retroachievements username account sign in login", "", false, false, false, false},
    {"log.level", "system.diagnostics", "Logging", 900, "never", "", "", "", false, false, false,
     false},
    {"log.channels", "system.diagnostics", "Logging", 901, "never", "", "", "", false, false, false,
     false},
    {"mods.allow_native_mods", "system.mods", "Security", 900, "never", "", "native plugins", "",
     false, false, false, false},
    {"mods.catalog_urls", "system.mods", "Security", 901, "never", "", "mod catalog sources", "",
     false, false, false, false},
};

struct ConditionField
{
    std::string_view name;
    bool SettingConditionContext::* field = nullptr;
};

constexpr std::array<ConditionField, 10> kConditionFields = {{
    {"vanilla", &SettingConditionContext::vanilla},
    {"locked", &SettingConditionContext::assists_locked},
    {"hardcore", &SettingConditionContext::assists_locked},
    {"assists_locked", &SettingConditionContext::assists_locked},
    {"developer", &SettingConditionContext::developer},
    {"dev", &SettingConditionContext::developer},
    {"save_states", &SettingConditionContext::save_states},
    {"mods", &SettingConditionContext::mods_manageable},
    {"mod_store", &SettingConditionContext::mod_store},
    {"party_editor", &SettingConditionContext::party_editor},
}};

constexpr std::array<ConditionField, 2> kLanguageFields = {{
    {"language", &SettingConditionContext::language},
    {"open_card_save", &SettingConditionContext::open_card_save},
}};

bool EvaluateTerm(std::string_view term, const SettingConditionContext& context) noexcept
{
    term = core::TrimAscii(term);
    if (term.empty())
    {
        return true;
    }
    const bool negate = term.front() == '!';
    if (negate)
    {
        term = core::TrimAscii(term.substr(1U));
    }
    bool value = false;
    if (term == "always")
    {
        value = true;
    }
    else if (const auto* it = std::ranges::find(kConditionFields, term, &ConditionField::name);
             it != kConditionFields.end())
    {
        value = context.*(it->field);
    }
    else if (const auto* lang_it = std::ranges::find(kLanguageFields, term, &ConditionField::name);
             lang_it != kLanguageFields.end())
    {
        value = context.*(lang_it->field);
    }
    return negate ? !value : value;
}

constexpr SettingPresetOverride kVisionOverrides[] = {
    {"video.flash_reduction", 1},
    {"video.hud_opacity", 80},
    {"gameplay.screen_shake", 0},
};

constexpr SettingPresetOverride kHearingOverrides[] = {
    {"audio.muted", 0},
    {"audio.music_volume", 40},
    {"audio.sfx_volume", 100},
};

constexpr SettingPresetOverride kMotorOverrides[] = {
    {"gameplay.turbo_confirm", 1},
    {"gameplay.vibration_strength", 0},
};

constexpr SettingPreset kAccessibilityPresets[] = {
    {"vision", "Vision Preset", "Reduce flashes and raise HUD contrast for light sensitivity.",
     "vision", kVisionOverrides},
    {"hearing", "Hearing Preset",
     "Keep effects loud and lower music so dialogue and cues stay clear.", "hearing",
     kHearingOverrides},
    {"motor", "Motor Preset", "Enable repeated-confirm input and turn off controller vibration.",
     "motor", kMotorOverrides},
};

} // namespace

bool EvaluateSettingCondition(std::string_view expression,
                              const SettingConditionContext& context) noexcept
{
    expression = core::TrimAscii(expression);
    if (expression.empty())
    {
        return true;
    }
    while (!expression.empty())
    {
        const std::size_t split = expression.find_first_of(",&");
        const std::string_view term =
            split == std::string_view::npos ? expression : expression.substr(0, split);
        if (!EvaluateTerm(term, context))
        {
            return false;
        }
        if (split == std::string_view::npos)
        {
            break;
        }
        expression.remove_prefix(split + 1U);
    }
    return true;
}

const SettingMetadata* FindSettingMetadata(std::string_view id) noexcept
{
    const auto* const it = std::ranges::find(kMeta, id, &SettingMetadata::id);
    return it == std::end(kMeta) ? nullptr : it;
}

void ApplySettingMetadata(std::span<SettingSpec> specs) noexcept
{
    constexpr int kFallbackOrder = 1000;
    for (SettingSpec& spec : specs)
    {
        const SettingMetadata* meta = FindSettingMetadata(spec.id);
        if (meta == nullptr)
        {
            spec.menu_group = "system";
            spec.menu_section = "Other";
            spec.menu_order = kFallbackOrder;
            spec.cheat = spec.section == "cheats";
            spec.hardcore_locked = spec.cheat;
            spec.restart_required = spec.apply_mode == ApplyMode::Restart;
            spec.advanced = spec.menu_tier == SettingTier::Advanced;
            continue;
        }
        spec.menu_group = meta->group;
        spec.menu_section = meta->section;
        spec.menu_order = meta->order;
        spec.visible_when = meta->visible_when;
        spec.enabled_when = meta->enabled_when;
        spec.search_synonyms = meta->synonyms;
        spec.preset_tags = meta->preset_tags;
        spec.advanced = meta->advanced;
        spec.restart_required = meta->restart_required || spec.apply_mode == ApplyMode::Restart;
        spec.accessibility = meta->accessibility;
        spec.experimental = meta->experimental;
        spec.cheat = spec.section == "cheats";
        spec.hardcore_locked = spec.cheat;
    }
}

std::span<const SettingPreset> AccessibilityPresets() noexcept
{
    return kAccessibilityPresets;
}

} // namespace runtime
