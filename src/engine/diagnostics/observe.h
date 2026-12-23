#pragma once

#include "base/clock.h"
#include "base/raii.h"
#include "engine/diagnostics/metrics.h"
#include "engine/settings/options.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform
{
class DigestLogger;
}

namespace runtime
{
class AudioRecorder;
class CCrashReporter;

inline constexpr int kObserveReached = 0;
inline constexpr int kObserveTimeout = 2;

class SessionObserver
{
public:
    SessionObserver();
    ~SessionObserver();

    SessionObserver(const SessionObserver&) = delete;
    SessionObserver& operator=(const SessionObserver&) = delete;

    void Start(const Options& options, std::span<const runtime::ProgramImage> images,
               AudioRecorder* audio_out = nullptr, platform::DigestLogger* digest_log = nullptr);

    void SetDigestLogger(platform::DigestLogger* digest_log) noexcept { m_digest_log = digest_log; }

    void SetCrashReporter(std::function<CCrashReporter*()> provider)
    {
        m_crash_reporter = std::move(provider);
    }

    void OnVBlank(std::int64_t vblank, bool display_on);
    void OnTick(const FrameSample& sample, bool presented);
    [[nodiscard]] std::optional<std::int64_t> EventVBlank(std::string_view event) const;
    void OnImagesChanged(const runtime::OverlayRegistry& registry);
    [[noreturn]] void Finish(int status, const char* reason);
    void WriteReport(int status, const char* reason);

private:
    struct LoadedImage
    {
        std::int64_t vblank = 0;
        const char* image = nullptr;
    };

    struct Shot
    {
        std::string at;
        std::int64_t vblank = 0;
        std::string path;
    };

    void RecordLoadedImage(const runtime::ProgramImage& image);
    void WriteShot(const core::VBlankAnchor& anchor, std::int64_t vblank);
    [[nodiscard]] std::vector<std::string> LogTail() const;
    void WriteReportJSON(int status, const char* reason) const;

    const Options* m_options = nullptr;
    std::span<const runtime::ProgramImage> m_images;
    const runtime::OverlayRegistry* m_registry = nullptr;
    AudioRecorder* m_audio_out = nullptr;
    platform::DigestLogger* m_digest_log = nullptr;
    std::function<CCrashReporter*()> m_crash_reporter;
    std::vector<bool> m_installed;
    std::vector<LoadedImage> m_loaded;
    std::atomic<std::int64_t> m_vblank{0};
    core::DisplayEdgeTracker m_display;
    std::vector<bool> m_shot_taken;
    struct FrametimeHistory;
    std::unique_ptr<FrametimeHistory> m_frametime;
    core::UniqueFile m_frametime_stream;
    std::vector<Shot> m_shots;
    std::filesystem::path m_log;
    std::string m_vram;
    std::atomic<bool> m_finishing{false};
};

} // namespace runtime
