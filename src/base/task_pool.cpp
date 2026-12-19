#include "base/task_pool.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <utility>

namespace core
{
namespace
{

constexpr std::size_t kMaxDefaultWorkers = 3U;
constexpr std::size_t kMinQueueCapacity = 2U;

} // namespace

TaskPool::BoundedQueue::BoundedQueue(std::size_t requested_capacity)
{
    const std::size_t capacity =
        std::bit_ceil(std::max<std::size_t>(requested_capacity, kMinQueueCapacity));
    m_cells = std::make_unique<Cell[]>(capacity);
    m_mask = capacity - 1U;
    for (std::size_t i = 0; i < capacity; ++i)
    {
        m_cells[i].sequence.store(i, std::memory_order_relaxed);
    }
}

bool TaskPool::BoundedQueue::Enqueue(Task task) noexcept
{
    std::size_t pos = m_enqueue_pos.load(std::memory_order_relaxed);
    for (;;)
    {
        Cell& cell = m_cells[pos & m_mask];
        const std::size_t seq = cell.sequence.load(std::memory_order_acquire);
        const std::intptr_t diff =
            static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos);
        if (diff == 0)
        {
            if (m_enqueue_pos.compare_exchange_weak(pos, pos + 1U, std::memory_order_relaxed))
            {
                cell.task = std::move(task);
                cell.sequence.store(pos + 1U, std::memory_order_release);
                return true;
            }
        }
        else if (diff < 0)
        {
            return false;
        }
        else
        {
            pos = m_enqueue_pos.load(std::memory_order_relaxed);
        }
    }
}

bool TaskPool::BoundedQueue::Dequeue(Task& out) noexcept
{
    std::size_t pos = m_dequeue_pos.load(std::memory_order_relaxed);
    for (;;)
    {
        Cell& cell = m_cells[pos & m_mask];
        const std::size_t seq = cell.sequence.load(std::memory_order_acquire);
        const std::intptr_t diff =
            static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos + 1U);
        if (diff == 0)
        {
            if (m_dequeue_pos.compare_exchange_weak(pos, pos + 1U, std::memory_order_acq_rel,
                                                    std::memory_order_relaxed))
            {
                out = std::move(cell.task);
                cell.task = Task();
                cell.sequence.store(pos + m_mask + 1U, std::memory_order_release);
                return true;
            }
        }
        else if (diff < 0)
        {
            return false;
        }
        else
        {
            pos = m_dequeue_pos.load(std::memory_order_relaxed);
        }
    }
}

TaskPool::TaskPool(std::size_t worker_count, std::size_t capacity_per_queue)
    : m_high(capacity_per_queue), m_normal(capacity_per_queue)
{
    if (worker_count == 0U)
    {
        const unsigned int hardware = std::thread::hardware_concurrency();
        const std::size_t available = hardware > 1U ? static_cast<std::size_t>(hardware - 1U) : 1U;
        worker_count = std::clamp<std::size_t>(available, 1U, kMaxDefaultWorkers);
    }
    m_workers.reserve(worker_count);
    for (std::size_t i = 0; i < worker_count; ++i)
    {
        m_workers.emplace_back([this] { WorkerLoop(); });
    }
}

TaskPool::~TaskPool()
{
    Shutdown();
}

bool TaskPool::Submit(Task task, TaskPriority priority) noexcept
{
    if (m_shutdown.load(std::memory_order_acquire) || !task)
    {
        return false;
    }
    m_active_submits.fetch_add(1U, std::memory_order_acq_rel);
    if (m_shutdown.load(std::memory_order_acquire))
    {
        m_active_submits.fetch_sub(1U, std::memory_order_acq_rel);
        return false;
    }
    m_queued.fetch_add(1U, std::memory_order_relaxed);
    BoundedQueue& queue = priority == TaskPriority::High ? m_high : m_normal;
    if (!queue.Enqueue(std::move(task)))
    {
        m_queued.fetch_sub(1U, std::memory_order_relaxed);
        m_dropped.fetch_add(1U, std::memory_order_relaxed);
        m_active_submits.fetch_sub(1U, std::memory_order_acq_rel);
        return false;
    }
    m_submitted.fetch_add(1U, std::memory_order_relaxed);
    m_active_submits.fetch_sub(1U, std::memory_order_acq_rel);
    m_wake.fetch_add(1U, std::memory_order_release);
    m_wake.notify_one();
    return true;
}

bool TaskPool::TryPop(Task& out) noexcept
{
    return m_high.Dequeue(out) || m_normal.Dequeue(out);
}

void TaskPool::WorkerLoop()
{
    Task task;
    for (;;)
    {
        const std::uint32_t wake = m_wake.load(std::memory_order_acquire);
        if (TryPop(task))
        {
            task();
            task = Task();
            m_completed.fetch_add(1U, std::memory_order_relaxed);
            m_queued.fetch_sub(1U, std::memory_order_relaxed);
            continue;
        }
        if (m_shutdown.load(std::memory_order_acquire))
        {
            if (TryPop(task))
            {
                task();
                task = Task();
                m_completed.fetch_add(1U, std::memory_order_relaxed);
                m_queued.fetch_sub(1U, std::memory_order_relaxed);
                continue;
            }
            break;
        }
        m_wake.wait(wake, std::memory_order_relaxed);
    }
}

void TaskPool::Drain()
{
    Task task;
    while (TryPop(task))
    {
        task();
        task = Task();
        m_completed.fetch_add(1U, std::memory_order_relaxed);
        m_queued.fetch_sub(1U, std::memory_order_relaxed);
    }
}

void TaskPool::Shutdown() noexcept
{
    if (m_shutdown.exchange(true, std::memory_order_acq_rel))
    {
        if (m_shutdown_complete.load(std::memory_order_acquire))
        {
            return;
        }
    }
    while (m_active_submits.load(std::memory_order_acquire) != 0U)
    {
        std::this_thread::yield();
    }
    m_wake.fetch_add(1U, std::memory_order_release);
    m_wake.notify_all();
    for (auto& worker : m_workers)
    {
        if (worker.joinable())
        {
            worker.join();
        }
    }
    Drain();
    m_shutdown_complete.store(true, std::memory_order_release);
}

TaskPoolStats TaskPool::Stats() const noexcept
{
    TaskPoolStats stats{};
    stats.submitted = m_submitted.load(std::memory_order_relaxed);
    stats.completed = m_completed.load(std::memory_order_relaxed);
    stats.dropped = m_dropped.load(std::memory_order_relaxed);
    stats.queued = m_queued.load(std::memory_order_relaxed);
    stats.workers = m_workers.size();
    return stats;
}

} // namespace core
