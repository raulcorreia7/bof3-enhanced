#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/video_types.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/gpu_frame_replay.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/sdl/pass_table.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "internal.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx
{
namespace detail
{

PresentRect DrawableSafeArea(int width, int height) noexcept
{
    const GPUContext& gpu = ActiveGPU();
    const PresentRect full{0, 0, width, height};
    if (gpu.present.headless_drawable || gpu.res.window == nullptr)
    {
        return full;
    }
    SDL_Rect safe{};
    int window_w = 0;
    int window_h = 0;
    if (!SDL_GetWindowSize(gpu.res.window, &window_w, &window_h) ||
        !SDL_GetWindowSafeArea(gpu.res.window, &safe))
    {
        return full;
    }
    const PresentRect bounds{safe.x, safe.y, safe.w, safe.h};
    return MapSafeAreaToDrawable(bounds, window_w, window_h, width, height);
}

bool IsWidescreenScene() noexcept
{
    const GPUContext& gpu = ActiveGPU();
    return gpu.present.scene_aspect.IsWidescreen(gpu.present.guest_draw_tick);
}

bool IsOutside(SceneEnvironment region)
{
    return psx::ReceivesSunlight(region) && region != SceneWater;
}

float DayPhaseNorm(const FieldEnvironment& field, const FieldEffects& effects)
{
    if (!psx::ReceivesSunlight(field.region))
    {
        return -1.0F;
    }
    constexpr int kFastMode = 5;
    constexpr int kSlowMode = 6;
    constexpr int kGoldenMode = 7;
    constexpr int kBlueHourMode = 8;
    constexpr int kOvercastMode = 9;
    constexpr int kBloodMoonMode = 10;
    constexpr float kQuarterTurn = 0.25F;
    constexpr float kGoldenPhase = 0.41F;
    constexpr float kBlueHourPhase = 0.54F;
    constexpr float kNoonPhase = 0.25F;
    constexpr float kNightPhase = 0.75F;
    constexpr std::uint32_t kFastPeriod = 30U * 60U * 5U;
    constexpr std::uint32_t kSlowPeriod = 4U * kFastPeriod;
    if (effects.day_night_cycle <= 0)
    {
        return -1.0F;
    }
    if (effects.day_night_cycle == kGoldenMode)
    {
        return kGoldenPhase;
    }
    if (effects.day_night_cycle == kBlueHourMode)
    {
        return kBlueHourPhase;
    }
    if (effects.day_night_cycle == kOvercastMode)
    {
        return kNoonPhase;
    }
    if (effects.day_night_cycle == kBloodMoonMode)
    {
        return kNightPhase;
    }
    if (effects.day_night_cycle < kFastMode)
    {
        return static_cast<float>(effects.day_night_cycle - 1) * kQuarterTurn;
    }
    const std::uint32_t period = effects.day_night_cycle == kSlowMode ? kSlowPeriod : kFastPeriod;
    return static_cast<float>(OutdoorClockTick(field) % period) / static_cast<float>(period);
}

unsigned DayPhase(const FieldEnvironment& field, const FieldEffects& effects)
{
    const float norm = DayPhaseNorm(field, effects);
    if (norm < 0.0F)
    {
        return 0U;
    }
    constexpr unsigned kCycle = 256U;
    return std::min(kCycle - 1U, 1U + static_cast<unsigned>(norm * static_cast<float>(kCycle)));
}

unsigned AtmosphereFlags(const FieldEnvironment& field, const FieldEffects& effects)
{
    // Only the presence bit belongs here. Weather IDs use a separate uniform
    // so Chrysm and later settings cannot switch on a color grade.
    constexpr unsigned kWeather = 1U << 8U;
    constexpr unsigned kGrade = 11U;
    constexpr unsigned kDetail = 1U << 15U;
    constexpr unsigned kDaylight = 1U << 16U;
    unsigned flags = (static_cast<unsigned>(effects.color_grade) << kGrade) |
                     (effects.scene_detail != 0 ? kDetail : 0U);
    if (psx::ReceivesSunlight(field.region))
    {
        flags |= (effects.weather > 0 ? kWeather : 0U) |
                 (DayPhaseNorm(field, effects) >= 0.0F ? kDaylight : 0U);
    }
    return flags;
}

unsigned EnvironmentFlags(const FieldEnvironment& field, const FieldEffects& effects)
{
    constexpr unsigned kParticles = 1U << 4U;
    constexpr unsigned kWater = 1U << 6U;
    constexpr unsigned kFishing = 1U << 19U;
    const bool outside = IsOutside(field.region);
    unsigned flags = AtmosphereFlags(field, effects);
    if (effects.ambient_particles != 0 &&
        ((outside && field.region != SceneMap && field.region != SceneOutdoorBattle) ||
         field.region == SceneMine || field.region == SceneCamp))
    {
        flags |= kParticles;
    }
    const auto rules = std::span{field.emitter_rules}.first(
        std::min<std::size_t>(field.emitter_rule_count, SCENE_MAX_EMITTER_RULES));
    if (effects.water_effects != 0 &&
        (field.region == SceneWater || field.region == SceneMap ||
         field.light_atlas == SceneAtlasTidal || field.camera.water_tolerance > 0.0F ||
         std::ranges::any_of(rules, [](const SceneEmitterRule& rule)
                             { return (rule.match[2] & SceneRuleFlagWaterSheet) != 0; })))
    {
        flags |= kWater;
        if (field.light_atlas == SceneAtlasFishing)
        {
            flags |= kFishing;
        }
    }
    return flags == 0 ? 0 : flags | static_cast<unsigned>(field.region);
}

void ReleaseLightMaskDstIfWidthChanged(unsigned width) noexcept
{
    auto& targets = ActiveGPU().targets;
    if (targets.light_mask_dst && targets.light_mask_dst_w != width)
    {
        targets.light_mask_dst.Reset();
        targets.light_mask_dst_w = 0U;
    }
    if (targets.material_normal_dst && targets.material_normal_dst_w != width)
    {
        targets.material_normal_dst.Reset();
        targets.material_normal_dst_w = 0U;
    }
    if (targets.battle_actor_dst && targets.battle_actor_dst_w != width)
    {
        targets.battle_actor_dst.Reset();
        targets.battle_actor_dst_w = 0U;
    }
    if (targets.scene_depth_dst && targets.scene_depth_dst_w != width)
    {
        targets.scene_depth_dst.Reset();
        targets.scene_depth_dst_w = 0U;
    }
}

bool ClearSceneDepthPage(PostSlot slot, unsigned width, const SDL_Rect& clear)
{
    auto& gpu = ActiveGPU();
    // Both PS1 pages share one attachment. A full-target fallback would erase the visible page.
    if (!gpu.targets.scene_depth_mrt_supported || !gpu.res.clear_depth_pipe ||
        gpu.targets.scene_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        ClearPostPage(slot, width, clear);
        return false;
    }
    auto* target =
        EnsurePostTarget(PostPass(slot), width, kWideBaseHeight, gpu.targets.scene_depth_format);
    return target && FillTargetRectWithPipe(target, width, kWideBaseHeight, clear, 0, 0, 0,
                                            gpu.res.clear_depth_pipe.Get());
}

void ClearPostPage(PostSlot slot, unsigned width, const SDL_Rect& clear)
{
    if (auto* target = EnsurePostTarget(PostPass(slot), width, kWideBaseHeight))
    {
        FillTargetRect(target, width, kWideBaseHeight, clear, 0, 0, 0);
    }
}

void ClearAuxLightPages(GPUContext& gpu, std::size_t index, unsigned width, const SDL_Rect& clear,
                        const FieldEnvironment& environment, bool midpoint)
{
    auto& page = gpu.present.pages[index];
    const bool battle_reveal =
        gpu.present.BattleRevealEnabled() && IsBattleRegion(environment.region);
    const bool need_depth = gpu.LightingEnabled() || battle_reveal;
    ClearPostPage(PostSlot::SurfaceAux, width, clear);
    page.scene_depth = need_depth && ClearSceneDepthPage(PostSlot::SceneDepth, width, clear);
    page.scene_depth_midpoint =
        need_depth && midpoint && ClearSceneDepthPage(PostSlot::SceneDepthMidpoint, width, clear);
    if (battle_reveal)
    {
        ClearPostPage(PostSlot::BattleActor, width, clear);
        if (midpoint)
        {
            ClearPostPage(PostSlot::BattleActorMidpoint, width, clear);
        }
    }
    if (midpoint && need_depth)
    {
        ClearPostPage(PostSlot::LightMidpoint, width, clear);
        ClearPostPage(PostSlot::SurfaceAuxMidpoint, width, clear);
    }
}

bool IsLuminousExteriorArea(std::uint16_t area_id) noexcept
{
    constexpr std::array<std::uint16_t, 10> kAreas = {42U,  48U,  76U,  82U,  138U,
                                                      139U, 143U, 145U, 188U, 190U};
    return std::ranges::find(kAreas, area_id) != kAreas.end();
}

bool HasApplicableSceneLightSources(const FieldEnvironment& env) noexcept
{
    if ((env.flags & SceneEnvFlagChrysm) != 0U)
    {
        return true;
    }
    switch (env.region)
    {
    case SceneCamp:
    case SceneMine:
    case SceneBattle:
    case SceneOutdoorBattle:
    case SceneDefault:
        return true;
    case SceneMap:
    case SceneRoad:
    case SceneWater:
    case SceneDesert:
        return false;
    default:
        return IsLuminousExteriorArea(env.area_id);
    }
}

void BeginLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    const auto width = static_cast<unsigned>(WideLogicalWidth());
    auto& slot = PostPass(PostSlot::LightMask);
    if (!slot.target || slot.target_w != width)
    {
        ClearLightPages();
        ReleaseLightMaskDstIfWidthChanged(width);
    }
    PrepareLightPipeline(slot);
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const int page = gpu.batch.scissor.y / kPageHeight;
    const auto index = static_cast<std::size_t>(page);
    const SDL_Rect clear{0, page * kPageHeight, WideLogicalWidth(), kPageHeight};
    auto& page_state = gpu.present.pages[index];
    page_state.ClearLightAndReveal();
    if (!slot.pipe || !EnsurePostTarget(slot, width, kWideBaseHeight))
    {
        return;
    }
    // A rewritten mask needs a new gather, even for an empty ordering table.
    // Keep the published shadow textures valid until their replacement is drawn.
    ++gpu.targets.scene_content_gen;
    FillTargetRect(slot.target.Get(), width, kWideBaseHeight, clear, 0, 0, 0);
    const RadianceLightMode rad_mode = gpu.present.LightMode();
    const bool has_sources =
        rad_mode == RadianceLightMode::AllLighting ||
        (rad_mode == RadianceLightMode::Curated && HasApplicableSceneLightSources(environment));
    page_state.BeginLight(environment, has_sources);
    page_state.tailored_auras = gpu.present.pending_world_auras;
    gpu.present.pending_world_auras.Clear();
    ClearAuxLightPages(gpu, index, width, clear, environment, gpu.motion_state.motion.rendering);
}

void StepSceneParticles(GPUContext& gpu, const FieldEnvironment& field, int logical_w) noexcept
{
    SetWeatherLogicalViewWidth(static_cast<float>(logical_w));
    SetActiveVisualViewportWidth(logical_w);
    const auto& effects = gpu.present.field_effects;
    const std::uint64_t tick = CurrentVideoTick();
    auto& previous = gpu.present.last_weather_tick;
    if (IsWeatherVanillaDisabled() || previous == tick)
    {
        return;
    }
    // Effects advance on guest VBlanks. Cuts and restored saves cannot cause a spawn backlog.
    constexpr std::uint64_t kMaxSteps = 6U;
    const auto delta = previous && tick > *previous ? tick - *previous : 1U;
    const auto steps = delta <= kMaxSteps ? delta : 1U;
    previous = tick;
    const float dt_sec = gpu.present.display_pal ? 1.0F / 50.0F : 1.0F / 60.0F;

    const bool in_battle = IsBattleRegion(field.region);
    if (gpu.present.cam_delta_valid && gpu.present.last_weather_area_id != field.area_id)
    {
        // Impact anchors belong to the old room. Weather owns its own area and
        // preset lifetime, including field battles on the same map.
        ClearBattleImpactPulses();
        ClearRenderLightImpulses();
    }

    float cam_dx_norm = 0.0F;
    float cam_dy_norm = 0.0F;
    constexpr float kMaxCamDelta = 48.0F;
    const float logical_h = static_cast<float>(std::max(1, gpu.disp_h));
    if (!in_battle && gpu.present.cam_delta_valid &&
        gpu.present.last_weather_area_id == field.area_id && !gpu.present.last_weather_in_battle)
    {
        const float raw_dx = field.cam_x - gpu.present.last_weather_cam_x;
        const float raw_dy = field.cam_y - gpu.present.last_weather_cam_y;
        if (std::abs(raw_dx) < kMaxCamDelta && std::abs(raw_dy) < kMaxCamDelta)
        {
            cam_dx_norm = raw_dx / static_cast<float>(std::max(1, logical_w));
            cam_dy_norm = raw_dy / logical_h;
        }
    }
    gpu.present.last_weather_cam_x = field.cam_x;
    gpu.present.last_weather_cam_y = field.cam_y;
    gpu.present.last_weather_area_id = field.area_id;
    gpu.present.last_weather_in_battle = in_battle;
    gpu.present.cam_delta_valid = true;

    // A guest tick may have several interpolated presents. Each owns the same motes.
    const auto& present = gpu.present;
    const bool casting = field.active_bmagic_id != 0U && effects.spell_particles > 0;
    const bool sustained =
        present.sustained_aura_cb && !present.light_controls.reduced_motion && casting;
    for (std::uint64_t i = 0; i < steps; ++i)
    {
        StepWeatherParticles(dt_sec, field.area_id, cam_dx_norm / static_cast<float>(steps),
                             cam_dy_norm / static_cast<float>(steps));
        StepRenderLightImpulses(dt_sec);
        StepBattleImpactPulses(dt_sec);
        if (sustained)
        {
            present.sustained_aura_cb(field, effects.status_aura_fx, tick - (steps - i - 1U),
                                      present.light_controls.experimental_spell_aura_mode);
        }
    }
}

// The CPU builds battle panels before the draw list reaches the renderer.
// The same page decision must enable both the stage pan and its UI layout.
static bool NeedsScenePage(const GPUPresentConfig& present, const FieldEnvironment& field)
{
    return present.SceneEffectsEnabled() || present.PostNeedsDepth() || present.TerrainAa() ||
           EnvironmentFlags(field, present.field_effects) != 0U || present.render_overrides_any ||
           present.BattleRevealActiveFor(field.region);
}

void ActivateWorldLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto index = static_cast<std::size_t>(gpu.batch.scissor.y / kPageHeight);
    const auto& effects = gpu.present.field_effects;
    const auto& lights = gpu.present.light_controls;
    const bool battle_fx =
        IsBattleRegion(environment.region) &&
        (effects.spell_particles || effects.combat_particles || effects.status_aura_fx ||
         lights.spell_impact_fx || lights.battle_modern_fx);
    // Sparse captures must age field interactions between shots as well as battle effects.
    if (gpu.res.headless_mode && (battle_fx || effects.combat_particles || lights.battle_modern_fx))
    {
        StepSceneParticles(gpu, environment, EffectiveDisplayWidth());
    }
    if (!battle_fx && !NeedsScenePage(gpu.present, environment))
    {
        gpu.present.scene_layer =
            gpu.present.PostNeedsCoverage() ? psx::SceneLayer::World : psx::SceneLayer::Inactive;
        gpu.present.pages[index].Reset();
        return;
    }
    gpu.present.scene_layer = psx::SceneLayer::World;
    BeginLightPage(environment);
}

void SetSceneLayerNow(psx::SceneLayer layer, FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    gpu.motion_state.motion.in_overlay_layer = (layer == psx::SceneLayer::Overlay);
    // Spell geometry needs camera motion even when the scene has no lighting pass.
    gpu.motion_state.motion.spell_active =
        layer == psx::SceneLayer::World && environment.active_bmagic_id != 0U;
    constexpr int kStageWing = 120 / SceneWingUnit;
    constexpr std::uint8_t kStageLimits = kStageWing | (kStageWing << SceneWingBits);
    const auto limits = (environment.flags & SceneEnvFlagBoundedStage) != 0U
                            ? kStageLimits
                            : environment.scenery_limits;
    const bool owns_viewport =
        layer == psx::SceneLayer::World ||
        (environment.flags & (SceneEnvFlagWidescreenScene | SceneEnvFlagStandard4x3Scene)) != 0U;
    if (owns_viewport && gpu.present.scenery_limits != limits)
    {
        Draw_FlushBuffer();
        gpu.present.scenery_limits = limits;
    }
    const bool reveal_transition =
        gpu.present.BattleRevealActiveFor(environment.region) ||
        (gpu.present.scene_layer != psx::SceneLayer::Inactive && gpu.present.BattleRevealEnabled());
    if ((!gpu.LightingEnabled() && !reveal_transition && !gpu.present.PostNeedsCoverage()) ||
        !gpu.res.device)
    {
        return;
    }
    Draw_FlushBuffer();
    if (layer == psx::SceneLayer::Overlay)
    {
        // Field overlays can be the only draw on a cleared chapter or loading page.
        // Battle overlays can start the stage with a split spell wash.
        if (gpu.present.pending_world_env && !IsBattleRegion(gpu.present.pending_world_env->region))
        {
            gpu.present.pending_world_env.reset();
            gpu.present.pending_world_auras.Clear();
        }
        if (gpu.present.pending_world_env || gpu.present.scene_layer == psx::SceneLayer::World)
        {
            gpu.present.scene_layer = layer;
        }
        return;
    }
    gpu.present.pending_world_env.reset();
    gpu.present.pending_world_auras.Clear();
    gpu.present.scene_layer = psx::SceneLayer::Inactive;
    if (gpu.display_rgb24)
    {
        ClearLightPages();
        gpu.present.staging_auras.Clear();
        return;
    }
    if (layer != psx::SceneLayer::World)
    {
        // A panel or blank main table replaces the world. Secondary tables
        // never own its pixels, even after a long pause between submissions.
        if (owns_viewport && IsFullWidthMainDisplayScissor(gpu.batch.scissor))
        {
            gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].ClearLightAndReveal();
        }
        gpu.present.staging_auras.Clear();
        return;
    }
    // DR_AREA can replace an already valid scissor inside this ordering table.
    // The first primitive determines the page, including during paused replay.
    gpu.present.pending_world_env = environment;
    gpu.present.pending_world_auras = gpu.present.staging_auras;
    gpu.present.staging_auras.Clear();
}

void SetDrawBucketNow(psx::DrawBucket bucket)
{
    auto& gpu = ActiveGPU();
    const psx::DrawBucket prev = gpu.present.draw_bucket;
    if (prev == bucket)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.draw_bucket = bucket;
    const bool is_world_bucket = bucket != psx::DrawBucket::Unknown &&
                                 bucket != psx::DrawBucket::GameUI &&
                                 bucket != psx::DrawBucket::TopFade;
    if (((prev == psx::DrawBucket::Unknown && is_world_bucket) ||
         bucket == psx::DrawBucket::Backdrop) &&
        !gpu.present.pending_world_env && IsMainDisplayScissor(gpu.batch.scissor))
    {
        const auto page = DisplayPageIndex(gpu.batch.scissor.y);
        gpu.present.pages[page].ClearOverlayLayers();
    }
}

void SetViewportClipNow(bool enabled)
{
    if (ActiveGPU().batch.clip_to_viewport == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().batch.clip_to_viewport = enabled;
}

namespace
{
[[nodiscard]] std::optional<int> ComputeDesiredWidescreenExtraCols(const GPUContext& gpu, int win_w,
                                                                   int win_h) noexcept
{
    const float base_aspect =
        ResolveBaseDisplayAspect(gpu.present.present_aspect_mode, gpu.disp_horiz,
                                 gpu.present.disp_v_lines, gpu.present.display_pal);
    const auto& ws = gpu.present.widescreen;
    if (ws.IsAuto())
    {
        if ((gpu.res.headless_mode && !gpu.present.headless_drawable) || win_w <= 0 || win_h <= 0)
        {
            return 0;
        }
        const PresentRect safe = DrawableSafeArea(win_w, win_h);
        return ResolveWidescreenLayout(
                   {
                       .mode = kWidescreenModeAuto,
                       .drawable_w = win_w,
                       .drawable_h = win_h,
                       .safe_area = safe,
                       .base_aspect = base_aspect,
                       .pixel_aspect_ratio = 1.0F,
                       .integer_scale = (gpu.present.present_aspect_mode == AspectMode::Integer),
                       .base_height = std::max(1, gpu.disp_h),
                   })
            .extra_cols;
    }
    if (ws.IsPreset())
    {
        return ResolveWidescreenPresetExtraCols(ws.preset_or_cols, base_aspect);
    }
    if (ws.kind == GPUPresentConfig::WidescreenModeKind::ManualCols)
    {
        return ws.preset_or_cols;
    }
    return 0;
}
} // namespace

void ApplyPendingWidescreen()
{
    GPUContext& gpu = ActiveGPU();
    if (!gpu.present.widescreen.dirty)
    {
        return;
    }
    gpu.present.widescreen.dirty = false;
    if (gpu.present.widescreen.IsAuto() && !gpu.res.headless_mode &&
        !gpu.present.headless_drawable && gpu.res.window != nullptr)
    {
        int px_w = 0;
        int px_h = 0;
        if (SDL_GetWindowSizeInPixels(gpu.res.window, &px_w, &px_h) && px_w > 0 && px_h > 0)
        {
            gpu.present.win_w = px_w;
            gpu.present.win_h = px_h;
        }
    }
    if (const auto desired =
            ComputeDesiredWidescreenExtraCols(gpu, gpu.present.win_w, gpu.present.win_h))
    {
        SetWidescreenExtraCols(*desired);
    }
}

void SyncLiveWidescreenForSwapchain(int sc_w, int sc_h)
{
    GPUContext& gpu = ActiveGPU();
    if (sc_w > 0 && sc_h > 0 && (gpu.present.win_w != sc_w || gpu.present.win_h != sc_h))
    {
        gpu.present.win_w = sc_w;
        gpu.present.win_h = sc_h;
        gpu.present.display_target_dirty = true;
        if (gpu.present.widescreen.IsDynamic())
        {
            gpu.present.widescreen.dirty = true;
        }
    }
    if (!gpu.present.widescreen.dirty && !gpu.present.widescreen.IsDynamic())
    {
        return;
    }
    const auto desired = ComputeDesiredWidescreenExtraCols(gpu, sc_w, sc_h);
    if (!desired)
    {
        return;
    }
    const int clamped_desired = core::math::Clamp(*desired, 0, psx::kMaxWidescreenExtraCols);
    const int next_render_extra = ComputeRenderExtraCols(
        clamped_desired, gpu.present.scene_aspect.keep_overscan, SoftwareRendering());
    if (next_render_extra == psx::WidescreenHostExtraCols() &&
        clamped_desired != gpu.present.present_widescreen_extra_cols)
    {
        gpu.present.widescreen.dirty = false;
        SetWidescreenExtraCols(clamped_desired);
    }
}

void ApplyDisplayPendingChanges()
{
    if (!ActiveGPU().res.device && !InitPlatform())
    {
        return;
    }
    ApplyPendingInternalRes();
    if (ActiveGPU().present.cur_disp_w != ActiveGPU().disp_w ||
        ActiveGPU().present.cur_disp_h != ActiveGPU().disp_h)
    {
        ActiveGPU().present.cur_disp_w = ActiveGPU().disp_w;
        ActiveGPU().present.cur_disp_h = ActiveGPU().disp_h;
    }
}

}

namespace
{
constexpr int kDitherOnMode = 2;
constexpr int kVsyncOffMode = 1;
constexpr int kVsyncOnMode = 2;
constexpr int kVsyncLimitlessMode = 3;
}

using namespace platform::gfx::detail;

void SetOverlayHooks(IOverlayHooks* hooks)
{
    HostVideo().AttachOverlay(hooks);
}

void Sdl3VideoBackend::AttachOverlay(IOverlayHooks* hooks)
{
    ActiveGPU().overlay_hooks = hooks;
    if (hooks != nullptr && ActiveGPU().res.device)
    {
        hooks->OnInit(WindowHandle{ActiveGPU().res.window},
                      GpuDeviceHandle{ActiveGPU().res.device.get()});
    }
}

void SetInternalResolution(std::uint32_t scale)
{
    if (scale <= GPUPresentConfig::kInternalResMax)
    {
        ActiveGPU().present.pending_internal_res = scale;
    }
}

std::uint32_t GetInternalResolution()
{
    return ActiveGPU().present.internal_res;
}

void SetAspectMode(int mode)
{
    constexpr int kMaxAspectMode = static_cast<int>(AspectMode::Stretch);
    const auto next = static_cast<AspectMode>(core::math::Clamp(mode, 0, kMaxAspectMode));
    GPUContext& gpu = ActiveGPU();
    if (gpu.present.present_aspect_mode == next)
    {
        return;
    }
    gpu.present.present_aspect_mode = next;
    gpu.present.display_target_dirty = true;
    InvalidatePausedSceneCache();
    if (gpu.present.widescreen.IsDynamic())
    {
        gpu.present.widescreen.dirty = true;
    }
}

WidescreenLayout DetectWidescreenLayout(int drawable_w, int drawable_h, PresentRect safe_area,
                                        float base_aspect, float pixel_aspect_ratio) noexcept
{
    return ResolveWidescreenLayout({
        .mode = kWidescreenModeAuto,
        .drawable_w = drawable_w,
        .drawable_h = drawable_h,
        .safe_area = safe_area,
        .base_aspect = base_aspect,
        .pixel_aspect_ratio = pixel_aspect_ratio,
    });
}

int ResolveWidescreenExtraCols(int width, int height, float base_aspect) noexcept
{
    return ResolveWidescreenLayout({
                                       .mode = kWidescreenModeAuto,
                                       .drawable_w = width,
                                       .drawable_h = height,
                                       .safe_area = {0, 0, width, height},
                                       .base_aspect = base_aspect,
                                       .pixel_aspect_ratio = 1.0F,
                                   })
        .extra_cols;
}

void SetWidescreenMode(int extra_cols, bool automatic)
{
    GPUContext& gpu = ActiveGPU();
    using Kind = GPUPresentConfig::WidescreenModeKind;
    gpu.present.widescreen = {
        .kind = automatic ? Kind::Auto : (extra_cols > 0 ? Kind::ManualCols : Kind::Off),
        .preset_or_cols = automatic ? 0 : extra_cols,
        .dirty = true,
    };
    InvalidatePausedSceneCache();
}

void SetWidescreenPresetMode(int mode)
{
    GPUContext& gpu = ActiveGPU();
    using Kind = GPUPresentConfig::WidescreenModeKind;
    gpu.present.widescreen = {
        .kind = mode == kWidescreenModeAuto
                    ? Kind::Auto
                    : (mode == kWidescreenModeOff ? Kind::Off : Kind::Preset),
        .preset_or_cols = (mode == kWidescreenModeAuto || mode == kWidescreenModeOff) ? 0 : mode,
        .dirty = true,
    };
    InvalidatePausedSceneCache();
}

void SetWidescreenExtraCols(int extra_cols)
{
    GPUContext& gpu = ActiveGPU();
    const int prev_present_extra = gpu.present.present_widescreen_extra_cols;
    gpu.present.present_widescreen_extra_cols =
        core::math::Clamp(extra_cols, 0, psx::kMaxWidescreenExtraCols);
    psx::SetWidescreenVisibleExtraCols(gpu.present.present_widescreen_extra_cols);
    const bool present_changed = prev_present_extra != gpu.present.present_widescreen_extra_cols;
    int render_extra =
        ComputeRenderExtraCols(gpu.present.present_widescreen_extra_cols,
                               gpu.present.scene_aspect.keep_overscan, SoftwareRendering());
    if (psx::WidescreenHostExtraCols() == render_extra)
    {
        if (present_changed)
        {
            gpu.present.display_target_dirty = true;
            SetActiveVisualViewportWidth(WidePresentActive() ? EffectiveDisplayWidth()
                                                             : kWideBaseWidth);
            InvalidatePausedSceneCache();
        }
        return;
    }
    Draw_FlushBuffer();
    RetireWideTargets();
    psx::SetWidescreenHostExtraCols(render_extra);
    SetActiveVisualViewportWidth(WidePresentActive() ? EffectiveDisplayWidth() : kWideBaseWidth);
    ActiveGPU().present.display_target_dirty = true;
    InvalidatePausedSceneCache();
    ApplyPendingInternalRes();
}

int GetWidescreenExtraCols()
{
    return ActiveGPU().present.present_widescreen_extra_cols;
}

void KeepWidescreenOverscan(bool enabled)
{
    ActiveGPU().present.scene_aspect.SetKeepOverscan(enabled);
    SetWidescreenExtraCols(GetWidescreenExtraCols());
}

void MarkWidescreenWorld(std::uint64_t vblank)
{
    ActiveGPU().present.scene_aspect.OnWorldLease(vblank);
}

void SetPresentLinearFilter(bool linear)
{
    ActiveGPU().present.present_linear = linear;
    InvalidatePausedSceneCache();
}

void SetOutputFilter(int mode)
{
    const int clamped = core::math::Clamp(mode, 0, kOutputFilterMax);
    if (ActiveGPU().present.present_shader == clamped)
    {
        return;
    }
    ActiveGPU().present.present_shader = clamped;
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetPresentShader(int preset)
{
    SetOutputFilter(preset);
}

void SetPostAaMode(int mode)
{
    const auto next = static_cast<PostAaMode>(core::math::Clamp(mode, 0, kPostAaModeMax));
    if (ActiveGPU().present.post_aa_mode == next)
    {
        return;
    }
    auto& gpu = ActiveGPU();
    const bool needed_depth = gpu.present.PostNeedsDepth();
    const bool needed_mask = gpu.present.TerrainAa();
    gpu.present.post_aa_mode = next;
    if (needed_depth != gpu.present.PostNeedsDepth() || needed_mask != gpu.present.TerrainAa())
    {
        gpu.motion_state.replay_dirty = true;
    }
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

namespace
{
void RefreshPostCoverage(bool had_coverage)
{
    auto& gpu = ActiveGPU();
    if (had_coverage == gpu.present.PostNeedsCoverage())
    {
        return;
    }
    if (!gpu.LightingEnabled() && !gpu.present.BattleRevealEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
    }
    // A 1x display can use canonical VRAM until a filter needs per-pixel ownership.
    gpu.motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}
}

void SetDisplayEffect(int mode)
{
    const auto next = static_cast<DisplayEffect>(core::math::Clamp(mode, 0, kDisplayEffectMax));
    if (ActiveGPU().present.display_effect == next)
    {
        return;
    }
    Draw_FlushBuffer();
    const bool had_coverage = ActiveGPU().present.PostNeedsCoverage();
    ActiveGPU().present.display_effect = next;
    RefreshPostCoverage(had_coverage);
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetFieldEffects(FieldEffects effects)
{
    effects.ambient_particles = ClampFxLevel(effects.ambient_particles, kMaxEffectIntensity);
    effects.water_effects = ClampFxLevel(effects.water_effects, kMaxEffectIntensity);
    effects.scene_detail = ClampFxLevel(effects.scene_detail, kMaxEffectIntensity);
    effects.depth_fog = ClampFxLevel(effects.depth_fog, kMaxEffectIntensity);
    effects.surface_sheen = ClampFxLevel(effects.surface_sheen, kMaxEffectIntensity);
    effects.spell_particles = ClampFxLevel(effects.spell_particles, kMaxEffectIntensity);
    effects.combat_particles = ClampFxLevel(effects.combat_particles, kMaxEffectIntensity);
    effects.status_aura_fx = ClampFxLevel(effects.status_aura_fx, kMaxEffectIntensity);
    auto& gpu = ActiveGPU();
    if (gpu.present.field_effects == effects)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.field_effects = effects;
    InvalidatePausedSceneCache();
    SyncVisualFxFieldControls(effects);
    gpu.motion_state.replay_dirty = true;
    if (!gpu.LightingEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        ClearLightPages(true);
    }
    ReleaseUnusedPostPasses();
}

void SetPostEffects(PostEffects effects)
{
    constexpr int kMaxCasPercent = 100;
    auto& gpu = ActiveGPU();
    effects.bloom = ClampFxLevel(effects.bloom, kMaxEffectIntensity);
    effects.depth_of_field = ClampFxLevel(effects.depth_of_field, kMaxEffectIntensity);
    effects.cas_sharpness = core::math::Clamp(effects.cas_sharpness, 0, kMaxCasPercent);
    if (gpu.present.post_effects == effects)
    {
        return;
    }
    const bool depth_changed =
        (gpu.present.post_effects.depth_of_field != 0) != (effects.depth_of_field != 0);
    Draw_FlushBuffer();
    const bool had_coverage = gpu.present.PostNeedsCoverage();
    gpu.present.post_effects = effects;
    RefreshPostCoverage(had_coverage);
    InvalidatePausedSceneCache();
    if (depth_changed)
    {
        gpu.motion_state.replay_dirty = true;
    }
    ReleaseUnusedPostPasses();
}

GpuFeatureCapabilities QueryGpuFeatureCapabilities() noexcept
{
    return ActiveGPU().present.feature_caps;
}

void SetHdrConfig(const HdrConfig& config) noexcept
{
    auto& gpu = ActiveGPU();
    HdrConfig clamped = config;
    clamped.peak_nits = ClampHdrPeakNits(clamped.peak_nits);
    clamped.paper_white_nits = ClampHdrPaperWhiteNits(clamped.paper_white_nits);
    if (gpu.present.hdr == clamped)
    {
        return;
    }
    if (gpu.present.light_controls.diorama_details && clamped.tonemap != gpu.present.hdr.tonemap)
    {
        gpu.motion_state.replay_dirty = true;
    }
    gpu.present.hdr = clamped;
    InvalidatePausedSceneCache();
    gpu.present.applied_swapchain_composition = -1;
    if (clamped.mode == HdrMode::Off)
    {
        gpu.present.active_hdr_mode = HdrSwapchainMode::Sdr;
    }
    if (gpu.res.device && gpu.res.window_claim && gpu.res.window != nullptr)
    {
        ConfigureVSync(gpu.present.target_fps);
    }
}

HdrConfig GetHdrConfig() noexcept
{
    return ActiveGPU().present.hdr;
}

namespace
{
LightControls ClampLightControls(LightControls controls)
{
    controls.ambient_occlusion = ClampFxLevel(controls.ambient_occlusion, kMaxLightingQuality);
    controls.rim_lighting = ClampFxLevel(controls.rim_lighting, kMaxEffectIntensity);
    controls.contact_shadows = ClampFxLevel(controls.contact_shadows, kMaxEffectIntensity);
    controls.pbr_micro_relief = ClampFxLevel(controls.pbr_micro_relief, kMaxEffectIntensity);
    controls.spell_impact_fx = ClampFxLevel(controls.spell_impact_fx, kMaxEffectIntensity);
    controls.pbr_shading = ClampFxLevel(controls.pbr_shading, kMaxEffectIntensity);
    controls.battle_modern_fx = ClampFxLevel(controls.battle_modern_fx, kMaxEffectIntensity);
    controls.experimental_pbr_mode =
        ClampFxLevel(controls.experimental_pbr_mode, kMaxEffectIntensity);
    controls.experimental_shadow_mode =
        ClampFxLevel(controls.experimental_shadow_mode, kMaxEffectIntensity);
    controls.experimental_spell_aura_mode =
        ClampFxLevel(controls.experimental_spell_aura_mode, kMaxEffectIntensity);
    return controls;
}
} // namespace

bool UsesWideStage(SceneEnvironment region) noexcept
{
    const auto& present = ActiveGPU().present;
    FieldEnvironment field{};
    field.region = region;
    return present.light_controls.wide_boss_framing && NeedsScenePage(present, field);
}

void SetSceneLighting(int radiance, int shadows, LightControls controls)
{
    auto& gpu = ActiveGPU();
    radiance = core::math::Clamp(radiance, 0, kMaxLightingQuality);
    shadows = core::math::Clamp(shadows, 0, kMaxLightingQuality);
    controls = ClampLightControls(controls);
    if (gpu.present.radiance_cascades == radiance && gpu.present.soft_shadows == shadows &&
        gpu.present.light_controls == controls)
    {
        return;
    }
    Draw_FlushBuffer();
    const bool was_lighting = gpu.LightingEnabled();
    const bool was_scene_fx = gpu.SceneEffectsEnabled();
    const bool changed_details =
        gpu.present.light_controls.diorama_details != controls.diorama_details;
    const bool changed_modern_shadows =
        gpu.present.light_controls.modern_shadows != controls.modern_shadows;
    const bool changed_modern_lighting =
        gpu.present.light_controls.modern_lighting != controls.modern_lighting;
    const bool changed_motion =
        gpu.present.light_controls.reduced_motion != controls.reduced_motion;
    const bool hid_paint = gpu.present.HidesPaintedShadows();
    gpu.present.radiance_cascades = radiance;
    gpu.present.soft_shadows = shadows;
    gpu.present.light_controls = controls;
    if (changed_details && (!NeedsSceneTarget() || SceneTargetAllocationFailed(gpu)))
    {
        RetireWideTargets();
        ApplyPendingInternalRes();
    }
    InvalidatePausedSceneCache();
    SyncVisualFxLightControls(controls);
    if (changed_details || changed_modern_shadows || changed_modern_lighting || changed_motion ||
        hid_paint != gpu.present.HidesPaintedShadows() || was_lighting != gpu.LightingEnabled() ||
        was_scene_fx != gpu.SceneEffectsEnabled())
    {
        gpu.motion_state.replay_dirty = true;
    }
    if (!gpu.LightingEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        ClearLightPages(true);
    }
    ReleaseUnusedPostPasses();
}

void SetTexturePolicy(int mode)
{
    const auto next = static_cast<TexturePolicy>(core::math::Clamp(mode, 0, kTexturePolicyMax));
    if (ActiveGPU().present.texture_policy == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.texture_policy = next;
    ActiveGPU().motion_state.replay_dirty = true;
}

void SetPostFilter(int mode)
{
    constexpr std::array<std::pair<PostAaMode, DisplayEffect>, 10> kLegacyMap = {{
        {PostAaMode::None, DisplayEffect::None},
        {PostAaMode::Fxaa, DisplayEffect::None},
        {PostAaMode::None, DisplayEffect::Crt},
        {PostAaMode::Fxaa, DisplayEffect::Crt},
        {PostAaMode::Smaa, DisplayEffect::None},
        {PostAaMode::None, DisplayEffect::CrtHeavy},
        {PostAaMode::None, DisplayEffect::Ntsc},
        {PostAaMode::None, DisplayEffect::Lcd},
        {PostAaMode::Smaa, DisplayEffect::Crt},
        {PostAaMode::Smaa, DisplayEffect::CrtHeavy},
    }};
    const int clamped = core::math::Clamp(mode, 0, kPostFilterMax);
    const auto next = static_cast<PostFilter>(clamped);
    const auto [aa, eff] = kLegacyMap[static_cast<std::size_t>(clamped)];
    ActiveGPU().present.post_filter = next;
    SetPostAaMode(static_cast<int>(aa));
    SetDisplayEffect(static_cast<int>(eff));
}

void SetDitherMode(int mode)
{
    const int clamped = core::math::Clamp(mode, 0, kDitherModeMax);
    const bool next_force = (clamped == kDitherOnMode);
    if (clamped == ActiveGPU().present.dither_setting &&
        next_force == ActiveGPU().present.dither_force_on)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.dither_setting = clamped;
    ActiveGPU().present.dither_force_on = next_force;
    ActiveGPU().motion_state.replay_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

void SetColor24Bit(bool enabled)
{
    if (ActiveGPU().present.color_24bit == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.color_24bit = enabled;
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetChromaSmoothing(bool enabled)
{
    if (ActiveGPU().present.chroma_smooth == enabled)
    {
        return;
    }
    ActiveGPU().present.chroma_smooth = enabled;
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetAntiAliasMode(int mode)
{
    const auto next = static_cast<AntiAliasMode>(core::math::Clamp(mode, 0, kAntiAliasModeMax));
    if (ActiveGPU().present.aa_mode == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.aa_mode = next;
    ActiveGPU().motion_state.replay_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

void SetTextureFilter(int mode)
{
    const int clamped = core::math::Clamp(mode, 0, kTextureFilterMax);
    if (ActiveGPU().present.tex_3d_filter == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.tex_3d_filter = clamped;
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetPixelArtSmoothing(int level)
{
    const int clamped = ClampFxLevel(level, kMaxEffectIntensity);
    if (ActiveGPU().present.pixel_art_smoothing == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.pixel_art_smoothing = clamped;
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

static GPUTextureHandle UploadSkin(const psx::TextureOverride& layer)
{
    const auto& rgba = *layer.rgba;
    // The display shader reserves a zero scale shift for unmodified VRAM.
    const unsigned repeat = layer.scale == 1 ? 2U : 1U;
    const auto width = static_cast<unsigned>(layer.region.width * layer.scale) * repeat;
    const auto height = static_cast<unsigned>(layer.region.height * layer.scale) * repeat;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
    if (repeat == 1U)
    {
        std::memcpy(pixels.data(), rgba.data(), rgba.size());
        for (auto& pixel : pixels)
        {
            if ((pixel >> 24U) == 0U)
            {
                pixel = 0;
            }
        }
        return CreateAndUploadUpscaledTexture(width, height, pixels);
    }
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const auto offset =
                ((y / repeat) * static_cast<unsigned>(layer.region.width * layer.scale) +
                 x / repeat) *
                4U;
            const auto* src = rgba.data() + offset;
            if (src[3] != 0)
            {
                std::memcpy(&pixels[y * width + x], src, sizeof(std::uint32_t));
            }
        }
    }
    return CreateAndUploadUpscaledTexture(width, height, pixels);
}

const PageOverrides::Layer* PageOverrides::ResolveOnPage(const GPUVertex& v)
{
    if ((v.tpage & kTpageNoTextureBit) != 0U || v.twin != kDefaultTwin)
    {
        return nullptr;
    }
    auto uv = IsolatedSpriteRect(v);
    if (uv.w <= 0 || uv.h <= 0)
    {
        uv = {v.u_min, v.v_min, v.u_max - v.u_min + 1, v.v_max - v.v_min + 1};
    }
    const psx::TextureRegion sample{static_cast<int>(v.tpage & kTpagePageMask), uv.x, uv.y, uv.w,
                                    uv.h};
    for (auto& layer : layers)
    {
        if (!layer.image.Contains(sample))
        {
            continue;
        }
        if (!layer.texture)
        {
            layer.texture = UploadSkin(layer.image);
        }
        if (layer.texture)
        {
            return &layer;
        }
    }
    return nullptr;
}

void SetPageOverrides(std::vector<psx::TextureOverride> layers)
{
    auto& gpu = ActiveGPU();
    if (gpu.res.IsReady())
    {
        Draw_FlushBuffer();
        gpu.motion_state.replay_dirty = true;
    }
    gpu.ReleasePageTextures();
    gpu.overrides = {};
    for (auto& image : layers)
    {
        if (image.region.page >= 0 && image.region.page < 32)
        {
            gpu.overrides.pages |= 1U << image.region.page;
            gpu.overrides.layers.push_back({std::move(image), {}});
        }
    }
}

void SetTextureSource(std::unique_ptr<ITextureSource> source)
{
    auto& gpu = ActiveGPU();
    if (gpu.res.IsReady())
    {
        Draw_FlushBuffer();
        // Albedo, normals and ORM share a key that does not identify their provider.
        if (!gpu.tex_cache.tex_scale_cache.empty())
        {
            ReleaseTexScaleCache();
        }
        gpu.motion_state.replay_dirty = true;
    }
    gpu.textures = std::move(source);
}

void SetTextureModPacks(std::span<const std::filesystem::path> packs)
{
    auto& gpu = ActiveGPU();
    if (gpu.textures && gpu.textures->SetModPacks(packs))
    {
        ReleaseTexScaleCache();
        gpu.motion_state.replay_dirty = true;
    }
}

void SetMovieSource(std::unique_ptr<IMovieSource> source)
{
    ActiveGPU().movie.Arm(std::move(source));
}

void SetGpuDebugEnabled(bool enabled) noexcept
{
    detail::SetGpuDebugOverride(enabled);
}

void SetTextureScale(int scale)
{
    const int normalized = NormalizeTextureScale(scale);
    if (ActiveGPU().present.texture_scale == normalized)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGPU().present.texture_scale = normalized;
    ActiveGPU().tex_cache.tex_scale_hits = 0U;
    ActiveGPU().tex_cache.tex_scale_misses = 0U;
    ActiveGPU().tex_cache.tex_scale_evictions = 0U;
    ActiveGPU().tex_cache.tex_scale_upload_us = 0.0;
    if (normalized > 0)
    {
        (void)EnsureRgb24Shadow();
    }
    else if (!ActiveGPU().display_rgb24)
    {
        ReleaseRgb24Shadow();
    }
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

int GetTextureScale()
{
    return ActiveGPU().present.texture_scale;
}

void SetTextureScaleAlgo(int algo)
{
    const int clamped = core::math::Clamp(algo, 0, kTextureScaleAlgoMax);
    if (ActiveGPU().present.texture_scale_algo == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGPU().present.texture_scale_algo = clamped;
    ActiveGPU().motion_state.replay_dirty = true;
    ActiveGPU().tex_cache.tex_scale_hits = 0U;
    ActiveGPU().tex_cache.tex_scale_misses = 0U;
    ActiveGPU().tex_cache.tex_scale_evictions = 0U;
    ActiveGPU().tex_cache.tex_scale_upload_us = 0.0;
}

void SetTextureScaleCacheBudgetBytes(std::uint64_t budget_bytes)
{
    constexpr std::uint64_t kMinBudgetBytes = 64ULL * 1024ULL;
    const auto& gpu = ActiveGPU();
    if (gpu.present.feature_caps.UsesSharedMemoryPolicy())
    {
        budget_bytes = std::min(budget_bytes, gpu.res.policy.texture_budget);
    }
    ActiveGPU().tex_cache.tex_scale_budget_bytes = std::max(budget_bytes, kMinBudgetBytes);
    if (ActiveGPU().tex_cache.tex_scale_cache_bytes > ActiveGPU().tex_cache.tex_scale_budget_bytes)
    {
        ReleaseTexScaleCache();
    }
}

std::uint64_t GetTextureScaleCacheBudgetBytes()
{
    return ActiveGPU().tex_cache.tex_scale_budget_bytes;
}

void SetMotionInterpolationMode(int mode)
{
    const int clamped = core::math::Clamp(mode, 0, kMotionInterpolationModeMax);
    auto& gpu = ActiveGPU();
    const int prev = gpu.motion_state.motion_interpolation_mode;
    if (clamped != prev)
    {
        ResetFieldMotion();
        gpu.motion_state.motion_interpolation_mode = clamped;
        constexpr int kSmoothMode = static_cast<int>(MotionInterpolationMode::Smooth);
        if ((prev >= kSmoothMode) != (clamped >= kSmoothMode) &&
            gpu.present.vsync_mode == VsyncMode::Auto && gpu.res.IsDeviceReady())
        {
            gpu.present.pending_vsync_mode = VsyncMode::Auto;
        }
        ReleaseUnusedPostPasses();
    }
}

void SetMotionInterpolation(bool enabled)
{
    SetMotionInterpolationMode(enabled ? static_cast<int>(MotionInterpolationMode::Standard)
                                       : static_cast<int>(MotionInterpolationMode::Off));
}

int MotionInterpolationModeValue() noexcept
{
    return ActiveGPU().motion_state.motion_interpolation_mode;
}

bool MotionInterpolationEnabled() noexcept
{
    return ActiveGPU().motion_state.motion_interpolation_mode > 0;
}

void SetMotionInterpolationAlpha(float vblank_alpha, bool fractional_present) noexcept
{
    auto& motion = ActiveGPU().motion_state.motion;
    motion.pending_alpha = core::math::Clamp(vblank_alpha, 0.0F, 1.0F);
    motion.fractional_present = fractional_present;
}

float MotionInterpolationAlphaValue() noexcept
{
    return ActiveGPU().motion_state.motion.pending_alpha;
}

double DisplayRefreshHz() noexcept
{
    return DetectDisplayRefreshHz();
}

std::uint64_t DisplayConfigGeneration() noexcept
{
    return platform::gfx::detail::DisplayConfigGenerationValue();
}

void SetGPURebuildCallback(void (*fn)(void*) noexcept, void* user) noexcept
{
    ActiveGPU().gpu_rebuild_fn = fn;
    ActiveGPU().gpu_rebuild_user = user;
}

void QueueFieldMotion(std::uint64_t vblank, bool continuous, const psx::FieldCameraSnapshot* camera)
{
    if (MotionInterpolationEnabled())
    {
        auto& motion = ActiveGPU().motion_state.motion;
        static const bool s_trace = []
        {
            const char* value = core::GetEnv("ENHANCED_CAMERA_TRACE");
            return value != nullptr && std::string_view(value) == "1";
        }();
        if (s_trace)
        {
            const auto named = [](const FieldMotion::Surface& surface)
            { return surface.name != 0U; };
            const auto loose = [](const FieldMotion::Surface& surface)
            { return surface.name != 0U && !surface.matched; };
            core::Log::Info("motion",
                            "draw={} page={} tracking={} rendering={} tracked={} matched={} "
                            "moved={} unmatched={} named={} unmatched_named={} anchors={} "
                            "next_continuous={} epoch={}",
                            motion.draw_tick, motion.page, motion.tracking, motion.rendering,
                            motion.tracked, motion.matched, motion.moved, motion.previous.remaining,
                            std::ranges::count_if(motion.current.surfaces, named),
                            std::ranges::count_if(motion.previous.surfaces, loose),
                            motion.current.anchors.size(), continuous,
                            camera != nullptr ? camera->epoch : 0U);
        }
        motion.queued_tick = vblank + 2U;
        motion.queued_continuous = continuous;
        motion.queued_camera = camera != nullptr ? *camera : psx::FieldCameraSnapshot{};
    }
}

void ResetFieldMotion()
{
    if (auto* target = ActiveGPU().motion_state.motion.target.Get())
    {
        ClearLightingGatherCache(ActiveGPU(), target);
    }
    const float pending_alpha = ActiveGPU().motion_state.motion.pending_alpha;
    const bool fractional_present = ActiveGPU().motion_state.motion.fractional_present;
    ActiveGPU().motion_state.motion = {};
    ActiveGPU().motion_state.motion.pending_alpha = pending_alpha;
    ActiveGPU().motion_state.motion.fractional_present = fractional_present;
}

void SetFlashReduction(bool enabled)
{
    SetVisualFxFlashReduction(enabled);
    auto& gpu = ActiveGPU();
    if (gpu.present.flash_reduction == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.flash_reduction = enabled;
    InvalidatePausedSceneCache();
    gpu.motion_state.replay_dirty = true;
    if (!enabled)
    {
        gpu.present.frame_flash_peak = 0.0F;
        gpu.present.flash_damp_alpha = 0.0F;
    }
}

void SetScreenShakeOffset(float dx_norm, float dy_norm) noexcept
{
    ActiveGPU().present.shake_dx = dx_norm;
    ActiveGPU().present.shake_dy = dy_norm;
}

std::pair<float, float> GetScreenShakeOffset() noexcept
{
    return {ActiveGPU().present.shake_dx, ActiveGPU().present.shake_dy};
}

float GetFlashDampAlpha()
{
    return ActiveGPU().present.flash_damp_alpha;
}

DisplayViewport GetDisplayViewport()
{
    return BuildDisplayViewport(ActiveGPU());
}

psx::FrameInfo GetFrameInfo()
{
    return ActiveGPU().Frame();
}

const char* GetGPUDriverName()
{
    if (!ActiveGPU().res.device)
    {
        return "none";
    }
    const char* name = SDL_GetGPUDeviceDriver(ActiveGPU().res.device.get());
    return name != nullptr ? name : "unknown";
}

void SetVsyncMode(int mode)
{
    VsyncMode next = VsyncMode::Auto;
    if (mode == kVsyncOffMode)
    {
        next = VsyncMode::Off;
    }
    else if (mode == kVsyncOnMode)
    {
        next = VsyncMode::On;
    }
    else if (mode == kVsyncLimitlessMode)
    {
        next = VsyncMode::Limitless;
    }
    if (next != ActiveGPU().present.EffectiveVsyncMode())
    {
        ActiveGPU().present.pending_vsync_mode = next;
    }
}

void SetDebugShowVRAM(bool show)
{
    if (ActiveGPU().present.debug_show_vram == show)
    {
        return;
    }
    ActiveGPU().present.debug_show_vram = show;
    if (show && !HasDisplayTarget())
    {
        ActiveGPU().present.display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

namespace
{
template <typename EnumT>
constexpr EnumT SafeEnum(int raw, EnumT lo, EnumT hi, EnumT fallback) noexcept
{
    return (raw >= static_cast<int>(lo) && raw <= static_cast<int>(hi)) ? static_cast<EnumT>(raw)
                                                                        : fallback;
}

VsyncMode ResolveSnapshotVsyncMode(VsyncMode pending) noexcept
{
    return pending;
}
} // namespace

VideoConfigSnapshot GetVideoConfigSnapshot() noexcept
{
    const GPUContext& g = ActiveGPU();
    return VideoConfigSnapshot{
        .internal_res = g.present.pending_internal_res,
        .aspect_mode = g.present.present_aspect_mode,
        .output_filter = SafeEnum(g.present.present_shader, OutputFilter::SharpBilinear,
                                  OutputFilter::PixelArtSmooth, OutputFilter::Nearest),
        .post_filter = g.present.post_filter,
        .post_aa_mode = g.present.post_aa_mode,
        .display_effect = g.present.display_effect,
        .radiance_cascades = g.present.radiance_cascades,
        .soft_shadows = g.present.soft_shadows,
        .light_intensity = g.present.light_controls.light_intensity,
        .base_light = g.present.light_controls.base_light,
        .light_reach = g.present.light_controls.light_reach,
        .shadow_strength = g.present.light_controls.shadow_strength,
        .ambient_occlusion = g.present.light_controls.ambient_occlusion,
        .rim_lighting = g.present.light_controls.rim_lighting,
        .ambient_particles = g.present.field_effects.ambient_particles,
        .water_effects = g.present.field_effects.water_effects,
        .day_night_cycle = g.present.field_effects.day_night_cycle,
        .weather = g.present.field_effects.weather,
        .color_grade = g.present.field_effects.color_grade,
        .scene_detail = g.present.field_effects.scene_detail,
        .tex_3d_filter = SafeEnum(g.present.tex_3d_filter, TextureFilter::Nearest,
                                  TextureFilter::PixelArtSmooth, TextureFilter::Nearest),
        .texture_policy = g.present.texture_policy,
        .dither_mode = SafeEnum(g.present.dither_setting, DitherMode::Auto, DitherMode::Deband,
                                DitherMode::Auto),
        .color_24bit = g.present.color_24bit,
        .chroma_smooth = g.present.chroma_smooth,
        .aa_mode = g.present.aa_mode,
        .tex_scale_algo = TextureScaleAlgo::Mmpx,
        .present_linear = g.present.present_linear,
        .flash_reduction = g.present.flash_reduction,
        .pbr_shading = g.present.light_controls.pbr_shading,
        .combat_particles = g.present.field_effects.combat_particles,
        .status_aura_fx = g.present.field_effects.status_aura_fx,
        .battle_modern_fx = g.present.light_controls.battle_modern_fx,
        .experimental_pbr_mode = g.present.light_controls.experimental_pbr_mode,
        .experimental_shadow_mode = g.present.light_controls.experimental_shadow_mode,
        .experimental_spell_aura_mode = g.present.light_controls.experimental_spell_aura_mode,
        .pixel_art_smoothing = g.present.pixel_art_smoothing,
        .vsync_mode = ResolveSnapshotVsyncMode(g.present.EffectiveVsyncMode()),
    };
}

VideoStats GetVideoStats()
{
    const auto& gpu = ActiveGPU();
    VideoStats out{};
    out.frame_time_ms = gpu.present.stats.last_frame_time_us / kMicrosPerMs;
    out.draw_time_ms = gpu.present.stats.last_draw_time_us / kMicrosPerMs;
    out.fps = out.frame_time_ms > 0.0 ? (kMsPerSecond / out.frame_time_ms) : 0.0;
    out.internal_res = gpu.present.internal_res;
    out.gpu_batches = gpu.present.last_batches;
    out.gpu_triangles = gpu.present.last_triangles;
    out.gpu_hazard_flushes = gpu.present.last_hazard_flushes;
    out.vram_used_bytes = ComputeGPUMemoryBytes();
    out.vram_upload_total = gpu.targets.upload_total;
    out.vram_upload_skips = gpu.targets.upload_skips;
    out.tex_scale_cache_hits = gpu.tex_cache.tex_scale_hits;
    out.tex_scale_cache_misses = gpu.tex_cache.tex_scale_misses;
    out.tex_scale_evictions = gpu.tex_cache.tex_scale_evictions;
    out.tex_scale_cache_bytes = gpu.tex_cache.tex_scale_cache_bytes;
    out.tex_scale_upload_us = gpu.tex_cache.tex_scale_upload_us;
    out.driver_vsync = gpu.present.stats.using_driver_vsync;
    out.display_on = gpu.disp_on;
    return out;
}

FrameVideoStats GetFrameVideoStats() noexcept
{
    const auto& gpu = ActiveGPU();
    return FrameVideoStats{
        .draw_time_ms = gpu.present.stats.last_draw_time_us / kMicrosPerMs,
        .gpu_batches = gpu.present.last_batches,
        .gpu_triangles = gpu.present.last_triangles,
        .gpu_hazard_flushes = gpu.present.last_hazard_flushes,
    };
}

bool IsDriverVsyncActive() noexcept
{
    return ActiveGPU().present.stats.using_driver_vsync;
}

void ClearTargetsForSoftReset()
{
    if (!ActiveGPU().res.IsReady() || !ActiveGPU().targets.vram_1x)
    {
        return;
    }
    const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
    FillTargetRect(ActiveGPU().targets.vram_1x.Get(), kVRAMWidth, kVRAMHeight, full, 0, 0, 0);
    MarkVRAMDirty(full);
    ClearAllHwBlendDepth();
    if (HasDisplayTarget())
    {
        const unsigned rs = ActiveRenderScale();
        const SDL_Rect scaled = ScaleRect(full, rs);
        FillTargetRect(ActiveGPU().targets.display_nx.Get(), kVRAMWidth * rs, kVRAMHeight * rs,
                       scaled, 0, 0, 0);
        ActiveGPU().targets.msaa_dirty_rect = scaled;
        ActiveGPU().targets.msaa_needs_resolve = false;
    }
    if (ActiveGPU().targets.wide_target)
    {
        const SDL_Rect wide{0, 0, static_cast<int>(ActiveGPU().targets.wide_target_w),
                            static_cast<int>(ActiveGPU().targets.wide_target_h)};
        FillTargetRect(ActiveGPU().targets.wide_target.Get(), ActiveGPU().targets.wide_target_w,
                       ActiveGPU().targets.wide_target_h, wide, 0, 0, 0);
        ActiveGPU().targets.wide_msaa_dirty_rect = wide;
        ActiveGPU().targets.wide_msaa_needs_resolve = false;
    }
}

void ResetGPUForSoftReset()
{
    ClearLightingGatherCache(ActiveGPU());
    auto& gpu = ActiveGPU();
    const bool prev_rgb24 = gpu.display_rgb24;
    gpu.motion_state.frame_replay.Clear();
    Draw_Reset();
    ClearLightPages();
    ResetTransientSceneEffects(gpu);
    gpu.present.scene_aspect.Reset();
    gpu.present.last_src_w = gpu.present.last_src_h = 0.0F;
    gpu.present.guest_draw_tick = 0;
    gpu.movie.Reset();
    ClearUploadCache();
    ReleaseTexScaleCache();
    gpu.disp_on = false;
    gpu.display_rgb24 = false;
    gpu.targets.rgb24_dirty = true;
    TransitionDisplayColorMode(gpu, prev_rgb24);
    SyncVramShadowNeed(gpu);
    gpu.draw_offset_x = 0;
    gpu.draw_offset_y = 0;
    gpu.area_start_x = 0;
    gpu.area_start_y = 0;
    gpu.area_end_x = kVRAMWidth - 1;
    gpu.area_end_y = kVRAMHeight - 1;
    gpu.batch.scissor = {0, 0, kVRAMWidth, kVRAMHeight};
    ClearTargetsForSoftReset();
}

void Sdl3VideoBackend::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void Sdl3VideoBackend::Reset()
{
    ActiveGPU().motion_state.frame_replay.Clear();
    Draw_Reset();
}

void Sdl3VideoBackend::HardReset()
{
    ResetGPUForSoftReset();
}

void Sdl3VideoBackend::DisplayEnable(bool on)
{
    Draw_DisplayEnable(on ? 1U : 0U);
}

void Sdl3VideoBackend::DisplayArea(unsigned int x, unsigned int y)
{
    ActiveGPU().motion_state.frame_replay.BeginDisplayFrame();
    ActiveGPU().motion_state.replay_dirty = false;
    Draw_DisplayArea(x, y);
}

void Sdl3VideoBackend::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayHorizontalRange(start, end);
}

void Sdl3VideoBackend::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayVerticalRange(start, end);
}

void Sdl3VideoBackend::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    Draw_SetDisplayMode(&mode);
}

void Sdl3VideoBackend::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    ActiveGPU().motion_state.frame_replay.Record(TexpageCommand{mode});
    Draw_SetTexpageMode(&mode);
}

void Sdl3VideoBackend::SetTextureWindow(unsigned int mask_x, unsigned int mask_y,
                                        unsigned int off_x, unsigned int off_y)
{
    ActiveGPU().motion_state.frame_replay.Record(
        TextureWindowCommand{mask_x, mask_y, off_x, off_y});
    Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void BeginSceneAuraStaging() noexcept
{
    auto& present = ActiveGPU().present;
    present.staging_auras.Clear();
    present.accepting_auras = true;
}

std::uint32_t AuraControls(void* /*host*/) noexcept
{
    const auto& present = ActiveGPU().present;
    if (present.field_effects.status_aura_fx == 0)
    {
        return EngineAuraDisabled;
    }
    return present.light_controls.reduced_motion ? static_cast<std::uint32_t>(EngineAuraStill) : 0U;
}

std::uint32_t SubmitTailoredAuras(void* /*host*/, const EngineAuraSample* samples,
                                  std::uint32_t count) noexcept
{
    auto& gpu = ActiveGPU();
    if (!gpu.present.accepting_auras ||
        !psx::ValidateEngineAuraSamples(samples, count, SCENE_MAX_BATTLE_COMBATANTS))
    {
        return 0U;
    }
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        gpu.present.staging_auras.samples[i] = samples[i];
    }
    gpu.present.accepting_auras = false;
    gpu.present.staging_auras.count = count;
    gpu.present.staging_auras.serial = gpu.present.next_aura_page_serial++;
    return 1U;
}

void Sdl3VideoBackend::BeginSceneAuraStaging() noexcept
{
    platform::gfx::BeginSceneAuraStaging();
}

void Sdl3VideoBackend::SetSceneLayer(psx::SceneLayer layer, FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    if ((environment.flags & SceneEnvFlagStandard4x3Scene) != 0U &&
        gpu.present.scene_aspect.mode != GPUPresentConfig::SceneAspectMode::Explicit4x3)
    {
        Draw_FlushBuffer();
        ClearLightPages();
        ResetTransientSceneEffects(gpu);
    }
    if (gpu.present.scene_aspect.OnSceneLayer(environment.flags, layer, gpu.display_rgb24,
                                              CurrentVideoTick()))
    {
        gpu.present.display_target_dirty = true;
    }
    // Always record scene layers so paused-overlay replay works when toggling lighting ON from Off.
    gpu.motion_state.replay_world_layer = (layer == psx::SceneLayer::World);
    gpu.present.accepting_auras = false;
    const auto& auras = gpu.present.staging_auras;
    auto& replay = gpu.motion_state.frame_replay;
    const SceneLayerCommand command{layer, environment};
    if (layer == psx::SceneLayer::World && auras.serial != 0U)
    {
        // Keep the variable payload out of ReplayRecord, which is also used for every primitive.
        std::array<std::uint32_t, sizeof(auras.samples) / 4U + 2U> words;
        const auto bytes = auras.count * sizeof(EngineAuraSample);
        std::memcpy(words.data(), &auras.serial, sizeof(auras.serial));
        std::memcpy(words.data() + 2, auras.samples.data(), bytes);
        replay.Record(command, std::span{words}.first(2U + bytes / 4U));
    }
    else
    {
        replay.Record(command);
    }
    SetSceneLayerNow(layer, environment);
}

void Sdl3VideoBackend::SetDrawBucket(psx::DrawBucket bucket)
{
    ActiveGPU().motion_state.frame_replay.Record(DrawBucketCommand{bucket});
    SetDrawBucketNow(bucket);
}

void Sdl3VideoBackend::SetViewportClip(bool enabled)
{
    ActiveGPU().motion_state.frame_replay.Record(ViewportClipCommand{enabled});
    SetViewportClipNow(enabled);
}

void Sdl3VideoBackend::SetAreaStart(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(AreaStartCommand{x, y});
    Draw_SetAreaStart(x, y);
}

void Sdl3VideoBackend::SetAreaEnd(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(AreaEndCommand{x, y});
    Draw_SetAreaEnd(x, y);
}

void Sdl3VideoBackend::SetOffset(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(OffsetCommand{x, y});
    Draw_SetOffset(x, y);
}

void Sdl3VideoBackend::SetMask(int set_mask, int check_mask)
{
    ActiveGPU().motion_state.frame_replay.Record(MaskCommand{set_mask, check_mask});
    Draw_SetMask(set_mask, check_mask);
}

void Sdl3VideoBackend::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                                  std::uint8_t b)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    ActiveGPU().motion_state.frame_replay.Record(ClearCommand{rect, r, g, b});
    Draw_ClearImage(&rect, r, g, b);
}

void Sdl3VideoBackend::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    if (pixels != nullptr && rect.w > 0 && rect.h > 0)
    {
        const std::uint64_t pixel_count =
            static_cast<std::uint64_t>(rect.w) * static_cast<std::uint64_t>(rect.h);
        constexpr std::uint64_t kMaxVramPixels =
            static_cast<std::uint64_t>(kVRAMWidth) * static_cast<std::uint64_t>(kVRAMHeight);
        if (pixel_count <= kMaxVramPixels)
        {
            if (const auto* src_pixels = ResolveLoadImageSource(pixels); src_pixels != nullptr)
            {
                ActiveGPU().motion_state.frame_replay.RecordLoadImage(
                    rect, std::span(src_pixels, static_cast<std::size_t>(pixel_count)));
            }
        }
    }
    Draw_LoadImage(&rect, pixels);
}

void Sdl3VideoBackend::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    Draw_StoreImage(&rect, pixels);
}

void Sdl3VideoBackend::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    ActiveGPU().motion_state.frame_replay.Record(MoveCommand{rect, dst_x, dst_y});
    Draw_MoveImage(&rect, dst_x, dst_y);
}

int Sdl3VideoBackend::PushPrim(const std::uint32_t* packets, int max_len)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    auto owner = ResolvePrimitiveOwner(packets);
    if (owner.anchored && ActiveGPU().textures)
    {
        owner.offset = ActiveGPU().textures->SpriteOffsetFor(packets);
    }
    ActiveGPU().motion_state.motion.owner = owner;
    // Item labels are tagged by packet address. A paused redraw copies the packet
    // and can enable replacements even if the original frame used native sprites.
    constexpr unsigned kShadedSprite8 = 0x74U;
    constexpr int kSpriteWords = 3;
    const std::uint16_t item_key =
        packets && max_len >= kSpriteWords && (packets[0] >> kTopByteShift) == kShadedSprite8
            ? psx::ItemIconKey(packets)
            : 0U;
    const int consumed = Draw_PushPrim(packets, max_len, item_key);
    if (consumed > 0)
    {
        ActiveGPU().motion_state.frame_replay.Record(
            PrimCommand{.anchor_y = owner.anchor_y,
                        .anchored = owner.anchored,
                        .raised = owner.raised,
                        .battle_role = owner.battle_role,
                        .combatant_slot = owner.combatant_slot,
                        .offset = owner.offset,
                        .pose = owner.pose,
                        .item_key = item_key,
                        .painted_shadow = owner.painted_shadow},
            std::span(packets, static_cast<std::size_t>(std::min(consumed, max_len))));
    }
    return consumed;
}

void Sdl3VideoBackend::FlushBuffer()
{
    Draw_FlushBuffer();
}

int Sdl3VideoBackend::ExequeSync()
{
    return Draw_ExequeSync();
}

psx::FrameInfo Sdl3VideoBackend::GetFrameInfo() const
{
    return platform::gfx::GetFrameInfo();
}

bool Sdl3VideoBackend::CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out)
{
    return CaptureVRAMAndGPUSnapshot(vram_out, gpu_out);
}

bool Sdl3VideoBackend::RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in)
{
    return RestoreVRAMAndGPUSnapshot(vram_in, gpu_in);
}

Sdl3VideoBackend& DefaultVideo() noexcept
{
    static Sdl3VideoBackend s_video;
    return s_video;
}

void SetSpellRadianceCallback(SpellRadianceCallback fn) noexcept
{
    platform::gfx::detail::ActiveGPU().present.spell_radiance_cb = fn;
}

void SetSustainedAuraCallback(SustainedAuraCallback fn) noexcept
{
    platform::gfx::detail::ActiveGPU().present.sustained_aura_cb = fn;
}

} // namespace platform::gfx
