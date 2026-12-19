#include "engine/update_worker.h"

#include "engine/update.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace engine
{

UpdateWorker::UpdateWorker(CheckFn check, StageFn stage, ApplyFn apply,
                           std::filesystem::path staging_root)
    : m_check(std::move(check)), m_stage(std::move(stage)), m_apply(std::move(apply)),
      m_staging_root(std::move(staging_root))
{
    m_thread = std::thread([this] { Run(); });
}

UpdateWorker::~UpdateWorker()
{
    Shutdown();
}

void UpdateWorker::Shutdown()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable() && m_thread.get_id() != std::this_thread::get_id())
    {
        m_thread.join();
    }
}

bool UpdateWorker::RequestCheck(std::string_view current_version)
{
    {
        const std::scoped_lock lock(m_mutex);
        if (m_stop)
        {
            return false;
        }
        m_jobs.push_back(
            Job{.kind = UpdateTaskKind::Check, .version = std::string(current_version)});
    }
    m_pending.fetch_add(1U, std::memory_order_acq_rel);
    m_cv.notify_one();
    return true;
}

bool UpdateWorker::RequestDownload()
{
    {
        const std::scoped_lock lock(m_mutex);
        if (m_stop || !m_has_check || !m_last_check.ok || !m_last_check.update_available)
        {
            return false;
        }
        m_jobs.push_back(Job{.kind = UpdateTaskKind::Download, .version = {}});
    }
    m_pending.fetch_add(1U, std::memory_order_acq_rel);
    m_cv.notify_one();
    return true;
}

std::vector<UpdateWorkerResult> UpdateWorker::Poll()
{
    std::vector<UpdateWorkerResult> out;
    const std::scoped_lock lock(m_mutex);
    out.swap(m_results);
    return out;
}

void UpdateWorker::SetPhase(UpdatePhase phase) noexcept
{
    m_phase.store(static_cast<std::uint8_t>(phase), std::memory_order_release);
}

UpdateWorkerResult UpdateWorker::RunCheckJob(const Job& job)
{
    UpdateWorkerResult result{.kind = UpdateTaskKind::Check,
                              .ok = false,
                              .check = {},
                              .staged = {},
                              .applied = {},
                              .message = {}};
    SetPhase(UpdatePhase::Checking);
    result.check = m_check ? m_check(job.version) : UpdateCheck{};
    result.ok = result.check.ok;
    result.message = result.check.error;
    if (result.ok)
    {
        const std::scoped_lock lock(m_mutex);
        m_last_check = result.check;
        m_has_check = true;
    }
    SetPhase(result.ok ? UpdatePhase::Idle : UpdatePhase::Failed);
    return result;
}

UpdateWorkerResult UpdateWorker::RunDownloadJob()
{
    UpdateWorkerResult result{.kind = UpdateTaskKind::Download,
                              .ok = false,
                              .check = {},
                              .staged = {},
                              .applied = {},
                              .message = {}};
    UpdateCheck check;
    {
        const std::scoped_lock lock(m_mutex);
        check = m_last_check;
    }
    const UpdateProgressFn progress = [this](UpdatePhase phase) { SetPhase(phase); };
    SetPhase(UpdatePhase::Downloading);
    result.staged = m_stage ? m_stage(check, m_staging_root, progress) : UpdateStaged{};
    result.ok = result.staged.ok;
    result.message = result.staged.message;
    if (result.ok && m_apply)
    {
        SetPhase(UpdatePhase::Applying);
        result.applied = m_apply(result.staged);
        result.ok = result.applied.ok;
        result.message = result.applied.message;
    }
    SetPhase(result.ok ? UpdatePhase::Ready : UpdatePhase::Failed);
    return result;
}

void UpdateWorker::RunJob(const Job& job)
{
    UpdateWorkerResult result =
        job.kind == UpdateTaskKind::Check ? RunCheckJob(job) : RunDownloadJob();
    {
        const std::scoped_lock lock(m_mutex);
        m_results.push_back(std::move(result));
    }
    m_pending.fetch_sub(1U, std::memory_order_acq_rel);
}

void UpdateWorker::Run()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stop || !m_jobs.empty(); });
            if (m_stop)
            {
                const std::size_t dropped = m_jobs.size();
                m_jobs.clear();
                if (dropped > 0U)
                {
                    m_pending.fetch_sub(dropped, std::memory_order_acq_rel);
                }
                return;
            }
            if (m_jobs.empty())
            {
                continue;
            }
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        RunJob(job);
    }
}

} // namespace engine
