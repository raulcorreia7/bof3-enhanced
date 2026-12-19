#pragma once

#include "engine/update.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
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
///
/// Shutdown is non-blocking: queued jobs are dropped and an in-flight network/disk job finishes on
/// a detached thread using shared state, so quitting never waits for HTTP timeouts. Worker
/// callbacks must not capture objects owned by the session/overlay unless they use shared
/// ownership that outlives the last job.
class UpdateWorker
{
public:
    struct State;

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
    [[nodiscard]] std::size_t Pending() const noexcept;

    [[nodiscard]] bool Busy() const noexcept { return Pending() > 0U; }

    [[nodiscard]] UpdatePhase Phase() const noexcept;

    /// Stop accepting work, drop queued jobs, and detach the worker thread without waiting for an
    /// in-flight callback to finish. Safe to call multiple times.
    void Shutdown();

    /// Deterministic test/helper wait for results or worker completion. Returns false if the
    /// worker stopped without a result.
    [[nodiscard]] bool WaitForResult(std::vector<UpdateWorkerResult>& out);

    /// Deterministic test/helper wait until the detached worker thread has finished.
    void WaitForShutdown();

private:
    std::shared_ptr<State> m_state;
    std::thread m_thread;
};

} // namespace engine
