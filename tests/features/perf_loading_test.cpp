#include "console/cdrom/cd.h"
#include "console/psyq/libcd.h"

#include "../test_util.h"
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

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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

int g_failures = 0;

void Check(bool ok, const char* expr, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "perf_loading_test:%d: FAIL: %s\n", line, expr);
        ++g_failures;
    }
}

#define BOF3_TEST_CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

// Valid 1x1 opaque red RGBA PNG.
constexpr auto kRedPixelPng = std::to_array<std::uint8_t>({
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

void AssertAllPerfTogglesOff(const engine::Options& opt, const engine::Settings& settings)
{
    const auto pol = engine::PerfRuntimePolicy::Resolve(opt, settings);
    BOF3_TEST_CHECK(!pol.loading_turbo);
    BOF3_TEST_CHECK(!pol.asset_cache);
    BOF3_TEST_CHECK(!pol.async_texture_decode);
    BOF3_TEST_CHECK(!pol.async_rewind);
}

void CheckRewindFeaturePolicy(engine::Settings settings)
{
    engine::CRewindFeature rewind_feature;
    rewind_feature.SetAllowAsyncCompress(false);
    settings.rewind_enabled = true;
    settings.async_rewind = true;
    rewind_feature.OnSettings(settings);
    if constexpr (engine::kSaveStatesEnabled)
    {
        BOF3_TEST_CHECK(rewind_feature.Buffer() != nullptr);
        BOF3_TEST_CHECK(!rewind_feature.Buffer()->AsyncCompressEnabled());
    }
    else
    {
        BOF3_TEST_CHECK(rewind_feature.Buffer() == nullptr);
    }
}

void TestPerfRuntimePolicyVanillaAndReplayBypass()
{
    const engine::Options options{};
    engine::Settings settings{};
    const auto enhanced = engine::PerfRuntimePolicy::Resolve(options, settings);
    BOF3_TEST_CHECK(enhanced.loading_turbo);
    BOF3_TEST_CHECK(enhanced.asset_cache);
    BOF3_TEST_CHECK(enhanced.async_texture_decode);
    if constexpr (engine::kSaveStatesEnabled)
    {
        BOF3_TEST_CHECK(enhanced.async_rewind);
    }

    engine::Settings vanilla_settings = settings;
    engine::ApplyVanillaSettings(vanilla_settings);
    BOF3_TEST_CHECK(!vanilla_settings.loading_turbo);
    BOF3_TEST_CHECK(!vanilla_settings.asset_cache);
    BOF3_TEST_CHECK(!vanilla_settings.async_texture_decode);
    if constexpr (engine::kSaveStatesEnabled)
    {
        BOF3_TEST_CHECK(!vanilla_settings.async_rewind);
    }

    engine::Options opt{};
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

void TestLoadingTurboControllerSpeedupAndBypass()
{
    constexpr unsigned kBatch = 16U;
    constexpr unsigned kTotalLoadVBlanks = 160U;
    engine::LoadingTurboController ctrl(kBatch);
    const auto t0 = std::chrono::steady_clock::now();

    const auto bypass = ctrl.Plan(false, true, false, t0);
    BOF3_TEST_CHECK(!bypass.active);
    BOF3_TEST_CHECK(!bypass.skip_present);
    BOF3_TEST_CHECK(bypass.batch_vblanks == 1U);

    unsigned remaining = kTotalLoadVBlanks;
    unsigned host_ticks = 0U;
    unsigned presents = 0U;
    auto now = t0;
    while (remaining > 0U)
    {
        const auto plan = ctrl.Plan(true, true, false, now);
        BOF3_TEST_CHECK(plan.active && plan.batch_vblanks == kBatch);
        remaining = remaining > plan.batch_vblanks ? remaining - plan.batch_vblanks : 0U;
        ++host_ticks;
        presents += plan.skip_present ? 0U : 1U;
        now += std::chrono::milliseconds(1);
    }
    BOF3_TEST_CHECK(host_ticks == 10U && presents == 1U && ctrl.Stats().skipped_presents == 9U);

    now += std::chrono::milliseconds(engine::LoadingTurboController::kHeartbeatIntervalMs);
    const auto heartbeat = ctrl.Plan(true, true, false, now);
    BOF3_TEST_CHECK(heartbeat.active && !heartbeat.skip_present);

    const auto done = ctrl.Plan(true, false, false, now);
    BOF3_TEST_CHECK(!done.active && !done.skip_present);
}

void TestCdDriveDataLoadingExcludesRealtimeStreams()
{
    psx::CdDrive drive;
    drive.Reset();
    BOF3_TEST_CHECK(!drive.IsDataLoading());

    std::uint8_t mode_data = CdlModeSpeed;
    (void)drive.ExecuteCommand(CdlSetmode, &mode_data, nullptr);
    (void)drive.ExecuteCommand(CdlReadN, nullptr, nullptr);
    BOF3_TEST_CHECK(drive.IsReading());
    BOF3_TEST_CHECK(drive.IsDataLoading());

    auto mode_rt = static_cast<std::uint8_t>(CdlModeSpeed | CdlModeRT);
    (void)drive.ExecuteCommand(CdlSetmode, &mode_rt, nullptr);
    BOF3_TEST_CHECK(drive.IsReading());
    BOF3_TEST_CHECK(!drive.IsDataLoading());
}

void TestBoundedByteLruEvictionAndLz77Cache()
{
    constexpr std::size_t kEntrySize = 1024U;
    constexpr std::size_t kBudgetBytes = 2048U;
    auto cache = std::make_shared<engine::BoundedByteLruCache>(
        engine::AssetCacheConfig{.max_bytes = kBudgetBytes, .max_entries = 4U});

    (void)cache->Put("a", std::vector<std::uint8_t>(kEntrySize, 1U));
    (void)cache->Put("b", std::vector<std::uint8_t>(kEntrySize, 2U));
    BOF3_TEST_CHECK(cache->Get("a") != nullptr);
    (void)cache->Put("c", std::vector<std::uint8_t>(kEntrySize, 3U));

    BOF3_TEST_CHECK(cache->Get("a") != nullptr);
    BOF3_TEST_CHECK(cache->Get("c") != nullptr);
    BOF3_TEST_CHECK(cache->Get("b") == nullptr);
    BOF3_TEST_CHECK(cache->Stats().bytes_used <= kBudgetBytes);
    BOF3_TEST_CHECK(cache->Stats().evictions == 1U);

    std::atomic<int> decompress_calls{0};
    const std::array<std::uint8_t, 8> compressed{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    const auto decompressor = [&](std::span<const std::uint8_t> in)
    {
        ++decompress_calls;
        return std::vector<std::uint8_t>(in.begin(), in.end());
    };
    const auto first = cache->DecompressLz77Cached("emi:field01:0", compressed, decompressor);
    const auto second = cache->DecompressLz77Cached("emi:field01:0", compressed, decompressor);
    BOF3_TEST_CHECK(first != nullptr && second != nullptr);
    BOF3_TEST_CHECK(decompress_calls.load() == 1);
    BOF3_TEST_CHECK(*first == *second);
}

void TestAssetSourceDiskWorkerPrefetch()
{
    const TempDirGuard tmp("asset_cache");
    std::filesystem::create_directories(tmp.path / "emi" / "bin");
    const auto file_path = tmp.path / "emi" / "bin" / "0";
    {
        std::ofstream out(file_path, std::ios::binary);
        out.write("HELLOWORLD", 10);
    }
    auto vfs = std::make_shared<engine::AssetSource>();
    BOF3_TEST_CHECK(vfs->Mount(tmp.path));
    auto vfs_cache = std::make_shared<engine::BoundedByteLruCache>();
    vfs->SetCache(vfs_cache);

    engine::DiskWorker worker;
    worker.Start();
    BOF3_TEST_CHECK(vfs_cache->PrefetchAsset("emi/bin/0", vfs, worker));
    worker.Flush();
    worker.Shutdown();

    BOF3_TEST_CHECK(vfs_cache->Stats().prefetch_completed == 1U);
    BOF3_TEST_CHECK(vfs_cache->Stats().entry_count == 1U);

    const auto loaded = vfs->ReadAll("emi/bin/0");
    BOF3_TEST_CHECK(loaded.has_value() && loaded->size() == 10U);
    BOF3_TEST_CHECK(vfs_cache->Stats().hits >= 1U);

    vfs_cache->SetEnabled(false);
    BOF3_TEST_CHECK(vfs_cache->Stats().entry_count == 0U);
    BOF3_TEST_CHECK(vfs_cache->Get("emi/bin/0") == nullptr);
}

void TestTextureDecodeCacheAsyncAndBoundedLru()
{
    if (engine::media::ActiveImageDecoderBackend() == engine::media::ImageDecoderBackend::None)
    {
        return;
    }
    constexpr std::size_t kSmallBudget = 8U;
    auto cache = std::make_shared<engine::media::TextureDecodeCache>(
        engine::media::TextureDecodeCacheConfig{.max_bytes = kSmallBudget, .max_entries = 4U});

    engine::DiskWorker worker;
    worker.Start();
    const bool queued = cache->RequestAsyncDecode(
        "tex_red", []()
        { return std::vector<std::uint8_t>(kRedPixelPng.begin(), kRedPixelPng.end()); }, worker);
    BOF3_TEST_CHECK(queued);
    worker.Flush();
    worker.Shutdown();

    const auto img = cache->TryGet("tex_red");
    BOF3_TEST_CHECK(img != nullptr && img->width == 1 && img->height == 1);
    BOF3_TEST_CHECK(img->rgba.size() == 4U && img->rgba[0] == 255U && img->rgba[1] == 0U &&
                    img->rgba[2] == 0U && img->rgba[3] == 255U);
    BOF3_TEST_CHECK(cache->Stats().async_completed == 1U && cache->Stats().hits == 1U);

    (void)cache->DecodeOrGet("tex_2", kRedPixelPng);
    (void)cache->DecodeOrGet("tex_3", kRedPixelPng);
    BOF3_TEST_CHECK(cache->Stats().bytes_used <= kSmallBudget && cache->Stats().evictions >= 1U);
    BOF3_TEST_CHECK(cache->TryGet("tex_red") == nullptr);

    cache->SetEnabled(false);
    BOF3_TEST_CHECK(cache->Stats().entry_count == 0U);
}

void TestAsyncRewindCompressionParityAndSafety()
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
        BOF3_TEST_CHECK(sync_buf.Push(vsync, state) && async_buf.Push(vsync, state));
        async_buf.FlushAsync();
    }

    BOF3_TEST_CHECK(sync_buf.Size() == kFrames && async_buf.Size() == kFrames);
    BOF3_TEST_CHECK(async_buf.GopCount() == sync_buf.GopCount());
    for (std::size_t i = 0U; i < kFrames; ++i)
    {
        std::uint64_t sync_vs = 0U;
        std::uint64_t async_vs = 0U;
        std::vector<std::uint8_t> sync_bytes;
        std::vector<std::uint8_t> async_bytes;
        BOF3_TEST_CHECK(sync_buf.PeekAt(i, sync_vs, sync_bytes));
        BOF3_TEST_CHECK(async_buf.PeekAt(i, async_vs, async_bytes));
        BOF3_TEST_CHECK(sync_vs == async_vs && sync_bytes == async_bytes);
    }

    async_buf.SetAsyncCompress(false);
    BOF3_TEST_CHECK(!async_buf.AsyncCompressEnabled());
    async_buf.Clear();
    BOF3_TEST_CHECK(async_buf.Size() == 0U);
}

void TestSystemRamAwareLruCacheCaps()
{
    constexpr std::size_t kMiB = 1024UZ * 1024UZ;

    const auto rpi_1g = engine::AssetCacheConfig::ForSystemRamMiB(1024);
    const auto rpi_2g = engine::AssetCacheConfig::ForSystemRamMiB(2048);
    const auto mid_4g = engine::AssetCacheConfig::ForSystemRamMiB(4096);
    const auto desk_16g = engine::AssetCacheConfig::ForSystemRamMiB(16384);
    const auto unknown_asset = engine::AssetCacheConfig::ForSystemRamMiB(0);
    BOF3_TEST_CHECK(rpi_1g.max_bytes == 4UZ * kMiB && rpi_1g.max_entries == 64UZ);
    BOF3_TEST_CHECK(rpi_2g.max_bytes == 8UZ * kMiB && rpi_2g.max_entries == 128UZ);
    BOF3_TEST_CHECK(mid_4g.max_bytes == 16UZ * kMiB && mid_4g.max_entries == 256UZ);
    BOF3_TEST_CHECK(desk_16g.max_bytes == 32UZ * kMiB && desk_16g.max_entries == 512UZ);
    BOF3_TEST_CHECK(unknown_asset.max_bytes == engine::AssetCacheConfig::kDefaultMaxBytes);

    const auto tex_1g = engine::media::TextureDecodeCacheConfig::ForSystemRamMiB(1024);
    const auto tex_2g = engine::media::TextureDecodeCacheConfig::ForSystemRamMiB(2048);
    const auto tex_4g = engine::media::TextureDecodeCacheConfig::ForSystemRamMiB(4096);
    const auto tex_16g = engine::media::TextureDecodeCacheConfig::ForSystemRamMiB(16384);
    const auto unknown_tex = engine::media::TextureDecodeCacheConfig::ForSystemRamMiB(-1);
    BOF3_TEST_CHECK(tex_1g.max_bytes == 8UZ * kMiB && tex_1g.max_entries == 64UZ);
    BOF3_TEST_CHECK(tex_2g.max_bytes == 16UZ * kMiB && tex_2g.max_entries == 128UZ);
    BOF3_TEST_CHECK(tex_4g.max_bytes == 32UZ * kMiB && tex_4g.max_entries == 256UZ);
    BOF3_TEST_CHECK(tex_16g.max_bytes == 64UZ * kMiB && tex_16g.max_entries == 512UZ);
    BOF3_TEST_CHECK(unknown_tex.max_bytes ==
                    engine::media::TextureDecodeCacheConfig::kDefaultMaxBytes);
}

} // namespace

int main()
{
    TestPerfRuntimePolicyVanillaAndReplayBypass();
    TestLoadingTurboControllerSpeedupAndBypass();
    TestCdDriveDataLoadingExcludesRealtimeStreams();
    TestBoundedByteLruEvictionAndLz77Cache();
    TestAssetSourceDiskWorkerPrefetch();
    TestTextureDecodeCacheAsyncAndBoundedLru();
    TestAsyncRewindCompressionParityAndSafety();
    TestSystemRamAwareLruCacheCaps();
    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("perf_loading_test: all checks passed\n");
    return 0;
}
