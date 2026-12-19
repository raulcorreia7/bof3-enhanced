#include "engine/update_worker.h"

#include "engine/update.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace engine
{

namespace
{
struct UpdateWorkerJob
{
    UpdateTaskKind kind = UpdateTaskKind::Check;
    std::string version;
};
} // namespace

struct UpdateWorker::State
{
    using Job = UpdateWorkerJob;

    UpdateWorker::CheckFn check;
    UpdateWorker::StageFn stage;
    UpdateWorker::ApplyFn apply;
    std::filesystem::path staging_root;
    mutable std::mutex mutex;
    std::condition_variable work_cv;
    std::condition_variable results_cv;
    std::condition_variable done_cv;
    std::deque<Job> jobs;
    std::vector<UpdateWorkerResult> results;
    UpdateCheck last_check;
    bool has_check = false;
    bool stop = false;
    bool worker_done = false;
    std::size_t pending = 0U;
    std::atomic<std::uint8_t> phase{static_cast<std::uint8_t>(UpdatePhase::Idle)};
};

namespace
{
void SetWorkerPhase(UpdateWorker::State& state, UpdatePhase phase) noexcept
{
    state.phase.store(static_cast<std::uint8_t>(phase), std::memory_order_release);
}

UpdateWorkerResult RunCheckJob(UpdateWorker::State& state, const UpdateWorkerJob& job)
{
    UpdateWorkerResult result{.kind = UpdateTaskKind::Check,
                              .ok = false,
                              .check = {},
                              .staged = {},
                              .applied = {},
                              .message = {}};
    SetWorkerPhase(state, UpdatePhase::Checking);
    result.check = state.check ? state.check(job.version) : UpdateCheck{};
    result.ok = result.check.ok;
    result.message = result.check.error;
    if (result.ok)
    {
        const std::scoped_lock lock(state.mutex);
        state.last_check = result.check;
        state.has_check = true;
    }
    SetWorkerPhase(state, result.ok ? UpdatePhase::Idle : UpdatePhase::Failed);
    return result;
}

UpdateWorkerResult RunDownloadJob(UpdateWorker::State& state)
{
    UpdateWorkerResult result{.kind = UpdateTaskKind::Download,
                              .ok = false,
                              .check = {},
                              .staged = {},
                              .applied = {},
                              .message = {}};
    UpdateCheck check;
    bool stopped = false;
    {
        const std::scoped_lock lock(state.mutex);
        check = state.last_check;
        stopped = state.stop;
    }
    if (stopped)
    {
        return result;
    }
    const UpdateProgressFn progress = [&state](UpdatePhase phase) { SetWorkerPhase(state, phase); };
    SetWorkerPhase(state, UpdatePhase::Downloading);
    result.staged = state.stage ? state.stage(check, state.staging_root, progress) : UpdateStaged{};
    result.ok = result.staged.ok;
    result.message = result.staged.message;
    bool apply_ok = true;
    {
        const std::scoped_lock lock(state.mutex);
        apply_ok = !state.stop;
    }
    if (result.ok && apply_ok && state.apply)
    {
        SetWorkerPhase(state, UpdatePhase::Applying);
        result.applied = state.apply(result.staged);
        result.ok = result.applied.ok;
        result.message = result.applied.message;
    }
    SetWorkerPhase(state, result.ok ? UpdatePhase::Ready : UpdatePhase::Failed);
    return result;
}

UpdateWorkerResult RunWorkerJob(UpdateWorker::State& state, const UpdateWorkerJob& job)
{
    return job.kind == UpdateTaskKind::Check ? RunCheckJob(state, job) : RunDownloadJob(state);
}

void WorkerLoop(std::shared_ptr<UpdateWorker::State> state)
{
    for (;;)
    {
        UpdateWorkerJob job;
        {
            std::unique_lock lock(state->mutex);
            state->work_cv.wait(lock, [&state] { return state->stop || !state->jobs.empty(); });
            if (state->stop)
            {
                break;
            }
            job = std::move(state->jobs.front());
            state->jobs.pop_front();
        }
        UpdateWorkerResult result = RunWorkerJob(*state, job);
        bool deliver = false;
        {
            const std::scoped_lock lock(state->mutex);
            deliver = !state->stop;
            if (deliver)
            {
                state->results.push_back(std::move(result));
            }
            if (state->pending > 0U)
            {
                --state->pending;
            }
        }
        if (deliver)
        {
            state->results_cv.notify_all();
        }
    }
    {
        const std::scoped_lock lock(state->mutex);
        state->worker_done = true;
    }
    state->results_cv.notify_all();
    state->done_cv.notify_all();
}

} // namespace

UpdateWorker::UpdateWorker(CheckFn check, StageFn stage, ApplyFn apply,
                           std::filesystem::path staging_root)
    : m_state(std::make_shared<State>())
{
    m_state->check = std::move(check);
    m_state->stage = std::move(stage);
    m_state->apply = std::move(apply);
    m_state->staging_root = std::move(staging_root);
    const std::shared_ptr<State> state = m_state;
    m_thread = std::thread([state] { WorkerLoop(state); });
}

UpdateWorker::~UpdateWorker()
{
    Shutdown();
}

void UpdateWorker::Shutdown()
{
    if (!m_state)
    {
        return;
    }
    {
        const std::scoped_lock lock(m_state->mutex);
        m_state->stop = true;
        const std::size_t dropped = m_state->jobs.size();
        m_state->jobs.clear();
        m_state->pending = m_state->pending >= dropped ? m_state->pending - dropped : 0U;
    }
    m_state->work_cv.notify_all();
    if (m_thread.joinable())
    {
        m_thread.detach();
    }
}

bool UpdateWorker::RequestCheck(std::string_view current_version)
{
    {
        const std::scoped_lock lock(m_state->mutex);
        if (m_state->stop)
        {
            return false;
        }
        m_state->jobs.push_back(UpdateWorkerJob{.kind = UpdateTaskKind::Check,
                                                .version = std::string(current_version)});
        ++m_state->pending;
    }
    m_state->work_cv.notify_one();
    return true;
}

bool UpdateWorker::RequestDownload()
{
    {
        const std::scoped_lock lock(m_state->mutex);
        if (m_state->stop || !m_state->has_check || !m_state->last_check.ok ||
            !m_state->last_check.update_available)
        {
            return false;
        }
        m_state->jobs.push_back(UpdateWorkerJob{.kind = UpdateTaskKind::Download, .version = {}});
        ++m_state->pending;
    }
    m_state->work_cv.notify_one();
    return true;
}

std::vector<UpdateWorkerResult> UpdateWorker::Poll()
{
    std::vector<UpdateWorkerResult> out;
    const std::scoped_lock lock(m_state->mutex);
    out.swap(m_state->results);
    return out;
}

std::size_t UpdateWorker::Pending() const noexcept
{
    if (!m_state)
    {
        return 0U;
    }
    const std::scoped_lock lock(m_state->mutex);
    return m_state->pending;
}

UpdatePhase UpdateWorker::Phase() const noexcept
{
    return m_state ? static_cast<UpdatePhase>(m_state->phase.load(std::memory_order_acquire))
                   : UpdatePhase::Idle;
}

bool UpdateWorker::WaitForResult(std::vector<UpdateWorkerResult>& out)
{
    out.clear();
    if (!m_state)
    {
        return false;
    }
    std::unique_lock lock(m_state->mutex);
    m_state->results_cv.wait(lock,
                             [&] { return !m_state->results.empty() || m_state->worker_done; });
    out.swap(m_state->results);
    return !out.empty();
}

void UpdateWorker::WaitForShutdown()
{
    if (!m_state)
    {
        return;
    }
    std::unique_lock lock(m_state->mutex);
    m_state->done_cv.wait(lock, [&] { return m_state->worker_done; });
}

} // namespace engine
