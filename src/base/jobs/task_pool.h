#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

namespace core::jobs
{

inline constexpr std::size_t kCacheLineBytes = 64U;

enum class TaskPriority : std::uint8_t
{
    Normal = 0,
    High = 1,
};

struct TaskPoolStats
{
    std::uint64_t submitted = 0;
    std::uint64_t completed = 0;
    std::uint64_t dropped = 0;
    std::uint64_t queued = 0;
    std::uint64_t stolen = 0;
    std::size_t workers = 0;
};

// Lightweight waitable completion counter safe for stack allocation.
// Tracks active notifiers so waiting callers and destructors never race
// with a worker returning from atomic::notify_all().
class TaskCounter
{
public:
    explicit TaskCounter(std::uint32_t initial = 0U) noexcept : m_remaining(initial) {}

    ~TaskCounter() noexcept;

    TaskCounter(const TaskCounter&) = delete;
    TaskCounter& operator=(const TaskCounter&) = delete;

    void Add(std::uint32_t count = 1U) noexcept
    {
        m_remaining.fetch_add(count, std::memory_order_relaxed);
    }

    void Done(std::uint32_t count = 1U) noexcept
    {
        m_notifying.fetch_add(1U, std::memory_order_relaxed);
        const std::uint32_t prev = m_remaining.fetch_sub(count, std::memory_order_acq_rel);
        if (prev == count)
        {
            m_remaining.notify_all();
        }
        m_notifying.fetch_sub(1U, std::memory_order_release);
    }

    [[nodiscard]] std::uint32_t Remaining() const noexcept
    {
        return m_remaining.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool IsComplete() const noexcept { return Remaining() == 0U; }

private:
    friend class TaskPool;

    void WaitForNotifiers() const noexcept;

    alignas(kCacheLineBytes) std::atomic<std::uint32_t> m_remaining{0U};
    std::atomic<std::uint32_t> m_notifying{0U};
};

// Copyable handle referencing a heap-allocated TaskCounter for detached jobs.
class JobHandle
{
public:
    JobHandle() = default;

    explicit JobHandle(std::shared_ptr<TaskCounter> counter) noexcept
        : m_counter(std::move(counter))
    {
    }

    [[nodiscard]] bool Valid() const noexcept { return m_counter != nullptr; }

    [[nodiscard]] bool IsComplete() const noexcept
    {
        return m_counter == nullptr || m_counter->IsComplete();
    }

private:
    friend class TaskPool;

    std::shared_ptr<TaskCounter> m_counter;
};

// Work-stealing job system with per-worker Chase-Lev deques and bounded
// priority injection queues. External Submit() never waits: when the bounded
// injection queue is full the caller gets false and can retry or fall back.
class TaskPool
{
public:
    using Task = std::function<void()>;

    // Default queue capacity bounds memory while absorbing a typical burst of
    // texture or asset jobs; callers may size it per pool.
    static constexpr std::size_t kDefaultQueueCapacity = 1024U;

    explicit TaskPool(std::size_t worker_count = 0,
                      std::size_t capacity_per_queue = kDefaultQueueCapacity);
    ~TaskPool();

    TaskPool(const TaskPool&) = delete;
    TaskPool& operator=(const TaskPool&) = delete;
    TaskPool(TaskPool&&) = delete;
    TaskPool& operator=(TaskPool&&) = delete;

    [[nodiscard]] bool Submit(Task task, TaskPriority priority = TaskPriority::Normal) noexcept;
    [[nodiscard]] bool Submit(Task task, TaskCounter& counter,
                              TaskPriority priority = TaskPriority::Normal) noexcept;
    [[nodiscard]] JobHandle SubmitWithHandle(Task task,
                                             TaskPriority priority = TaskPriority::Normal);

    // Helps execute queued/stolen work on the calling thread until counter hits 0.
    void Wait(const TaskCounter& counter) noexcept;
    void Wait(const JobHandle& handle) noexcept;

    // Splits [0, count) into chunks of at most grain elements and runs them
    // across workers with caller participation. Supports both fn(begin, end)
    // and fn(index) callables.
    template <typename Fn>
    void ParallelFor(std::size_t count, std::size_t grain, Fn&& fn,
                     TaskPriority priority = TaskPriority::Normal)
    {
        if (count == 0U)
        {
            return;
        }
        const std::size_t step = grain == 0U ? 1U : grain;
        const std::size_t chunks = (count + step - 1U) / step;
        if (chunks <= 1U || !HasWorkers() || IsShutdown())
        {
            RunParallelRange(fn, 0U, count);
            return;
        }
        TaskCounter counter(0U);
        for (std::size_t chunk = 1U; chunk < chunks; ++chunk)
        {
            const std::size_t begin = chunk * step;
            const std::size_t end = (count - begin) < step ? count : begin + step;
            if (!Submit([&fn, begin, end] { RunParallelRange(fn, begin, end); }, counter, priority))
            {
                RunParallelRange(fn, begin, end);
            }
        }
        RunParallelRange(fn, 0U, count < step ? count : step);
        Wait(counter);
    }

    // Helps execute queued/stolen work until all currently submitted jobs complete
    // without shutting down worker threads.
    void DrainPending() noexcept;

    void Shutdown() noexcept;

    [[nodiscard]] bool HasWorkers() const noexcept;
    [[nodiscard]] bool IsShutdown() const noexcept;

    [[nodiscard]] TaskPoolStats Stats() const noexcept;

private:
    struct Impl;

    template <typename Fn> static void RunParallelRange(Fn& fn, std::size_t begin, std::size_t end)
    {
        if constexpr (std::invocable<Fn&, std::size_t, std::size_t>)
        {
            fn(begin, end);
        }
        else
        {
            for (std::size_t i = begin; i < end; ++i)
            {
                fn(i);
            }
        }
    }

    std::unique_ptr<Impl> m_impl;
};

// Engine-wide lazy work-stealing pool bounded to clamp(hw - 1, 1, 8) workers.
[[nodiscard]] TaskPool& SharedTaskPool() noexcept;

// Drains all pending and in-flight jobs on SharedTaskPool() without tearing
// down the singleton (no-op if the pool was never initialized).
void DrainSharedTaskPool() noexcept;

} // namespace core::jobs
