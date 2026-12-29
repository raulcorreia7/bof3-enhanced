#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace runtime
{

class DiskWorker final
{
public:
    static constexpr std::size_t kMaxQueuedJobs = 256U;

    DiskWorker();
    ~DiskWorker();

    DiskWorker(const DiskWorker&) = delete;
    DiskWorker& operator=(const DiskWorker&) = delete;
    DiskWorker(DiskWorker&&) = delete;
    DiskWorker& operator=(DiskWorker&&) = delete;

    void Start();
    void Shutdown();
    void Flush();

    bool EnqueueAtomicWrite(std::filesystem::path path, std::vector<std::uint8_t> bytes);
    bool EnqueueTask(std::function<void()> task);

    void WatchFile(std::filesystem::path path);
    void SyncWatchedFile();
    [[nodiscard]] bool ConsumeWatchedFileChanged() noexcept;

    [[nodiscard]] bool IsRunning() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace runtime
