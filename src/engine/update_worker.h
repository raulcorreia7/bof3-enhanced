#pragma once

#include "engine/update.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace engine
{

enum class UpdateTaskKind : std::uint8_t
{
    Check = 0,
    Download,
};

struct UpdateWorkerResult
{
    UpdateTaskKind kind = UpdateTaskKind::Check;
    bool ok = false;
    UpdateCheck check;
    UpdateStaged staged;
    UpdateApplyResult applied;
    std::string message;
};

/// Runs update checks and download/stage/apply jobs on a background thread. Callers queue jobs
/// and poll completed results on the main thread at a frame boundary.
class UpdateWorker
{
public:
    using CheckFn = std::function<UpdateCheck(std::string_view current_version)>;
    using StageFn = std::function<UpdateStaged(const UpdateCheck&, const std::filesystem::path&,
                                               const UpdateProgressFn&)>;
    using ApplyFn = std::function<UpdateApplyResult(const UpdateStaged&)>;

    UpdateWorker(CheckFn check, StageFn stage, ApplyFn apply, std::filesystem::path staging_root);
    ~UpdateWorker();

    UpdateWorker(const UpdateWorker&) = delete;
    UpdateWorker& operator=(const UpdateWorker&) = delete;
    UpdateWorker(UpdateWorker&&) = delete;
    UpdateWorker& operator=(UpdateWorker&&) = delete;

    [[nodiscard]] bool RequestCheck(std::string_view current_version);
    [[nodiscard]] bool RequestDownload();
    [[nodiscard]] std::vector<UpdateWorkerResult> Poll();

    [[nodiscard]] std::size_t Pending() const noexcept
    {
        return m_pending.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool Busy() const noexcept { return Pending() > 0U; }

    [[nodiscard]] UpdatePhase Phase() const noexcept
    {
        return static_cast<UpdatePhase>(m_phase.load(std::memory_order_acquire));
    }

    void Shutdown();

private:
    struct Job
    {
        UpdateTaskKind kind = UpdateTaskKind::Check;
        std::string version;
    };

    void Run();
    void RunJob(const Job& job);
    [[nodiscard]] UpdateWorkerResult RunCheckJob(const Job& job);
    [[nodiscard]] UpdateWorkerResult RunDownloadJob();
    void SetPhase(UpdatePhase phase) noexcept;

    CheckFn m_check;
    StageFn m_stage;
    ApplyFn m_apply;
    std::filesystem::path m_staging_root;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::vector<UpdateWorkerResult> m_results;
    UpdateCheck m_last_check;
    bool m_has_check = false;
    bool m_stop = false;
    std::atomic<std::size_t> m_pending{0U};
    std::atomic<std::uint8_t> m_phase{static_cast<std::uint8_t>(UpdatePhase::Idle)};
    std::thread m_thread;
};

} // namespace engine
