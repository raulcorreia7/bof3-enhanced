#pragma once

#include "console/bus/console.h"
#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/snapshot.h"
#include "console/spu/audio.h"

#include "runtime/game.h"
#include "runtime/overlay_registry.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace core::memory
{
class Arena;
class IMemoryView;
} // namespace core::memory

namespace psx
{
class IDiscSource;
}

namespace runtime
{

struct Pads
{
    std::uint16_t port1 = 0;
};

// These counters describe which script hooks already ran on the saved timeline.
// Keep the disk representation free of pointers, bools and padding.
struct PluginEvents
{
    static constexpr std::uint32_t kNoArea = 0xFFFFFFFFU;
    std::uint32_t area = kNoArea;
    std::uint32_t round = 0;
    std::uint8_t commands_pending = 0;
    std::uint8_t battle_entering = 0;
    std::uint8_t started = 0;
    std::uint8_t area_pending = 0;
};

static_assert(sizeof(PluginEvents) == 3U * sizeof(std::uint32_t));

struct VBlankStep
{
    std::uint64_t vsync = 0;
    std::int64_t frame = 0;
    bool presented = false;
    bool running = false;
};

inline constexpr std::size_t kMaxSnapshotWriteBytes = std::size_t{6U} * 1024U * 1024U;

struct StartSnapshot
{
    std::vector<std::uint8_t> bytes;
    std::optional<psx::ResumeSites> sites;
    std::uint64_t saved_vsync = 0U;
};

[[nodiscard]] const core::memory::IMemoryView& LiveMemoryView() noexcept;

class Machine
{
public:
    using FrameInfo = psx::FrameInfo;

    static std::unique_ptr<Machine> Create(psx::IDiscSource& disc, const Game& game,
                                           psx::IVideo& video);

    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine();

    VBlankStep RunVBlank(const Pads& pads);

    [[nodiscard]] FrameInfo Frame() const;

    [[nodiscard]] std::span<const std::int16_t> Audio() const noexcept;

    void SetAsyncAudioReady(psx::SPUAudioReadyFn fn, void* user = nullptr,
                            double factor = 1.0) noexcept
    {
        m_async_audio_fn = fn;
        m_async_audio_user = user;
        m_async_audio_factor = factor;
    }

    [[nodiscard]] bool CanSnapshot() const;

    [[nodiscard]] bool IsRunning() const noexcept { return m_running; }

    [[nodiscard]] std::optional<psx::ResumeSites> CurrentResumeSites() const noexcept;
    [[nodiscard]] bool CanResume(const psx::ResumeSites& sites) const noexcept;

    void BindPluginEvents(PluginEvents* events) noexcept { m_plugin_events = events; }

    void SetSnapshotRules(std::string_view rules)
    {
        m_snapshot_rules.assign(rules.begin(), rules.end());
    }

    [[nodiscard]] std::optional<StartSnapshot>
    PrepareStartSnapshot(std::vector<std::uint8_t> bytes) const;
    [[nodiscard]] bool CanResume(const StartSnapshot& pending) const;
    [[nodiscard]] psx::SnapshotError SnapshotToArena(core::memory::Arena& arena,
                                                     std::span<const std::uint8_t>& out_view,
                                                     bool skip_crc = false) const;
    [[nodiscard]] psx::SnapshotError Snapshot(std::vector<std::uint8_t>& out_bytes) const;

    void SetRngMode(RngMode mode) noexcept
    {
        m_rng_mode = mode;
        m_console.events.SetRngBackend(mode == RngMode::Original ? psx::RngBackend::Original
                                                                 : psx::RngBackend::Modern);
    }

    void SeedRng(std::uint32_t seed) noexcept { m_console.events.SetRandSeed(seed); }

    [[nodiscard]] RngMode GetRngMode() const noexcept
    {
        if (m_console.events.GetRngBackend() == psx::RngBackend::Original)
        {
            return RngMode::Original;
        }
        return m_rng_mode == RngMode::Original ? RngMode::Modern : m_rng_mode;
    }

    [[nodiscard]] psx::SnapshotError Restore(std::span<const std::uint8_t> bytes);

    [[nodiscard]] static bool PlayLogoMovie();
    static void OnFrameBoundary();

    [[nodiscard]] const OverlayRegistry& Images() const { return m_overlays; }

    void SetOnImagesChanged(OverlayRegistry::OnChangeFn fn, void* user = nullptr);

    void SetSkipLogo(bool skip) noexcept { m_skip_logo = skip; }

    [[nodiscard]] bool SkipLogo() const noexcept { return m_skip_logo; }

    [[nodiscard]] std::int64_t FrameCount() const { return m_frame; }

    [[nodiscard]] std::uint64_t VSync() const { return m_vsync; }

    static void SetResidentImagePath(const std::filesystem::path& path);
    [[nodiscard]] static std::uint64_t ResidentImageID() noexcept;

private:
    void NotifyRestored(const std::optional<PluginEvents>& events);
    [[nodiscard]] psx::SnapshotError StopAfterFailedRestore();
    Machine(const Game& game, psx::IVideo& video);
    [[nodiscard]] bool PlayLogoMovieImpl();
    static void RunGameTrampoline();

    // Checkpoint and flight-recorder captures run serially at VBlank.
    // Reuse temporary storage, never the caller's completed snapshot.
    [[nodiscard]] psx::SnapshotError AddSnapshotChunks() const;
    PluginEvents* m_plugin_events = nullptr;
    std::vector<std::uint8_t> m_snapshot_rules;
    mutable psx::SnapshotWriter m_snapshot_writer;
    mutable std::vector<std::uint8_t> m_gpu_chunk;
    mutable std::vector<std::uint8_t> m_snapshot_chunk;
    mutable std::vector<std::size_t> m_region_offsets;
    mutable psx::Console m_console;
    psx::Console* m_prev_console = nullptr;
    const Game& m_game;
    psx::IVideo& m_video;
    psx::IVideo* m_prev_video = nullptr;
    OverlayRegistry m_overlays;
    std::vector<std::int16_t> m_audio;
    psx::SPUAudioReadyFn m_async_audio_fn = nullptr;
    void* m_async_audio_user = nullptr;
    double m_async_audio_factor = 1.0;
    std::uint64_t m_vsync = 0;
    std::int64_t m_frame = 0;
    bool m_running = true;
    bool m_skip_logo = false;
    RngMode m_rng_mode = RngMode::Original;
};

}
