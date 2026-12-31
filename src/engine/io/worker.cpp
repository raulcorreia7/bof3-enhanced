#include "engine/io/worker.h"

#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/platform/os/os.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr auto kWatchPollInterval = std::chrono::milliseconds(2000);
}

struct DiskWorker::Impl
{
    struct Job
    {
        std::filesystem::path atomic_path{};
        std::vector<std::uint8_t> atomic_bytes{};
        std::function<void()> task{};
    };

    ~Impl() { Shutdown(); }

    void Shutdown();
    void Flush();
    void WorkerLoop();
    bool WaitForJobLocked(std::unique_lock<std::mutex>& lock);
    void PollWatchedFileLocked();
    static void ExecuteJob(const Job& job);

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::condition_variable idle_cv;
    std::deque<Job> queue;
    bool in_flight = false;
    bool running = false;
    std::atomic<bool> stop_requested{false};

    std::filesystem::path watch_path;
    std::filesystem::file_time_type watch_mtime;
    bool watch_has_mtime = false;
    std::atomic<bool> watch_changed{false};

    std::thread thread;
};

DiskWorker::DiskWorker() : m_impl(std::make_unique<Impl>()) {}

DiskWorker::~DiskWorker() = default;

void DiskWorker::Start()
{
    if constexpr (!core::kSupportsBackgroundThreads)
    {
        // Single-threaded WebAssembly executes disk writes/tasks synchronously inline.
        return;
    }
    std::scoped_lock lock(m_impl->mutex);
    if (m_impl->running)
    {
        return;
    }
    m_impl->running = true;
    m_impl->stop_requested.store(false, std::memory_order_release);
    m_impl->thread = std::thread([impl = m_impl.get()]() { impl->WorkerLoop(); });
}

void DiskWorker::Shutdown()
{
    m_impl->Shutdown();
}

void DiskWorker::Flush()
{
    m_impl->Flush();
}

void DiskWorker::Impl::Shutdown()
{
    Flush();
    std::thread to_join;
    {
        std::scoped_lock lock(mutex);
        if (running)
        {
            running = false;
            stop_requested.store(true, std::memory_order_release);
        }
        if (thread.joinable() && std::this_thread::get_id() != thread.get_id())
        {
            to_join = std::move(thread);
        }
    }
    cv.notify_all();
    if (to_join.joinable())
    {
        to_join.join();
    }
}

void DiskWorker::Impl::Flush()
{
    std::unique_lock lock(mutex);
    if (std::this_thread::get_id() == thread.get_id())
    {
        return;
    }
    idle_cv.wait(lock, [this]() { return queue.empty() && !in_flight; });
}

bool DiskWorker::EnqueueAtomicWrite(std::filesystem::path path, std::vector<std::uint8_t> bytes)
{
    if (path.empty())
    {
        return false;
    }
    bool run_sync = false;
    {
        std::scoped_lock lock(m_impl->mutex);
        if (!m_impl->running)
        {
            run_sync = true;
        }
        else
        {
            for (Impl::Job& queued : m_impl->queue)
            {
                if (!queued.atomic_path.empty() && queued.atomic_path == path)
                {
                    queued.atomic_bytes = std::move(bytes);
                    return true;
                }
            }
            if (m_impl->queue.size() >= kMaxQueuedJobs)
            {
                core::Log::Warn("disk", "disk worker queue full; dropping write for \"{}\"",
                                path.string());
                return false;
            }
            m_impl->queue.push_back(
                Impl::Job{.atomic_path = std::move(path), .atomic_bytes = std::move(bytes)});
        }
    }
    if (run_sync)
    {
        std::string error;
        if (!core::fs::WriteFileAtomic(path, bytes, &error))
        {
            core::Log::Warn("disk", "{}", error);
            return false;
        }
        return true;
    }
    m_impl->cv.notify_one();
    return true;
}

bool DiskWorker::EnqueueTask(std::function<void()> task)
{
    if (!task)
    {
        return false;
    }
    bool run_sync = false;
    {
        std::scoped_lock lock(m_impl->mutex);
        if (!m_impl->running)
        {
            run_sync = true;
        }
        else
        {
            if (m_impl->queue.size() >= kMaxQueuedJobs)
            {
                core::Log::Warn("disk", "disk worker queue full; dropping async task");
                return false;
            }
            m_impl->queue.push_back(Impl::Job{.task = std::move(task)});
        }
    }
    if (run_sync)
    {
        task();
        return true;
    }
    m_impl->cv.notify_one();
    return true;
}

void DiskWorker::WatchFile(std::filesystem::path path)
{
    std::scoped_lock lock(m_impl->mutex);
    m_impl->watch_path = std::move(path);
    m_impl->watch_changed.store(false, std::memory_order_release);
    if (m_impl->watch_path.empty())
    {
        m_impl->watch_has_mtime = false;
        return;
    }
    std::error_code ec;
    m_impl->watch_mtime = std::filesystem::last_write_time(m_impl->watch_path, ec);
    m_impl->watch_has_mtime = !ec;
    m_impl->cv.notify_one();
}

void DiskWorker::SyncWatchedFile()
{
    std::scoped_lock lock(m_impl->mutex);
    m_impl->PollWatchedFileLocked();
    m_impl->watch_changed.store(false, std::memory_order_release);
}

bool DiskWorker::ConsumeWatchedFileChanged() noexcept
{
    return m_impl->watch_changed.exchange(false, std::memory_order_acq_rel);
}

bool DiskWorker::IsRunning() const noexcept
{
    std::scoped_lock lock(m_impl->mutex);
    return m_impl->running;
}

void DiskWorker::Impl::PollWatchedFileLocked()
{
    if (watch_path.empty())
    {
        return;
    }
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(watch_path, ec);
    if (!ec && (!watch_has_mtime || mtime != watch_mtime))
    {
        watch_mtime = mtime;
        watch_has_mtime = true;
        watch_changed.store(true, std::memory_order_release);
    }
}

void DiskWorker::Impl::ExecuteJob(const Job& job)
{
    if (!job.atomic_path.empty())
    {
        std::string error;
        if (!core::fs::WriteFileAtomic(job.atomic_path, job.atomic_bytes, &error))
        {
            core::Log::Warn("disk", "{}", error);
        }
    }
    if (job.task)
    {
        job.task();
    }
}

bool DiskWorker::Impl::WaitForJobLocked(std::unique_lock<std::mutex>& lock)
{
    while (queue.empty())
    {
        if (stop_requested.load(std::memory_order_acquire))
        {
            return false;
        }
        if (watch_path.empty())
        {
            cv.wait(lock,
                    [this]()
                    {
                        return !queue.empty() || !watch_path.empty() ||
                               stop_requested.load(std::memory_order_acquire);
                    });
            continue;
        }
        (void)cv.wait_for(
            lock, kWatchPollInterval,
            [this]() { return !queue.empty() || stop_requested.load(std::memory_order_acquire); });
        if (!stop_requested.load(std::memory_order_acquire))
        {
            PollWatchedFileLocked();
        }
    }
    return true;
}

void DiskWorker::Impl::WorkerLoop()
{
    core::os::ConfigureCurrentThreadForBackground();
    std::unique_lock lock(mutex);
    while (WaitForJobLocked(lock))
    {
        Job job = std::move(queue.front());
        queue.pop_front();
        in_flight = true;
        lock.unlock();
        ExecuteJob(job);
        lock.lock();
        in_flight = false;
        if (queue.empty())
        {
            idle_cv.notify_all();
        }
    }
}

} // namespace runtime
