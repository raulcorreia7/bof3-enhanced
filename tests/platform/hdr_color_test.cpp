#include "engine/media/textures.h"
#include "platform/video/hdr_color.h"
#include "platform/video/render_overrides.h"

#include <array>
#include <cmath>
#include <doctest.h>

namespace
{
using namespace platform;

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

} // namespace
