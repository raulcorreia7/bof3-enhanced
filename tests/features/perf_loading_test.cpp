#include "console/cdrom/cd.h"
#include "console/psyq/libcd.h"

#include "../test_util.h"
#include "base/task_pool.h"
#include "engine/asset_cache.h"
#include "engine/asset_source.h"
#include "engine/feature_flags.h"
#include "engine/media/image_decode.h"
#include "engine/media/texture_decode_cache.h"
#include "engine/perf_loading.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "engine/worker.h"
#include "features/registry.h"
#include "features/rewind/rewind.h"
#include "platform/window/host.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{

// Valid 1x1 opaque red RGBA PNG.
constexpr auto kRedPixelPNG = std::to_array<std::uint8_t>({
    0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU, 0x00U, 0x00U, 0x00U, 0x0DU,
    0x49U, 0x48U, 0x44U, 0x52U, 0x00U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U, 0x01U,
    0x08U, 0x02U, 0x00U, 0x00U, 0x00U, 0x90U, 0x77U, 0x53U, 0xDEU, 0x00U, 0x00U, 0x00U,
    0x0CU, 0x49U, 0x44U, 0x41U, 0x54U, 0x08U, 0xD7U, 0x63U, 0xF8U, 0xCFU, 0xC0U, 0x00U,
    0x00U, 0x03U, 0x01U, 0x01U, 0x00U, 0x18U, 0xDDU, 0x8DU, 0xB0U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x49U, 0x45U, 0x4EU, 0x44U, 0xAEU, 0x42U, 0x60U, 0x82U,
});

struct TempDirGuard
{
    std::filesystem::path path;

    explicit TempDirGuard(std::string_view tag) : path(test_util::MakeTempDir(tag)) {}

    ~TempDirGuard()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;
};

void AssertAllPerfTogglesOff(const runtime::Options& opt, const runtime::Settings& settings)
{
    const auto pol = runtime::PerfRuntimePolicy::Resolve(opt, settings);
    CHECK(!pol.loading_turbo);
    CHECK(!pol.asset_cache);
    CHECK(!pol.async_texture_decode);
    CHECK(!pol.async_rewind);
}

void CheckRewindFeaturePolicy(runtime::Settings settings)
{
    runtime::CRewindFeature rewind_feature;
    rewind_feature.SetAllowAsyncCompress(false);
    settings.rewind_enabled = true;
    settings.async_rewind = true;
    rewind_feature.OnSettings(settings);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(rewind_feature.Buffer() != nullptr);
        CHECK(!rewind_feature.Buffer()->AsyncCompressEnabled());
    }
    else
    {
        CHECK(rewind_feature.Buffer() == nullptr);
    }
}

TEST_CASE("perf_loading: runtime policy vanilla and replay bypass")
{
    const runtime::Options options{};
    runtime::Settings settings{};
    const auto enhanced = runtime::PerfRuntimePolicy::Resolve(options, settings);
    CHECK(!enhanced.loading_turbo);
    CHECK(enhanced.asset_cache);
    settings.loading_turbo = false;
    CHECK(!runtime::PerfRuntimePolicy::Resolve(options, settings).loading_turbo);
    settings.loading_turbo = true;
    CHECK(runtime::PerfRuntimePolicy::Resolve(options, settings).loading_turbo);
    CHECK(enhanced.async_texture_decode);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(enhanced.async_rewind);
    }

    runtime::Settings vanilla_settings = settings;
    runtime::ApplyVanillaSettings(vanilla_settings);
    CHECK(!vanilla_settings.loading_turbo);
    CHECK(!vanilla_settings.asset_cache);
    CHECK(!vanilla_settings.async_texture_decode);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(!vanilla_settings.async_rewind);
    }

    runtime::Options opt{};
    opt.vanilla = true;
    AssertAllPerfTogglesOff(opt, settings);
    opt = {};
    opt.input_script = "route.txt";
    AssertAllPerfTogglesOff(opt, settings);
    opt = {};
    opt.record_input = "record.txt";
    AssertAllPerfTogglesOff(opt, settings);
    opt = {};
    opt.soak_seed = 42U;
    AssertAllPerfTogglesOff(opt, settings);
    opt = {};
    opt.digest_log = "digest.log";
    AssertAllPerfTogglesOff(opt, settings);
    opt = {};
    opt.headless = true;
    AssertAllPerfTogglesOff(opt, settings);

    CheckRewindFeaturePolicy(settings);
}

TEST_CASE("perf_loading: loading turbo controller")
{
    constexpr unsigned kBatch = 16U;
    constexpr unsigned kTotalLoadVBlanks = 160U;
    runtime::LoadingTurboController ctrl(kBatch);
    const auto t0 = std::chrono::steady_clock::now();

    const auto bypass = ctrl.Plan(false, true, false, t0);
    CHECK(!bypass.active);
    CHECK(!bypass.skip_present);
    CHECK(bypass.batch_vblanks == 1U);

    unsigned remaining = kTotalLoadVBlanks;
    unsigned host_ticks = 0U;
    unsigned presents = 0U;
    auto now = t0;
    while (remaining > 0U)
    {
        const auto plan = ctrl.Plan(true, true, false, now);
        CHECK(plan.active);
        CHECK(plan.batch_vblanks == kBatch);
        remaining = remaining > plan.batch_vblanks ? remaining - plan.batch_vblanks : 0U;
        ++host_ticks;
        presents += plan.skip_present ? 0U : 1U;
        now += std::chrono::milliseconds(1);
    }
    CHECK(host_ticks == 10U);
    CHECK(presents == 1U);
    CHECK(ctrl.Stats().skipped_presents == 9U);

    now += std::chrono::milliseconds(runtime::LoadingTurboController::kHeartbeatIntervalMs);
    const auto heartbeat = ctrl.Plan(true, true, false, now);
    CHECK(heartbeat.active);
    CHECK(!heartbeat.skip_present);

    const auto done = ctrl.Plan(true, false, false, now);
    CHECK(!done.active);
    CHECK(!done.skip_present);
}

TEST_CASE("perf_loading: turbo defaults and immediate exit")
{
    CHECK(platform::PacedLoop::kMaxBatchVBlanks == 64U);
    CHECK(runtime::LoadingTurboController::kDefaultBatchVBlanks == 128U);
    CHECK(runtime::LoadingTurboController::kHeartbeatIntervalMs == 32);

    runtime::LoadingTurboController ctrl;
    const auto t0 = std::chrono::steady_clock::now();
    const auto enter = ctrl.Plan(true, true, false, t0);
    CHECK(enter.active);
    CHECK(!enter.skip_present);
    CHECK(enter.batch_vblanks == 128U);

    const auto mid = ctrl.Plan(true, true, false, t0 + std::chrono::milliseconds(16));
    CHECK(mid.active);
    CHECK(mid.skip_present);
    CHECK(mid.batch_vblanks == 128U);

    const auto hb = ctrl.Plan(true, true, false, t0 + std::chrono::milliseconds(32));
    CHECK(hb.active);
    CHECK(!hb.skip_present);

    const auto mid2 = ctrl.Plan(true, true, false, t0 + std::chrono::milliseconds(33));
    CHECK(mid2.active);
    CHECK(mid2.skip_present);

    // Exiting load immediately clears active and skip_present without waiting for heartbeat.
    const auto exit = ctrl.Plan(true, false, false, t0 + std::chrono::milliseconds(34));
    CHECK(!exit.active);
    CHECK(!exit.skip_present);
    CHECK(exit.batch_vblanks == 1U);

    // Re-entering a new load starts with a visible frame immediately.
    const auto reenter = ctrl.Plan(true, true, false, t0 + std::chrono::milliseconds(35));
    CHECK(reenter.active);
    CHECK(!reenter.skip_present);

    runtime::Settings preset{};
    runtime::ApplyGameplayPreset(preset, static_cast<int>(runtime::GameplayPreset::Vanilla));
    CHECK(!preset.loading_turbo);
    for (const auto p : {runtime::GameplayPreset::Modern, runtime::GameplayPreset::Story,
                         runtime::GameplayPreset::FastGrind, runtime::GameplayPreset::Hardcore,
                         runtime::GameplayPreset::Sandbox})
    {
        runtime::ApplyGameplayPreset(preset, static_cast<int>(p));
        CHECK(preset.loading_turbo);
    }
}

TEST_CASE("perf_loading: default 128-vblank batch strictly requires pure blocking load")
{
    CHECK(runtime::LoadingTurboController::kDefaultBatchVBlanks == 128U);
    runtime::LoadingTurboController ctrl;
    const auto t0 = std::chrono::steady_clock::now();

    const auto idle = ctrl.Plan(true, false, false, t0);
    CHECK(!idle.active);
    CHECK(idle.batch_vblanks == 1U);

    const auto active = ctrl.Plan(true, true, false, t0 + std::chrono::milliseconds(1));
    CHECK(active.active);
    CHECK(active.batch_vblanks == 128U);
    CHECK(!active.skip_present);

    const auto exited = ctrl.Plan(true, false, false, t0 + std::chrono::milliseconds(2));
    CHECK(!exited.active);
    CHECK(exited.batch_vblanks == 1U);
    CHECK(!exited.skip_present);
}

TEST_CASE("perf_loading: CD drive data loading")
{
    psx::CdDrive drive;
    drive.Reset();
    CHECK(!drive.IsDataLoading());

    std::uint8_t mode_data = CdlModeSpeed;
    (void)drive.ExecuteCommand(CdlSetmode, &mode_data, nullptr);
    (void)drive.ExecuteCommand(CdlReadN, nullptr, nullptr);
    CHECK(drive.IsReading());
    CHECK(drive.IsDataLoading());

    auto mode_rt = static_cast<std::uint8_t>(CdlModeSpeed | CdlModeRT);
    (void)drive.ExecuteCommand(CdlSetmode, &mode_rt, nullptr);
    CHECK(drive.IsReading());
    CHECK(!drive.IsDataLoading());
}

TEST_CASE("perf_loading: bounded byte LRU and LZ77 cache")
{
    constexpr std::size_t kEntrySize = 1024U;
    constexpr std::size_t kBudgetBytes = 2048U;
    auto cache = std::make_shared<runtime::BoundedByteLruCache>(
        runtime::AssetCacheConfig{.max_bytes = kBudgetBytes, .max_entries = 4U});

    (void)cache->Put("a", std::vector<std::uint8_t>(kEntrySize, 1U));
    (void)cache->Put("b", std::vector<std::uint8_t>(kEntrySize, 2U));
    CHECK(cache->Get("a") != nullptr);
    (void)cache->Put("c", std::vector<std::uint8_t>(kEntrySize, 3U));

    CHECK(cache->Get("a") != nullptr);
    CHECK(cache->Get("c") != nullptr);
    CHECK(cache->Get("b") == nullptr);
    CHECK(cache->Stats().bytes_used <= kBudgetBytes);
    CHECK(cache->Stats().evictions == 1U);

    std::atomic<int> decompress_calls{0};
    const std::array<std::uint8_t, 8> compressed{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    const auto decompressor = [&](std::span<const std::uint8_t> in)
    {
        ++decompress_calls;
        return std::vector<std::uint8_t>(in.begin(), in.end());
    };
    const auto first = cache->DecompressLz77Cached("emi:field01:0", compressed, decompressor);
    const auto second = cache->DecompressLz77Cached("emi:field01:0", compressed, decompressor);
    CHECK(first != nullptr);
    CHECK(second != nullptr);
    CHECK(decompress_calls.load() == 1);
    if (first != nullptr && second != nullptr)
    {
        CHECK(*first == *second);
    }
}

TEST_CASE("perf_loading: asset source disk worker prefetch")
{
    const TempDirGuard tmp("asset_cache");
    std::filesystem::create_directories(tmp.path / "emi" / "bin");
    const auto file_path = tmp.path / "emi" / "bin" / "0";
    {
        std::ofstream out(file_path, std::ios::binary);
        out.write("HELLOWORLD", 10);
    }
    auto vfs = std::make_shared<runtime::AssetSource>();
    CHECK(vfs->Mount(tmp.path));
    auto vfs_cache = std::make_shared<runtime::BoundedByteLruCache>();
    vfs->SetCache(vfs_cache);

    runtime::DiskWorker worker;
    worker.Start();
    CHECK(vfs_cache->PrefetchAsset("emi/bin/0", vfs, worker));
    worker.Flush();
    worker.Shutdown();

    CHECK(vfs_cache->Stats().prefetch_completed == 1U);
    CHECK(vfs_cache->Stats().entry_count == 1U);

    const auto loaded = vfs->ReadAll("emi/bin/0");
    CHECK(loaded.has_value());
    if (loaded)
    {
        CHECK(loaded->size() == 10U);
    }
    CHECK(vfs_cache->Stats().hits >= 1U);

    vfs_cache->SetEnabled(false);
    CHECK(vfs_cache->Stats().entry_count == 0U);
    CHECK(vfs_cache->Get("emi/bin/0") == nullptr);
}

TEST_CASE("perf_loading: texture decode cache")
{
    if (platform::media::ActiveImageDecoderBackend() == platform::media::ImageDecoderBackend::None)
    {
        return;
    }
    constexpr std::size_t kSmallBudget = 8U;
    auto cache = std::make_shared<platform::media::TextureDecodeCache>(
        platform::media::TextureDecodeCacheConfig{.max_bytes = kSmallBudget, .max_entries = 4U});

    runtime::DiskWorker worker;
    worker.Start();
    const bool queued = cache->RequestAsyncDecode(
        "tex_red", []()
        { return std::vector<std::uint8_t>(kRedPixelPNG.begin(), kRedPixelPNG.end()); }, worker);
    CHECK(queued);
    worker.Flush();
    worker.Shutdown();

    const auto img = cache->TryGet("tex_red");
    CHECK(img != nullptr);
    if (img != nullptr)
    {
        CHECK(img->width == 1);
        CHECK(img->height == 1);
        CHECK(img->rgba.size() == 4U);
        CHECK(img->rgba[0] == 255U);
        CHECK(img->rgba[1] == 0U);
        CHECK(img->rgba[2] == 0U);
        CHECK(img->rgba[3] == 255U);
    }
    CHECK(cache->Stats().async_completed == 1U);
    CHECK(cache->Stats().hits == 1U);

    (void)cache->DecodeOrGet("tex_2", kRedPixelPNG);
    (void)cache->DecodeOrGet("tex_3", kRedPixelPNG);
    CHECK(cache->Stats().bytes_used <= kSmallBudget);
    CHECK(cache->Stats().evictions >= 1U);
    CHECK(cache->TryGet("tex_red") == nullptr);

    cache->SetEnabled(false);
    CHECK(cache->Stats().entry_count == 0U);
}

TEST_CASE("perf_loading: texture decode cache parallel task pool")
{
    if (platform::media::ActiveImageDecoderBackend() == platform::media::ImageDecoderBackend::None)
    {
        return;
    }
    constexpr std::size_t kTextureCount = 16U;
    auto cache = std::make_shared<platform::media::TextureDecodeCache>(
        platform::media::TextureDecodeCacheConfig{.max_bytes = 64UZ * 1024UZ, .max_entries = 64U});

    core::TaskPool pool(4U, 64U);
    for (std::size_t i = 0U; i < kTextureCount; ++i)
    {
        const bool queued = cache->RequestAsyncDecode(
            "pool_tex_" + std::to_string(i), []()
            { return std::vector<std::uint8_t>(kRedPixelPNG.begin(), kRedPixelPNG.end()); }, pool);
        CHECK(queued);
    }
    pool.Shutdown();

    CHECK(cache->Stats().async_completed == kTextureCount);
    for (std::size_t i = 0U; i < kTextureCount; ++i)
    {
        const auto img = cache->TryGet("pool_tex_" + std::to_string(i));
        CHECK(img != nullptr);
        if (img != nullptr)
        {
            CHECK(img->width == 1);
            CHECK(img->height == 1);
            CHECK(img->rgba[0] == 255U);
            CHECK(img->rgba[3] == 255U);
        }
    }
}

TEST_CASE("perf_loading: async rewind compression parity")
{
    constexpr std::size_t kStateSize = 32UZ * 1024UZ;
    constexpr std::size_t kFrames = 24U;
    constexpr std::size_t kKeyframeInterval = 8U;
    constexpr std::size_t kBudgetBytes = 4UZ * 1024UZ * 1024UZ;

    core::RewindBuffer sync_buf(core::RewindConfig{
        .max_memory_bytes = kBudgetBytes,
        .keyframe_interval = kKeyframeInterval,
        .async_compress = false,
    });
    core::RewindBuffer async_buf(core::RewindConfig{
        .max_memory_bytes = kBudgetBytes,
        .keyframe_interval = kKeyframeInterval,
        .async_compress = true,
    });

    std::vector<std::uint8_t> state(kStateSize, 0x2AU);
    for (std::size_t i = 0U; i < kFrames; ++i)
    {
        for (std::size_t j = 0U; j < 256U; ++j)
        {
            state[((i * 131U) + j) % kStateSize] =
                static_cast<std::uint8_t>(((i * 17U) + j) & 0xFFU);
        }
        const std::uint64_t vsync = 100U + (i * 30U);
        const bool pushed = sync_buf.Push(vsync, state);
        CHECK(pushed);
        if (pushed)
        {
            CHECK(async_buf.Push(vsync, state));
        }
        async_buf.FlushAsync();
    }

    CHECK(sync_buf.Size() == kFrames);
    CHECK(async_buf.Size() == kFrames);
    CHECK(async_buf.GopCount() == sync_buf.GopCount());
    for (std::size_t i = 0U; i < kFrames; ++i)
    {
        std::uint64_t sync_vs = 0U;
        std::uint64_t async_vs = 0U;
        std::vector<std::uint8_t> sync_bytes;
        std::vector<std::uint8_t> async_bytes;
        CHECK(sync_buf.PeekAt(i, sync_vs, sync_bytes));
        CHECK(async_buf.PeekAt(i, async_vs, async_bytes));
        CHECK(sync_vs == async_vs);
        CHECK(sync_bytes == async_bytes);
    }

    async_buf.SetAsyncCompress(false);
    CHECK(!async_buf.AsyncCompressEnabled());
    async_buf.Clear();
    CHECK(async_buf.Size() == 0U);
}

TEST_CASE("perf_loading: system RAM aware cache caps")
{
    constexpr std::size_t kMiB = 1024UZ * 1024UZ;

    const auto rpi_1g = runtime::AssetCacheConfig::ForSystemRamMiB(1024);
    const auto rpi_2g = runtime::AssetCacheConfig::ForSystemRamMiB(2048);
    const auto mid_4g = runtime::AssetCacheConfig::ForSystemRamMiB(4096);
    const auto desk_16g = runtime::AssetCacheConfig::ForSystemRamMiB(16384);
    const auto unknown_asset = runtime::AssetCacheConfig::ForSystemRamMiB(0);
    CHECK(rpi_1g.max_bytes == 4UZ * kMiB);
    CHECK(rpi_1g.max_entries == 64UZ);
    CHECK(rpi_2g.max_bytes == 8UZ * kMiB);
    CHECK(rpi_2g.max_entries == 128UZ);
    CHECK(mid_4g.max_bytes == 16UZ * kMiB);
    CHECK(mid_4g.max_entries == 256UZ);
    CHECK(desk_16g.max_bytes == 32UZ * kMiB);
    CHECK(desk_16g.max_entries == 512UZ);
    CHECK(unknown_asset.max_bytes == runtime::AssetCacheConfig::kDefaultMaxBytes);

    const auto tex_1g = platform::media::TextureDecodeCacheConfig::ForSystemRamMiB(1024);
    const auto tex_2g = platform::media::TextureDecodeCacheConfig::ForSystemRamMiB(2048);
    const auto tex_4g = platform::media::TextureDecodeCacheConfig::ForSystemRamMiB(4096);
    const auto tex_16g = platform::media::TextureDecodeCacheConfig::ForSystemRamMiB(16384);
    const auto unknown_tex = platform::media::TextureDecodeCacheConfig::ForSystemRamMiB(-1);
    CHECK(tex_1g.max_bytes == 8UZ * kMiB);
    CHECK(tex_1g.max_entries == 64UZ);
    CHECK(tex_2g.max_bytes == 16UZ * kMiB);
    CHECK(tex_2g.max_entries == 128UZ);
    CHECK(tex_4g.max_bytes == 32UZ * kMiB);
    CHECK(tex_4g.max_entries == 256UZ);
    CHECK(tex_16g.max_bytes == 64UZ * kMiB);
    CHECK(tex_16g.max_entries == 512UZ);
    CHECK(unknown_tex.max_bytes == platform::media::TextureDecodeCacheConfig::kDefaultMaxBytes);
}

unsigned SimulateGameplayTurboTicks(runtime::GameplayTurboController& ctrl, bool active,
                                    unsigned vblanks_per_tick, unsigned cadence, unsigned phase,
                                    unsigned ticks, unsigned& out_max_consecutive_frozen)
{
    unsigned host_presents = 0U;
    unsigned consecutive_frozen = 0U;
    unsigned max_frozen = 0U;
    unsigned guest_vsync = 0U;
    for (unsigned t = 0U; t < ticks; ++t)
    {
        const auto plan = ctrl.Plan(active);
        bool any_host_presented = false;
        for (unsigned s = 0U; s < vblanks_per_tick; ++s)
        {
            const bool skip_host = plan.ShouldSkipHostPresent(s, vblanks_per_tick);
            const bool guest_presented = ((guest_vsync + phase) % cadence) == 0U;
            ++guest_vsync;
            if (guest_presented && !skip_host)
            {
                any_host_presented = true;
            }
        }
        ctrl.RecordBatch(plan.active, any_host_presented);
        if (any_host_presented)
        {
            ++host_presents;
            consecutive_frozen = 0U;
        }
        else
        {
            ++consecutive_frozen;
            max_frozen = std::max(max_frozen, consecutive_frozen);
        }
    }
    out_max_consecutive_frozen = max_frozen;
    return host_presents;
}

TEST_CASE("perf_loading: gameplay turbo 60/30/20 fps cadence avoids host freezes")
{
    CHECK(runtime::GameplayTurboController::kRenderTailVBlanks == 2U);
    CHECK(runtime::GameplayTurboController::kMaxBatchMs == 10);

    constexpr unsigned kTicks = 24U;
    for (const unsigned speed : {2U, 3U, 4U, 6U, 8U, 16U})
    {
        // 60 FPS and 30 FPS content never miss a single host frame in any phase.
        for (const unsigned cadence : {1U, 2U})
        {
            for (unsigned phase = 0U; phase < cadence; ++phase)
            {
                runtime::GameplayTurboController ctrl;
                unsigned max_frozen = 0U;
                const unsigned presents = SimulateGameplayTurboTicks(ctrl, true, speed, cadence,
                                                                     phase, kTicks, max_frozen);
                CHECK(presents == kTicks);
                CHECK(max_frozen == 0U);
            }
        }
    }

    // 20 FPS content under 3x/6x never freezes indefinitely: if the trailing 2 VBlanks miss the
    // render VBlank, the very next tick keeps host rendering active across the entire batch.
    for (const unsigned speed : {3U, 6U})
    {
        for (unsigned phase = 0U; phase < 3U; ++phase)
        {
            runtime::GameplayTurboController ctrl;
            unsigned max_frozen = 0U;
            const unsigned presents =
                SimulateGameplayTurboTicks(ctrl, true, speed, 3U, phase, kTicks, max_frozen);
            CHECK(presents >= kTicks / 2U);
            CHECK(max_frozen <= 1U);
        }
    }

    // When a tick presents nothing, force_render_all latches on until a frame renders and clears
    // immediately on Reset() or leaving gameplay turbo.
    runtime::GameplayTurboController ctrl;
    ctrl.RecordBatch(true, false);
    const auto forced = ctrl.Plan(true);
    CHECK(forced.force_render_all);
    for (unsigned s = 0U; s < 8U; ++s)
    {
        CHECK(!forced.ShouldSkipHostPresent(s, 8U));
    }
    ctrl.RecordBatch(false, false);
    CHECK(!ctrl.Plan(true).force_render_all);

    ctrl.RecordBatch(true, false);
    CHECK(ctrl.Plan(true).force_render_all);
    ctrl.Reset();
    CHECK(!ctrl.Plan(true).force_render_all);
}

TEST_CASE("perf_loading: gameplay turbo wall-clock budget and loading turbo preservation")
{
    runtime::GameplayTurboController ctrl;
    const auto t0 = std::chrono::steady_clock::now();

    const auto gameplay = ctrl.Plan(true);
    CHECK(gameplay.active);
    CHECK(gameplay.max_batch_ms == 10);
    CHECK(!gameplay.ShouldBreakBatch(0U, 8U, t0, t0 + std::chrono::milliseconds(9)));
    CHECK(gameplay.ShouldBreakBatch(0U, 8U, t0, t0 + std::chrono::milliseconds(10)));
    CHECK(gameplay.ShouldBreakBatch(6U, 8U, t0, t0 + std::chrono::milliseconds(25)));
    // Never trigger an early break on the final VBlank of the batch.
    CHECK(!gameplay.ShouldBreakBatch(7U, 8U, t0, t0 + std::chrono::milliseconds(25)));

    // LoadingTurbo / inactive gameplay turbo preserves exact skip-until-last semantics and never
    // breaks early by wall-clock budget.
    const auto loading = ctrl.Plan(false);
    CHECK(!loading.active);
    for (unsigned s = 0U; s < 7U; ++s)
    {
        CHECK(loading.ShouldSkipHostPresent(s, 8U));
    }
    CHECK(!loading.ShouldSkipHostPresent(7U, 8U));
    CHECK(!loading.ShouldBreakBatch(0U, 8U, t0, t0 + std::chrono::milliseconds(500)));

    // An early break before any unskipped present latches force_render_all for the next tick.
    ctrl.RecordBatch(gameplay.active, false);
    CHECK(ctrl.Plan(true).force_render_all);
    ctrl.RecordBatch(gameplay.active, true);
    CHECK(!ctrl.Plan(true).force_render_all);
}

} // namespace
