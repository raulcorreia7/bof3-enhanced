#pragma once

#include "console/memcard.h"

#include "engine/asset_cache.h"
#include "engine/asset_source.h"
#include "engine/diagnostics/audio_recorder.h"
#include "engine/input/host_input.h"
#include "engine/input/keybindings.h"
#include "features/achievements/probe.h"
#include "features/cheats/cheats.h"
#include "features/registry.h"
#ifdef BOF3_MOD_MANAGER
  #include "features/mods/mod_manager.h"
  #include "features/mods/script_session.h"
#endif
#include "engine/diagnostics/observe.h"
#include "engine/diagnostics/spu_log.h"
#include "engine/localization.h"
#include "engine/settings/options.h"
#include "engine/worker.h"
#ifdef BOF3_MOD_STORE_HTTP
  #include "engine/update.h"
  #include "engine/update_worker.h"
#endif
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

namespace frontend
{
class IHostVideo;
}

namespace psx
{
class IDiscSource;
}

namespace engine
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
        return m_logger ? sizeof(frontend::DigestLogger) : 0U;
    }

    [[nodiscard]] frontend::DigestLogger* Logger() noexcept { return m_logger.get(); }

private:
    std::filesystem::path m_path;
    std::unique_ptr<frontend::DigestLogger> m_logger;
};

struct Session
{
    achievements::Probe achievements;
    frontend::AudioOut live_audio;
    const machine::Game* game = nullptr;
    std::unique_ptr<machine::Machine> machine;
    std::int64_t frame = 0;
    std::int64_t vsyncs = 0;
    std::int64_t next_flight_snapshot_frame = 1;
    std::optional<machine::StartSnapshot> start_snapshot;
    bool suspend_restore_failed = false;
    bool crash_backup_restore = false;
    bool first_run_defaults = false;
    OverlayController overlay;
    SpuLogger spu_log;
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
    UpdateUiStatus update_ui_status;
    std::filesystem::path update_install_dir;
    std::filesystem::path update_prepared_new_dir;
    std::filesystem::path update_backup_dir;
    std::vector<std::string> launch_args;
    bool restart_requested = false;
#ifdef BOF3_MOD_STORE_HTTP
    std::unique_ptr<UpdateWorker> update_worker;
#endif
    std::vector<bool> dumped;
    CCheats cheats;
#ifdef BOF3_MOD_MANAGER
    ModManager mods;
    std::unique_ptr<ScriptSession> scripts;
#endif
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
    int soak_hold = 0;
    std::uint16_t soak_buttons = 0;
    bool sim_setup_pending = false;
    bool dump_failed = false;
    bool ra_hardcore_enforced = false;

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
void MountSessionVfs(Session& app, const std::filesystem::path& exe_dir, const machine::Game& game,
                     std::unique_ptr<psx::IDiscSource>& disc);
[[nodiscard]] bool PrepareFeatures(Session& app, const psx::IDiscSource& disc);
[[nodiscard]] bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc,
                                        frontend::IHostVideo& video);
void ReportMissingBodies(const machine::OverlayRegistry& overlays, bool list);
[[nodiscard]] bool PrepareToRun(Session& app, psx::IDiscSource& disc);
[[nodiscard]] bool PrepareInitialSimOptions(Session& app);
[[nodiscard]] std::string SetupFailureMessage(std::string_view command);
void FatalSessionError(const Session& app, std::string_view sentence);
void ApplyGameFixes(const Session& app);
[[nodiscard]] bool SessionAssistsLocked(const Session& app) noexcept;
void SyncSessionAssistPolicy(Session& app);
bool OpenCardSave(Session& app);
void UpdateFlightRuntimeSettings(Session& app) noexcept;
void FailCrashBackupRestore(Session& app, std::string_view reason, bool restart_required);

// Use only the change across one simulated step. A restore or restart starts with a new sample.
[[nodiscard]] std::uint16_t BattleRumble(machine::BattleHealth before, machine::BattleHealth after,
                                         int strength) noexcept;

void RunGameLoop(Session& app, frontend::IHostVideo& video,
                 std::chrono::steady_clock::time_point started);

void TrySaveSuspendState(const Session& app, const machine::Machine& machine);
bool TryWriteSaveSnapshot(const Session& app, int status);
void ShutdownSession(Session& app, int status, const char* why);

} // namespace engine
