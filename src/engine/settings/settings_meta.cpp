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
    {"qol.fast_story", "gameplay.pacing", "Fast-Forward & Loading", 900, "never", "", "", "", false,
     false, false, false},
    {"qol.fast_forward_mode", "gameplay.pacing", "Fast-Forward & Loading", 10, "", "",
     "hold toggle ff", "", false, false, false, false},
    {"qol.battle_fast_forward", "gameplay", "General", 25, "", "", "battle speed auto battle", "",
     false, false, false, false},
    {"qol.fast_cd_load", "gameplay.pacing", "Fast-Forward & Loading", 20, "", "",
     "disc load fast cd", "", false, false, false, false},
    {"gameplay.loading_turbo", "gameplay.pacing", "Fast-Forward & Loading", 30, "", "",
     "fast load turbo", "", true, false, false, false},
    {"gameplay.asset_cache", "gameplay.pacing", "Fast-Forward & Loading", 40, "", "",
     "emi lru cache prefetch", "", true, false, false, false},
    {"gameplay.async_texture_decode", "gameplay.pacing", "Fast-Forward & Loading", 50, "", "",
     "texture decode", "", true, false, false, false},
    {"qol.fast_run", "gameplay.pacing", "Movement & World", 60, "", "", "run speed sprint", "",
     false, false, false, false},
    {"qol.fast_run_speed", "gameplay.pacing", "Movement & World", 65, "", "",
     "fast run speed multiplier sprint percent", "", false, false, false, false},
    {"qol.always_run", "gameplay.pacing", "Movement & World", 70, "", "", "auto run", "", false,
     false, false, false},
    {"qol.always_sort", "gameplay.pacing", "Movement & World", 80, "", "", "inventory sort", "",
     false, false, false, false},
    {"qol.desert_compass", "gameplay.pacing", "Movement & World", 90, "", "", "desert directions",
     "", false, false, false, false},
    {"qol.fairy_speed", "gameplay.pacing", "Movement & World", 100, "", "", "fairy village", "",
     false, false, false, false},
    {"qol.skip_logo", "gameplay.pacing", "Startup & Title", 110, "", "", "logo movie intro", "",
     false, false, false, false},
    {"qol.quick_title", "gameplay.pacing", "Startup & Title", 120, "", "", "title load fast", "",
     false, false, false, false},
    {"qol.intro_fade", "gameplay.pacing", "Startup & Title", 130, "", "", "fade boot", "", false,
     false, false, true},
    {"qol.title_settings_shortcut", "gameplay.pacing", "Startup & Title", 140, "", "",
     "title shortcut", "", false, false, false, false},
    {"fixes.fix_desert_notes", "gameplay.pacing", "Retail Bug Fixes", 150, "", "",
     "desert directions typo", "", false, false, false, false},
    {"fixes.fix_item_rollback", "gameplay.pacing", "Retail Bug Fixes", 160, "", "",
     "unequipped gear rollback", "", false, false, false, false},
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

    // Gameplay balance, scaling, rewards, skills, world, and minigames
    {"cheats.leveling_speed", "gameplay.rewards", "Rewards & EXP", 10, "", "",
     "exp experience leveling level speed multiplier", "", false, false, false, false},
    {"cheats.zenny_multiplier", "gameplay.rewards", "Rewards & EXP", 20, "", "",
     "zenny money gold multiplier", "", false, false, false, false},
    {"cheats.drop_rate_multiplier", "gameplay.rewards", "Rewards & EXP", 30, "", "",
     "item drop rate", "", false, false, false, false},
    {"cheats.item_multiplier", "gameplay.rewards", "Rewards & EXP", 40, "", "", "item quantity", "",
     false, false, false, false},
    {"cheats.bench_exp_percent", "gameplay.rewards", "Rewards & EXP", 50, "", "",
     "bench party exp share", "", false, false, false, false},
    {"cheats.post_battle_recovery", "gameplay.balance.survival", "Survival & Recovery", 100, "", "",
     "heal hp ap survive", "", false, false, false, false},
    {"cheats.ap_cost_percent", "gameplay.balance.survival", "AP Economy", 110, "", "",
     "ability ap cost", "", false, false, false, false},
    {"cheats.dragon_ap_percent", "gameplay.balance.survival", "AP Economy", 120, "", "",
     "dragon transform ap", "", false, false, false, false},
    {"cheats.uncapped_damage", "gameplay.balance.survival", "Limits & RNG", 130, "", "",
     "damage limit 9999 32767", "", false, false, false, false},
    {"cheats.escape_rate_mode", "gameplay.balance.survival", "Limits & RNG", 140, "", "",
     "flee escape", "", false, false, false, false},
    {"cheats.escape_rate_percent", "gameplay.balance.survival", "Limits & RNG", 145, "", "",
     "flee escape percent rate", "", false, false, false, false},
    {"cheats.rng_mode", "gameplay.balance.survival", "Limits & RNG", 150, "", "",
     "random rng rolls original modern lucky unbiased fair", "", false, false, false, false},
    {"cheats.difficulty_scaling_mode", "gameplay.balance", "Difficulty Setup", 12, "", "",
     "difficulty scaling mode off dragon trial enemy level mutually exclusive", "", false, false,
     false, false},
    {"cheats.scaling_preset", "gameplay.balance", "Quick Setup", 5, "", "",
     "scaling preset classic modern challenge tactical hardcore overdrive", "", false, false, false,
     false},
    {"cheats.scaling_curve", "gameplay.balance", "Quick Setup", 10, "", "",
     "scaling curve classic balanced dynamic tactical overdrive glass cannon arcane surge iron "
     "vanguard chaos trial",
     "", false, false, false, false},
    {"cheats.overdrive_scaling", "gameplay.balance", "Quick Setup", 25, "", "",
     "heroic overdrive power boost scaling", "", false, false, false, false},
    {"cheats.max_level", "gameplay.balance", "Quick Setup", 30, "", "",
     "max level cap unlock 99 255 extended growth", "", false, false, false, false},
    {"cheats.magic_int_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 60, "", "",
     "magic intelligence int damage negative positive scaling", "", false, false, false, false},
    {"cheats.healing_int_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 65, "", "",
     "healing heal intelligence int scaling", "", false, false, false, false},
    {"cheats.skill_pwr_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 70, "", "",
     "skill attack power agility pwr agi scaling", "", false, false, false, false},
    {"cheats.crit_agi_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 75, "", "",
     "crit critical reprisal agility agi scaling", "", false, false, false, false},
    {"cheats.spell_crit_percent", "gameplay.balance.stats", "Stat Scaling Tuning", 80, "", "",
     "spell magic crit critical chance int intelligence damage", "", false, false, false, false},
    {"cheats.turn_speed_scaling", "gameplay.balance.stats", "Stat Scaling Tuning", 85, "", "",
     "turn speed order agility agi scaling", "", false, false, false, false},
    {"cheats.battle_regen_percent", "gameplay.balance.stats", "Stat Scaling Tuning", 90, "", "",
     "combat regen hp ap turn", "", false, false, false, false},
    {"cheats.monster_level_scaling", "gameplay.balance.enemies", "Enemy Level Scaling", 160,
     "enemy_level_mode", "", "area monster enemy level scale scaling exp experimental", "", false,
     false, true, false},
    {"cheats.monster_level_offset", "gameplay.balance.enemies", "Enemy Level Scaling", 165,
     "enemy_level_mode", "",
     "area monster enemy level offset relative custom negative positive experimental", "", false,
     false, true, false},
    {"cheats.monster_level_target", "gameplay.balance.enemies", "Enemy Level Scaling", 170,
     "enemy_level_mode", "", "area monster enemy fixed exact target level custom experimental", "",
     false, false, true, false},
    {"cheats.boss_scaling_mode", "gameplay.balance.enemies", "Bosses & Packs", 175,
     "difficulty_scaling_active", "",
     "boss scaling mode native matched tiered miniboss superboss experimental", "", false, false,
     true, false},
    {"cheats.enemy_pack_scaling", "gameplay.balance.enemies", "Bosses & Packs", 180, "", "",
     "enemy pack reinforcements swarm adaptive dragon trial random battles experimental", "", false,
     false, true, false},
    {"cheats.dragon_trial", "gameplay.balance", "Difficulty Setup", 15, "dragon_trial_mode", "",
     "dragon trial whelp brood kaiser difficulty scaling negative positive", "", false, false,
     false, false},
    {"cheats.dragon_trial_director", "gameplay.balance", "Difficulty Setup", 18,
     "dragon_trial_mode", "", "dragon trial director adaptive gentle standard aggressive cooldown",
     "", false, false, false, false},
    {"cheats.learn_rate_mode", "gameplay.rewards", "Skills & Masters", 100, "", "",
     "skill learn enemy examine", "", false, false, false, false},
    {"cheats.learn_rate_percent", "gameplay.rewards", "Skills & Masters", 105, "", "",
     "skill learn enemy examine percent multiplier", "", false, false, false, false},
    {"cheats.steal_rate_mode", "gameplay.rewards", "Skills & Masters", 110, "", "",
     "steal item chance", "", false, false, false, false},
    {"cheats.steal_rate_percent", "gameplay.rewards", "Skills & Masters", 115, "", "",
     "steal pilfer item chance percent multiplier", "", false, false, false, false},
    {"cheats.master_learn_all", "gameplay.rewards", "Skills & Masters", 120, "", "",
     "master skills learn", "", false, false, false, false},
    {"cheats.master_penalty_mode", "gameplay.rewards", "Skills & Masters", 130, "", "",
     "master penalty floor", "", false, false, false, false},
    {"cheats.master_level_mode", "gameplay.rewards", "Skills & Masters", 140, "", "",
     "master lessons levels faster", "", false, false, false, false},
    {"cheats.free_skill_notes", "gameplay.rewards", "Skills & Masters", 150, "", "",
     "skill ink notes", "", false, false, false, false},
    {"cheats.no_random_encounters", "gameplay.rewards", "Exploration & Economy", 200, "", "",
     "encounters battles off", "", false, false, false, false},
    {"cheats.encounter_rate", "gameplay.rewards", "Exploration & Economy", 210, "", "",
     "encounter battles rate", "", false, false, false, false},
    {"cheats.field_step_regen", "gameplay.rewards", "Exploration & Economy", 220, "", "",
     "field healing regen", "", false, false, false, false},
    {"cheats.field_step_regen_percent", "gameplay.rewards", "Exploration & Economy", 225, "", "",
     "field walking step hp ap regen drain percent custom", "", false, false, false, false},
    {"cheats.desert_water_mode", "gameplay.rewards", "Exploration & Economy", 230, "", "",
     "desert water thirst", "", false, false, false, false},
    {"cheats.shop_buy_percent", "gameplay.rewards", "Exploration & Economy", 240, "", "",
     "shop buy price", "", false, false, false, false},
    {"cheats.shop_sell_percent", "gameplay.rewards", "Exploration & Economy", 250, "", "",
     "shop sell price", "", false, false, false, false},
    {"cheats.fish_multiplier", "gameplay.rewards", "Minigames", 300, "", "", "fishing fish catch",
     "", false, false, false, false},
    {"cheats.fishing_tension_mode", "gameplay.rewards", "Minigames", 310, "", "",
     "fishing line tension", "", false, false, false, false},
    {"cheats.keep_fishing_lure", "gameplay.rewards", "Minigames", 320, "", "", "fishing lure snap",
     "", false, false, false, false},
    {"cheats.party_change_anywhere", "gameplay.party_tools", "Party & Progression", 5, "!vanilla",
     "", "party swap change anywhere reserve members", "", false, false, false, false},
    {"cheats.level_lock", "gameplay.party_tools", "", 10, "never", "", "level lock exp", "", false,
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
    {"video.texture_scale", "display.rendering", "Textures", 10, "", "", "upscale sprites textures",
     "", false, false, false, false},
    {"video.texture_policy", "display.rendering", "Textures", 20, "", "", "texture smart hybrid",
     "", false, false, false, false},
    {"video.tex_3d_filter", "display.rendering", "Textures", 30, "", "", "texture filter sampling",
     "", false, false, false, false},
    {"video.pixel_art_smoothing", "display.rendering", "Textures", 40, "", "",
     "pixel art smoothing diagonal corner rounding sprite smooth", "", false, false, false, false},
    {"video.precise_geometry", "display.rendering", "Geometry & Anti-Aliasing", 50, "", "",
     "precision vertices", "", false, false, false, false},
    {"video.aa_mode", "display.rendering", "Geometry & Anti-Aliasing", 60, "", "",
     "anti aliasing msaa ssaa", "", false, false, false, false},
    {"video.post_aa", "display.rendering", "Geometry & Anti-Aliasing", 70, "", "",
     "anti aliasing fxaa smaa cmaa2", "", false, false, false, false},
    {"video.present_shader", "display.rendering", "Output & Screen Filters", 80, "", "",
     "output filter scaling shader", "", false, false, false, false},
    {"video.cas_sharpness", "display.rendering", "Output & Screen Filters", 90, "!vanilla", "",
     "cas sharpness sharpen contrast adaptive", "", false, false, false, false},
    {"video.display_effect", "display.rendering", "Output & Screen Filters", 100, "", "",
     "crt ntsc lcd glow screen", "", false, false, false, false},
    {"video.motion_interpolation", "display.rendering", "Motion & Battle", 110, "", "",
     "frame interpolation smoothing", "", false, false, false, false},
    {"video.decoupled_render", "display.rendering", "Motion & Battle", 120, "", "",
     "decoupled render rate uncapped present refresh fps independent interpolation", "", false,
     false, false, false},
    {"display.battle_occlusion_reveal", "display.rendering", "Motion & Battle", 130, "!vanilla", "",
     "battle occlusion reveal silhouette translucent behind pillar tree", "", false, false, false,
     false},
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
    {"video.bloom", "display.color", "Color", 39, "!vanilla", "", "bloom glow karis kawase hdr", "",
     false, false, true, false},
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
    {"video.ui_scale", "display.hud", "Overlays", 37, "", "",
     "ui scale size zoom text menu overlay font percent", "vision", false, true, false, false},
    {"gameplay.input_display", "display.hud", "Overlays", 40, "", "", "controller input overlay",
     "", false, false, false, false},
    {"gameplay.info_panel", "display.hud", "Overlays", 50, "", "", "enemy hp info panel", "", false,
     false, false, false},
    {"video.flash_reduction", "system.accessibility", "Visual", 60, "", "",
     "photosensitivity flashes", "vision", false, true, false, false},
    {"video.scene_preset", "display.atmosphere", "Scene", 5, "!vanilla", "", "lighting atmosphere",
     "", false, false, true, false},
    {"video.radiance_cascades", "display.atmosphere", "Lighting & Shadows", 10, "!vanilla", "",
     "global illumination light", "", false, false, true, false},
    {"video.radiance_all_lighting", "display.atmosphere", "Lighting & Shadows", 15, "!vanilla", "",
     "radiance all spells fx lighting", "", false, false, true, false},
    {"video.light_intensity", "display.atmosphere", "Lighting & Shadows", 20, "!vanilla", "",
     "light bright", "", false, false, true, false},
    {"video.light_reach", "display.atmosphere", "Lighting & Shadows", 30, "!vanilla", "",
     "light distance", "", false, false, true, false},
    {"video.rim_lighting", "display.atmosphere", "Lighting & Shadows", 40, "!vanilla", "",
     "rim edge glow", "", false, false, true, false},
    {"video.pbr_shading", "display.atmosphere", "Lighting & Shadows", 45, "!vanilla", "",
     "pbr ggx microfacet normal roughness metallic specular", "", false, false, true, false},
    {"video.light_shafts", "display.atmosphere", "Lighting & Shadows", 50, "!vanilla", "",
     "god rays shafts", "", false, false, true, false},
    {"video.soft_shadows", "display.atmosphere", "Lighting & Shadows", 60, "!vanilla", "",
     "soft shadow", "", false, false, true, false},
    {"video.shadow_maps", "display.atmosphere", "Lighting & Shadows", 65, "!vanilla", "",
     "shadow map depth directional point light penumbra pcss", "", false, false, true, false},
    {"video.shadow_strength", "display.atmosphere", "Lighting & Shadows", 70, "!vanilla", "",
     "shadow dark", "", false, false, true, false},
    {"video.ambient_occlusion", "display.atmosphere", "Lighting & Shadows", 80, "!vanilla", "",
     "ao occlusion", "", false, false, true, false},
    {"video.day_night_cycle", "display.atmosphere", "Time & Weather", 90, "!vanilla", "",
     "clock time of day", "", false, false, true, false},
    {"video.environment_light", "display.atmosphere", "Time & Weather", 100, "!vanilla", "",
     "cloud dappled light", "", false, false, true, false},
    {"video.area_atmospheres", "display.atmosphere", "Time & Weather", 95, "never", "",
     "area atmosphere biome preset override fog experimental", "", false, false, true, false},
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
    {"video.contact_shadows", "display.atmosphere", "Eye Candy & Polish", 180, "!vanilla", "",
     "contact shadow feet sprite ground occlusion", "", false, false, true, false},
    {"video.pbr_micro_relief", "display.atmosphere", "Eye Candy & Polish", 190, "!vanilla", "",
     "pbr micro relief normal bump stone wood foliage", "", false, false, true, false},
    {"video.dynamic_caustics", "display.atmosphere", "Eye Candy & Polish", 200, "!vanilla", "",
     "caustics water glint crystal specular shimmer", "", false, false, true, false},
    {"video.spell_impact_fx", "display.atmosphere", "Eye Candy & Polish", 210, "!vanilla", "",
     "spell crit energy shimmer glow impact", "", false, false, true, false},
    {"video.combat_particles", "display.atmosphere", "Eye Candy & Polish", 215, "!vanilla", "",
     "combat hit crit parry spark elemental defeat particles", "", false, false, true, false},
    {"video.status_aura_fx", "display.atmosphere", "Eye Candy & Polish", 216, "!vanilla", "",
     "buff debuff status poison sleep dragon weretiger aura motes", "", false, false, true, false},
    {"video.battle_modern_fx", "display.atmosphere", "Eye Candy & Polish", 218, "!vanilla", "",
     "modern battle arena lights spotlight shockwave focus depth", "", false, false, true, false},
    {"video.cinematic_vignette", "display.atmosphere", "Eye Candy & Polish", 220, "!vanilla", "",
     "vignette filmic micro contrast lens polish", "", false, false, true, false},
    {"video.character_micro_fx", "display.atmosphere", "Eye Candy & Polish", 225, "!vanilla", "",
     "character enemy sprite glint rim sheen aura mote micro", "", false, false, true, false},
    {"video.yoshikawa_style", "display.atmosphere", "Eye Candy & Polish", 226, "!vanilla", "",
     "yoshikawa gouache watercolor sepia ink chrysm style", "", false, false, true, false},
    {"video.transition_polish", "display.atmosphere", "Eye Candy & Polish", 228, "!vanilla", "",
     "transition fade deband easing bloom damping", "", false, false, true, false},
    {"video.reactive_world_light", "display.atmosphere", "Eye Candy & Polish", 229, "!vanilla", "",
     "reactive breathing godrays proximity fill organic water living light", "", false, false, true,
     false},
    {"video.sprite_lighting", "display.atmosphere", "Yoshikawa Sprite & Spell Lab (Experimental)",
     230, "!vanilla", "", "yoshikawa cel ink sprite lighting drop shadow", "", false, false, true,
     true},
    {"video.spell_particles", "display.atmosphere", "Yoshikawa Sprite & Spell Lab (Experimental)",
     240, "!vanilla", "", "yoshikawa spell breath particles ember frost spark holy", "", false,
     false, true, true},
    {"video.spell_geometry_polish", "display.atmosphere",
     "Yoshikawa Sprite & Spell Lab (Experimental)", 250, "!vanilla", "",
     "yoshikawa spell ribbon beam polygon shimmer smooth", "", false, false, true, true},
    {"video.gi_bounce", "display.atmosphere", "Yoshikawa Sprite & Spell Lab (Experimental)", 260,
     "!vanilla", "", "yoshikawa multi bounce gi penumbra shadow", "", false, false, true, true},
    {"video.experimental_pbr_mode", "display.atmosphere",
     "Yoshikawa Sprite & Spell Lab (Experimental)", 265, "!vanilla", "",
     "experimental pbr anisotropic cel metal cloth chrysm thin film iridescence", "", false, false,
     true, false},
    {"video.experimental_shadow_mode", "display.atmosphere",
     "Yoshikawa Sprite & Spell Lab (Experimental)", 270, "!vanilla", "",
     "experimental shadow raymarch sky umbra emitter mie volumetrics", "", false, false, true,
     false},
    {"video.experimental_spell_aura_mode", "display.atmosphere",
     "Yoshikawa Sprite & Spell Lab (Experimental)", 275, "!vanilla", "",
     "experimental spell prism heat haze ground halo rings beams", "", false, false, true, false},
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
    {"audio.preset", "audio", "Output", 45, "", "",
     "sound dsp preset studio analog cinema headphones", "", false, false, false, false},
    {"audio.device", "audio", "Output", 50, "", "", "speaker headphones output device", "", false,
     false, false, false},
    {"audio.latency", "audio", "Output", 60, "", "", "audio delay lag buffer", "", true, false,
     false, false},
    {"audio.low_pass", "audio", "Output", 70, "", "", "filter muffled", "", false, false, false,
     false},
    {"audio.character", "audio", "Output", 80, "", "", "sound character warm clear", "", false,
     false, false, false},
    {"audio.voice_interpolation", "audio", "Output", 82, "", "",
     "voice interpolation resampling gaussian cubic hermite sinc8", "", true, false, false, false},
    {"audio.mix_quality", "audio", "Output", 84, "", "",
     "mix quality precision hardware16 studio float32 limiter dc blocker", "", true, false, false,
     false},
    {"audio.stereo_width", "audio", "Output", 86, "", "", "stereo width mid side mono wide imaging",
     "", true, false, false, false},
    {"qol.fast_forward_audio", "audio", "Behavior", 90, "", "", "fast forward audio pitch stretch",
     "", false, false, false, false},
    {"audio.mute_on_focus_loss", "audio", "Behavior", 100, "", "", "unfocused silence mute", "",
     false, false, false, false},

    // Controls
    {"feedback.preset", "controls", "Options", 5, "", "",
     "feedback haptic vibration shake preset tactile impact arcade", "motor", false, false, false,
     false},
    {"gameplay.vibration_strength", "controls", "Options", 10, "", "",
     "rumble vibration haptic controller", "motor", false, false, false, false},
    {"gameplay.vibration_combat", "controls", "Options", 12, "", "",
     "rumble vibration haptic combat battle hit crit", "motor", true, false, false, false},
    {"gameplay.vibration_field", "controls", "Options", 14, "", "",
     "rumble vibration haptic field world fishing minigame", "motor", true, false, false, false},
    {"gameplay.vibration_ui", "controls", "Options", 16, "", "",
     "rumble vibration haptic menu ui cursor confirm", "motor", true, false, false, false},
    {"gameplay.screen_shake", "controls", "Options", 18, "", "",
     "shake micro-shake impact screen haptic", "vision", false, false, false, false},
    {"feedback.audio_ducking", "controls", "Options", 19, "", "",
     "audio ducking bgm music dip crit boss roar dragon shift", "hearing", false, false, false,
     false},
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
    {"gameplay.touch_auto_dim", "controls.touch", "", 60, "", "",
     "touch virtual pad idle dim fade opacity android mobile", "", false, false, false, false},
    {"gameplay.glyph_style", "controls", "Options", 5, "", "",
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
    {"debug.noclip", "system.developer", "Debug", 15, "developer", "",
     "noclip walk through walls collision bypass", "", false, false, false, false},
    {"audio.mute_output", "system.developer", "Audio", 20, "developer", "", "mute system audio", "",
     false, false, false, false},
    {"updates.check_automatically", "system.updates", "Updates", 10, "", "",
     "automatic update check github release before intro", "", false, false, false, false},
    {"updates.channel", "system.updates", "Updates", 20, "", "",
     "update channel stable beta dev prerelease release", "", false, false, false, true},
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

constexpr std::array<ConditionField, 13> kConditionFields = {{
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
