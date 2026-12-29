#include "../test_util.h"
#include "engine/assets/asset_cache.h"
#include "engine/core/fs/fs.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/io/worker.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <system_error>
#include <thread>
#include <vector>

namespace runtime::test
{
namespace
{
namespace fs = std::filesystem;

TEST_CASE("disk_worker: atomic write and flush")
{
    const fs::path dir = test_util::MakeTempDir("bof3-disk-worker");
    DiskWorker worker;
    worker.Start();
    CHECK(worker.IsRunning());

    const fs::path target = dir / "card1.mcr";
    const std::vector<std::uint8_t> first = {1U, 2U, 3U, 4U};
    const std::vector<std::uint8_t> latest = {9U, 8U, 7U, 6U, 5U};
    CHECK(worker.EnqueueAtomicWrite(target, first));
    CHECK(worker.EnqueueAtomicWrite(target, latest));
    worker.Flush();

    const auto read_back = core::fs::ReadFileBytes(target);
    CHECK(read_back.has_value());
    if (read_back)
    {
        CHECK(*read_back == latest);
    }

    std::atomic<bool> ran_off_main{false};
    const std::thread::id main_id = std::this_thread::get_id();
    CHECK(worker.EnqueueTask([&]() { ran_off_main.store(std::this_thread::get_id() != main_id); }));
    worker.Shutdown();
    CHECK_FALSE(worker.IsRunning());
    CHECK(ran_off_main.load());

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("disk_worker: watched file change")
{
    const fs::path dir = test_util::MakeTempDir("bof3-disk-worker");
    const fs::path cfg = dir / "bof3.toml";
    CHECK(core::fs::WriteFileAtomic(cfg, std::vector<std::uint8_t>{'a', '\n'}));

    DiskWorker worker;
    worker.Start();
    // Wait until the worker is parked idle with no watch path so WatchFile must wake it.
    CHECK(worker.EnqueueTask([]() {}));
    worker.Flush();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    worker.WatchFile(cfg);
    CHECK_FALSE(worker.ConsumeWatchedFileChanged());

    // Advance mtime explicitly so coarse filesystem timestamps always register a change.
    std::error_code ec;
    const auto old_time = fs::last_write_time(cfg, ec);
    CHECK_FALSE(static_cast<bool>(ec));
    fs::last_write_time(cfg, old_time + std::chrono::seconds(2), ec);
    CHECK_FALSE(static_cast<bool>(ec));

    bool detected = false;
    // Allow generous headroom over the 500 ms poll interval on contended CI runners; exits on first
    // hit.
    for (int i = 0; i < 100 && !detected; ++i)
    {
        if (worker.ConsumeWatchedFileChanged())
        {
            detected = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(detected);
    CHECK_FALSE(worker.ConsumeWatchedFileChanged());
    worker.Shutdown();

    fs::remove_all(dir, ec);
}

TEST_CASE("task_pool: SharedTaskPool and DrainSharedTaskPool reuse cleanly")
{
    core::jobs::TaskPool& pool = core::jobs::SharedTaskPool();
    CHECK(&pool == &core::jobs::SharedTaskPool());
    const core::jobs::TaskPoolStats initial = pool.Stats();
    CHECK(initial.workers >= 1U);
    CHECK(initial.workers <= 8U);

    std::atomic<int> sum{0};
    for (int i = 1; i <= 16; ++i)
    {
        CHECK(pool.Submit([&sum, i] { sum.fetch_add(i, std::memory_order_relaxed); }));
    }
    core::jobs::DrainSharedTaskPool();
    CHECK(sum.load(std::memory_order_acquire) == 136);
    CHECK_FALSE(pool.IsShutdown());

    // Pool stays usable after draining and supports BoundedByteLruCache prefetch.
    auto cache = std::make_shared<BoundedByteLruCache>();
    CHECK(cache->Prefetch(
        "shared/prefetch.bin", []() -> std::optional<std::vector<std::uint8_t>>
        { return std::vector<std::uint8_t>{0x11U, 0x22U, 0x33U}; }, pool));
    core::jobs::DrainSharedTaskPool();
    const auto hit = cache->Get("shared/prefetch.bin");
    CHECK(hit != nullptr);
    if (hit)
    {
        CHECK(hit->size() == 3U);
    }
}

TEST_CASE("disk_worker: re-entrant Flush and Shutdown from worker task do not deadlock")
{
    DiskWorker worker;
    worker.Start();
    std::atomic<bool> finished{false};
    CHECK(worker.EnqueueTask(
        [&]()
        {
            worker.Flush();
            worker.Shutdown();
            finished.store(true, std::memory_order_release);
        }));
    // Wait with bounded timeout instead of risking hanging the test suite.
    for (int i = 0; i < 200 && !finished.load(std::memory_order_acquire); ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(finished.load(std::memory_order_acquire));
    worker.Shutdown();
}
} // namespace
} // namespace engine::test
