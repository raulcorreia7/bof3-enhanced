#pragma once

#include "app/enhanced/engine_services.h"
#include "app/enhanced/session_mods.h"
#include "app/enhanced/session_updater.h"
#include "console/memcard.h"

#include "engine/asset_cache.h"
#include "engine/asset_source.h"
#include "engine/dev/hot_reload.h"
#include "engine/diagnostics/audio_recorder.h"
#include "engine/diagnostics/observe.h"
#include "engine/diagnostics/spu_log.h"
#include "engine/feedback/feedback_sinks.h"
#include "engine/input/host_input.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/settings/options.h"
#include "engine/worker.h"
#include "features/achievements/probe.h"
#include "features/cheats/cheats.h"
#include "features/registry.h"
#include "platform/audio/audio_out.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/game.h"
#include "runtime/machine.h"
#include "ui/screens/overlay.h"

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
class IHostVideo;
}

namespace runtime
{
class GameModuleSlot;
}

namespace psx
{
class IDiscSource;
}

namespace runtime
{

class CAsyncCardStore final : public psx::ICardStore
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
    psx::CDiskCardStore m_disk;
    DiskWorker* m_worker = nullptr;
};

class CDigestLogFeature final : public IFeature
{
public:
    void SetPath(std::filesystem::path path) { m_path = std::move(path); }

    [[nodiscard]] std::string_view Name() const noexcept override { return "digest_log"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override
    {
        return m_logger != nullptr && m_logger->IsOpen();
    }

    void Enable() override;

    [[nodiscard]] bool Start() override
    {
        Enable();
        return IsEnabled();
    }

    void Disable() override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override
    {
        return m_logger ? sizeof(platform::DigestLogger) : 0U;
    }

    [[nodiscard]] platform::DigestLogger* Logger() noexcept { return m_logger.get(); }

private:
    std::filesystem::path m_path;
    std::unique_ptr<platform::DigestLogger> m_logger;
};

struct Session
{
    runtime::Probe achievements;
    platform::AudioOut live_audio;
    const runtime::Game* game = nullptr;
    runtime::GameModuleSlot* game_module_slot = nullptr;
    psx::IDiscSource* active_disc = nullptr;
    platform::IHostVideo* active_video = nullptr;
    HotReloadManager hot_reload;
    std::unique_ptr<runtime::Machine> machine;
    std::int64_t frame = 0;
    std::int64_t vsyncs = 0;
    std::int64_t next_flight_snapshot_frame = 1;
    std::optional<runtime::StartSnapshot> start_snapshot;
    bool suspend_restore_failed = false;
    bool crash_backup_restore = false;
    bool first_run_defaults = false;
    bool safe_mode_active = false;
    bool boot_lock_cleared = false;
    std::filesystem::path boot_lock_path;
    OverlayController overlay;
    SessionUpdater updater;
    SPULogger spu_log;
    CHudFeature hud;
    CInputDisplayFeature input_display;
    CScreenshotFeature screenshot;
    CWidescreenFeature widescreen;
    CVideoFiltersFeature video_filters;
    CTextureScaleFeature texture_scale;
    CAudioFiltersFeature audio_filters;
    AudioRecorder audio_out;
    CFeatureRegistry features;
    CFastForwardFeature fast_forward;
    CRewindFeature rewind;
    std::filesystem::path executable;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    std::vector<std::string> launch_args;
    std::vector<bool> dumped;
    CCheats cheats;
    CompositeFeedbackSink feedback_sink;
    CFeedbackFeature feedback;
    SessionModsPtr mods;
    CFastStoryFeature fast_story;
    CDigestLogFeature digest_log;
    DiskWorker disk_worker;
    ui::Localization localization;
    CAsyncCardStore async_card_store;
    InputScript script;
    CCrashBackupFeature crash_backup;
    CBattleFastForwardFeature battle_ff;
    CLogoSkipFeature logo_skip;
    CAutoSaveAreaFeature auto_save_area;
    Settings settings;
    LaunchOverrides launch_overrides;
    CCrashRecorderFeature flight;
    SessionObserver observer;
    Options options;
    std::shared_ptr<AssetSource> asset_vfs;
    std::shared_ptr<BoundedByteLruCache> asset_cache;
    std::string asset_fingerprint;
    std::string disc_sha256;
    CSDLInput input;
    std::uint32_t soak_state = 0;
    EngineServices services;
    int soak_hold = 0;
    std::uint16_t soak_buttons = 0;
    bool sim_setup_pending = false;
    bool dump_failed = false;
    bool ra_hardcore_enforced = false;
    bool update_relaunch_pending = false;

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
void MountSessionVFS(Session& app, const std::filesystem::path& exe_dir, const runtime::Game& game,
                     std::unique_ptr<psx::IDiscSource>& disc);
[[nodiscard]] bool PrepareFeatures(Session& app, const psx::IDiscSource& disc);
[[nodiscard]] bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc,
                                        platform::IHostVideo& video);
void ReportMissingBodies(const runtime::OverlayRegistry& overlays, bool list);
[[nodiscard]] bool PrepareToRun(Session& app, psx::IDiscSource& disc);
[[nodiscard]] bool PrepareInitialSimOptions(Session& app);
[[nodiscard]] std::string SetupFailureMessage(std::string_view command);
void FatalSessionError(const Session& app, std::string_view sentence);
void ApplyGameFixes(const Session& app);
void ApplySessionRules(const Session& app);
[[nodiscard]] bool SessionAssistsLocked(const Session& app) noexcept;
void SyncSessionAssistPolicy(Session& app);
bool OpenCardSave(Session& app);
void UpdateFlightRuntimeSettings(Session& app) noexcept;
void FailCrashBackupRestore(Session& app, std::string_view reason, bool restart_required);

void RunGameLoop(Session& app, platform::IHostVideo& video,
                 std::chrono::steady_clock::time_point started);

void TrySaveSuspendState(const Session& app, const runtime::Machine& machine);
bool TryWriteSaveSnapshot(const Session& app, int status);
void ShutdownSession(Session& app, int status, const char* why);

} // namespace runtime
