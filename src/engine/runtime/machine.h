#pragma once

#include "psx/gpu/video.h"
#include "psx/spu/audio.h"
#include "psx/state/snapshot.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/overlay_registry.h"

#include <array>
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
} // namespace psx

namespace runtime
{

using ResumeSites = std::array<std::uint8_t, 8>;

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

// Budget for the resident state and both RGBA light-mask pages at the widest viewport.
inline constexpr std::size_t kMaxSnapshotWriteBytes = std::size_t{8U} * 1024U * 1024U;

struct StartSnapshot
{
    std::vector<std::uint8_t> bytes;
    std::optional<ResumeSites> sites;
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
    [[nodiscard]] bool FlushMemoryCards();
    void ReloadMemoryCard(int port);

    VBlankStep RunVBlank(const Pads& pads);

    [[nodiscard]] FrameInfo Frame() const;

    [[nodiscard]] std::span<const std::int16_t> Audio() const noexcept;

    void SetAsyncAudioReady(psx::SPUAudioReadyFn fn, void* user = nullptr,
                            double factor = 1.0) noexcept;

    [[nodiscard]] bool CanSnapshot() const;

    [[nodiscard]] bool IsRunning() const noexcept;

    [[nodiscard]] std::optional<ResumeSites> CurrentResumeSites() const noexcept;
    [[nodiscard]] bool CanResume(const ResumeSites& sites) const noexcept;

    void BindPluginEvents(PluginEvents* events) noexcept;

    void SetSnapshotRules(std::string_view rules);

    [[nodiscard]] std::optional<StartSnapshot>
    PrepareStartSnapshot(std::vector<std::uint8_t> bytes) const;
    [[nodiscard]] bool CanResume(const StartSnapshot& pending) const;
    [[nodiscard]] psx::SnapshotError SnapshotToArena(core::memory::Arena& arena,
                                                     std::span<const std::uint8_t>& out_view,
                                                     bool skip_crc = false) const;
    [[nodiscard]] psx::SnapshotError Snapshot(std::vector<std::uint8_t>& out_bytes) const;

    void SetRngMode(RngMode mode) noexcept;
    void SeedRng(std::uint32_t seed) noexcept;
    [[nodiscard]] RngMode GetRngMode() const noexcept;

    [[nodiscard]] psx::SnapshotError Restore(std::span<const std::uint8_t> bytes,
                                             bool preserve_memcards = false);

    [[nodiscard]] static bool PlayLogoMovie();
    static void OnFrameBoundary();

    [[nodiscard]] const OverlayRegistry& Images() const;

    void SetOnImagesChanged(OverlayRegistry::OnChangeFn fn, void* user = nullptr);

    void SetSkipLogo(bool skip) noexcept;
    [[nodiscard]] bool SkipLogo() const noexcept;

    [[nodiscard]] std::int64_t FrameCount() const;
    [[nodiscard]] std::uint64_t VSync() const;

    static void SetResidentImagePath(const std::filesystem::path& path);
    [[nodiscard]] static std::uint64_t ResidentImageID() noexcept;

private:
    struct Impl;

    void NotifyRestored(const std::optional<PluginEvents>& events);
    [[nodiscard]] psx::SnapshotError StopAfterFailedRestore();
    Machine(const Game& game, psx::IVideo& video);
    [[nodiscard]] bool PlayLogoMovieImpl();
    static void RunGameTrampoline();

    // Checkpoint and flight-recorder captures run serially at VBlank.
    // Reuse temporary storage, never the caller's completed snapshot.
    [[nodiscard]] psx::SnapshotError AddSnapshotChunks() const;

    std::unique_ptr<Impl> m_impl;
};

} // namespace runtime
