#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace core
{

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
    std::size_t workers = 0;
};

// Fixed-capacity, lock-free producer queues. Submit never waits: when the
// queues are full the caller gets false and can retry on a later frame.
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

    [[nodiscard]] bool Submit(Task task, TaskPriority priority = TaskPriority::Normal) noexcept;
    void Shutdown() noexcept;

    [[nodiscard]] bool IsShutdown() const noexcept
    {
        return m_shutdown.load(std::memory_order_acquire);
    }

    [[nodiscard]] TaskPoolStats Stats() const noexcept;

private:
    struct Cell
    {
        std::atomic<std::size_t> sequence{0};
        Task task{};
    };

    class BoundedQueue
    {
    public:
        explicit BoundedQueue(std::size_t requested_capacity);
        [[nodiscard]] bool Enqueue(Task task) noexcept;
        [[nodiscard]] bool Dequeue(Task& out) noexcept;

    private:
        std::unique_ptr<Cell[]> m_cells;
        std::size_t m_mask = 0;
        std::atomic<std::size_t> m_enqueue_pos{0};
        std::atomic<std::size_t> m_dequeue_pos{0};
    };

    [[nodiscard]] bool TryPop(Task& out) noexcept;
    void WorkerLoop();
    void Drain();

    BoundedQueue m_high;
    BoundedQueue m_normal;
    std::vector<std::thread> m_workers;
    std::atomic<bool> m_shutdown{false};
    std::atomic<bool> m_shutdown_complete{false};
    std::atomic<std::uint32_t> m_wake{0};
    std::atomic<std::uint64_t> m_submitted{0};
    std::atomic<std::uint64_t> m_completed{0};
    std::atomic<std::uint64_t> m_dropped{0};
    std::atomic<std::uint64_t> m_queued{0};
    std::atomic<std::uint32_t> m_active_submits{0};
};

} // namespace core
