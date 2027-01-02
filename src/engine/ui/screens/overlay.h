#pragma once
#include "engine/ui/screens/ui_module_abi.h"
#include "sdk/runtime/ui_skin.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace modding
{
struct Manifest;
struct ModPack;
} // namespace modding

namespace platform::audio
{
class IAudioOutput;
} // namespace platform::audio

namespace psx
{
class IDiscSource;
} // namespace psx

namespace runtime
{
class CheatSystem;
class CrashReporter;
class DiskWorker;
struct FeedbackEvent;
struct FrameSample;
struct Game;
class IInput;
struct LaunchOverrides;
class MetricsTracker;
class Machine;
class RewindBuffer;
struct RouterOutput;
struct Settings;
struct InspectorSnapshot;
struct SaveStateEnvelope;
} // namespace runtime

namespace ui
{
class Canvas;
class Localization;
class OverlayBridge;
struct OverlayState;

struct OverlayBridgeDeleter
{
    void operator()(OverlayBridge* bridge) const noexcept;
};

using OverlayBridgePtr = std::unique_ptr<OverlayBridge, OverlayBridgeDeleter>;

void SyncRestoredRng(runtime::Machine& machine, runtime::Settings* settings, bool vanilla);

enum class BootPhase : std::uint8_t
{
    Running = 0,
    Picker = 1,
    Fatal = 2,
    CrashRecovery = 3,
};

enum class CrashRecoveryChoice : std::uint8_t
{
    Dismiss = 0,
    Resume = 1,
};

struct ModStoreItem
{
    std::string id;
    std::string name;
    std::string description;
    std::string version;
    std::string installed_version;
    std::string category;
    std::string badge;
    std::string transfer_phase;
    std::string incompatible_reason;
    std::string thumbnail_sprite;
    std::string banner_sprite;
    std::uint64_t bytes = 0U;
    bool restart_required = false;
    bool installed = false;
    bool update_available = false;
    bool incompatible = false;
    bool install_pending = false;
};

enum class ModStoreUpdateKind : std::uint8_t
{
    Catalog,
    Install,
};

struct ModStoreUpdate
{
    ModStoreUpdateKind kind = ModStoreUpdateKind::Catalog;
    bool ok = false;
    std::string id;
    std::string message;
    std::vector<ModStoreItem> items;
};

struct UpdatePromptInfo
{
    std::string current_version;
    std::string latest_version;
    std::string title;
    std::string summary;
    std::string release_notes;
    std::size_t asset_size = 0U;
    bool forced = false;
    bool pending_ready = false;
    bool user_initiated = false;
    std::uint64_t prompt_id = 0U;
};

struct UpdateProgressInfo
{
    std::string phase;
    std::string version;
    std::string error;
    std::size_t downloaded_bytes = 0U;
    std::size_t total_bytes = 0U;
    float fraction = 0.0F;
    bool active = false;
    bool indeterminate = false;
    bool ready_to_restart = false;
    bool failed = false;
};

struct OverlayHostConfig
{
    const runtime::Game* game = nullptr;
    runtime::Machine* machine = nullptr;
    psx::IDiscSource* disc = nullptr;
    runtime::Settings* settings = nullptr;
    runtime::CheatSystem* cheats = nullptr;
    std::function<runtime::MetricsTracker*()> metrics = {};
    runtime::IInput* input = nullptr;
    platform::audio::IAudioOutput* audio = nullptr;
    runtime::DiskWorker* disk_worker = nullptr;
    std::function<runtime::CrashReporter*()> crash_reporter = {};
    Localization* localization = nullptr;
    std::function<runtime::Machine*()> reset_machine = {};
    std::function<runtime::Machine*()> reset_to_title = {};
    std::function<bool()> open_card_save = {};
    std::function<bool()> save_suspend = {};
    /// The rewind feature's buffer, or null while rewind is off. The feature owns it (allocated on
    /// enable, freed on disable), so callers must not cache the pointer across settings changes.
    std::function<runtime::RewindBuffer*()> rewind_buffer = {};
    std::function<runtime::SaveStateEnvelope()> save_envelope = {};
    std::function<void(const runtime::SaveStateEnvelope&)> restore_save_envelope = {};
    std::function<void()> on_settings_changed = {};
    std::function<void()> test_feedback = {};
    std::function<void(const runtime::FeedbackEvent&)> push_feedback = {};
    std::filesystem::path settings_file;
    const runtime::LaunchOverrides* launch_overrides = nullptr;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    std::filesystem::path guides_dir = {};
    std::filesystem::path guide_bookmarks_file = {};
    std::string initial_surface;
    std::string open_menu;
    std::vector<std::string> languages = {};
    std::function<int()> language_index = {};
    std::function<bool(int)> select_language = {};
    bool force_fast_cd_load = false;
    bool offscreen = false;
    bool vanilla = false;
    bool ra_hardcore = false;
    std::function<bool()> is_hardcore = {};
    std::function<std::string()> achievements_status = {};
    std::function<void()> achievements_logout = {};
};

// Optional typed view adapter for hosts that also expose pack metadata alongside script manifests.
struct OverlayModLookup
{
    struct View
    {
        const modding::Manifest* manifest = nullptr;
        const modding::ModPack* pack = nullptr;
        bool started = false;
        bool media_mounted = false;
    };

    std::function<View(std::size_t)> lookup;

    const modding::Manifest* operator()(std::size_t index) const { return lookup(index).manifest; }
};

struct OverlayModsConfig
{
    std::function<const runtime::SkinImages&()> skin_images = {};
    std::function<bool()> script_hud_visible = {};
    std::function<void(const Canvas&)> script_hud = {};
    std::function<std::size_t()> count = {};
    std::function<std::string(std::size_t)> name = {};
    std::function<std::string(std::size_t)> help = {};
    std::function<bool(std::size_t)> enabled = {};
    std::function<const modding::Manifest*(std::size_t)> info = {};
    std::function<OverlayModLookup::View(std::size_t)> lookup = {};
    std::function<bool(std::size_t)> needs_consent = {};
    std::function<bool(std::size_t)> consent = {};
    std::function<int(std::size_t, std::size_t)> setting = {};
    std::function<void(std::size_t, std::size_t)> action = {};
    std::function<void(std::size_t)> reset_settings = {};
    std::function<bool(std::size_t, std::size_t, int)> set_setting = {};
    std::function<bool(std::size_t)> toggle = {};
    std::function<std::string()> manifest = {};
    std::function<std::string(std::vector<ModStoreItem>&)> store_refresh = {};
    std::function<std::pair<bool, std::string>(std::string_view)> store_install = {};
    std::function<std::pair<bool, std::string>(std::string_view)> store_remove = {};
    /// Background mod store operations: start a job, poll completed updates, and query busy state.
    std::function<bool()> store_refresh_async = {};
    std::function<bool(std::string_view)> store_install_async = {};
    std::function<std::vector<ModStoreUpdate>()> store_poll = {};
    std::function<bool()> store_busy = {};
};

struct OverlayDevConfig
{
    std::filesystem::path ui_root;
    std::function<std::pair<bool, std::string>(std::string_view)> console_eval_lua = {};
    std::function<std::optional<std::string>(std::string_view, std::string_view)>
        console_script_cmd = {};
    std::function<std::vector<std::pair<std::string, std::string>>()> console_script_cmds = {};
    std::function<std::string()> console_mods_list = {};
    std::function<std::string()> console_mods_reload = {};
    std::function<std::pair<bool, std::string>(std::string_view)> reload = {};
    std::function<std::string(std::string_view)> watch_cmd = {};
    std::function<runtime::InspectorSnapshot()> read_inspector = {};
    std::function<void()> metrics_reset = {};
};

struct OverlayUpdaterConfig
{
    std::function<std::string()> status = {};
    std::function<void()> check_async = {};
    std::function<void()> stage_next_launch_async = {};
    std::function<void()> force_reinstall_async = {};
    std::function<void()> verify_files_async = {};
    std::function<void()> apply_now_async = {};
    std::function<void()> cancel = {};
    std::function<void(std::string_view)> skip_version = {};
    std::function<void()> clear_skip_version = {};
    std::function<void(std::string_view)> on_channel_change = {};
    std::function<std::optional<UpdatePromptInfo>()> poll = {};
    std::function<UpdateProgressInfo()> progress = {};
};

struct OverlayConfig
{
    OverlayHostConfig host{};
    OverlayModsConfig mods{};
    OverlayDevConfig dev{};
    OverlayUpdaterConfig updater{};
};

class OverlayController final : public IOverlayRuntime
{
public:
    OverlayController();
    ~OverlayController() override;

    OverlayController(const OverlayController&) = delete;
    OverlayController& operator=(const OverlayController&) = delete;

    void Install(const OverlayConfig& config) override;
    void Close() override;
    [[nodiscard]] bool IsInstalled() const noexcept override;
    [[nodiscard]] CrashRecoveryChoice RunCrashRecovery(std::string_view summary,
                                                       const std::filesystem::path& crash_folder,
                                                       const std::filesystem::path& resume_zip,
                                                       bool can_resume) override;

    [[nodiscard]] bool IsPaused() const override;
    [[nodiscard]] unsigned FastForwardSteps() const override;
    [[nodiscard]] bool IsUncappedFastForward() const override;

    void ShowMessage(std::string_view message) override;
    void ShowToast(std::string_view message, std::string_view style = "info") override;
    void PlayCue(std::string_view cue) override;
    void StepPaused() override;
    [[nodiscard]] bool ProcessPendingSaveState() override;
    void StepPendingCardSave() override;
    [[nodiscard]] bool ApplyCardSavePadOverride(std::uint16_t& pad_port1) noexcept override;
    std::uint16_t FilterTitleSettingsPad(std::uint16_t pad) override;
    void PollFastForward(const runtime::RouterOutput& router) override;
    void AfterVBlank(const runtime::RouterOutput& router, bool presented,
                     const runtime::FrameSample& sample, bool allow_rewind_capture = true,
                     FastForwardPoll ff_poll = FastForwardPoll::PollNow) override;
    void ResetRewindHistory(std::uint64_t current_vsync) override;

    [[nodiscard]] UIHotReloadSnapshot CaptureHotReloadState() const noexcept override;
    void RestoreHotReloadState(const UIHotReloadSnapshot& state) noexcept override;

    [[nodiscard]] OverlayState& State() noexcept { return *m_state; }

    [[nodiscard]] const OverlayState& State() const noexcept { return *m_state; }

private:
    std::unique_ptr<OverlayState> m_state;
    OverlayBridgePtr m_bridge;
};

using DiscCheck = std::function<std::string(const std::filesystem::path&)>;

std::string WrongDiscSentence(const std::optional<std::string>& found, const runtime::Game& game,
                              std::string_view reason);
bool AskForDisc(const runtime::Game& game, std::string_view message, const DiscCheck& check,
                const std::filesystem::path& settings_file = {},
                runtime::Settings* settings = nullptr);
void ShowFatal(const runtime::Game& game, std::string_view sentence);

void RunBootFatal(const runtime::Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path);

} // namespace ui
