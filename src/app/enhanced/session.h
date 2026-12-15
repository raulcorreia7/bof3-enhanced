#pragma once

#include "console/memcard.h"

#include "features/achievements/probe.h"
#include "runtime/diagnostics/audio_recorder.h"
#if BOF3_FEATURE_CHEATS
#include "features/cheats/cheats.h"
#endif
#include "features/registry.h"
#include "runtime/input/input_sdl.h"
#include "runtime/input/keybindings.h"
#ifdef BOF3_MOD_MANAGER
#include "features/mods/mod_manager.h"
#include "features/mods/script_session.h"
#endif
#include "base/worker.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/diagnostics/observe.h"
#include "runtime/diagnostics/spu_log.h"
#include "runtime/game.h"
#include "runtime/machine.h"
#include "runtime/settings/options.h"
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
    AudioOut live_audio;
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
#if BOF3_FEATURE_HUD
    CHudFeature hud;
#endif
#if BOF3_FEATURE_INPUT_DISPLAY
    CInputDisplayFeature input_display;
#endif
#if BOF3_FEATURE_SCREENSHOT
    CScreenshotFeature screenshot;
#endif
#if BOF3_FEATURE_WIDESCREEN
    CWidescreenFeature widescreen;
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    CVideoFiltersFeature video_filters;
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    CTextureScaleFeature texture_scale;
#endif
#if BOF3_FEATURE_AUDIO_FILTERS
    CAudioFiltersFeature audio_filters;
#endif
    AudioRecorder audio_out;
    CFeatureRegistry features;
#if BOF3_FEATURE_FAST_FORWARD
    CFastForwardFeature fast_forward;
#endif
#if BOF3_FEATURE_REWIND
    CRewindFeature rewind;
#endif
    std::filesystem::path executable;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    std::vector<bool> dumped;
#if BOF3_FEATURE_CHEATS
    CCheats cheats;
#endif
#ifdef BOF3_MOD_MANAGER
    ModManager mods;
    std::unique_ptr<ScriptSession> scripts;
#endif
#if BOF3_FEATURE_FAST_STORY
    CFastStoryFeature fast_story;
#endif
    CDigestLogFeature digest_log;
    CAsyncCardStore async_card_store;
    InputScript script;
#if BOF3_FEATURE_CRASH_BACKUP
    CCrashBackupFeature crash_backup;
#endif
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    CBattleFastForwardFeature battle_ff;
#endif
#if BOF3_FEATURE_SKIP_LOGO
    CLogoSkipFeature logo_skip;
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    CAutoSaveAreaFeature auto_save_area;
#endif
    Settings settings;
    LaunchOverrides launch_overrides;
#if BOF3_FEATURE_CRASH_RECORDER
    CCrashRecorderFeature flight;
#endif
    SessionObserver observer;
    Options options;
    std::string asset_fingerprint;
    CSDLInput input;
    std::uint32_t soak_state = 0;
    int soak_hold = 0;
    std::uint16_t soak_buttons = 0;
    bool sim_setup_pending = false;
    bool dump_failed = false;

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
[[nodiscard]] bool PrepareFeatures(Session& app, const psx::IDiscSource& disc);
[[nodiscard]] bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc,
                                        frontend::IHostVideo& video);
void ReportMissingBodies(const machine::OverlayRegistry& overlays, bool list);
[[nodiscard]] bool PrepareToRun(Session& app, psx::IDiscSource& disc);
[[nodiscard]] bool PrepareInitialSimOptions(Session& app);
[[nodiscard]] std::string SetupFailureMessage(std::string_view command);
void FatalSessionError(const Session& app, std::string_view sentence);
void ApplyGameFixes(const Session& app);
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
