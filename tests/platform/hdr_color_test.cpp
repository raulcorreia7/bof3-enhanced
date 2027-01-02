#include "engine/media/textures.h"
#include "engine/platform/api/video_types.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/video.h"

#include <array>
#include <cmath>
#include <doctest.h>
#include <limits>
#include <numbers>

namespace
{
using namespace platform;
using namespace platform::gfx;

TEST_CASE("hdr_color: PQ ST2084 transfer round-trip")
{
    CHECK(LinearToPq(0.0F) == doctest::Approx(0.0F));
    CHECK(PqToLinear(0.0F) == doctest::Approx(0.0F));
    for (const float nits : {80.0F, 200.0F, 400.0F, 1000.0F, 4000.0F, 10000.0F})
    {
        const float norm = nits / kPqRefNits;
        const float pq = LinearToPq(norm);
        CHECK(pq >= 0.0F);
        CHECK(pq <= 1.0F);
        CHECK(PqToLinear(pq) == doctest::Approx(norm).epsilon(0.002F));
    }
}

TEST_CASE("hdr_color: Rec.709 to Rec.2020 preserves white point")
{
    const auto white = Rec709ToRec2020({1.0F, 1.0F, 1.0F});
    CHECK(white[0] == doctest::Approx(1.0F).epsilon(0.0005F));
    CHECK(white[1] == doctest::Approx(1.0F).epsilon(0.0005F));
    CHECK(white[2] == doctest::Approx(1.0F).epsilon(0.0005F));
    const auto black = Rec709ToRec2020({0.0F, 0.0F, 0.0F});
    CHECK(black[0] == doctest::Approx(0.0F));
    CHECK(black[1] == doctest::Approx(0.0F));
    CHECK(black[2] == doctest::Approx(0.0F));
}

TEST_CASE("hdr_color: Reinhard, ACES, and AgX monotonic highlight roll-off")
{
    for (const TonemapMode mode : {TonemapMode::Reinhard, TonemapMode::Aces, TonemapMode::Agx})
    {
        float prev = -1.0F;
        for (const float x : {0.0F, 0.1F, 0.5F, 1.0F, 2.0F, 5.0F})
        {
            const auto out = ApplyTonemap({x, x, x}, mode, 5.0F);
            CHECK(out[0] >= 0.0F);
            CHECK(out[0] <= 5.001F);
            CHECK(out[0] >= prev);
            prev = out[0];
        }
    }
}

TEST_CASE("hdr_color: paper-white UI preservation and HDR bloom headroom")
{
    constexpr float kPaper = 200.0F;
    constexpr float kPeak = 1000.0F;
    // scRGB: linear 1.0 (paper-white GameUI) -> exact paper/80.0; bloom (3.0) exceeds paper white.
    const auto ui_scrgb = EncodeHdrOutput({1.0F, 1.0F, 1.0F}, HdrSwapchainMode::ScRgbLinear, kPaper,
                                          kPeak, TonemapMode::None);
    CHECK(ui_scrgb[0] == doctest::Approx(kPaper / kScRgbRefNits));
    const auto bloom_scrgb = EncodeHdrOutput({3.0F, 3.0F, 3.0F}, HdrSwapchainMode::ScRgbLinear,
                                             kPaper, kPeak, TonemapMode::None);
    CHECK(bloom_scrgb[0] > ui_scrgb[0]);
    CHECK(bloom_scrgb[0] == doctest::Approx(3.0F * (kPaper / kScRgbRefNits)));

    // HDR10 PQ: linear 1.0 -> exact LinearToPq(paper/10000.0); bloom (3.0) exceeds paper white.
    const auto ui_pq = EncodeHdrOutput({1.0F, 1.0F, 1.0F}, HdrSwapchainMode::Hdr10Pq, kPaper, kPeak,
                                       TonemapMode::None);
    CHECK(ui_pq[0] == doctest::Approx(LinearToPq(kPaper / kPqRefNits)).epsilon(0.001F));
    const auto bloom_pq = EncodeHdrOutput({3.0F, 3.0F, 3.0F}, HdrSwapchainMode::Hdr10Pq, kPaper,
                                          kPeak, TonemapMode::None);
    CHECK(bloom_pq[0] > ui_pq[0]);

    // SDR stays strictly in [0, 1].
    const auto sdr = EncodeHdrOutput({4.0F, 4.0F, 4.0F}, HdrSwapchainMode::Sdr, kPaper, kPeak,
                                     TonemapMode::Aces);
    CHECK(sdr[0] >= 0.0F);
    CHECK(sdr[0] <= 1.0F);

    // Retro-faithful None mode: exact identity in-gamut [0, 1] and hue-preserving rolloff > 1.0.
    const auto dark_gray = ApplyTonemap({0.015F, 0.015F, 0.015F}, TonemapMode::None, 1.0F);
    CHECK(dark_gray[0] == doctest::Approx(0.015F));
    const auto white_sdr = ApplyTonemap({1.0F, 1.0F, 1.0F}, TonemapMode::None, 1.0F);
    CHECK(white_sdr[0] == doctest::Approx(1.0F));
    const auto hot_orange = ApplyTonemap({2.0F, 1.0F, 0.2F}, TonemapMode::None, 1.0F);
    CHECK(hot_orange[0] == doctest::Approx(1.0F));
    CHECK(hot_orange[1] > 0.5F);
    CHECK(hot_orange[1] < 1.0F);
    CHECK(hot_orange[2] < hot_orange[1]);
}

TEST_CASE("hdr_color: neutral shoulder preserves authored hues and the blue gamut edge")
{
    const auto neutral_dark =
        ApplyTonemap({0.015F, 0.015F, 0.015F}, TonemapMode::KhronosPbrNeutral, 1.0F);
    CHECK(neutral_dark[0] == doctest::Approx(0.015F));
    const auto neutral_mid =
        ApplyTonemap({0.76F, 0.50F, 0.25F}, TonemapMode::KhronosPbrNeutral, 1.0F);
    CHECK(neutral_mid[0] == doctest::Approx(0.76F));
    const auto neutral_hi = ApplyTonemap({3.0F, 3.0F, 3.0F}, TonemapMode::KhronosPbrNeutral, 1.0F);
    CHECK(neutral_hi[0] > 0.85F);
    CHECK(neutral_hi[0] < 1.0F);
    CHECK((neutral_hi[0] == neutral_hi[1] && neutral_hi[1] == neutral_hi[2]));

    using Pixel = std::array<float, 3>;
    constexpr Pixel kActor{8, 2, 1};
    constexpr Pixel kChrysm{1, 0.5F, 8};
    for (const auto& ink : {kActor, kChrysm})
    {
        const auto mapped = ApplyTonemap(ink, TonemapMode::KhronosPbrNeutral, 1.0F);
        const auto source = platform::gfx::detail::LinearToOklab(ink);
        const auto target = platform::gfx::detail::LinearToOklab(mapped);
        const float dot = source.a * target.a + source.b * target.b;
        CHECK(dot > 0.0F);
        const float angle = std::atan2(source.a * target.b - source.b * target.a, dot);
        CHECK(std::abs(angle) <= 2.0F * std::numbers::pi_v<float> / 180.0F);
    }
    const auto blue = ApplyTonemap({0, 0, 0.77F}, TonemapMode::KhronosPbrNeutral, 1.0F);
    CHECK(blue[2] > 0.76F);
}

TEST_CASE("companion brightmap suffixes and shadow/reflection render overrides")
{
    CHECK(runtime::IsCompanionBrightmapFilename("media/render/16x16-abcd_e.png"));
    CHECK(runtime::IsCompanionBrightmapFilename("media/render/16x16-abcd_brightmap.png"));
    CHECK(runtime::IsCompanionBrightmapFilename("media/render/16x16-abcd_emissive.png"));
    CHECK(!runtime::IsCompanionBrightmapFilename("media/render/16x16-abcd.png"));
    CHECK(!runtime::IsCompanionBrightmapFilename("media/render/16x16-abcd_n.png"));
    CHECK(!runtime::IsCompanionBrightmapFilename("media/render/16x16-abcd_orm.png"));

    RenderOverrides overrides;
    const bool ok = ParseRenderOverridesTOML(R"(
schema = 1

[atmosphere]
shadow_strength = 1.4
shadow_softness = 1.8
reflection_strength = 0.75
reflection_ripple = 1.5
reflection_zone_mask = 3
)",
                                             overrides);
    CHECK(ok);
    if (!ok)
    {
        return;
    }
    CHECK(overrides.global_atmosphere.shadow_strength.value_or(0.0F) == doctest::Approx(1.4F));
    CHECK(overrides.global_atmosphere.shadow_softness.value_or(0.0F) == doctest::Approx(1.8F));
    CHECK(overrides.global_atmosphere.reflection_strength.value_or(0.0F) == doctest::Approx(0.75F));
    CHECK(overrides.global_atmosphere.reflection_ripple.value_or(0.0F) == doctest::Approx(1.5F));
    CHECK(overrides.global_atmosphere.reflection_zone_mask.value_or(0) == 3);
}

TEST_CASE("gpu feature capability gating across Basic, Standard, High, and Ultra tiers")
{
    const platform::gfx::RequestedRenderFeatures req{
        .radiance_cascades = 4,
        .soft_shadows = 4,
        .ambient_occlusion = 4,
        .rim_lighting = 3,
        .depth_fog = 3,
        .surface_sheen = 3,
        .depth_of_field = 3,
        .bloom = 3,
        .hdr_output = true,
        .compute_upscale = true,
        .aa_mode = platform::gfx::AntiAliasMode::Msaa4x,
        .post_aa_mode = platform::gfx::PostAaMode::Smaa,
    };

    const platform::gfx::GpuFeatureCapabilities basic{
        .tier = platform::gfx::GpuFeatureTier::Basic,
        .driver = "gles",
        .supports_scene_depth_mrt = false,
        .supports_hdr_float = false,
        .supports_compute = false,
        .supports_msaa_4x = false,
        .is_constrained_driver = true,
    };
    const auto eff_basic = platform::gfx::ResolveEffectiveRenderFeatures(req, basic);
    CHECK(eff_basic.radiance_cascades == 0);
    CHECK(eff_basic.soft_shadows == 0);
    CHECK(eff_basic.ambient_occlusion == 0);
    CHECK(eff_basic.depth_fog == 0);
    CHECK(eff_basic.surface_sheen == 0);
    CHECK(eff_basic.depth_of_field == 0);
    CHECK(!eff_basic.depth_aware_effects);
    CHECK(eff_basic.bloom == 0);
    CHECK(!eff_basic.hdr_output);
    CHECK(!eff_basic.compute_upscale);
    CHECK(eff_basic.aa_mode == platform::gfx::AntiAliasMode::Off);
    CHECK(eff_basic.post_aa_mode == platform::gfx::PostAaMode::Cmaa2);

    const platform::gfx::GpuFeatureCapabilities standard{
        .tier = platform::gfx::GpuFeatureTier::Standard,
        .driver = "llvmpipe",
        .supports_scene_depth_mrt = true,
        .supports_hdr_float = true,
        .supports_compute = true,
        .supports_msaa_4x = false,
        .is_software = true,
    };
    const auto eff_std = platform::gfx::ResolveEffectiveRenderFeatures(req, standard);
    CHECK(eff_std.radiance_cascades == 3);
    CHECK(eff_std.soft_shadows == 3);
    CHECK(eff_std.ambient_occlusion == 3);
    CHECK(eff_std.depth_fog == 3);
    CHECK(eff_std.depth_of_field == 3);
    CHECK(eff_std.bloom == 3);
    CHECK(eff_std.depth_aware_effects);
    CHECK(eff_std.aa_mode == platform::gfx::AntiAliasMode::Msaa2x);
    CHECK(eff_std.post_aa_mode == platform::gfx::PostAaMode::Smaa);

    const platform::gfx::GpuFeatureCapabilities high{
        .tier = platform::gfx::GpuFeatureTier::High,
        .driver = "vulkan",
        .supports_scene_depth_mrt = true,
        .supports_hdr_float = true,
        .supports_compute = true,
        .supports_msaa_4x = false,
    };
    const auto eff_high = platform::gfx::ResolveEffectiveRenderFeatures(req, high);
    CHECK(eff_high.depth_aware_effects);
    CHECK(eff_high.hdr_output);
    CHECK(eff_high.compute_upscale);
    CHECK(eff_high.aa_mode == platform::gfx::AntiAliasMode::Msaa2x);

    const platform::gfx::GpuFeatureCapabilities ultra{
        .tier = platform::gfx::GpuFeatureTier::Ultra,
        .driver = "vulkan",
        .supports_scene_depth_mrt = true,
        .supports_hdr_float = true,
        .supports_compute = true,
        .supports_msaa_4x = true,
    };
    const auto eff_ultra = platform::gfx::ResolveEffectiveRenderFeatures(req, ultra);
    CHECK(eff_ultra.radiance_cascades == 4);
    CHECK(eff_ultra.soft_shadows == 4);
    CHECK(eff_ultra.ambient_occlusion == 4);
    CHECK(eff_ultra.aa_mode == platform::gfx::AntiAliasMode::Msaa4x);
    CHECK(eff_ultra.bloom == 3);
    CHECK(eff_ultra.depth_of_field == 3);
    CHECK(eff_ultra.hdr_output);
    CHECK(eff_ultra.compute_upscale);
    CHECK(platform::gfx::EffectIntensityScalar(0) == doctest::Approx(0.0F));
    CHECK(platform::gfx::EffectIntensityScalar(1) == doctest::Approx(0.55F));
    CHECK(platform::gfx::EffectIntensityScalar(2) == doctest::Approx(1.15F));
    CHECK(platform::gfx::EffectIntensityScalar(3) == doctest::Approx(1.85F));
}

TEST_CASE("gpu_capabilities: MakeVulkanApiVersion and profile capability fields")
{
    CHECK(platform::gfx::MakeVulkanApiVersion(1U, 3U) == 0x00403000U);
    CHECK(platform::gfx::MakeVulkanApiVersion(1U, 1U) == 0x00401000U);
    CHECK(platform::gfx::MakeVulkanApiVersion(1U, 0U) == 0x00400000U);
    CHECK(platform::gfx::MakeVulkanApiVersion(1U, 3U, 7U) == 0x00403007U);

    const platform::gfx::VulkanDeviceProfile default_profile{};
    CHECK(default_profile.api_major == 1U);
    CHECK(default_profile.api_minor == 0U);
    CHECK(!default_profile.features.anisotropy);
    CHECK(!default_profile.features.depth_clamping);
    CHECK(!default_profile.features.clip_distance);
    CHECK(!default_profile.features.indirect_draw_first_instance);

    const platform::gfx::GpuFeatureCapabilities default_caps{};
    CHECK(default_caps.vulkan_api_major == 0U);
    CHECK(default_caps.vulkan_api_minor == 0U);
    CHECK(!default_caps.device_features.anisotropy);
    CHECK(!default_caps.device_features.depth_clamping);
    CHECK(!default_caps.device_features.clip_distance);
    CHECK(!default_caps.device_features.indirect_draw_first_instance);
}

TEST_CASE("gpu_capabilities: ResolveSamplerAnisotropy gates and caps linear filtering")
{
    const auto nearest_with_cap = platform::gfx::ResolveSamplerAnisotropy(false, true, 16.0F);
    CHECK(!nearest_with_cap.enabled);
    CHECK(nearest_with_cap.max_anisotropy == doctest::Approx(1.0F));

    const auto linear_without_cap = platform::gfx::ResolveSamplerAnisotropy(true, false, 8.0F);
    CHECK(!linear_without_cap.enabled);
    CHECK(linear_without_cap.max_anisotropy == doctest::Approx(1.0F));

    const auto linear_default = platform::gfx::ResolveSamplerAnisotropy(true, true);
    CHECK(linear_default.enabled);
    CHECK(linear_default.max_anisotropy == doctest::Approx(platform::gfx::kDefaultMaxAnisotropy));

    const auto linear_clamped = platform::gfx::ResolveSamplerAnisotropy(true, true, 64.0F);
    CHECK(linear_clamped.enabled);
    CHECK(linear_clamped.max_anisotropy == doctest::Approx(platform::gfx::kMaxAnisotropyLimit));

    const auto linear_low = platform::gfx::ResolveSamplerAnisotropy(true, true, 1.0F);
    CHECK(!linear_low.enabled);
    CHECK(linear_low.max_anisotropy == doctest::Approx(1.0F));

    const auto linear_nan = platform::gfx::ResolveSamplerAnisotropy(
        true, true, std::numeric_limits<float>::quiet_NaN());
    CHECK(!linear_nan.enabled);
    CHECK(linear_nan.max_anisotropy == doctest::Approx(1.0F));
}

} // namespace
