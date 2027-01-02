#include "engine/platform/video/sdl/scene_lights.h"
#include "engine/platform/video/shaders/psx_spv.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace platform::gfx::detail
{
namespace
{
SDL_GPUComputePipeline* EnsureSoleContactPipeline()
{
    return ActiveGPU().res.sole_contact_pipe.Resolve(
        "light_sole_contact.comp", {kLightSoleContactSpv, kLightSoleContactSpvLen}, 8U, 8U, 1U, 2U);
}

SDL_GPUTexture* EnsureSoleContactStorageTex(PostSlot slot_id, unsigned w, unsigned h)
{
    auto& slot = PostPass(slot_id);
    constexpr SDL_GPUTextureFormat kFmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    if (slot.target && slot.target_w == w && slot.target_h == h && slot.target_format == kFmt)
    {
        return slot.target.Get();
    }
    auto* dev = ActiveGPU().res.device.get();
    if (!dev || w == 0U || h == 0U)
    {
        return nullptr;
    }
    SDL_GPUTexture* tex = CreateFrameTexture2D(dev, w, h, kFmt, SDL_GPU_SAMPLECOUNT_1,
                                               TextureComputePipeline::kUsage);
    if (!tex)
    {
        return nullptr;
    }
    slot.target.Reset(dev, tex);
    slot.target_w = w;
    slot.target_h = h;
    slot.target_format = kFmt;
    return tex;
}

float SafeHdrHeadroom(const GPUPresentConfig& present) noexcept
{
    if (!present.HdrActive())
    {
        return 1.0F;
    }
    return std::clamp(present.hdr.peak_nits / std::max(present.hdr.paper_white_nits, 80.0F), 1.0F,
                      8.0F);
}

TailLayerUbo PackTailLayer(const EngineAuraLayerSample& src, float gain_scale, bool reduced_motion,
                           bool flash_reduction) noexcept
{
    TailLayerUbo dst{};
    const float peak_cap = flash_reduction ? 0.020F : 1.0F;
    dst.radiance = {src.radiance[0], src.radiance[1], src.radiance[2],
                    std::min(src.radiance[3] * gain_scale, peak_cap)};
    dst.motion = {src.motion[0], reduced_motion ? 0.0F : src.motion[1],
                  reduced_motion ? 0.5F : src.motion[2], src.motion[3]};
    dst.band = {src.band[0], src.band[1], src.band[2], src.band[3]};
    dst.segment = {src.segment[0], src.segment[1], src.segment[2], src.segment[3]};
    dst.shape = {src.shape[0], src.shape[1], src.shape[2], src.shape[3]};
    dst.trim = {src.trim[0], src.trim[1], src.trim[2], src.trim[3]};
    return dst;
}

TailRowUbo PackTailRow(const EngineAuraSample& src, float gain_scale, bool reduced_motion,
                       bool flash_reduction) noexcept
{
    TailRowUbo dst{};
    dst.pose = {src.pose[0], src.pose[1], src.pose[2], src.pose[3]};
    dst.guard[0] = {src.guard[0][0], src.guard[0][1], src.guard[0][2], src.guard[0][3]};
    dst.guard[1] = {src.guard[1][0], src.guard[1][1], src.guard[1][2], src.guard[1][3]};
    const float max_y = flash_reduction ? std::min(src.limits[0], 0.020F) : src.limits[0];
    dst.limits = {max_y, src.limits[1], src.limits[2], src.limits[3]};
    dst.layer[0] = PackTailLayer(src.layer[0], gain_scale, reduced_motion, flash_reduction);
    dst.layer[1] = PackTailLayer(src.layer[1], gain_scale, reduced_motion, flash_reduction);
    return dst;
}

} // namespace

std::array<float, kVec4Count> BuildDepthRectUbo(const GPUContext& gpu,
                                                const SDL_Rect& orig_src_rect, bool midpoint,
                                                std::size_t page) noexcept
{
    const bool wide_view = WidePresentActive() || midpoint;
    const float scale = static_cast<float>(std::max(
        1U, midpoint
                ? gpu.motion_state.motion.scale
                : (WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale())));
    if (orig_src_rect.w > 0 && orig_src_rect.h > 0)
    {
        const float x_off = wide_view ? 0.0F : static_cast<float>(psx::WidescreenHostExtraCols());
        return {(static_cast<float>(orig_src_rect.x) / scale) + x_off,
                static_cast<float>(orig_src_rect.y) / scale,
                std::max(1.0F, static_cast<float>(orig_src_rect.w) / scale),
                std::max(1.0F, static_cast<float>(orig_src_rect.h) / scale)};
    }
    const int margin = wide_view ? ((WideLogicalWidth() - EffectiveDisplayWidth()) / 2)
                                 : (psx::WidescreenHostExtraCols() + gpu.disp_x);
    const int eff_w = wide_view ? EffectiveDisplayWidth() : gpu.disp_w;
    const int page_y = static_cast<int>(page) * (kWideBaseHeight / 2);
    const int disp_h = std::max(1, gpu.disp_h);
    return {static_cast<float>(margin), static_cast<float>(page_y),
            static_cast<float>(std::max(1, eff_w)), static_cast<float>(disp_h)};
}

std::array<float, kVec4Count> ComputeLayerUvRect(const GPUContext& gpu,
                                                 const SDL_Rect& orig_src_rect, std::size_t page,
                                                 bool midpoint) noexcept
{
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const unsigned scale = std::max(
        1U, midpoint ? gpu.motion_state.motion.scale
                     : (WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale()));
    const unsigned src_full_w =
        midpoint ? (gpu.motion_state.motion.width * scale)
                 : (WidePresentActive() ? gpu.targets.wide_target_w
                                        : (static_cast<unsigned>(WideLogicalWidth()) * scale));
    const float lw = static_cast<float>(std::max(1U, src_full_w));
    const float lh = static_cast<float>(std::max(1U, static_cast<unsigned>(kPageHeight) * scale));
    const auto page_off_y =
        static_cast<float>(static_cast<int>(page) * kPageHeight * static_cast<int>(scale));
    return {
        static_cast<float>(orig_src_rect.x) / lw,
        (static_cast<float>(orig_src_rect.y) - page_off_y) / lh,
        static_cast<float>(orig_src_rect.w) / lw,
        static_cast<float>(orig_src_rect.h) / lh,
    };
}

float ProjectionFocalPixels(const GPUContext& gpu, const PresentUbo& view) noexcept
{
    constexpr float kFieldFocal = 1000.0F;
    const auto page = DisplayPageIndex(static_cast<int>(view.tex_h));
    const float focal = gpu.present.pages[page].projection_focal;
    return focal > 0.0F ? focal : kFieldFocal;
}

std::array<float, kVec4Count> BuildViewProjectionVec(const GPUContext& gpu, const PresentUbo& view,
                                                     bool has_depth,
                                                     const FieldLightCamera& sample) noexcept
{
    const auto page_idx = DisplayPageIndex(static_cast<int>(view.tex_h));
    const auto& page = gpu.present.pages[page_idx];
    const bool sampled = sample.focal > 0.0F && page.projection_valid;
    const float focal = sampled ? sample.focal : ProjectionFocalPixels(gpu, view);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const float raw_cx =
        sampled ? sample.cx : (page.projection_valid ? page.projection_cx : 160.0F);
    const float raw_cy =
        sampled ? sample.cy : (page.projection_valid ? page.projection_cy : 120.0F);
    const LightViewAnchor principal = ProjectScreenToLightView(raw_cx, raw_cy, margin, view);
    const bool valid_depth = has_depth && page.projection_valid;
    return {principal.x, principal.y, focal, valid_depth ? 1.0F : 0.0F};
}

FieldLightCamera BuildFieldLightCamera(const GPUContext& gpu, const LightView& view,
                                       const FieldEnvironment& field) noexcept
{
    const auto& page = gpu.present.pages[DisplayPageIndex(static_cast<int>(view.ubo.tex_h))];
    if (!page.projection_valid || !(field.camera.focus_depth > 0.0F) ||
        IsBattleRegion(field.region) || field.light_atlas == SceneAtlasFishing)
    {
        return {};
    }
    if (view.interpolated)
    {
        return view.sample;
    }
    // FieldCamera stores A = transpose(R) and eye = -A t. The Q12 rotation is
    // not orthogonal enough to recover the integer GTE translation by transposing A.
    const auto& a = field.camera.world_from_view;
    const auto cofactor = [&](unsigned j, unsigned k)
    { return static_cast<double>(a[1][j]) * a[2][k] - static_cast<double>(a[1][k]) * a[2][j]; };
    const auto determinant = [&](unsigned i, unsigned j, unsigned k)
    { return a[0][i] * cofactor(j, k) + a[0][j] * cofactor(k, i) + a[0][k] * cofactor(i, j); };
    const double det = determinant(0, 1, 2);
    constexpr double kRotationTolerance = 0.01;
    if (!(std::abs(det - 1.0) < kRotationTolerance))
    {
        return {};
    }
    const auto translation = [&](unsigned j, unsigned k)
    { return std::round(-determinant(3, j, k) / det); };
    return {page.projection_focal,
            page.projection_cx,
            page.projection_cy,
            {translation(1, 2), translation(2, 0), translation(0, 1)}};
}

bool FieldLightCamera::Project(const SceneCamera& camera, RenderDynamicLight& light) const noexcept
{
    const auto& a = camera.world_from_view;
    const auto axis = [&](std::size_t i)
    {
        return (a[0][i] * light.x + a[1][i] * light.y + a[2][i] * light.view_z) +
               static_cast<float>(translation[i]);
    };
    const float z = axis(2);
    if (!(focal > 0.0F) || !(z > focal * 0.5F) || !std::isfinite(z))
    {
        return false;
    }
    const float x = cx + axis(0) * focal / z;
    const float y = cy + axis(1) * focal / z;
    light.x = x;
    light.y = y;
    light.view_z = z;
    return std::isfinite(x) && std::isfinite(y);
}

bool HasGlassFacets(const FieldEnvironment& field) noexcept
{
    const auto rules = std::span{field.emitter_rules}.first(
        std::min<std::size_t>(field.emitter_rule_count, SCENE_MAX_EMITTER_RULES));
    return std::ranges::any_of(rules,
                               [](const SceneEmitterRule& rule)
                               {
                                   return rule.match[3] == SceneRuleChromaCrystal &&
                                          (rule.extra[3] > 0.5F ||
                                           (rule.match[2] & SceneRuleFlagGlassFacet) != 0);
                               });
}

SDL_GPUTexture* ResolveFacetSurface(const GPUContext& gpu, std::size_t page, bool midpoint) noexcept
{
    const auto& state = gpu.present.pages[page];
    if (!state.light || !HasModernWorldLights(gpu.present.light_controls) ||
        !HasGlassFacets(state.environment))
    {
        return nullptr;
    }
    return PostPass(midpoint ? PostSlot::SurfaceAuxMidpoint : PostSlot::SurfaceAux).target.Get();
}

bool PackTailoredAura(const TailoredAuraPageData& auras, const BattleCombatantVisual& c,
                      const GPUPresentConfig& present, TailRowUbo& out) noexcept
{
    const auto samples = std::span{auras.samples}.first(auras.count);
    const auto it = std::ranges::find(samples, c.slot_id, &EngineAuraSample::owner);
    if (it == samples.end() || static_cast<std::uint32_t>(it->instance) != c.instance_key ||
        (it->layer[0].radiance[3] <= 0.0F && it->layer[1].radiance[3] <= 0.0F))
    {
        return false;
    }
    out = PackTailRow(*it, EffectIntensityScalar(present.field_effects.status_aura_fx),
                      present.light_controls.reduced_motion, present.flash_reduction);
    return true;
}

FrameRenderContextUbo BuildFrameRenderContextUbo(const GPUContext& gpu,
                                                 const FieldEnvironment& field,
                                                 const LightView& view, float sun_phase,
                                                 const RenderAtmosphereOverride& atmo,
                                                 int color_grade_mode, int time_variant) noexcept
{
    FrameRenderContextUbo ctx = DefaultFrameRenderContext();
    const auto& present = gpu.present;
    const auto& lc = present.light_controls;
    const bool outdoor = psx::ReceivesSunlight(field.region);
    const bool battle = IsBattleRegion(field.region);
    const bool world_map = field.region == SceneMap;
    const bool has_water =
        ApplyBoolOverride(present.field_effects.water_effects, atmo.water_effects) != 0 &&
        (field.region == SceneWater || world_map || field.light_atlas == SceneAtlasSea ||
         field.light_atlas == SceneAtlasTidal || field.light_atlas == SceneAtlasFishing);
    const bool hdr_active = present.HdrActive();

    ctx.cameraWorldPos = {field.cam_x, field.cam_y, 0.0F, field.cam_yaw};
    ctx.cameraDelta = {0.0F, 0.0F, 0.0F, present.cam_delta_valid ? 1.0F : 0.0F};
    ctx.boatScrollUV = {0.0F, 0.0F, 0.0F, 0.0F};
    const float vw =
        std::max(view.ubo.dst_w > 0.0F ? view.ubo.dst_w : static_cast<float>(view.rect.w), 1.0F);
    const float vh =
        std::max(view.ubo.dst_h > 0.0F ? view.ubo.dst_h : static_cast<float>(view.rect.h), 1.0F);
    ctx.viewportSize = {vw, vh, 1.0F / vw, 1.0F / vh};
    const std::uint32_t wrapped_frame = field.frame % (128U * 30U);
    ctx.animTime = lc.reduced_motion ? 0.0F : static_cast<float>(wrapped_frame) / 30.0F;

    std::uint32_t sflags = outdoor ? kSceneFlagOutdoor : kSceneFlagIndoor;
    if (has_water)
    {
        sflags |= kSceneFlagHasWater;
    }
    if (battle)
    {
        sflags |= kSceneFlagArena;
    }
    if (world_map)
    {
        sflags |= kSceneFlagWorldMap;
    }
    if (hdr_active)
    {
        sflags |= kSceneFlagHdrActive;
    }
    if (lc.modern_shadows)
    {
        sflags |= kSceneFlagModernShadows;
    }
    if (lc.modern_lighting)
    {
        sflags |= kSceneFlagModernLighting;
    }
    sflags |= lc.diorama_details ? kSceneFlagDetails : 0U;
    if (present.layer_isolation_debug == LayerIsolationDebugMode::Composite &&
        HasGlassFacets(field))
    {
        sflags |= kSceneFlagGlassFacets;
        if (present.Deband() || present.post_aa_mode != PostAaMode::None)
        {
            sflags |= kSceneFlagFilterGlass;
        }
    }
    ctx.sceneFlags = sflags;
    ctx.maxShadowReach = world_map ? 24.0F : 60.0F;
    const float sun_sin = sun_phase >= 0.0F ? std::sin(sun_phase * 6.2831853F) : 0.65F;
    ctx.solarHeight = sun_sin;

    if (field.biome_grade.valid != 0U)
    {
        ctx.waterMaskRange = {
            field.biome_grade.water_mask_range[0], field.biome_grade.water_mask_range[1],
            field.biome_grade.water_mask_range[2], field.biome_grade.water_mask_range[3]};
        ctx.indoorDefaultDir = {
            field.biome_grade.indoor_default_dir[0], field.biome_grade.indoor_default_dir[1],
            field.biome_grade.indoor_default_dir[2], field.biome_grade.indoor_default_dir[3]};
    }

    ShaderVec4 sh{0.0F, 0.0F, 0.0F, 0.0F};
    ShaderVec4 mid{0.0F, 0.0F, 0.0F, 0.0F};
    ShaderVec4 hi{0.0F, 0.0F, 0.0F, 0.0F};
    switch (color_grade_mode)
    {
    case 1:
        sh = {0.004F, 0.006F, 0.015F, 1.0F};
        mid = {0.006F, 0.006F, 0.015F, 1.0F};
        hi = {0.004F, 0.005F, 0.012F, 1.0F};
        break;
    case 2:
        sh = {0.0F, -0.005F, -0.015F, 1.0F};
        mid = {0.0F, -0.005F, -0.015F, 1.0F};
        hi = {0.0F, -0.003F, -0.010F, 1.0F};
        break;
    case 3:
        sh = {-0.012F, 0.002F, 0.002F, 0.8F};
        hi = {0.014F, 0.003F, 0.004F, 0.8F};
        break;
    case 4:
        sh = {0.022F, 0.0F, 0.0F, 0.9F};
        hi = {-0.016F, 0.0F, 0.0F, 0.9F};
        break;
    case 5:
        sh = {-0.010F, -0.003F, -0.009F, 1.0F};
        mid = {0.0F, 0.0F, 0.0F, 0.25F};
        hi = {0.010F, 0.004F, 0.011F, 1.0F};
        break;
    case 6:
        sh = {-0.014F, 0.003F, 0.004F, 0.9F};
        hi = {0.016F, 0.004F, 0.006F, 0.9F};
        break;
    case 7:
        sh = {-0.028F, -0.006F, -0.018F, 1.0F};
        mid = {-0.018F, -0.005F, -0.014F, 1.0F};
        hi = {-0.010F, -0.003F, -0.009F, 1.0F};
        break;
    case 8:
        sh = {-0.018F, 0.012F, 0.036F, 1.0F};
        mid = {-0.014F, 0.012F, 0.036F, 1.0F};
        hi = {-0.008F, 0.009F, 0.026F, 1.0F};
        break;
    default:
        if ((lc.diorama_details || lc.modern_lighting) && field.biome_grade.valid != 0U &&
            present.field_effects.color_grade == 0)
        {
            sh = {std::clamp(field.biome_grade.oklab_grade_shadow[0], -0.012F, 0.012F),
                  std::clamp(field.biome_grade.oklab_grade_shadow[1], -0.010F, 0.010F),
                  std::clamp(field.biome_grade.oklab_grade_shadow[2], -0.010F, 0.010F),
                  std::clamp(field.biome_grade.oklab_grade_shadow[3], 0.0F, 1.0F)};
            mid = {std::clamp(field.biome_grade.oklab_grade_mid[0], -0.010F, 0.010F),
                   std::clamp(field.biome_grade.oklab_grade_mid[1], -0.010F, 0.010F),
                   std::clamp(field.biome_grade.oklab_grade_mid[2], -0.010F, 0.010F),
                   std::clamp(field.biome_grade.oklab_grade_mid[3], 0.0F, 1.0F)};
            hi = {std::clamp(field.biome_grade.oklab_grade_high[0], -0.012F, 0.012F),
                  std::clamp(field.biome_grade.oklab_grade_high[1], -0.010F, 0.010F),
                  std::clamp(field.biome_grade.oklab_grade_high[2], -0.010F, 0.010F),
                  std::clamp(field.biome_grade.oklab_grade_high[3], 0.0F, 1.0F)};
        }
        break;
    }

    const float day_factor = std::clamp((sun_sin + 0.45F) / 1.10F, 0.0F, 1.0F);
    const float warm_horizon = std::clamp(1.0F - std::abs(sun_sin) / 0.64F, 0.0F, 1.0F);
    const float weather_cover = (present.field_effects.weather != 0 && outdoor) ? 0.35F : 0.0F;
    ctx.skyGradeParams = {day_factor, weather_cover, warm_horizon,
                          (outdoor && sun_phase >= 0.0F) ? 1.0F : 0.0F};
    if (time_variant == 1)
    {
        sh.y -= 0.008F;
        sh.z -= 0.028F;
        sh.w = std::max(sh.w, 0.85F);
        mid.x -= 0.035F;
        mid.z -= 0.018F;
        mid.w = std::max(mid.w, 0.85F);
    }
    else if (time_variant == 2)
    {
        sh.z -= 0.012F;
        sh.w = std::max(sh.w, 0.70F);
        mid.x -= 0.015F;
        mid.w = std::max(mid.w, 0.70F);
    }
    else if (time_variant == 3)
    {
        sh.y += 0.018F;
        sh.z -= 0.010F;
        sh.w = std::max(sh.w, 0.90F);
        hi.y += 0.032F;
        hi.z += 0.012F;
        hi.w = std::max(hi.w, 0.90F);
    }
    ctx.oklabGradeShadow = sh;
    ctx.oklabGradeMid = mid;
    ctx.oklabGradeHigh = hi;

    ctx.lightingBudget = DefaultLightingBudget();
    ctx.lightingBudget.hdrHeadroom = SafeHdrHeadroom(present);
    ctx.lightingBudget.shadowMaxOpacity =
        lc.modern_shadows ? (battle ? 0.74F : 0.82F) : (battle ? 0.45F : 0.58F);
    const bool boss_battle = battle && (field.battle_visual_flags & SceneBattleVisBoss) != 0U;
    ctx.lightingBudget.giCeiling =
        boss_battle ? 0.16F : (battle ? 0.18F : (outdoor ? 0.45F : 0.75F));
    std::uint32_t bflags = kBudgetFlagPaperRoll;
    if (hdr_active)
    {
        bflags |= kBudgetFlagHdrActive;
    }
    if (battle)
    {
        bflags |= kBudgetFlagArenaMode;
    }
    ctx.lightingBudget.budgetFlags = bflags;
    return ctx;
}

StylizedShadingUbo BuildStylizedShadingUbo(const GPUContext& gpu, SceneEnvironment region) noexcept
{
    StylizedShadingUbo s = DefaultStylizedShading();
    const auto& lc = gpu.present.light_controls;
    const int exp_pbr = lc.experimental_pbr_mode;
    const int exp_shadow = EffectiveExperimentalShadowMode(gpu, region);
    const bool aniso_cel = (exp_pbr == 1 || exp_pbr == 3);
    const bool mineral_prism = (exp_pbr == 2 || exp_pbr == 3);
    s.coolShadowTint.w = exp_pbr > 0 ? 0.45F : 0.28F;
    s.warmKeyTint.w = exp_pbr > 0 ? 0.045F : 0.0F;
    s.velvetCoolTint.w = aniso_cel ? 0.046F : 0.0F;
    s.velvetWarmTint.w = aniso_cel ? 0.42F : 0.0F;
    s.mineralStopA.w = mineral_prism ? 1.15F : 0.0F;
    if (exp_shadow == 1 || exp_shadow == 3)
    {
        s.shadowGlazeAndInk = {1.06F, 1.02F, 0.90F, 3.0F};
    }
    else if (exp_shadow == 2)
    {
        s.shadowGlazeAndInk = {0.96F, 1.00F, 1.06F, 3.0F};
    }
    return s;
}

AuraStyleUbo BuildAuraStyleUbo(const GPUContext& gpu, const FieldEnvironment& field,
                               const LightView& view, float fade, bool has_depth) noexcept
{
    AuraStyleUbo a = DefaultAuraStyle();
    const auto& present = gpu.present;
    const auto& lc = present.light_controls;
    const bool muted = present.flash_reduction || lc.reduced_motion;
    const float battle_scalar = EffectIntensityScalar(lc.battle_modern_fx);
    const float aura_scalar = EffectIntensityScalar(present.field_effects.status_aura_fx);
    a.sceneFade = std::clamp(fade, 0.0F, 1.0F);
    if (battle_scalar > 0.0F)
    {
        a.effectLevel = battle_scalar;
    }
    else if (aura_scalar > 0.0F)
    {
        a.effectLevel = aura_scalar;
        a.presenceFillGain = 0.0F;
    }
    else
    {
        a.effectLevel = 0.0F;
    }
    a.animTime = muted ? 0.0F : std::fmod(static_cast<float>(field.frame) / 60.0F, 16.0F);
    a.focalPixels = ProjectionFocalPixels(gpu, view.ubo);
    std::uint32_t flags = 0U;
    if (muted)
    {
        flags |= kAuraFlagMuted;
    }
    if (has_depth)
    {
        flags |= kAuraFlagDepthValid;
    }
    a.auraFlags = flags;
    return a;
}

CompositeStyleBundleUbo BuildCompositeStyleBundleUbo(const GPUContext& gpu,
                                                     const FieldEnvironment& field,
                                                     const LightView& view, float fade,
                                                     bool has_depth,
                                                     const LightCompositeModUbo& mod_ubo,
                                                     const AuraSelectionResult& aura_sel) noexcept
{
    CompositeStyleBundleUbo bundle{};
    bundle.style = BuildStylizedShadingUbo(gpu, field.region);
    const auto& lc = gpu.present.light_controls;
    // The game leaves the midtone weight at zero in dark or mineral-rich rooms.
    // Avoid activating a BRDF pass when the material setting is disabled.
    if (lc.diorama_details && lc.experimental_pbr_mode == 0 &&
        gpu.present.field_effects.color_grade == 0 && field.biome_grade.valid &&
        field.biome_grade.oklab_grade_mid[3] > 0.0F)
    {
        auto& style = bundle.style;
        style.coolShadowTint = {0.965F, 0.945F, 0.925F, 0.20F};
        style.warmKeyTint = {1.105F, 1.055F, 0.970F, 0.030F};
        style.velvetWarmTint.w = 0.12F;
    }
    bundle.aura = BuildAuraStyleUbo(gpu, field, view, fade, has_depth);
    bundle.aura.animTime = aura_sel.anim_time_sec;
    bundle.aura.auraFlags |= (aura_sel.tailored_row_mask & 0x3FU) << 8U;
    if (aura_sel.has_active_aura && bundle.aura.effectLevel <= 0.0F)
    {
        bundle.aura.effectLevel = EffectIntensityScalar(gpu.present.field_effects.status_aura_fx);
        bundle.aura.presenceFillGain = 0.0F;
    }
    for (std::size_t i = 0U; i < kMaxCombatantAnchors; ++i)
    {
        const auto& src = mod_ubo.anchors[i];
        bundle.combatants[i].anchorPos = {src.pos[0], src.pos[1], src.pos[2], src.pos[3]};
        bundle.combatants[i].anchorCol = {src.col[0], src.col[1], src.col[2], src.col[3]};
        bundle.combatants[i].footXY_viewZ_teamSign = {src.foot[0], src.foot[1], src.foot[2],
                                                      src.foot[3]};
        bundle.auraMeta[i] = aura_sel.aura_meta[i];
        bundle.tailRows[i] = aura_sel.tail_rows[i];
    }
    return bundle;
}

SDL_GPUTexture* BuildAuraField(FrameCommands cmd, const LightView& view, SDL_GPUTexture* src,
                               SDL_GPUTexture* mask, SDL_GPUTexture* surface_aux,
                               SDL_GPUTexture* depth_tex, const FieldEnvironment& field,
                               LightCompositeModUbo& mod_ubo, AuraSelectionResult& aura_sel)
{
    auto& gpu = ActiveGPU();
    aura_sel = ResolveAuraPresentation(gpu, field, view, mod_ubo);
    auto* fallback = EnsureFallbackTex(cmd, gpu.targets.depth_fallback_tex, {0, 0, 0, 0});
    if (!aura_sel.has_active_aura || !gpu.present.feature_caps.supports_hdr_float ||
        view.rect.w <= 0 || view.rect.h <= 0 || !src || !mask || !surface_aux || !depth_tex)
    {
        mod_ubo.modern_params[3] = 0.0F;
        return fallback;
    }

    const auto w = static_cast<unsigned>(view.rect.w);
    const auto h = static_cast<unsigned>(view.rect.h);
    constexpr SDL_GPUTextureFormat kAuraFmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    auto& seed_slot = PostPass(PostSlot::AuraSeed);
    auto& field_h_slot = PostPass(PostSlot::AuraFieldH);
    auto& field_v_slot = PostPass(PostSlot::AuraFieldV);
    auto* seed_tex = EnsurePostTarget(seed_slot, w, h, kAuraFmt);
    auto* field_h_tex = EnsurePostTarget(field_h_slot, w, h, kAuraFmt);
    auto* field_v_tex = EnsurePostTarget(field_v_slot, w, h, kAuraFmt);
    auto* seed_pipe =
        EnsurePostPipeline(seed_slot, kAuraSeedSpv, kAuraSeedSpvLen, kAuraFmt, 4U, 1U);
    auto* field_pipe =
        EnsurePostPipeline(field_h_slot, kAuraFieldSpv, kAuraFieldSpvLen, kAuraFmt, 2U, 1U);
    auto* sampler = gpu.res.sampler.Get();
    if (!seed_tex || !field_h_tex || !field_v_tex || !seed_pipe || !field_pipe || !sampler)
    {
        return fallback;
    }

    struct alignas(16) AuraSeedUbo
    {
        std::array<float, 4> mask_rect{};
        std::array<float, 4> src_rect{};
        std::array<float, 4> view_params{};
        std::array<float, 4> ctrl{};
        std::array<ShaderInt4, 3> slot_to_row{};
        std::array<ShaderVec4, kMaxCombatantAnchors> owner_foot_z_clear{};
        std::array<ShaderVec4, kMaxCombatantAnchors> owner_bounds{};
    };

    struct alignas(16) AuraPropUbo
    {
        std::int32_t size_x = 0;
        std::int32_t size_y = 0;
        std::int32_t vertical = 0;
        std::int32_t reserved = 0;
    };

    AuraSeedUbo seed_ubo{};
    seed_ubo.mask_rect = {view.ubo.tex_w, view.ubo.tex_h, view.ubo.dst_w, view.ubo.dst_h};
    seed_ubo.src_rect = {view.ubo.src_x, view.ubo.src_y, view.ubo.src_w, view.ubo.src_h};
    seed_ubo.view_params = mod_ubo.view;
    const bool has_water =
        gpu.present.field_effects.water_effects != 0 &&
        (field.region == SceneWater || field.region == SceneMap ||
         field.light_atlas == SceneAtlasSea || field.light_atlas == SceneAtlasTidal ||
         field.light_atlas == SceneAtlasFishing);
    seed_ubo.ctrl = {
        static_cast<float>(aura_sel.anchor_count),
        has_water ? 1.0F : 0.0F,
        0.0F,
        0.0F,
    };
    for (std::size_t g = 0U; g < 3U; ++g)
    {
        seed_ubo.slot_to_row[g] = {
            aura_sel.slot_to_row[g * 4U + 0U],
            aura_sel.slot_to_row[g * 4U + 1U],
            aura_sel.slot_to_row[g * 4U + 2U],
            aura_sel.slot_to_row[g * 4U + 3U],
        };
    }
    seed_ubo.owner_foot_z_clear = aura_sel.owner_foot_z_clear;
    seed_ubo.owner_bounds = aura_sel.owner_bounds;

    const SDL_Rect logical_rect{0, 0, view.rect.w, view.rect.h};
    const std::array<SDL_GPUTextureSamplerBinding, 4> seed_inputs = {
        {{mask, sampler}, {surface_aux, sampler}, {depth_tex, sampler}, {src, sampler}}};
    const std::array<UniformBufferSlice, 1> seed_ubos = {
        {{&seed_ubo, static_cast<Uint32>(sizeof(seed_ubo))}}};
    const std::array<SDL_GPUTexture*, 1> seed_targets = {seed_tex};
    // clear_target MUST be false: DrawFullscreenPassEx clears alpha to 1.0 (which means row 0!).
    DrawFullscreenPassEx(cmd, seed_pipe, seed_targets, false, logical_rect, seed_inputs, seed_ubos,
                         false);

    AuraPropUbo prop_h{view.rect.w, view.rect.h, 0, 0};
    const std::array<SDL_GPUTextureSamplerBinding, 2> h_inputs = {
        {{seed_tex, sampler}, {seed_tex, sampler}}};
    const std::array<UniformBufferSlice, 1> h_ubos = {
        {{&prop_h, static_cast<Uint32>(sizeof(prop_h))}}};
    const std::array<SDL_GPUTexture*, 1> h_targets = {field_h_tex};
    DrawFullscreenPassEx(cmd, field_pipe, h_targets, false, logical_rect, h_inputs, h_ubos, false);

    AuraPropUbo prop_v{view.rect.w, view.rect.h, 1, 0};
    const std::array<SDL_GPUTextureSamplerBinding, 2> v_inputs = {
        {{seed_tex, sampler}, {field_h_tex, sampler}}};
    const std::array<UniformBufferSlice, 1> v_ubos = {
        {{&prop_v, static_cast<Uint32>(sizeof(prop_v))}}};
    const std::array<SDL_GPUTexture*, 1> v_targets = {field_v_tex};
    DrawFullscreenPassEx(cmd, field_pipe, v_targets, false, logical_rect, v_inputs, v_ubos, false);

    return field_v_tex;
}

SDL_GPUTexture* ComputeSoleContact(FrameCommands cmd, const LightView& view, SDL_GPUTexture* mask,
                                   SDL_GPUTexture* depth_tex, const LightAoModUbo& mod_ubo)
{
    auto* pipeline = EnsureSoleContactPipeline();
    const auto w = static_cast<unsigned>(view.rect.w);
    const auto h = static_cast<unsigned>(view.rect.h);
    if (!pipeline || w == 0U || h == 0U || !ActiveGPU().present.feature_caps.supports_hdr_float)
    {
        return EnsureNormalFallbackTex(cmd);
    }
    auto* tex_h = EnsureSoleContactStorageTex(PostSlot::SoleContactH, w, h);
    auto* tex_v = EnsureSoleContactStorageTex(PostSlot::SoleContactV, w, h);
    if (!tex_h || !tex_v)
    {
        return EnsureNormalFallbackTex(cmd);
    }
    const bool has_key = mod_ubo.key[0] != 0.0F || mod_ubo.key[1] != 0.0F || mod_ubo.key[2] != 0.0F;

    struct SoleContactUbo
    {
        std::array<float, 4> mask_rect;
        std::array<float, 4> params;
    };

    const Uint32 gx = (w + 7U) / 8U;
    const Uint32 gy = (h + 7U) / 8U;
    auto* sampler = ActiveGPU().res.sampler.Get();
    const std::array<float, 4> mask_rect{view.ubo.tex_w, view.ubo.tex_h, view.ubo.dst_w,
                                         view.ubo.dst_h};

    auto dispatch = [&](SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex, float axis) -> bool
    {
        const SoleContactUbo ubo{
            .mask_rect = mask_rect,
            .params = {axis, 10.0F, has_key ? 4.0F : 6.0F, 0.0F},
        };
        SDL_GPUStorageTextureReadWriteBinding rw{};
        rw.texture = dst_tex;
        rw.cycle = true;
        const ScopedComputePass pass(cmd, &rw, 1);
        if (!pass)
        {
            return false;
        }
        SDL_BindGPUComputePipeline(pass.Get(), pipeline);
        const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {
            {{src_tex, sampler}, {depth_tex, sampler}}};
        SDL_BindGPUComputeSamplers(pass.Get(), 0, bindings.data(), 2);
        SDL_PushGPUComputeUniformData(cmd, 0, &ubo, sizeof(ubo));
        SDL_DispatchGPUCompute(pass.Get(), gx, gy, 1);
        return true;
    };

    if (!dispatch(mask, tex_h, 0.0F) || !dispatch(tex_h, tex_v, 1.0F))
    {
        return EnsureNormalFallbackTex(cmd);
    }
    return tex_v;
}

FieldModUbo BuildFieldModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                             const FieldEffects& eff, float sun_phase,
                             const RenderAtmosphereOverride& atmo,
                             const RenderMaterialProfile& mat_g, bool has_tint, float refl_strength,
                             bool has_depth)
{
    constexpr unsigned kRedShift = 16U;
    constexpr unsigned kGreenShift = 8U;
    constexpr std::uint32_t kChanMask = 0xFFU;
    constexpr float kChanMax = 255.0F;
    const auto srgb = [](std::uint32_t rgb, float alpha)
    {
        return std::array{static_cast<float>((rgb >> kRedShift) & kChanMask) / kChanMax,
                          static_cast<float>((rgb >> kGreenShift) & kChanMask) / kChanMax,
                          static_cast<float>(rgb & kChanMask) / kChanMax, alpha};
    };
    const auto tint = [](std::optional<std::uint32_t> rgb)
    {
        const auto lin = Rgb24ToLinear(rgb.value_or(0xFFFFFFU));
        return std::array{lin.r, lin.g, lin.b, rgb ? 1.0F : 0.0F};
    };
    const float ground_z = std::max(0.0F, field.foot_view_z);
    constexpr int kDefaultReflectionZoneMask = 3;
    constexpr int kBlueHourMode = 8;
    constexpr int kBloodMoonMode = 10;
    const int time_variant =
        eff.day_night_cycle >= kBlueHourMode && eff.day_night_cycle <= kBloodMoonMode
            ? eff.day_night_cycle - kBlueHourMode + 1
            : 0;
    const float weather = WeatherStrength(field, eff.weather);
    const AtmosphereFogParams fog = ResolveAtmosphereFog(
        sun_phase, eff.day_night_cycle, eff.weather, field.region, eff.depth_fog, atmo, weather);
    const bool particles_in_shader = !gpu.present.light_controls.reduced_motion &&
                                     !gpu.present.flash_reduction && eff.weather != 0 &&
                                     !UsesWeatherParticlePool(field.area_id);
    const std::uint32_t tint_rgb = has_tint ? mat_g.albedo_tint : 0xFFFFFFU;
    return {
        .fog_params = srgb(fog.color_rgb, fog.density),
        .tint_params = srgb(tint_rgb, 0.0F),
        .reflect_params =
            {refl_strength, atmo.reflection_ripple.value_or(1.0F),
             static_cast<float>(atmo.reflection_zone_mask.value_or(kDefaultReflectionZoneMask)),
             static_cast<float>(ScenePostFmt() != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)},
        .style_params = {static_cast<float>(eff.weather), particles_in_shader ? weather : -weather,
                         static_cast<float>(time_variant), has_depth ? ground_z : -1.0F},
        .fx_scale = {static_cast<float>(gpu.present.light_controls.diorama_details),
                     EffectIntensityScalar(eff.scene_detail),
                     EffectIntensityScalar(eff.water_effects),
                     gpu.present.light_controls.reduced_motion
                         ? 0.0F
                         : EffectIntensityScalar(eff.ambient_particles)},
        .ambient_tint = tint(atmo.ambient_color),
        .key_tint = tint(atmo.key_color),
    };
}

} // namespace platform::gfx::detail
