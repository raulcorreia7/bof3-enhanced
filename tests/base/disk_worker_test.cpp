#include "../test_util.h"
#include "base/fs.h"
#include "engine/worker.h"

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

    const auto read_back = core::ReadFileBytes(target);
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
    CHECK(core::WriteFileAtomic(cfg, std::vector<std::uint8_t>{'a', '\n'}));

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
} // namespace
} // namespace engine::test
