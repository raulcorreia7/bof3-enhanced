#pragma once

#include "compat/psx/memcard/memcard.h"
#include "engine/achievements/probe.h"
#include "engine/cheats/cheats.h"
#include "engine/core/enhancement_policy.h"
#include "engine/dev/hot_reload.h"
#include "engine/diagnostics/audio_recorder.h"
#include "engine/diagnostics/observe.h"
#include "engine/diagnostics/spu_log.h"
#include "engine/features/registry.h"
#include "engine/feedback/feedback_sinks.h"
#include "engine/input/host_input.h"
#include "engine/io/worker.h"
#include "engine/platform/audio/audio_out.h"
#include "engine/platform/video/upscaler_module_abi.h"
#include "engine/runtime/dynamic_module.h"
#include "engine/runtime/machine.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/ui_module_abi.h"
#include "engine/ui/toolkit/localization.h"
#include "hosts/enhanced/session_mods.h"
#include "hosts/enhanced/session_updater.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform
{
class IWindowHost;

namespace gfx
{
class IHostVideo;
}

namespace input
{
class IPadInputSource;
}
} // namespace platform

namespace runtime
{
class AssetSource;
class BoundedByteLruCache;
class DigestLogger;
struct Game;
class GameModuleSlot;
class Machine;

using UIModuleSlot = DynamicModuleSlot<ui::UIModuleHost, ui::UIModuleDescriptor>;
using UpscalerModuleSlot =
    DynamicModuleSlot<platform::gfx::UpscalerModuleHost, platform::gfx::UpscalerModuleDescriptor>;
}

namespace psx
{
class IDiscSource;
}

namespace runtime
{

class AsyncCardStore final : public psx::ICardStore
{
public:
    void Configure(std::filesystem::path save_dir, DiskWorker* worker)
    {
        m_disk.SetSaveDir(std::move(save_dir));
        m_worker = worker;
    }

    void SetCardName(int port, std::string_view name) { m_disk.SetCardName(port, name); }

    [[nodiscard]] const std::string& CardName(int port) const noexcept
    {
        return m_disk.CardName(port);
    }

    [[nodiscard]] bool Active() const { return m_disk.Active(); }

    void EnsureReady() override { m_disk.EnsureReady(); }

    [[nodiscard]] psx::CardReadStatus Read(int port, std::vector<std::uint8_t>& out) override
    {
        if (m_worker != nullptr)
        {
            m_worker->Flush();
        }
        return m_disk.Read(port, out);
    }

    bool Write(int port, std::span<const std::uint8_t> data) override;

private:
    psx::DiskCardStore m_disk;
    DiskWorker* m_worker = nullptr;
};

class DigestLogSystem final : public IFeature
{
public:
    DigestLogSystem() = default;
    ~DigestLogSystem() override;

    DigestLogSystem(const DigestLogSystem&) = delete;
    DigestLogSystem& operator=(const DigestLogSystem&) = delete;
    DigestLogSystem(DigestLogSystem&&) = delete;
    DigestLogSystem& operator=(DigestLogSystem&&) = delete;

    void SetPath(std::filesystem::path path) { m_path = std::move(path); }

    [[nodiscard]] std::string_view Name() const noexcept override { return "digest_log"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override;

    void Enable() override;

    [[nodiscard]] bool Start() override
    {
        Enable();
        return IsEnabled();
    }

    void Disable() override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] DigestLogger* Logger() noexcept { return m_logger.get(); }

private:
    std::filesystem::path m_path;
    std::unique_ptr<DigestLogger> m_logger;
};

class OverlayHost
{
public:
    [[nodiscard]] bool Bind(const ui::UIModuleDescriptor* descriptor)
    {
        Destroy();
        if (descriptor == nullptr || descriptor->create_overlay == nullptr)
        {
            return false;
        }
        m_instance = descriptor->create_overlay();
        if (m_instance == nullptr)
        {
            return false;
        }
        m_descriptor = descriptor;
        return true;
    }

    void Destroy() noexcept
    {
        if (m_instance != nullptr && m_descriptor != nullptr &&
            m_descriptor->destroy_overlay != nullptr)
        {
            m_descriptor->destroy_overlay(m_instance);
        }
        m_instance = nullptr;
        m_descriptor = nullptr;
    }

    OverlayHost() = default;

    ~OverlayHost() { Destroy(); }

    OverlayHost(const OverlayHost&) = delete;
    OverlayHost& operator=(const OverlayHost&) = delete;

    [[nodiscard]] const ui::UIModuleDescriptor* Descriptor() const noexcept { return m_descriptor; }

    void Install(const ui::OverlayConfig& config)
    {
        if (m_instance != nullptr)
        {
            m_instance->Install(config);
        }
    }

    void Close()
    {
        if (m_instance != nullptr)
        {
            m_instance->Close();
        }
    }

    [[nodiscard]] bool IsInstalled() const noexcept
    {
        return m_instance != nullptr && m_instance->IsInstalled();
    }

    [[nodiscard]] ui::CrashRecoveryChoice
    RunCrashRecovery(std::string_view summary, const std::filesystem::path& crash_folder,
                     const std::filesystem::path& resume_zip, bool can_resume)
    {
        return m_instance != nullptr
                   ? m_instance->RunCrashRecovery(summary, crash_folder, resume_zip, can_resume)
                   : ui::CrashRecoveryChoice::Dismiss;
    }

    [[nodiscard]] bool IsPaused() const { return m_instance != nullptr && m_instance->IsPaused(); }

    [[nodiscard]] unsigned FastForwardSteps() const
    {
        return m_instance != nullptr ? m_instance->FastForwardSteps() : 1U;
    }

    [[nodiscard]] bool IsUncappedFastForward() const
    {
        return m_instance != nullptr && m_instance->IsUncappedFastForward();
    }

    void ShowMessage(std::string_view message)
    {
        if (m_instance != nullptr)
        {
            m_instance->ShowMessage(message);
        }
    }

    void ShowToast(std::string_view message, std::string_view style = "info")
    {
        if (m_instance != nullptr)
        {
            m_instance->ShowToast(message, style);
        }
    }

    void PlayCue(std::string_view cue)
    {
        if (m_instance != nullptr)
        {
            m_instance->PlayCue(cue);
        }
    }

    void StepPaused()
    {
        if (m_instance != nullptr)
        {
            m_instance->StepPaused();
        }
    }

    [[nodiscard]] bool ProcessPendingSaveState()
    {
        return m_instance != nullptr && m_instance->ProcessPendingSaveState();
    }

    void StepPendingCardSave()
    {
        if (m_instance != nullptr)
        {
            m_instance->StepPendingCardSave();
        }
    }

    [[nodiscard]] bool ApplyCardSavePadOverride(std::uint16_t& pad_port1) noexcept
    {
        return m_instance != nullptr && m_instance->ApplyCardSavePadOverride(pad_port1);
    }

    std::uint16_t FilterTitleSettingsPad(std::uint16_t pad)
    {
        return m_instance != nullptr ? m_instance->FilterTitleSettingsPad(pad) : pad;
    }

    void PollFastForward(const RouterOutput& router)
    {
        if (m_instance != nullptr)
        {
            m_instance->PollFastForward(router);
        }
    }

    void AfterVBlank(const RouterOutput& router, bool presented, const FrameSample& sample,
                     bool allow_rewind_capture = true,
                     ui::FastForwardPoll ff_poll = ui::FastForwardPoll::PollNow)
    {
        if (m_instance != nullptr)
        {
            m_instance->AfterVBlank(router, presented, sample, allow_rewind_capture, ff_poll);
        }
    }

    void ResetRewindHistory(std::uint64_t current_vsync)
    {
        if (m_instance != nullptr)
        {
            m_instance->ResetRewindHistory(current_vsync);
        }
    }

    [[nodiscard]] ui::UIHotReloadSnapshot CaptureHotReloadState() const noexcept
    {
        return m_instance != nullptr ? m_instance->CaptureHotReloadState()
                                     : ui::UIHotReloadSnapshot{};
    }

    void RestoreHotReloadState(const ui::UIHotReloadSnapshot& state) noexcept
    {
        if (m_instance != nullptr)
        {
            m_instance->RestoreHotReloadState(state);
        }
    }

private:
    const ui::UIModuleDescriptor* m_descriptor = nullptr;
    ui::IOverlayRuntime* m_instance = nullptr;
};

enum class StartSnapshotMode : std::uint8_t
{
    None,
    Suspend,
    CrashBackup,
    Explicit,
};

enum class SuspendState : std::uint8_t
{
    Normal,
    RestoreFailed,
};

struct BootState
{
    StartSnapshotMode snapshot_mode = StartSnapshotMode::None;
    SuspendState suspend_state = SuspendState::Normal;
    bool first_run_defaults = false;
    bool safe_mode = false;
    bool boot_lock_cleared = false;
    std::filesystem::path boot_lock_path;

    [[nodiscard]] bool IsCrashBackupRestore() const noexcept
    {
        return snapshot_mode == StartSnapshotMode::CrashBackup;
    }

    [[nodiscard]] bool SuspendRestoreFailed() const noexcept
    {
        return suspend_state == SuspendState::RestoreFailed;
    }

    void ClearBootLock() noexcept
    {
        if (boot_lock_cleared || boot_lock_path.empty())
        {
            return;
        }
        boot_lock_cleared = true;
        std::error_code ec;
        std::filesystem::remove(boot_lock_path, ec);
    }
};

struct Session
{
    Session() noexcept;
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    runtime::Probe achievements;
    platform::audio::AudioOut live_audio;
    platform::audio::NullAudioOutput null_audio;
    std::unique_ptr<platform::IWindowHost> window_host;
    std::unique_ptr<platform::input::IPadInputSource> input_backend;
    const runtime::Game* game = nullptr;
    runtime::GameModuleSlot* game_module_slot = nullptr;
    UIModuleSlot* ui_module_slot = nullptr;
    UpscalerModuleSlot* upscaler_module_slot = nullptr;
    psx::IDiscSource* active_disc = nullptr;
    platform::gfx::IHostVideo* active_video = nullptr;
    std::optional<ReloadCategory> pending_reload;
    std::unique_ptr<IHotReloadManager> hot_reload = CreateHotReloadManager();
    std::unique_ptr<runtime::Machine> machine;
    std::int64_t frame = 0;
    std::int64_t vsyncs = 0;
    std::int64_t next_flight_snapshot_frame = 1;
    std::optional<runtime::StartSnapshot> start_snapshot;
    BootState boot;
    OverlayHost overlay;
    SessionUpdater updater;
    SPULogger spu_log;
    HudController hud;
    InputDisplayController input_display;
    ScreenshotController screenshot;
    WidescreenController widescreen;
    VideoFiltersSystem video_filters;
    TextureScaleSystem texture_scale;
    AudioFiltersSystem audio_filters;
    AudioRecorder audio_out;
    FeatureRegistry features;
    FastForwardController fast_forward;
    RewindSystem rewind;
    std::filesystem::path executable;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    std::vector<std::string> launch_args;
    std::vector<bool> dumped;
    CheatSystem cheats;
    CompositeFeedbackSink feedback_sink;
    FeedbackSystem feedback;
    SessionModsPtr mods;
    FastStoryController fast_story;
    DigestLogSystem digest_log;
    DiskWorker disk_worker;
    ui::Localization localization;
    AsyncCardStore async_card_store;
    InputScript script;
    CrashBackupSystem crash_backup;
    BattleFastForwardController battle_ff;
    LogoSkipController logo_skip;
    AutoSaveAreaSystem auto_save_area;
    Settings settings;
    LaunchOverrides launch_overrides;
    CrashRecorderSystem flight;
    SessionObserver observer;
    Options options;
    std::shared_ptr<AssetSource> asset_vfs;
    std::shared_ptr<BoundedByteLruCache> asset_cache;
    std::string asset_fingerprint;
    std::string disc_sha256;
    std::unique_ptr<IHostInput> input = CreateHostInput();
    std::uint32_t soak_state = 0;
    platform::audio::IAudioOutput* active_audio = nullptr;
    int soak_hold = 0;
    std::uint16_t soak_buttons = 0;
    bool sim_setup_pending = false;
    bool dump_failed = false;
    bool ra_hardcore_enforced = false;
    bool update_relaunch_pending = false;

    [[nodiscard]] platform::audio::IAudioOutput& Audio() noexcept
    {
        return active_audio != nullptr ? *active_audio
                                       : static_cast<platform::audio::IAudioOutput&>(null_audio);
    }

    [[nodiscard]] const platform::audio::IAudioOutput& Audio() const noexcept
    {
        return active_audio != nullptr
                   ? *active_audio
                   : static_cast<const platform::audio::IAudioOutput&>(null_audio);
    }

    [[nodiscard]] std::string CommandName() const { return executable.stem().string(); }

    [[nodiscard]] bool RequiredSnapshotPending() const
    {
        return start_snapshot.has_value() && !options.load_snapshot.empty();
    }
};

[[nodiscard]] bool Windowed(const Options& options);
[[nodiscard]] bool LoadInputScript(Session& app);
[[nodiscard]] std::unique_ptr<psx::IDiscSource> OpenDisc(Session& app,
                                                         const std::filesystem::path& settings_dir);
void MountSessionVFS(Session& app, const std::filesystem::path& exe_dir,
                     std::unique_ptr<psx::IDiscSource>& disc);
[[nodiscard]] bool PrepareFeatures(Session& app, const psx::IDiscSource& disc);
[[nodiscard]] bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc,
                                        platform::gfx::IHostVideo& video);
void ReportMissingBodies(const runtime::OverlayRegistry& overlays, bool list);
[[nodiscard]] bool PrepareToRun(Session& app, psx::IDiscSource& disc);
[[nodiscard]] bool PrepareInitialSimOptions(Session& app);
[[nodiscard]] std::string SetupFailureMessage(std::string_view command);
void FatalSessionError(const Session& app, std::string_view sentence);
void ApplyGameFixes(const Session& app);
void ApplySessionRules(const Session& app);
[[nodiscard]] core::EnhancementPolicy SessionPolicy(const Session& app) noexcept;
[[nodiscard]] bool SessionAssistsLocked(const Session& app) noexcept;
void SyncSessionAssistPolicy(Session& app);
bool OpenCardSave(Session& app);
void UpdateFlightRuntimeSettings(Session& app) noexcept;
void FailCrashBackupRestore(Session& app, std::string_view reason, bool restart_required);

void RunGameLoop(Session& app, platform::gfx::IHostVideo& video,
                 std::chrono::steady_clock::time_point started);

void TrySaveSuspendState(const Session& app, const runtime::Machine& machine);
bool TryWriteSaveSnapshot(const Session& app, int status);
void ShutdownSession(Session& app, int status, const char* why);

// Cross-TU session boot/binding helpers shared between session_boot.cpp and session_bindings.cpp.
void SyncEffectiveMotion(const Session& app) noexcept;
void SyncMemCardSelection(Session& app);
[[nodiscard]] SaveStateEnvelope BuildCurrentSaveEnvelope(const Session& app);
[[nodiscard]] runtime::ProbeConfig BuildAchievementsConfig(const Session& app);
void ApplyRuntimeSettings(const Session& app, bool locked,
                          platform::audio::IAudioOutput* audio = nullptr);
void OnOverlaySettingsChanged(Session& app);
void InstallWindowedServices(Session& app, psx::IDiscSource& disc,
                             platform::gfx::IHostVideo& video);
void HoldHangWatch(Session& app, bool held) noexcept;
void BeginCrashBackupSession(Session& app);
[[nodiscard]] bool RegisterGameplayFeatures(Session& app);
[[nodiscard]] bool RegisterDisplayAndToolFeatures(Session& app);
[[nodiscard]] bool EnableRunFeatures(Session& app);
[[noreturn]] void FinishOnHang(int status, const char* reason, void* user);
[[nodiscard]] std::filesystem::path ResolveCrashRoot(const Session& app);
[[nodiscard]] std::filesystem::path ResolveBackupDir(const Session& app);
[[nodiscard]] bool PrepareInitialSnapshot(Session& app);

// WebAssembly browser bridge helpers (implemented in session_web_bridge.cpp).
[[nodiscard]] bool WebPaused() noexcept;
[[nodiscard]] bool ConsumeWebResetRequested() noexcept;
[[nodiscard]] int WebTurboFactor() noexcept;
[[nodiscard]] std::uint16_t WebVirtualPad() noexcept;
void RecordWebFrameSample(const FrameSample& sample) noexcept;
void AttachWebSession(Session& app, platform::gfx::IHostVideo& video) noexcept;
void DetachWebSession() noexcept;

struct ScopedWebSession
{
    ScopedWebSession(Session& app, platform::gfx::IHostVideo& video) noexcept
    {
        AttachWebSession(app, video);
    }

    ~ScopedWebSession() noexcept { DetachWebSession(); }
};

} // namespace runtime
