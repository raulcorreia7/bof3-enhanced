#include "engine/settings/settings_meta.h"

#include "engine/core/text/strings.h"
#include "engine/platform/api/video_types.h"
#include "engine/settings/options.h"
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
     true},
    {"saves.card1", "play.memory_cards", "Cards", 900, "never", "", "memory card slot 1", "", false,
     false, false},
    {"saves.card2", "play.memory_cards", "Cards", 901, "never", "", "memory card slot 2", "", false,
     false, false},

    // Gameplay root and pages
    {"gameplay.mode_preset", "gameplay", "General", 5, "", "",
     "game mode preset off balanced dynamic challenge overdrive custom vanilla modern hardcore",
     "gameplay", false, false, false},
    {"qol.message_speed", "gameplay", "General", 10, "", "", "text speed dialogue fast instant", "",
     true, false, false},
    {"qol.fast_forward_speed", "gameplay", "General", 20, "", "", "ff turbo speed multiplier", "",
     false, false, false},
    {"gameplay.master_alert", "gameplay", "Options", 30, "", "", "master lesson notification", "",
     false, false, false},
    {"audio.pause_on_focus_loss", "gameplay", "Options", 40, "", "", "unfocused pause background",
     "", false, false, false},
    {"qol.fast_story", "gameplay.pacing", "Fast-Forward & Loading", 900, "never", "", "", "", false,
     false, false},
    {"qol.fast_forward_mode", "gameplay.pacing", "Fast-Forward & Loading", 10, "", "",
     "hold toggle ff", "", false, false, false},
    {"qol.battle_fast_forward", "gameplay", "General", 25, "", "", "battle speed auto battle", "",
     false, false, false},
    {"qol.fast_cd_load", "gameplay.pacing", "Fast-Forward & Loading", 20, "", "",
     "disc load fast cd", "", false, false, false},
    {"gameplay.loading_turbo", "gameplay.pacing", "Fast-Forward & Loading", 30, "", "",
     "fast load turbo", "", false, false, false},
    {"gameplay.asset_cache", "gameplay.pacing", "Fast-Forward & Loading", 40, "", "",
     "emi lru cache prefetch", "", false, false, false},
    {"gameplay.async_texture_decode", "gameplay.pacing", "Fast-Forward & Loading", 50, "", "",
     "texture decode", "", false, false, false},
    {"qol.fast_run", "gameplay.pacing", "Movement & World", 60, "", "", "run speed sprint", "",
     false, false, false},
    {"qol.fast_run_speed", "gameplay.pacing", "Movement & World", 65, "", "",
     "fast run speed multiplier sprint percent", "", false, false, false},
    {"qol.always_run", "gameplay.pacing", "Movement & World", 70, "", "", "auto run", "", false,
     false, false},
    {"qol.always_sort", "gameplay.pacing", "Movement & World", 80, "", "", "inventory sort", "",
     false, false, false},
    {"qol.desert_compass", "gameplay.pacing", "Movement & World", 90, "", "", "desert directions",
     "", false, false, false},
    {"qol.fairy_speed", "gameplay.pacing", "Movement & World", 100, "", "", "fairy village", "",
     false, false, false},
    {"qol.skip_logo", "gameplay.pacing", "Startup & Title", 110, "", "", "logo movie intro", "",
     false, false, false},
    {"qol.quick_title", "gameplay.pacing", "Startup & Title", 120, "", "", "title load fast", "",
     false, false, false},
    {"qol.intro_fade", "gameplay.pacing", "Startup & Title", 130, "", "", "fade boot", "", false,
     false, true},
    {"qol.title_settings_shortcut", "gameplay.pacing", "Startup & Title", 140, "", "",
     "title shortcut", "", false, false, false},
    {"fixes.fix_desert_notes", "gameplay.pacing", "Retail Bug Fixes", 150, "", "",
     "desert directions typo", "", false, false, false},
    {"fixes.fix_item_rollback", "gameplay.pacing", "Retail Bug Fixes", 160, "", "",
     "unequipped gear rollback", "", false, false, false},
    {"gameplay.rewind_enabled", "gameplay.recovery", "Rewind", 10, "", "", "save state rewind", "",
     false, false, false},
    {"gameplay.rewind_memory_mb", "gameplay.recovery", "Rewind", 20, "", "", "rewind buffer size",
     "", false, false, false},
    {"gameplay.async_rewind", "gameplay.recovery", "Rewind", 30, "", "", "rewind compression", "",
     false, false, false},
    {"gameplay.suspend_on_quit", "gameplay.recovery", "Saves", 40, "", "", "suspend resume", "",
     false, false, false},
    {"gameplay.crash_backup_minutes", "gameplay.recovery", "Recovery", 50, "", "", "crash backup",
     "", false, false, false},
    {"gameplay.auto_save_area", "gameplay.recovery", "Recovery", 60, "", "", "autosave area", "",
     false, false, false},

    // Gameplay balance, scaling, rewards, skills, world, and minigames
    {"cheats.leveling_speed", "gameplay.rewards", "Rewards & EXP", 10, "", "",
     "exp experience leveling level speed multiplier", "", false, false, false},
    {"cheats.zenny_multiplier", "gameplay.rewards", "Rewards & EXP", 20, "", "",
     "zenny money gold multiplier", "", false, false, false},
    {"cheats.drop_rate_multiplier", "gameplay.rewards", "Rewards & EXP", 30, "", "",
     "item drop rate", "", false, false, false},
    {"cheats.item_multiplier", "gameplay.rewards", "Rewards & EXP", 40, "", "", "item quantity", "",
     false, false, false},
    {"cheats.bench_exp_percent", "gameplay.rewards", "Rewards & EXP", 50, "", "",
     "bench party exp share", "", false, false, false},
    {"cheats.post_battle_recovery", "gameplay.balance.survival", "Survival & Recovery", 100, "", "",
     "heal hp ap survive", "", false, false, false},
    {"cheats.ap_cost_percent", "gameplay.balance.survival", "AP Economy", 110, "", "",
     "ability ap cost", "", false, false, false},
    {"cheats.dragon_ap_percent", "gameplay.balance.survival", "AP Economy", 120, "", "",
     "dragon transform ap", "", false, false, false},
    {"cheats.uncapped_damage", "gameplay.balance.survival", "Limits & RNG", 130, "", "",
     "damage limit 9999 32767", "", false, false, false},
    {"cheats.escape_rate_mode", "gameplay.balance.survival", "Limits & RNG", 140, "", "",
     "flee escape", "", false, false, false},
    {"cheats.escape_rate_percent", "gameplay.balance.survival", "Limits & RNG", 145, "", "",
     "flee escape percent rate", "", false, false, false},
    {"cheats.rng_mode", "gameplay.balance.survival", "Limits & RNG", 150, "", "",
     "random rng rolls classic modern smooth smoothing lucky", "", false, false, false},
    {"cheats.difficulty_scaling_mode", "gameplay.balance", "Difficulty Setup", 12, "never", "",
     "difficulty scaling mode off dragon trial enemy level mutually exclusive", "", false, false,
     false},
    {"cheats.scaling_curve", "gameplay.balance", "Quick Setup", 10, "", "",
     "scaling curve off balanced dynamic challenge overdrive", "", false, false, false},
    {"cheats.max_level", "gameplay.balance", "Quick Setup", 30, "", "",
     "max level cap unlock 99 255 extended growth", "", false, false, false},
    {"cheats.magic_int_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 60, "", "",
     "magic intelligence int damage negative positive scaling", "", false, false, false},
    {"cheats.healing_int_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 65, "", "",
     "healing heal intelligence int scaling", "", false, false, false},
    {"cheats.skill_pwr_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 70, "", "",
     "skill attack power agility pwr agi scaling", "", false, false, false},
    {"cheats.crit_agi_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 75, "", "",
     "crit critical reprisal agility agi scaling", "", false, false, false},
    {"cheats.spell_crit_percent", "gameplay.balance.stats", "Stat Scaling Tuning", 80, "", "",
     "spell magic crit critical chance int intelligence damage", "", false, false, false},
    {"cheats.turn_speed_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 85, "", "",
     "turn speed order agility agi scaling", "", false, false, false},
    {"cheats.battle_regen_percent", "gameplay.balance.stats", "Stat Scaling Tuning", 90, "", "",
     "combat regen hp ap turn", "", false, false, false},
    {"cheats.monster_level_scaling", "gameplay.balance.enemies", "Enemy Level Scaling", 160,
     "never", "", "area monster enemy level scale scaling exp experimental", "", false, true,
     false},
    {"cheats.monster_level_offset", "gameplay.balance.enemies", "Enemy Level Scaling", 165, "never",
     "", "area monster enemy level offset relative custom negative positive experimental", "",
     false, true, false},
    {"cheats.monster_level_target", "gameplay.balance.enemies", "Enemy Level Scaling", 170, "never",
     "", "area monster enemy fixed exact target level custom experimental", "", false, true, false},
    {"cheats.boss_scaling_mode", "gameplay.balance.enemies", "Bosses & Packs", 175,
     "difficulty_scaling_active", "",
     "boss scaling mode native matched tiered miniboss superboss experimental", "", false, true,
     false},
    {"cheats.enemy_pack_scaling", "gameplay.balance.enemies", "Bosses & Packs", 180,
     "difficulty_scaling_active", "",
     "enemy pack reinforcements swarm adaptive dragon trial random battles experimental", "", false,
     true, false},
    {"cheats.dragon_trial", "gameplay.balance", "Difficulty Setup", 15, "", "",
     "dragon trial whelp brood kaiser difficulty scaling negative positive", "", false, false,
     false},
    {"cheats.dragon_trial_director", "gameplay.balance", "Difficulty Setup", 18, "", "",
     "dragon trial director adaptive gentle standard aggressive cooldown", "", false, false, false},
    {"gameplay.enemy_action_tickets", "gameplay.balance", "Enemy Action Tickets", 20, "", "",
     "enemy action tickets large pack swarm director tactical aggressive custom", "", false, false,
     false},
    {"gameplay.enemy_ticket_anti_dogpile", "gameplay.balance", "Enemy Action Tickets", 21, "", "",
     "enemy ticket anti dogpile focus fire spread target", "", false, false, false},
    {"gameplay.enemy_ticket_allow_examine", "gameplay.balance", "Enemy Action Tickets", 22, "", "",
     "enemy ticket reserve observe examine defend", "", false, false, false},
    {"gameplay.enemy_ticket_attackers", "gameplay.balance", "Enemy Action Tickets", 23, "", "",
     "enemy ticket max attackers offense custom", "", false, false, false},
    {"gameplay.enemy_ticket_aoe", "gameplay.balance", "Enemy Action Tickets", 24, "", "",
     "enemy ticket max aoe area skill custom", "", false, false, false},
    {"gameplay.enemy_ticket_support", "gameplay.balance", "Enemy Action Tickets", 25, "", "",
     "enemy ticket max support heal buff debuff custom", "", false, false, false},
    {"gameplay.enemy_ticket_defend", "gameplay.balance", "Enemy Action Tickets", 26, "", "",
     "enemy ticket max defend guard custom", "", false, false, false},
    {"cheats.learn_rate_mode", "gameplay.rewards", "Skills & Masters", 100, "", "",
     "skill learn enemy examine", "", false, false, false},
    {"cheats.learn_rate_percent", "gameplay.rewards", "Skills & Masters", 105, "", "",
     "skill learn enemy examine percent multiplier", "", false, false, false},
    {"cheats.steal_rate_mode", "gameplay.rewards", "Skills & Masters", 110, "", "",
     "steal item chance", "", false, false, false},
    {"cheats.steal_rate_percent", "gameplay.rewards", "Skills & Masters", 115, "", "",
     "steal pilfer item chance percent multiplier", "", false, false, false},
    {"cheats.master_learn_all", "gameplay.rewards", "Skills & Masters", 120, "", "",
     "master skills learn", "", false, false, false},
    {"cheats.master_penalty_mode", "gameplay.rewards", "Skills & Masters", 130, "", "",
     "master penalty floor", "", false, false, false},
    {"cheats.master_level_mode", "gameplay.rewards", "Skills & Masters", 140, "", "",
     "master lessons levels faster", "", false, false, false},
    {"cheats.free_skill_notes", "gameplay.rewards", "Skills & Masters", 150, "", "",
     "skill ink notes", "", false, false, false},
    {"cheats.no_random_encounters", "gameplay.rewards", "Exploration & Economy", 200, "", "",
     "encounters battles off", "", false, false, false},
    {"cheats.encounter_rate", "gameplay.rewards", "Exploration & Economy", 210, "", "",
     "encounter battles rate", "", false, false, false},
    {"cheats.field_step_regen", "gameplay.rewards", "Exploration & Economy", 220, "", "",
     "field healing regen", "", false, false, false},
    {"cheats.field_step_regen_percent", "gameplay.rewards", "Exploration & Economy", 225, "", "",
     "field walking step hp ap regen drain percent custom", "", false, false, false},
    {"cheats.desert_water_mode", "gameplay.rewards", "Exploration & Economy", 230, "", "",
     "desert water thirst", "", false, false, false},
    {"cheats.shop_buy_percent", "gameplay.rewards", "Exploration & Economy", 240, "", "",
     "shop buy price", "", false, false, false},
    {"cheats.shop_sell_percent", "gameplay.rewards", "Exploration & Economy", 250, "", "",
     "shop sell price", "", false, false, false},
    {"cheats.fish_multiplier", "gameplay.rewards", "Minigames", 300, "", "", "fishing fish catch",
     "", false, false, false},
    {"cheats.fishing_tension_mode", "gameplay.rewards", "Minigames", 310, "", "",
     "fishing line tension", "", false, false, false},
    {"cheats.keep_fishing_lure", "gameplay.rewards", "Minigames", 320, "", "", "fishing lure snap",
     "", false, false, false},
    {"cheats.party_change_anywhere", "gameplay.party_tools", "Party & Progression", 5, "!vanilla",
     "", "party swap change anywhere reserve members", "", false, false, false},
    {"cheats.level_lock", "gameplay.party_tools", "", 10, "never", "", "level lock exp", "", false,
     false, false},

    // Display
    {"video.look_preset", "display", "Look", 10, "", "", "graphics visual preset quality", "look",
     false, false, false},
    {"video.fullscreen", "display", "Window", 20, "", "", "borderless window full screen", "",
     false, false, false},
    {"video.internal_res", "display", "Resolution", 30, "", "", "render resolution upscale auto",
     "", false, false, false},
    {"video.aspect", "display", "Resolution", 40, "", "",
     "screen scaling aspect ratio stretch integer zoom crop fill", "", false, false, false},
    {"video.widescreen", "display", "Resolution", 50, "", "",
     "viewport widescreen wide 16:9 21:9 32:9 ultrawide", "", false, false, false},
    {"video.vsync", "display", "Window", 60, "", "", "tearing vertical sync frames pacing", "",
     false, false, false},
    {"video.frame_limit", "display", "Window", 65, "", "",
     "frame limit fps cap limiter refresh rate unlimited", "", false, false, false},
    {"video.texture_scale", "display.rendering", "Textures", 10, "", "", "upscale sprites textures",
     "", false, false, false},
    {"video.texture_policy", "display.rendering", "Textures", 20, "", "", "texture smart hybrid",
     "", false, false, false},
    {"video.tex_3d_filter", "display.rendering", "Textures", 30, "", "", "texture filter sampling",
     "", false, false, false},
    {"video.pixel_art_smoothing", "display.rendering", "Textures", 40, "", "",
     "pixel art smoothing diagonal corner rounding sprite smooth", "", false, false, false},
    {"video.sprite_contours", "display.rendering", "Textures", 45, "", "",
     "sprites smooth outline silhouette ink edges antialiasing", "", false, false, false},
    {"video.precise_geometry", "display.rendering", "Geometry & Anti-Aliasing", 50, "", "",
     "precision vertices", "", false, false, false},
    {"video.aa_mode", "display.rendering", "Geometry & Anti-Aliasing", 60, "", "",
     "anti aliasing msaa ssaa", "", false, false, false},
    {"video.post_aa", "display.rendering", "Geometry & Anti-Aliasing", 70, "", "",
     "anti aliasing fxaa smaa cmaa2", "", false, false, false},
    {"video.present_shader", "display.rendering", "Output & Screen Filters", 80, "", "",
     "output filter scaling shader", "", false, false, false},
    {"video.cas_sharpness", "display.rendering", "Output & Screen Filters", 90, "!vanilla", "",
     "cas sharpness sharpen contrast adaptive", "", false, false, false},
    {"video.display_effect", "display.rendering", "Output & Screen Filters", 100, "", "",
     "crt ntsc lcd glow screen", "", false, false, false},
    {"video.motion_interpolation", "display.rendering", "Motion & Battle", 110, "", "",
     "frame interpolation smoothing", "", false, false, false},
    {"video.decoupled_render", "display.rendering", "Motion & Battle", 120, "", "",
     "decoupled render rate uncapped present refresh fps independent interpolation", "", false,
     false, false},
    {"display.wide_boss_framing", "display.rendering", "Motion & Battle", 135, "!vanilla", "",
     "large boss view wide camera wing", "", false, true, false},
    {"display.battle_occlusion_reveal", "display.rendering", "Motion & Battle", 130, "!vanilla", "",
     "battle occlusion reveal silhouette translucent contour watercolor soft window behind pillar "
     "tree fresnel glass chrysm echo shimmer",
     "", false, false, false},
    {"video.dither", "display.color", "Color & Video", 10, "", "", "dithering banding", "", false,
     false, false},
    {"video.color_24bit", "display.color", "Color & Video", 20, "", "", "color depth 24 bit rgb555",
     "", false, false, false},
    {"video.chroma_smooth", "display.color", "Color & Video", 30, "", "", "fmv video smoothing", "",
     false, false, false},
    {"video.hdr", "display.color", "HDR & Brightness", 32, "!vanilla", "",
     "hdr scrgb pq hdr10 wide gamut", "", false, false, false},
    {"video.hdr_peak_nits", "display.color", "HDR & Brightness", 34, "!vanilla", "",
     "hdr peak nits luminance", "", false, false, false},
    {"video.hdr_paper_white_nits", "display.color", "HDR & Brightness", 36, "!vanilla", "",
     "hdr paper white nits ui luminance", "", false, false, false},
    {"video.tonemap", "display.color", "HDR & Brightness", 38, "!vanilla", "",
     "tonemap tone mapping reinhard aces agx khronos pbr neutral", "", false, false, false},
    {"video.bloom", "display.atmosphere", "Lighting & Shadows", 95, "!vanilla", "",
     "bloom glow karis kawase hdr", "", false, true, false},
    {"display.opening_movie", "display.color", "Opening Movie", 40, "", "",
     "opening movie fmv intro 60fps 720 1080 1440", "", false, false, false},
    {"video.metrics_hud_mode", "display.hud", "Performance HUD", 10, "", "",
     "fps performance overlay", "", false, false, false},
    {"video.hud_opacity", "display.hud", "Performance HUD", 20, "", "", "hud transparency",
     "vision", true, false, false},
    {"video.hud_corner", "display.hud", "Performance HUD", 30, "", "", "hud position corner", "",
     false, false, false},
    {"ui.layout_style", "display.hud", "Overlays", 32, "", "",
     "ui layout style modern compact handheld steam deck classic", "vision", false, false, false},
    {"ui.theme_style", "display.hud", "Overlays", 33, "", "",
     "ui theme palette midnight slate chrysm azure warm paper high contrast wcag", "vision", true,
     false, false},
    {"ui.motion_feel", "display.hud", "Overlays", 34, "", "",
     "ui motion feel animation transition instant crisp fluid reduced motion spring", "vision",
     true, false, false},
    {"video.ui_font", "display.hud", "Overlays", 35, "", "",
     "ui font classic pixel bof3 typeface modern hq smooth upscale ttf", "", false, false, false},
    {"video.ui_scale", "display.hud", "Overlays", 900, "never", "",
     "ui scale size zoom text menu overlay font percent", "", false, false, false},
    {"video.ui_font_scale", "display.hud", "Overlays", 36, "", "",
     "font size text scale menu overlay readability percent", "vision", true, false, false},
    {"video.ui_scale_x", "display.hud", "Overlays", 37, "", "",
     "horizontal ui scale width padding spacing percent", "vision", true, false, false},
    {"video.ui_scale_y", "display.hud", "Overlays", 38, "", "",
     "vertical ui scale height row padding spacing percent", "vision", true, false, false},
    {"gameplay.input_display", "display.hud", "Overlays", 40, "", "", "controller input overlay",
     "", false, false, false},
    {"gameplay.info_panel", "display.hud", "Overlays", 50, "", "", "enemy hp info panel", "", false,
     false, false},
    {"video.flash_reduction", "system.accessibility", "Visual & Motion", 60, "", "",
     "photosensitivity flashes", "vision", true, false, false},
    {"video.reduced_motion", "system.accessibility", "Visual & Motion", 65, "!vanilla", "",
     "motion shake distortion particles", "vision", true, false, false},
    {"video.scene_preset", "display.atmosphere", "Scene", 5, "!vanilla", "", "lighting atmosphere",
     "", false, true, false},
    {"video.diorama_details", "display.atmosphere", "Scene", 6, "!vanilla", "",
     "diorama contact bounce terrain sprites anti aliasing", "", false, true, false},
    // Clean player-facing 2D-HD & hybrid 3D lighting/atmosphere stack.
    {"video.radiance_cascades", "display.atmosphere", "Lighting & Shadows", 10, "!vanilla", "",
     "global illumination light", "", false, true, false},
    {"video.modern_lighting", "display.atmosphere", "Lighting & Shadows", 15, "!vanilla", "",
     "modern world indoor lights windows lanterns bounce 3d", "", false, false, false},
    {"video.radiance_all_lighting", "display.atmosphere", "Lighting & Shadows", 18, "!vanilla", "",
     "radiance all spells fx lighting", "", false, true, false},
    {"video.light_intensity", "display.atmosphere", "Lighting & Shadows", 20, "!vanilla", "",
     "light bright", "", false, true, false},
    {"video.base_light", "display.atmosphere", "Lighting & Shadows", 25, "!vanilla", "",
     "brightness scenery exposure lamps", "", false, true, false},
    {"video.light_reach", "display.atmosphere", "Lighting & Shadows", 30, "!vanilla", "",
     "light distance", "", false, true, false},
    {"video.soft_shadows", "display.atmosphere", "Lighting & Shadows", 40, "!vanilla", "",
     "soft shadow", "", false, true, false},
    {"video.modern_shadows", "display.atmosphere", "Lighting & Shadows", 45, "!vanilla", "",
     "modern shadows projected 3d depth raymarch", "", false, false, false},
    {"video.shadow_strength", "display.atmosphere", "Lighting & Shadows", 50, "!vanilla", "",
     "shadow dark", "", false, true, false},
    {"video.contact_shadows", "display.atmosphere", "Lighting & Shadows", 60, "!vanilla", "",
     "contact shadow feet sprite ground occlusion", "", false, true, false},
    {"video.hide_painted_shadows", "display.atmosphere", "Lighting & Shadows", 65, "!vanilla", "",
     "painted original sprite shadow double remove", "", false, false, false},
    {"video.ambient_occlusion", "display.atmosphere", "Lighting & Shadows", 70, "!vanilla", "",
     "ao occlusion", "", false, true, false},
    {"video.experimental_shadow_mode", "display.atmosphere", "Lighting & Shadows", 80, "!vanilla",
     "", "experimental shadow raymarch sky umbra emitter mie volumetrics", "", false, true, false},
    {"video.rim_lighting", "display.atmosphere", "Lighting & Shadows", 90, "!vanilla", "",
     "rim edge glow", "", false, true, false},
    {"video.pbr_shading", "display.atmosphere", "Color & Surfaces", 162, "!vanilla", "",
     "pbr ggx microfacet normal roughness metallic specular", "", false, true, false},
    {"video.pbr_micro_relief", "display.atmosphere", "Color & Surfaces", 165, "!vanilla", "",
     "pbr micro relief normal bump stone wood foliage", "", false, true, false},
    {"video.day_night_cycle", "display.atmosphere", "Time & Weather", 120, "!vanilla", "",
     "clock time of day", "", false, true, false},
    {"video.weather", "display.atmosphere", "Time & Weather", 130, "!vanilla", "", "rain snow fog",
     "", false, true, false},
    {"video.depth_fog", "display.atmosphere", "Time & Weather", 140, "!vanilla", "",
     "depth fog atmosphere haze exponential", "", false, true, false},
    {"video.ambient_particles", "display.atmosphere", "Time & Weather", 150, "!vanilla", "",
     "leaves dust particles", "", false, true, false},
    {"video.color_grade", "display.atmosphere", "Color & Surfaces", 160, "!vanilla", "", "palette",
     "", false, true, false},
    {"video.scene_detail", "display.atmosphere", "Color & Surfaces", 170, "!vanilla", "",
     "surface detail texture", "", false, true, false},
    {"video.surface_sheen", "display.atmosphere", "Color & Surfaces", 180, "!vanilla", "",
     "surface sheen wet fresnel reflection", "", false, true, false},
    {"video.depth_of_field", "display.atmosphere", "Color & Surfaces", 190, "!vanilla", "",
     "depth of field dof bokeh tilt shift diorama", "", false, true, false},
    {"video.water_effects", "display.atmosphere", "Color & Surfaces", 200, "!vanilla", "",
     "water ripples reflections", "", false, true, false},
    {"video.combat_particles", "display.fx", "Spells & Combat", 210, "!vanilla", "",
     "combat hit crit parry spark elemental defeat particles", "", false, true, false},
    {"video.status_aura_fx", "display.fx", "Spells & Combat", 220, "!vanilla", "",
     "buff debuff status poison sleep dragon weretiger aura motes", "", false, true, false},
    {"video.spell_impact_fx", "display.fx", "Spells & Combat", 225, "!vanilla", "",
     "spell crit energy shimmer glow impact", "", false, true, false},
    {"video.battle_modern_fx", "display.fx", "Spells & Combat", 228, "!vanilla", "",
     "modern battle arena lights spotlight shockwave focus depth", "", false, true, false},
    {"video.spell_particles", "display.fx", "Spells & Combat", 295, "!vanilla", "",
     "yoshikawa spell breath particles ember frost spark holy", "", false, true, false},
    {"video.experimental_pbr_mode", "display.atmosphere", "Color & Surfaces", 166, "!vanilla", "",
     "experimental pbr anisotropic cel metal cloth chrysm thin film iridescence", "", false, true,
     false},
    {"video.experimental_spell_aura_mode", "display.fx", "Spells & Combat", 315, "!vanilla", "",
     "experimental spell prism heat haze ground halo rings beams", "", false, true, false},
    {"window.width", "display", "Window", 900, "never", "", "", "", false, false, true},
    {"window.height", "display", "Window", 901, "never", "", "", "", false, false, true},

    // Audio
    {"audio.volume", "audio", "Volume", 10, "", "", "loudness master sound", "", true, false,
     false},
    {"audio.muted", "audio", "Volume", 20, "", "", "silence mute sound", "hearing", true, false,
     false},
    {"audio.music_volume", "audio", "Volume", 30, "", "", "bgm soundtrack music", "hearing", true,
     false, false},
    {"audio.sfx_volume", "audio", "Volume", 40, "", "", "effects sfx sound", "hearing", true, false,
     false},
    {"audio.preset", "audio", "Preset", 5, "", "",
     "sound dsp preset studio analog cinema headphones", "", false, false, false},
    {"audio.device", "audio", "Output", 50, "", "", "speaker headphones output device", "", false,
     false, false},
    {"audio.latency", "audio", "Output", 60, "", "", "audio delay lag buffer", "", false, false,
     false},
    {"audio.low_pass", "audio", "Output", 70, "", "", "filter muffled", "", false, false, false},
    {"audio.character", "audio", "Output", 80, "", "", "sound character warm clear", "", false,
     false, false},
    {"audio.voice_interpolation", "audio", "Output", 82, "", "",
     "voice interpolation resampling gaussian cubic hermite sinc8", "", false, false, false},
    {"audio.mix_quality", "audio", "Output", 84, "", "",
     "mix quality precision hardware16 studio float32 limiter dc blocker", "", false, false, false},
    {"audio.stereo_width", "audio", "Output", 86, "", "", "stereo width mid side mono wide imaging",
     "", false, false, false},
    {"qol.fast_forward_audio", "audio", "Behavior", 90, "", "", "fast forward audio pitch stretch",
     "", false, false, false},
    {"audio.mute_on_focus_loss", "audio", "Behavior", 100, "", "", "unfocused silence mute", "",
     false, false, false},

    // Controls
    {"feedback.preset", "controls", "Options", 5, "", "",
     "feedback haptic vibration shake preset tactile impact arcade", "motor", false, false, false},
    {"gameplay.vibration_strength", "controls", "Options", 10, "", "",
     "rumble vibration haptic controller", "motor", false, false, false},
    {"gameplay.vibration_combat", "controls", "Options", 12, "", "",
     "rumble vibration haptic combat battle hit crit", "motor", false, false, false},
    {"gameplay.vibration_field", "controls", "Options", 14, "", "",
     "rumble vibration haptic field world fishing minigame", "motor", false, false, false},
    {"gameplay.vibration_ui", "controls", "Options", 16, "", "",
     "rumble vibration haptic menu ui cursor confirm", "motor", false, false, false},
    {"gameplay.screen_shake", "controls", "Options", 18, "", "",
     "shake micro-shake impact screen haptic", "vision", false, false, false},
    {"feedback.audio_ducking", "controls", "Options", 19, "", "",
     "audio ducking bgm music dip crit boss roar dragon shift", "hearing", false, false, false},
    {"gameplay.turbo_confirm", "controls", "Options", 20, "", "", "repeat confirm button", "motor",
     false, false, false},
    {"gameplay.touch_opacity", "controls.touch", "", 10, "", "",
     "touch virtual pad overlay opacity alpha android mobile", "", false, false, false},
    {"gameplay.touch_scale", "controls.touch", "", 20, "", "",
     "touch virtual pad scale size android mobile", "", false, false, false},
    {"gameplay.touch_layout", "controls.touch", "", 30, "", "",
     "touch virtual pad layout compact standard spread position android mobile", "", false, false,
     false},
    {"gameplay.touch_stick_mode", "controls.touch", "", 40, "", "",
     "touch virtual pad analog stick dpad movement android mobile", "", false, false, false},
    {"gameplay.touch_haptics", "controls.touch", "", 50, "", "",
     "touch virtual pad vibration haptic pulse android mobile", "motor", false, false, false},
    {"gameplay.touch_auto_dim", "controls.touch", "", 60, "", "",
     "touch virtual pad idle dim fade opacity android mobile", "", false, false, false},
    {"gameplay.glyph_style", "controls", "Options", 5, "", "",
     "button icons prompts playstation xbox switch", "", false, false, false},
    {"radial.slot_1", "controls.radial", "", 10, "!vanilla", "", "quick wheel radial north", "",
     false, false, false},
    {"radial.slot_2", "controls.radial", "", 20, "!vanilla", "", "quick wheel radial north east",
     "", false, false, false},
    {"radial.slot_3", "controls.radial", "", 30, "!vanilla", "", "quick wheel radial south east",
     "", false, false, false},
    {"radial.slot_4", "controls.radial", "", 40, "!vanilla", "", "quick wheel radial south", "",
     false, false, false},
    {"radial.slot_5", "controls.radial", "", 50, "!vanilla", "", "quick wheel radial south west",
     "", false, false, false},
    {"radial.slot_6", "controls.radial", "", 60, "!vanilla", "", "quick wheel radial north west",
     "", false, false, false},

    // System
    {"gameplay.developer_mode", "system.diagnostics", "Developer", 10, "", "", "dev mode console",
     "", false, false, false},
    {"video.debug_vram", "system.developer", "Debug", 10, "developer", "", "vram memory viewer", "",
     false, false, false},
    {"debug.noclip", "system.developer", "Debug", 15, "developer", "",
     "noclip walk through walls collision bypass", "", false, false, false},
    {"audio.mute_output", "system.developer", "Audio", 20, "developer", "", "mute system audio", "",
     false, false, false},
    {"updates.check_automatically", "system.updates", "Updates", 10, "", "",
     "automatic update check github release before intro", "", false, false, false},
    {"updates.channel", "system.updates", "Updates", 20, "", "",
     "update channel stable beta dev prerelease release", "", false, false, true},
    {"updates.target", "system.updates", "Updates", 30, "", "",
     "update target platform triple linux macos windows", "", false, false, true},
    {"updates.repository", "system.updates", "Updates", 40, "", "",
     "update repository github owner feed", "", false, false, true},
    {"updates.feed_url", "system.updates", "Updates", 50, "", "",
     "update feed api url release json", "", false, false, true},
    {"updates.download_base", "system.updates", "Updates", 60, "", "",
     "update download base url prefix release assets", "", false, false, true},
    {"updates.allow_custom_source", "system.updates", "Updates", 70, "", "",
     "custom update source allow https opt in", "", false, false, true},
    {"updates.prompt_enabled", "system.updates", "Updates", 80, "", "",
     "show update prompt asking ask startup", "", false, false, false},
    {"updates.auto_apply", "system.updates", "Updates", 81, "", "",
     "auto apply update automatic install", "", false, false, false},
    {"updates.show_changelog", "system.updates", "Updates", 82, "", "", "changelog release notes",
     "", false, false, false},
    {"updates.prompt_timeout_seconds", "system.updates", "Updates", 83, "", "",
     "timeout countdown continue skip seconds", "", false, false, false},
    {"updates.check_frequency_hours", "system.updates", "Updates", 84, "", "",
     "check frequency interval schedule hours", "", false, false, false},
    {"content.enabled", "system.updates", "Updates", 85, "", "",
     "registered content update upstream packs download", "", false, false, false},
    {"content.manifest_url", "system.updates", "Updates", 86, "", "",
     "content registry manifest url feed", "", false, false, false},
    {"content.manifest_file", "system.updates", "Updates", 87, "", "",
     "content registry local manifest file", "", false, false, false},
    {"content.allow_custom_source", "system.updates", "Updates", 88, "", "",
     "custom content source allow custom https opt in", "", false, false, false},
    {"content.auto_update", "system.updates", "Updates", 89, "", "",
     "auto update registered content automatic", "", false, false, false},
    {"updates.skip_version", "system.updates", "Updates", 900, "never", "", "skip version update",
     "", false, false, false},
    {"achievements.enabled", "system.achievements", "RetroAchievements", 10, "", "",
     "retroachievements trophies achievements enable", "", false, false, false},
    {"achievements.hardcore", "system.achievements", "RetroAchievements", 20, "", "",
     "retroachievements hardcore integrity lock cheats rewind", "", false, false, false},
    {"achievements.notifications", "system.achievements", "RetroAchievements", 30, "", "",
     "retroachievements toast notifications popup unlock", "", false, false, false},
    {"achievements.username", "system.achievements", "RetroAchievements", 40, "", "",
     "retroachievements username account sign in login", "", false, false, false},
    {"log.level", "system.diagnostics", "Logging", 900, "never", "", "", "", false, false, false},
    {"log.channels", "system.diagnostics", "Logging", 901, "never", "", "", "", false, false,
     false},
    {"mods.allow_native_mods", "system.mods", "Security", 900, "never", "", "native plugins", "",
     false, false, false},
    {"mods.catalog_urls", "system.mods", "Security", 901, "never", "", "mod catalog sources", "",
     false, false, false},
};

struct ConditionField
{
    std::string_view name;
    bool SettingConditionContext::* field = nullptr;
};

constexpr std::array<ConditionField, 14> kConditionFields = {{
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
    {"dragon_trial_mode", &SettingConditionContext::dragon_trial_mode},
    {"enemy_level_mode", &SettingConditionContext::enemy_level_mode},
    {"difficulty_scaling_active", &SettingConditionContext::difficulty_scaling_active},
    {"touch_first", &SettingConditionContext::touch_first},
}};

constexpr std::array<ConditionField, 2> kLanguageFields = {{
    {"language", &SettingConditionContext::language},
    {"open_card_save", &SettingConditionContext::open_card_save},
}};

template <std::size_t N>
const ConditionField* FindConditionField(const std::array<ConditionField, N>& table,
                                         std::string_view term) noexcept
{
    for (const ConditionField& entry : table)
    {
        if (entry.name == term)
        {
            return &entry;
        }
    }
    return nullptr;
}

bool EvaluateTerm(std::string_view term, const SettingConditionContext& context) noexcept
{
    term = core::string::TrimAscii(term);
    if (term.empty())
    {
        return true;
    }
    const bool negate = term.front() == '!';
    if (negate)
    {
        term = core::string::TrimAscii(term.substr(1U));
    }
    bool value = false;
    if (term == "always")
    {
        value = true;
    }
    else if (const ConditionField* const entry = FindConditionField(kConditionFields, term);
             entry != nullptr)
    {
        value = context.*(entry->field);
    }
    else if (const ConditionField* const lang_entry = FindConditionField(kLanguageFields, term);
             lang_entry != nullptr)
    {
        value = context.*(lang_entry->field);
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

struct SettingDependencyRule
{
    std::string_view id;
    std::string_view parent_id{};
    SettingPredicate is_visible = nullptr;
    SettingPredicate is_enabled = nullptr;
    std::string_view disabled_reason{};
};

bool NotStretchAspect(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.aspect_mode != static_cast<int>(platform::gfx::AspectMode::Stretch);
}

bool HasWideScene(const Settings& s, const SettingConditionContext& ctx) noexcept
{
    return s.widescreen_mode != static_cast<int>(WidescreenMode::Off) && NotStretchAspect(s, ctx);
}

bool HasTextureScale(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.texture_scale != 0;
}

bool UsesPixelArtFilter(const Settings& s, const SettingConditionContext&) noexcept
{
    const auto aa = static_cast<int>(platform::gfx::TextureFilter::PixelArtAA);
    const auto sm = static_cast<int>(platform::gfx::TextureFilter::PixelArtSmooth);
    const auto out_aa = static_cast<int>(platform::gfx::OutputFilter::PixelArtAA);
    const auto out_sm = static_cast<int>(platform::gfx::OutputFilter::PixelArtSmooth);
    return s.tex_3d_filter == aa || s.tex_3d_filter == sm || s.present_shader == out_aa ||
           s.present_shader == out_sm;
}

bool UsesCasFilter(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.present_shader == static_cast<int>(platform::gfx::OutputFilter::Cas);
}

bool HasRadiance(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.radiance_cascades != 0;
}

bool HasSoftShadows(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.soft_shadows != 0;
}

bool HasPbrShading(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.pbr_shading != 0;
}

bool HasHdr(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.hdr_mode != 0;
}

bool HasMetricsHud(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.metrics_hud_mode != 0;
}

bool NoFlashReduction(const Settings& s, const SettingConditionContext&) noexcept
{
    return !s.flash_reduction;
}

bool NoReducedMotion(const Settings& s, const SettingConditionContext&) noexcept
{
    return !s.reduced_motion;
}

bool AllowSpellParticles(const Settings& s, const SettingConditionContext&) noexcept
{
    return !s.flash_reduction && !s.reduced_motion;
}

bool NotMuted(const Settings& s, const SettingConditionContext&) noexcept
{
    return !s.muted;
}

bool StereoWidthEnabled(const Settings& s, const SettingConditionContext&) noexcept
{
    return !s.muted && s.audio_mix_quality != 0;
}

bool HasVibration(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.vibration_strength > 0;
}

bool HasFastRun(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.cheats.fast_run;
}

bool RandomEncountersOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return !s.cheats.no_random_encounters;
}

bool RewindOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.rewind_enabled;
}

bool FieldStepRegenOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.cheats.field_step_regen != 0;
}

bool EnemyTicketsOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.cheats.enemy_action_tickets != runtime::kEnemyTicketModeOff;
}

bool EnemyTicketsCustom(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.cheats.enemy_action_tickets == runtime::kEnemyTicketModeCustom;
}

bool UpdatesCheckOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.update_check_automatically;
}

bool UpdatesPromptVisible(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.update_check_automatically && !s.update_auto_apply;
}

bool UpdatesTimeoutVisible(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.update_check_automatically && !s.update_auto_apply && s.update_prompt_enabled;
}

bool UpdatesCustomSourceOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.update_allow_custom_source;
}

bool ContentEnabled(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.content_enabled;
}

bool ContentCustomSourceOn(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.content_enabled && s.content_allow_custom_source;
}

bool AchievementsEnabled(const Settings& s, const SettingConditionContext&) noexcept
{
    return s.achievements_enabled;
}

constexpr SettingDependencyRule kDependencies[] = {
    {"video.widescreen", "video.aspect", nullptr, &NotStretchAspect, "Disabled in Stretch mode"},
    {"video.texture_policy", "video.texture_scale", &HasTextureScale, nullptr, {}},
    {"video.pixel_art_smoothing", "video.tex_3d_filter", &UsesPixelArtFilter, nullptr, {}},
    {"video.cas_sharpness", "video.present_shader", &UsesCasFilter, nullptr, {}},
    {"video.base_light", "video.radiance_cascades", &HasRadiance, nullptr, {}},
    {"display.wide_boss_framing", "video.widescreen", nullptr, &HasWideScene,
     "Choose a wide aspect ratio"},
    {"video.light_intensity", "video.radiance_cascades", &HasRadiance, nullptr, {}},
    {"video.light_reach", "video.radiance_cascades", &HasRadiance, nullptr, {}},
    {"video.radiance_all_lighting", "video.radiance_cascades", &HasRadiance, nullptr, {}},
    {"video.shadow_strength", "video.soft_shadows", &HasSoftShadows, nullptr, {}},
    {"video.experimental_shadow_mode", "video.soft_shadows", &HasSoftShadows, nullptr, {}},
    {"video.hide_painted_shadows", "video.soft_shadows", &HasSoftShadows, nullptr, {}},
    {"video.pbr_micro_relief", "video.pbr_shading", &HasPbrShading, nullptr, {}},
    {"video.experimental_pbr_mode", "video.pbr_shading", &HasPbrShading, nullptr, {}},
    {"video.hdr_peak_nits", "video.hdr", &HasHdr, nullptr, {}},
    {"video.hdr_paper_white_nits", "video.hdr", &HasHdr, nullptr, {}},
    {"video.hud_opacity", "video.metrics_hud_mode", &HasMetricsHud, nullptr, {}},
    {"video.hud_corner", "video.metrics_hud_mode", &HasMetricsHud, nullptr, {}},
    {"video.spell_impact_fx", {}, nullptr, &NoFlashReduction, "Off while Flash Reduction is on"},
    {"video.spell_particles",
     {},
     nullptr,
     &AllowSpellParticles,
     "Off with Flash Reduction or Reduced Motion"},
    {"video.combat_particles", {}, nullptr, &NoReducedMotion, "Off while Reduced Motion is on"},
    {"video.ambient_particles", {}, nullptr, &NoReducedMotion, "Off while Reduced Motion is on"},
    {"gameplay.screen_shake", {}, nullptr, &NoReducedMotion, "Off while Reduced Motion is on"},
    {"audio.volume", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.music_volume", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.sfx_volume", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.low_pass", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.character", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.voice_interpolation", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.mix_quality", "audio.muted", nullptr, &NotMuted, "Off while Muted"},
    {"audio.stereo_width", "audio.mix_quality", nullptr, &StereoWidthEnabled,
     "Requires unmuted Modern mixing"},
    {"gameplay.vibration_combat", "gameplay.vibration_strength", &HasVibration, nullptr, {}},
    {"gameplay.vibration_field", "gameplay.vibration_strength", &HasVibration, nullptr, {}},
    {"gameplay.vibration_ui", "gameplay.vibration_strength", &HasVibration, nullptr, {}},
    {"qol.fast_run_speed", "qol.fast_run", &HasFastRun, nullptr, {}},
    {"cheats.encounter_rate", "cheats.no_random_encounters", &RandomEncountersOn, nullptr, {}},
    {"gameplay.rewind_memory_mb", "gameplay.rewind_enabled", &RewindOn, nullptr, {}},
    {"gameplay.async_rewind", "gameplay.rewind_enabled", &RewindOn, nullptr, {}},
    {"cheats.field_step_regen_percent", "cheats.field_step_regen", &FieldStepRegenOn, nullptr, {}},
    {"gameplay.enemy_ticket_anti_dogpile",
     "gameplay.enemy_action_tickets",
     &EnemyTicketsOn,
     nullptr,
     {}},
    {"gameplay.enemy_ticket_allow_examine",
     "gameplay.enemy_action_tickets",
     &EnemyTicketsOn,
     nullptr,
     {}},
    {"gameplay.enemy_ticket_attackers",
     "gameplay.enemy_action_tickets",
     &EnemyTicketsCustom,
     nullptr,
     {}},
    {"gameplay.enemy_ticket_aoe",
     "gameplay.enemy_action_tickets",
     &EnemyTicketsCustom,
     nullptr,
     {}},
    {"gameplay.enemy_ticket_support",
     "gameplay.enemy_action_tickets",
     &EnemyTicketsCustom,
     nullptr,
     {}},
    {"gameplay.enemy_ticket_defend",
     "gameplay.enemy_action_tickets",
     &EnemyTicketsCustom,
     nullptr,
     {}},
    {"updates.check_frequency_hours", "updates.check_automatically", &UpdatesCheckOn, nullptr, {}},
    {"updates.auto_apply", "updates.check_automatically", &UpdatesCheckOn, nullptr, {}},
    {"updates.prompt_enabled", "updates.check_automatically", &UpdatesPromptVisible, nullptr, {}},
    {"updates.show_changelog", "updates.check_automatically", &UpdatesPromptVisible, nullptr, {}},
    {"updates.prompt_timeout_seconds",
     "updates.prompt_enabled",
     &UpdatesTimeoutVisible,
     nullptr,
     {}},
    {"updates.repository", "updates.allow_custom_source", &UpdatesCustomSourceOn, nullptr, {}},
    {"updates.feed_url", "updates.allow_custom_source", &UpdatesCustomSourceOn, nullptr, {}},
    {"updates.download_base", "updates.allow_custom_source", &UpdatesCustomSourceOn, nullptr, {}},
    {"content.auto_update", "content.enabled", &ContentEnabled, nullptr, {}},
    {"content.allow_custom_source", "content.enabled", &ContentEnabled, nullptr, {}},
    {"content.manifest_url", "content.allow_custom_source", &ContentCustomSourceOn, nullptr, {}},
    {"content.manifest_file", "content.allow_custom_source", &ContentCustomSourceOn, nullptr, {}},
    {"achievements.hardcore", "achievements.enabled", &AchievementsEnabled, nullptr, {}},
    {"achievements.notifications", "achievements.enabled", &AchievementsEnabled, nullptr, {}},
    {"achievements.username", "achievements.enabled", &AchievementsEnabled, nullptr, {}},
};

const SettingDependencyRule* FindDependencyRule(std::string_view id) noexcept
{
    const auto* const it = std::ranges::find(kDependencies, id, &SettingDependencyRule::id);
    return it == std::end(kDependencies) ? nullptr : it;
}

} // namespace

bool EvaluateSettingCondition(std::string_view expression,
                              const SettingConditionContext& context) noexcept
{
    expression = core::string::TrimAscii(expression);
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
        spec.advanced = spec.menu_tier == SettingTier::Advanced;
        spec.parent_id = meta->parent_id;
        spec.is_visible = meta->is_visible;
        spec.is_enabled = meta->is_enabled;
        spec.disabled_reason = meta->disabled_reason;
        if (const SettingDependencyRule* dep = FindDependencyRule(spec.id); dep != nullptr)
        {
            if (spec.parent_id.empty())
            {
                spec.parent_id = dep->parent_id;
            }
            if (spec.is_visible == nullptr)
            {
                spec.is_visible = dep->is_visible;
            }
            if (spec.is_enabled == nullptr)
            {
                spec.is_enabled = dep->is_enabled;
            }
            if (spec.disabled_reason.empty())
            {
                spec.disabled_reason = dep->disabled_reason;
            }
        }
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
