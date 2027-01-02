#include "../test_util.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/psyq/libcd.h"
#include "compat/psx/spu/audio.h"
#include "compat/psx/spu/spu.h"
#include "engine/assets/asset_cache.h"
#include "engine/assets/asset_source.h"
#include "engine/assets/perf_loading.h"
#include "engine/core/feature_flags.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/features/registry.h"
#include "engine/io/worker.h"
#include "engine/media/image_decode.h"
#include "engine/media/texture_decode_cache.h"
#include "engine/platform/window/frame_pacer.h"
#include "engine/platform/window/host.h"
#include "engine/rewind/rewind.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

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
#include <utility>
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
    runtime::RewindSystem rewind_feature;
    rewind_feature.SetAllowAsyncCompress(false);
    settings.rewind_enabled = true;
    settings.async_rewind = true;
    rewind_feature.OnSettings(settings);
    if constexpr (core::kSaveStatesEnabled)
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
    if constexpr (core::kSaveStatesEnabled)
    {
        CHECK(enhanced.async_rewind);
    }

    runtime::Settings vanilla_settings = settings;
    runtime::ApplyVanillaSettings(vanilla_settings);
    CHECK(!vanilla_settings.loading_turbo);
    CHECK(!vanilla_settings.asset_cache);
    CHECK(!vanilla_settings.async_texture_decode);
    if constexpr (core::kSaveStatesEnabled)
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

    const auto bypass = ctrl.Plan(false, true, false);
    CHECK(!bypass.active);
    CHECK(bypass.batch_vblanks == 1U);

    unsigned remaining = kTotalLoadVBlanks;
    unsigned host_ticks = 0U;
    while (remaining > 0U)
    {
        const auto plan = ctrl.Plan(true, true, false);
        CHECK(plan.active);
        CHECK(plan.batch_vblanks == kBatch);
        remaining = remaining > plan.batch_vblanks ? remaining - plan.batch_vblanks : 0U;
        ++host_ticks;
    }
    CHECK(host_ticks == 10U);
    CHECK(ctrl.Stats().turbo_ticks == 10U);
    CHECK(ctrl.Stats().turbo_vblanks == kTotalLoadVBlanks);

    const auto done = ctrl.Plan(true, false, false);
    CHECK(!done.active);
}

TEST_CASE("perf_loading: turbo defaults and immediate exit")
{
    CHECK(platform::PacedLoop::kMaxBatchVBlanks == 64U);
    CHECK(runtime::LoadingTurboController::kDefaultBatchVBlanks == 128U);

    runtime::LoadingTurboController ctrl;
    const auto enter = ctrl.Plan(true, true, false);
    CHECK(enter.active);
    CHECK(enter.batch_vblanks == 128U);

    const auto exit = ctrl.Plan(true, false, false);
    CHECK(!exit.active);
    CHECK(exit.batch_vblanks == 1U);

    runtime::Settings preset{};
    runtime::ApplyGameplayPreset(preset, static_cast<int>(runtime::GameplayPreset::Off));
    CHECK(!preset.loading_turbo);
    for (const auto p : {runtime::GameplayPreset::Balanced, runtime::GameplayPreset::Dynamic,
                         runtime::GameplayPreset::Challenge, runtime::GameplayPreset::Overdrive})
    {
        runtime::ApplyGameplayPreset(preset, static_cast<int>(p));
        CHECK(preset.loading_turbo);
    }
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

    CHECK(vfs_cache->Stats().prefetch_completed == 1U);
    CHECK(vfs_cache->Stats().entry_count == 1U);

    const auto loaded = vfs->ReadAll("emi/bin/0");
    CHECK(loaded.has_value());
    if (loaded)
    {
        CHECK(loaded->size() == 10U);
    }
    CHECK(vfs_cache->Stats().hits >= 1U);

    const TempDirGuard overrides("asset_override");
    std::filesystem::create_directories(overrides.path / "emi" / "bin");
    std::ofstream(overrides.path / "emi" / "bin" / "0") << "new";
    CHECK(vfs->Mount(overrides.path));
    CHECK((vfs->ReadAll("emi/bin/0") == std::vector<std::uint8_t>{'n', 'e', 'w'}));

    vfs_cache->SetEnabled(false);
    CHECK(vfs_cache->Stats().entry_count == 0U);
    vfs_cache->SetEnabled(true);
    std::atomic<bool> release{false};
    CHECK(worker.EnqueueTask([&release] { release.wait(false); }));
    CHECK(vfs_cache->PrefetchAsset("emi/bin/0", vfs, worker));
    vfs_cache->SetEnabled(false);
    CHECK(vfs_cache->Stats().in_flight_count == 0U);
    vfs_cache->SetEnabled(true);
    release.store(true);
    release.notify_one();
    worker.Shutdown();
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
    // Under SIEVE eviction, hot tex_red (hit above) survives the cold scan while unvisited tex_2
    // is evicted.
    CHECK(cache->TryGet("tex_2") == nullptr);
    CHECK(cache->TryGet("tex_red") != nullptr);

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

    core::jobs::TaskPool pool(4U, 64U);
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

TEST_CASE("perf_loading: texture publication follows the mounted generation")
{
    if (platform::media::ActiveImageDecoderBackend() == platform::media::ImageDecoderBackend::None)
    {
        return;
    }
    auto cache = std::make_shared<platform::media::TextureDecodeCache>();
    core::jobs::TaskPool pool(1U, 16U);
    std::atomic_bool release{false};
    std::atomic_uint published{0U};
    std::atomic_uint failed{0U};
    const auto notify = [&](bool ready) { ++(ready ? published : failed); };
    const auto image = [&]
    {
        release.wait(false);
        return std::vector<std::uint8_t>(kRedPixelPNG.begin(), kRedPixelPNG.end());
    };
    const auto request =
        [&](std::string key, platform::media::TextureDecodeCache::EncodedLoaderFn load)
    {
        return cache->RequestAsyncDecode(std::move(key), std::move(load), pool, {},
                                         core::jobs::TaskPriority::Normal, notify);
    };
    CHECK(request("old", image));
    CHECK(!request("old", image));
    cache->Clear();
    CHECK(failed == 2U);

    // The old load will complete before the new job with the same name.
    CHECK(request("old", [] { return std::vector<std::uint8_t>{}; }));
    CHECK(request("current", image));
    CHECK(!request("current", image));
    release.store(true);
    release.notify_all();
    pool.Shutdown();

    CHECK(published == 2U);
    CHECK(failed == 3U);
    CHECK(cache->TryGet("old") == nullptr);
    CHECK(cache->TryGet("current") != nullptr);
    CHECK(!request("old", image));
    CHECK(failed == 4U);
    CHECK(cache->Stats().async_enqueued == 3U);
}

TEST_CASE("perf_loading: async rewind compression parity")
{
    constexpr std::size_t kStateSize = 32UZ * 1024UZ;
    constexpr std::size_t kFrames = 24U;
    constexpr std::size_t kKeyframeInterval = 8U;
    constexpr std::size_t kBudgetBytes = 4UZ * 1024UZ * 1024UZ;

    runtime::RewindBuffer sync_buf(runtime::RewindConfig{
        .max_memory_bytes = kBudgetBytes,
        .keyframe_interval = kKeyframeInterval,
        .async_compress = false,
    });
    runtime::RewindBuffer async_buf(runtime::RewindConfig{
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

TEST_CASE("perf_loading: turbo wall-clock batch budget stays responsive")
{
    CHECK(runtime::kTurboMaxBatchMs == 10);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!runtime::ShouldBreakTurboBatch(0U, 8U, t0, t0 + std::chrono::milliseconds(9)));
    CHECK(runtime::ShouldBreakTurboBatch(0U, 8U, t0, t0 + std::chrono::milliseconds(10)));
    CHECK(runtime::ShouldBreakTurboBatch(6U, 8U, t0, t0 + std::chrono::milliseconds(25)));
    CHECK(!runtime::ShouldBreakTurboBatch(7U, 8U, t0, t0 + std::chrono::milliseconds(25)));
    CHECK(!runtime::ShouldBreakTurboBatch(0U, 8U, t0, t0 + std::chrono::milliseconds(500), 0));
}

TEST_CASE("perf_loading: lock-free async SPU worker bit-exact parity")
{
    constexpr int kVBlanks = 64;
    constexpr int kDuckStart = 8;
    constexpr int kSwitchToSfx = 20;
    std::array<std::uint8_t, 16> adpcm{};
    adpcm.fill(0x5AU);
    adpcm[0] = 0x03U;
    adpcm[1] = 0x03U;

    using Blocks = std::array<std::vector<std::int16_t>, kVBlanks>;
    int callbacks = 0;
    auto run_sequence = [&](bool async_mode)
    {
        auto console = std::make_unique<psx::Console>();
        console->Init();
        psx::Console* const prev = psx::SetActiveConsole(console.get());
        psx::InitSPU();
        psx::ResetAudioClock();
        console->spu.MemWrite(0x1000U, adpcm.data(), adpcm.size());
        console->spu.WriteReg(0x00U, 0x3FFFU);
        console->spu.WriteReg(0x02U, 0x3FFFU);
        console->spu.WriteReg(0x04U, 0x1000U);
        console->spu.WriteReg(0x06U, static_cast<std::uint16_t>(0x1000U >> 3U));
        console->spu.WriteReg(0x08U, 0x00FFU);
        console->spu.WriteReg(0x0AU, 0x0000U);
        console->spu.WriteReg(0x0EU, static_cast<std::uint16_t>(0x1000U >> 3U));
        console->spu.MarkNextKeyOnMusic(0U);
        console->spu.WriteReg(0x188U, 1U);
        console->spu.WriteReg(0x0CU, 0x7FFFU);

        Blocks blocks;
        const auto on_ready = +[](std::span<const std::int16_t>, double, void* user)
        { ++(*static_cast<int*>(user)); };

        for (int v = 0; v < kVBlanks; ++v)
        {
            auto& buf = blocks[static_cast<std::size_t>(v)];
            if (v == kSwitchToSfx)
            {
                psx::DrainSPUWorker();
                console->spu.SetMusicVoiceMask(0U);
                console->spu.WriteReg(0x04U, 0x1400U);
            }
            psx::SetAudioMusicDuckGain(v >= kDuckStart ? 0.0F : 1.0F);
            if (async_mode)
            {
                psx::PumpAudioVBlankAsync(buf, on_ready, &callbacks, 1.0);
                // A later feedback change cannot alter the block already submitted.
                psx::SetAudioMusicDuckGain(1.0F);
            }
            else
            {
                psx::PumpAudioVBlank(buf);
            }
        }
        psx::ResetAudioClock();
        psx::SetActiveConsole(prev);
        return blocks;
    };

    const auto sync_pcm = run_sequence(false);
    const auto async_pcm = run_sequence(true);
    const auto audible = [](std::int16_t sample) { return sample != 0; };
    CHECK(callbacks == kVBlanks);
    CHECK(std::ranges::any_of(sync_pcm[kDuckStart - 1], audible));
    CHECK_FALSE(sync_pcm[kDuckStart + 1].empty());
    CHECK(std::ranges::none_of(sync_pcm[kDuckStart + 1], audible));
    CHECK(std::ranges::any_of(sync_pcm[kSwitchToSfx], audible));
    CHECK(async_pcm == sync_pcm);
}

} // namespace
