#pragma once

#include "base/raii.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/saves/saves.h"
#include "engine/settings/settings_table.h"
#include "features/rewind/rewind.h"
#include "platform/window/host.h"
#include "runtime/machine.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/console.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/pocket_guide.h"
#include "ui/screens/views.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/skin_atlas.h"
#include "ui/toolkit/text_layer.h"
#include "ui/toolkit/theme.h"
#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event;
struct SDL_KeyboardEvent;

namespace engine
{

struct SettingSpec;

enum class OverlayMode : std::uint8_t
{
    Hidden,
    MainMenu,
    RewindBar,
    Radial,
    QuickPause,
    Console,
    PocketGuide,
};

enum class BootValidationKind : std::uint8_t
{
    None = 0,
    Warning,
    Success,
    Error,
};

struct BootDiscEntry
{
    std::filesystem::path path;
    std::string label;
    std::string detail;
    bool exists = false;
};

struct BootPromptState
{
    std::string title;
    std::string subtitle;
    std::string message;
    std::string log_path;
    std::mutex dialog_mutex;
    std::filesystem::path pending_path;
    std::filesystem::path attempted_path;
    std::filesystem::path validated_path;
    const DiscCheck* check = nullptr;
    int focused_btn = 0;
    int picker_focus = 0;
    ui::Vec2 picker_pointer{-1.0F, -1.0F};
    bool accessibility_open = false;
    int accessibility_return_focus = 0;
    std::string accessibility_status;
    bool editing_path = false;
    bool drag_over = false;
    std::string path_input;
    std::string validation_heading;
    std::string validation_detail;
    BootValidationKind validation = BootValidationKind::None;
    std::uint64_t success_deadline_ns = 0U;
    std::vector<BootDiscEntry> recent_discs;
    bool accepted = false;
    bool dismissed = false;
    bool crash_can_resume = false;
    std::filesystem::path crash_folder;
};

struct TitleSettingsState
{
    std::uint16_t last_pad = 0;
    std::uint16_t consumed_pad = 0;
    std::uint8_t confirm_sound_vblanks = 0;
    bool selected = false;
    bool hovered = false;
    bool clicked = false;
    bool opened = false;
    ui::TextureHandle art_texture = ui::kInvalidTexture;
    int art_scale = 0;
    int art_algo = 0;
    ui::Backend::TexFilter art_filter = ui::Backend::TexFilter::PixelArtAA;
};

enum class CardSavePhase : std::uint8_t
{
    Idle = 0,
    Settling = 1,
    Queued = 2,
};

struct PendingCardSave
{
    CardSavePhase phase = CardSavePhase::Idle;
    std::uint32_t settle_vblanks = 0U;
    std::uint32_t cancel_pulse = 0U;
    bool close_field_menu = false;
    bool suspend_pending = false;
    std::string status_label;
};

struct PendingSlotOperation
{
    int slot = 0;
    bool load = false;
    std::uint64_t deadline_ns = 0;
    std::optional<machine::StartSnapshot> snapshot{};
};

struct UpdatePromptState
{
    UpdateUIStatus status;
    bool prompt_visible = false;
    bool progress_visible = false;
    bool auto_check_started = false;
    bool manual_check_pending = false;
    bool later_dismissed = false;
    int focused_button = 0;
    int progress_focus = 0;
    ui::Vec2 pointer{-1.0F, -1.0F};
};

struct OverlayState
{
    OverlayConfig cfg;
    BootPhase boot_phase = BootPhase::Running;
    BootPromptState boot;
    bool installed = false;
    bool gpu_ready = false;
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    SDL_GPUTextureFormat target_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    ui::Localization localization;
    DynamicChoicesRegistry dynamic_choices;
    std::unique_ptr<TextLayer> text_layer;
    std::uint64_t text_revision = 0;
    std::unique_ptr<ui::Backend> backend;
    ui::Backend* active_backend = nullptr;
    ui::SkinAtlas skin_atlas;
    ui::ConsoleState console;
    ui::PocketGuideState pocket_guide;
    UpdatePromptState update;

    OverlayMode mode = OverlayMode::Hidden;
    TitleSettingsState title_settings;
    ui::MenuState menu;
    std::unique_ptr<ui::IMenuHost> menu_host;
    ui::NavSampler nav_sampler;
    ui::NavInput nav;
    ui::NavMask nav_fired = 0;
    ui::Device pad_device = ui::Device::Xbox;
    bool bindings_dirty = false;
    float menu_alpha = 0.0F;
    float ui_anim_sec = 0.0F;
    float skin_idle_sec = 0.0F;
    float intro_fade_elapsed_sec = 0.0F;
    bool intro_fade_active = false;
    bool window_focused = true;
    bool focus_paused = false;
    bool fast_forward_toggled = false;
    bool fast_forward_active = false;
    bool ff_polled_this_tick = false;
    int previous_message_speed = 1;
    int party_editor_char = 0;
    std::vector<ModStoreItem> mod_store_items;
    std::string mod_store_status;
    bool mod_store_loaded = false;

    int active_slot = 1;
    std::optional<PendingSlotOperation> slot_operation;
    PendingCardSave card_save;
    std::array<SaveSlotCard, kSaveStateSlotCount> slots{};
    std::array<bool, kSaveStateSlotCount> slot_dirty{};
    bool settings_save_dirty = false;
    std::uint64_t settings_save_deadline_ns = 0U;
    std::uint64_t last_metrics_refresh_ns = 0U;

    Keybindings bindings = DefaultKeybindings();
    RebindState rebind{};
    RadialMenuState radial{};
    RadialLatch radial_latch{};
    RuntimeMetrics metrics{};
    std::vector<OsdToast> toasts;

    std::uint64_t last_rewind_vsync = 0;
    std::uint64_t rewind_cancel_vsync = 0;
    std::optional<psx::ResumeSites> last_rewind_sites;
    std::vector<std::uint8_t> rewind_cancel_snap;
    bool rewind_has_cancel = false;
    std::size_t rewind_cursor = 0;

    std::uint64_t last_tick_ns = 0;
    bool last_input_gamepad = false;
    bool pending_screenshot = false;
    std::uint32_t last_xruns = 0U;
    std::uint64_t xrun_until_ns = 0U;
    std::uint16_t last_game_pad = 0;
};

namespace overlay_detail
{

inline constexpr float kHalf = 0.5F;

[[nodiscard]] bool OverlayIsPaused(const OverlayState& ov) noexcept;
[[nodiscard]] bool IsInteractiveMode(OverlayMode mode) noexcept;

[[nodiscard]] inline bool AssistsLocked(const OverlayState& ov) noexcept
{
    return ov.cfg.vanilla || ov.cfg.ra_hardcore || (ov.cfg.is_hardcore && ov.cfg.is_hardcore());
}

[[nodiscard]] const std::filesystem::path& OverlayDataDir(const OverlayState& ov) noexcept;
[[nodiscard]] PadDeviceState ActivePadState(const OverlayState& ov);

void PushToast(OverlayState& ov, std::string text, ui::Color4 accent = theme::kAccent);
void SyncEffectiveAudio(const OverlayState& ov);
void SyncEffectiveVsync(const OverlayState& ov);
void ApplyOverlayRuntimeSettings(const OverlayState& ov);
void SaveCurrentSettings(OverlayState& ov);
void SaveCurrentKeybindings(OverlayState& ov);
void SetMode(OverlayState& ov, OverlayMode next);
void OpenMenuOnTab(OverlayState& ov, std::string_view tab_id);
void EnsureMenuHost(OverlayState& ov);
void CloseAllMenus(OverlayState& ov);
[[nodiscard]] machine::TitleMenu ReadTitleMenu(const OverlayState& ov);
void DrawTitleSettings(OverlayState& ov, const ui::UIFrame& frame);
void ReleaseTitleSettingsTexture(OverlayState& ov);
[[nodiscard]] bool HandleTitleSettingsModeChange(OverlayState& ov, OverlayMode previous);

void ReleaseSlotTextures(OverlayState& ov);
void RefreshSlotSummaries(OverlayState& ov);
void RefreshDirtyThumbnails(OverlayState& ov);
void DoSaveSlot(OverlayState& ov, int slot);
void DoLoadSlot(OverlayState& ov, int slot);
[[nodiscard]] bool ProcessPendingSlot(OverlayState& ov, std::uint64_t now_ns);
void CancelWaitingSlotOperation(OverlayState& ov, OverlayMode next);
void RequestCardSave(OverlayState& ov);
void CancelPendingCardSave(OverlayState& ov);
void StepPendingCardSave(OverlayState& ov);
[[nodiscard]] bool ApplyCardSavePad(OverlayState& ov, std::uint16_t& pad_port1) noexcept;
void DoDeleteSlot(OverlayState& ov, int slot);
void DoScreenshot(OverlayState& ov);
void OpenRewindBar(OverlayState& ov);
void CancelRewindBar(OverlayState& ov);
void DiscardRewindCancelPreview(OverlayState& ov);
void ClearRewindHistory(OverlayState& ov, std::uint64_t current_vsync);
[[nodiscard]] RewindBarViewData RewindView(OverlayState& ov);
void ApplyRewindView(OverlayState& ov, const RewindBarViewData& bar);
void MaybeCaptureRewindSnapshot(OverlayState& ov);
[[nodiscard]] core::RewindBuffer* ActiveRewind(const OverlayState& ov) noexcept;
[[nodiscard]] std::size_t RewindFrameCount(const OverlayState& ov) noexcept;
[[nodiscard]] float VBlankSpanSeconds(std::uint64_t from, std::uint64_t to) noexcept;
[[nodiscard]] float RewindBufferedSeconds(const OverlayState& ov) noexcept;

enum class OverlayCommand : std::uint8_t
{
    Resume = 0,
    OpenMenu,
    ToggleMenu,
    ToggleHelp,
    ToggleQuickPause,
    SaveActiveSlot,
    LoadActiveSlot,
    PrevSlot,
    NextSlot,
    OpenRewind,
    ToggleRewind,
    ToggleFastForward,
    CycleFastForwardSpeed,
    ToggleFastStory,
    ToggleFullscreen,
    TakeScreenshot,
    CycleMetricsHud,
    ToggleNoEncounters,
    ToggleFastRun,
    RestoreParty,
    GrantMaxZenny,
    CycleExpMultiplier,
    CycleZennyMultiplier,
    CycleDropRateMultiplier,
    CycleItemMultiplier,
    PromptSoftReset,
    SoftReset,
    OpenConsole,
    ExitGame,
    PromptReturnToTitle,
    ReturnToTitle,
    CardSave,
    TogglePocketGuide,
    Count,
};

struct OverlayCommandInfo
{
    OverlayCommand id = OverlayCommand::Count;
    std::string_view name;
    std::string_view label;
    bool vanilla_disabled = false;
    bool radial_assignable = false;
};

[[nodiscard]] std::span<const OverlayCommandInfo> OverlayCommandCatalog() noexcept;
[[nodiscard]] const OverlayCommandInfo* FindOverlayCommand(std::string_view name) noexcept;
[[nodiscard]] bool CommandDisabledInVanilla(OverlayCommand cmd) noexcept;
void DispatchCommand(OverlayState& ov, OverlayCommand cmd);

void DrawMainMenuShell(OverlayState& ov);
void BuildMenuModel(OverlayState& ov, ui::Model& model);
void ApplyMenuChanges(OverlayState& ov);
[[nodiscard]] bool IsRadialSetting(const SettingSpec& spec) noexcept;
void ExecuteSoftReset(OverlayState& ov);
void ExecuteReturnToTitle(OverlayState& ov);
void OpenSoftResetDialog(OverlayState& ov);
void OpenReturnToTitleDialog(OverlayState& ov);

void OpenConsole(OverlayState& ov);
void DrawConsoleMode(OverlayState& ov);
void OpenPocketGuide(OverlayState& ov);
void DrawPocketGuideMode(OverlayState& ov);
void EnsureSkinAtlasLoaded(OverlayState& ov);
void TickSkinIdleEviction(OverlayState& ov, float dt_sec);
void PlayUISfx(OverlayState& ov, machine::SkinSfxId id);
[[nodiscard]] theme::UITheme ActiveTheme(const OverlayState& ov);
[[nodiscard]] ui::Device ActiveDevice(const OverlayState& ov);
[[nodiscard]] ui::UIFrame CurrentFrame(const OverlayState& ov);

void DrawRadialMode(OverlayState& ov);
void HandleHotkeys(OverlayState& ov, const RouterOutput& router);
void UpdateFastForward(OverlayState& ov, const RouterOutput& router);
void UpdateRadial(OverlayState& ov, const RouterOutput& router);
void UpdateFastForwardAndRadial(OverlayState& ov, const RouterOutput& router);

void HandleBootSDLEvent(OverlayState& ov, const SDL_Event& event);
[[nodiscard]] RebindKey ToRebindKey(const SDL_KeyboardEvent& key);
void DrawBootCardFrame(OverlayState& ov, std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal);
void DrawDiscPickerFrame(OverlayState& ov);
void DrawDiscPickerFrame(OverlayState& ov, const ui::Canvas& c,
                         const theme::UITheme* theme_override = nullptr);
void OpenDiscPickerDialog(OverlayState& ov, bool folder);
void DismissBootPrompt(OverlayState& ov);
void HandleDiscPickerKeyDown(OverlayState& ov, const SDL_KeyboardEvent& key);
void HandleDiscPickerDrop(OverlayState& ov, const SDL_Event& event);
void SetDiscPickerPathInput(OverlayState& ov, bool active);
void HandleDiscPickerPathPad(OverlayState& ov, std::uint16_t fired);
[[nodiscard]] bool TryAcceptPendingBootDisc(OverlayState& ov);
void PopulateDiscPicker(OverlayState& ov, const machine::Game& game, const Settings* settings);
[[nodiscard]] bool UpdateCardVisible(const OverlayState& ov) noexcept;
void PollUpdate(OverlayState& ov);
void DrawUpdateOverlay(OverlayState& ov);
void DrawUpdateOverlay(OverlayState& ov, const ui::Canvas& c,
                       const theme::UITheme* theme_override = nullptr);
[[nodiscard]] std::string UpdateStatusSummary(const OverlayState& ov);
void BeginManualUpdateCheck(OverlayState& ov);
void RequestUpdateDownload(OverlayState& ov);
void RequestUpdateRestart(OverlayState& ov);
void DismissUpdateCard(OverlayState& ov);
void SkipUpdateVersion(OverlayState& ov);

void PollModStore(OverlayState& ov);
}

}
