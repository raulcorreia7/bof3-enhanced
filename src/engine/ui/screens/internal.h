#pragma once

#include "engine/core/enhancement_policy.h"
#include "engine/input/keybindings.h"
#include "engine/platform/api/handles.h"
#include "engine/settings/settings_table.h"
#include "engine/settings/ui_settings.h"
#include "engine/settings/video_settings.h"
#include "engine/ui/screens/console.h"
#include "engine/ui/screens/dev_hud.h"
#include "engine/ui/screens/dev_room.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/skin_atlas.h"
#include "engine/ui/toolkit/theme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace platform
{
struct HostEvent;
struct KeyEventData;
} // namespace platform

namespace runtime
{
class ConsoleRegistry;
class RewindBuffer;
struct SettingSpec;
struct StartSnapshot;
struct TitleMenu;
class WidescreenHUDLayout;
} // namespace runtime

namespace ui
{
class Backend;
class PageBuilder;
class GameUiTextureBridge;
class IMenuHost;
class OverlayHost;
struct PocketGuideState;
class TextLayer;

namespace detail
{
struct UpdatePromptState;
struct SaveSharing;
std::shared_ptr<SaveSharing> MakeSaveSharing();
}

enum class OverlayMode : std::uint8_t
{
    Hidden,
    MainMenu,
    RewindBar,
    Radial,
    QuickPause,
    Console,
    PocketGuide,
    DevRoom,
};

enum class OverlayScreenState : std::uint8_t
{
    BootPrompt = 0,
    Playing,
    PlayingFastForward,
    FocusPaused,
    MenuOpen,
    RewindActive,
    RadialActive,
    QuickPauseActive,
    ConsoleOpen,
    PocketGuideOpen,
    DevRoomOpen,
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

enum class BootOutcome : std::uint8_t
{
    Pending = 0,
    Accepted,
    Dismissed,
};

enum class DiscPickerSubView : std::uint8_t
{
    Browse = 0,
    PathInput,
    Accessibility,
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
    DiscPickerSubView sub_view = DiscPickerSubView::Browse;
    int accessibility_return_focus = 0;
    std::string accessibility_status;
    bool drag_over = false;
    std::string path_input;
    std::string validation_heading;
    std::string validation_detail;
    BootValidationKind validation = BootValidationKind::None;
    std::uint64_t success_deadline_ns = 0U;
    std::vector<BootDiscEntry> recent_discs;
    BootOutcome outcome = BootOutcome::Pending;
    bool crash_can_resume = false;
    std::filesystem::path crash_folder;

    [[nodiscard]] bool IsPending() const noexcept { return outcome == BootOutcome::Pending; }

    [[nodiscard]] bool IsAccepted() const noexcept { return outcome == BootOutcome::Accepted; }

    [[nodiscard]] bool IsDismissed() const noexcept { return outcome == BootOutcome::Dismissed; }

    [[nodiscard]] bool IsEditingPath() const noexcept
    {
        return sub_view == DiscPickerSubView::PathInput;
    }

    [[nodiscard]] bool IsAccessibilityOpen() const noexcept
    {
        return sub_view == DiscPickerSubView::Accessibility;
    }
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
    std::uint8_t art_filter = 2U;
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
    PendingSlotOperation();
    PendingSlotOperation(int slot_id, bool is_load);
    ~PendingSlotOperation();
    PendingSlotOperation(PendingSlotOperation&&) noexcept;
    PendingSlotOperation& operator=(PendingSlotOperation&&) noexcept;
    PendingSlotOperation(const PendingSlotOperation&) = delete;
    PendingSlotOperation& operator=(const PendingSlotOperation&) = delete;

    int slot = 0;
    bool load = false;
    std::uint64_t deadline_ns = 0;
    std::unique_ptr<runtime::StartSnapshot> snapshot;
};

enum class OverlayFocusOwner : std::uint8_t
{
    Game = 0,
    Menu,
    UpdateBanner,
};

enum class OverlayBackendPhase : std::uint8_t
{
    Uninstalled = 0,
    InstalledPendingGpu,
    Ready,
};

struct RewindCancelPreview
{
    std::uint64_t vsync = 0U;
    std::vector<std::uint8_t> snap;
};

// Only Display-owned values participate in comparison. Game state keeps advancing in Peek.
struct DisplayDraft
{
    runtime::VideoSettings video;
    runtime::UISettings hud;
    int movie;
    bool input;
    bool info;
    int window_w;
    int window_h;
};

struct OverlayState
{
    OverlayState();
    ~OverlayState();
    OverlayState(const OverlayState&) = delete;
    OverlayState& operator=(const OverlayState&) = delete;
    OverlayState(OverlayState&&) = delete;
    OverlayState& operator=(OverlayState&&) = delete;

    OverlayConfig cfg;
    BootPhase boot_phase = BootPhase::Running;
    BootPromptState boot;
    OverlayBackendPhase backend_phase = OverlayBackendPhase::Uninstalled;
    platform::WindowHandle window{};
    platform::GpuDeviceHandle device{};
    ui::Localization localization;
    runtime::DynamicChoicesRegistry dynamic_choices;
    std::unique_ptr<TextLayer> text_layer;
    std::uint64_t text_revision = 0;
    std::unique_ptr<ui::Backend> backend;
    ui::Backend* active_backend = nullptr;
    ui::SkinAtlas skin_atlas;
    runtime::SkinImages skin_images;
    std::unique_ptr<ui::GameUiTextureBridge> rml_texture_bridge;
    std::unique_ptr<ui::OverlayHost> rml_overlay_host;
    const runtime::BakedUISkin* rml_bound_skin = nullptr;
    bool rml_settings_loaded = false;
    std::shared_ptr<const runtime::WidescreenHUDLayout> hud_layout;
    ui::ConsoleState console;
    ui::DevHUDState dev_hud;
    std::unique_ptr<ui::PocketGuideState> pocket_guide;
    ui::DevRoomState dev_room;
    OverlayMode mode = OverlayMode::Hidden;
    bool return_to_menu = false;
    TitleSettingsState title_settings;
    ui::MenuState menu;
    std::optional<DisplayDraft> display_before;
    bool compare_held = false;
    ui::CompareMode compare_mode = ui::CompareMode::Off;
    float compare_split_x = 0.5F;
    int preview_preset_index = -1;
    std::string compare_ref_label{};
    std::string compare_draft_label{};
    bool prev_preset_prev_held = false;
    bool prev_preset_next_held = false;
    std::unique_ptr<ui::IMenuHost> menu_host;
    ui::NavSampler nav_sampler;
    ui::NavInput nav;
    ui::NavMask nav_fired = 0;
    ui::Device pad_device = ui::Device::Xbox;
    bool bindings_dirty = false;
    float menu_alpha = 0.0F;
    float ui_anim_sec = 0.0F;
    float skin_idle_sec = 0.0F;
    float localization_poll_sec = 0.0F;
    float intro_fade_elapsed_sec = 0.0F;
    bool intro_fade_active = false;
    bool window_focused = true;
    bool focus_paused = false;
    bool fast_forward_toggled = false;
    bool fast_forward_active = false;
    bool fast_forward_suppress_hold = false;
    int cached_window_px_w = 0;
    int cached_window_px_h = 0;
    float cached_window_dpi = 1.0F;
    int previous_message_speed = 1;
    int party_editor_char = 0;
    std::vector<ModStoreItem> mod_store_items;
    std::string mod_store_status;
    std::set<std::string> failed_mods;
    bool mod_store_loaded = false;

    int active_slot = 1;
    std::optional<PendingSlotOperation> slot_operation;
    PendingCardSave card_save;
    std::array<SaveSlotCard, runtime::kSaveStateSlotCount> slots{};
    std::array<bool, runtime::kSaveStateSlotCount> slot_dirty{};
    std::optional<std::uint64_t> settings_save_deadline_ns;
    std::uint64_t last_metrics_refresh_ns = 0U;

    runtime::Keybindings bindings = runtime::DefaultKeybindings();
    RebindState rebind{};
    RadialMenuState radial{};
    RadialLatch radial_latch{};
    RuntimeMetrics metrics{};
    std::vector<OsdToast> toasts;

    std::uint64_t last_rewind_vsync = 0;
    std::optional<std::array<std::uint8_t, 8>> last_rewind_sites;
    std::optional<RewindCancelPreview> rewind_cancel;
    std::size_t rewind_cursor = 0;

    std::uint64_t last_tick_ns = 0;
    bool last_input_gamepad = false;
    bool pending_screenshot = false;
    std::string pending_open_menu;
    std::uint32_t last_xruns = 0U;
    std::uint64_t xrun_until_ns = 0U;
    std::uint16_t last_game_pad = 0;
    int last_effective_dragon_tier = -1;
    int last_baseline_dragon_tier = -1;
    float dragon_tier_pulse_sec = 0.0F;
    std::shared_ptr<void> memcard_cache;
    std::shared_ptr<detail::SaveSharing> sharing = detail::MakeSaveSharing();
    bool editing_share = false;
    std::shared_ptr<void> hud_cache;
    std::shared_ptr<void> cached_registry;
    std::uint64_t cached_registry_key = 0U;
    std::unique_ptr<ui::detail::UpdatePromptState> update_prompt;
    OverlayFocusOwner focus_owner = OverlayFocusOwner::Game;

    [[nodiscard]] bool IsInstalled() const noexcept
    {
        return backend_phase != OverlayBackendPhase::Uninstalled;
    }

    [[nodiscard]] bool IsGpuReady() const noexcept
    {
        return backend_phase == OverlayBackendPhase::Ready;
    }
};

} // namespace ui

namespace ui::detail
{

inline constexpr float kHalf = 0.5F;

[[nodiscard]] OverlayScreenState ResolveOverlayScreenState(const OverlayState& ov) noexcept;
[[nodiscard]] OverlayFocusOwner ResolveOverlayFocusOwner(const OverlayState& ov) noexcept;
[[nodiscard]] bool OverlayIsPaused(const OverlayState& ov) noexcept;
[[nodiscard]] bool IsModalCoverMode(OverlayMode mode) noexcept;
[[nodiscard]] bool IsInteractiveMode(OverlayMode mode) noexcept;

[[nodiscard]] inline core::EnhancementPolicy OverlayPolicy(const OverlayState& ov) noexcept
{
    const bool hardcore =
        ov.cfg.host.ra_hardcore || (ov.cfg.host.is_hardcore && ov.cfg.host.is_hardcore());
    return core::EnhancementPolicy::FromVanilla(ov.cfg.host.vanilla, hardcore);
}

[[nodiscard]] inline bool AssistsLocked(const OverlayState& ov) noexcept
{
    return OverlayPolicy(ov).assists_locked;
}

[[nodiscard]] const std::filesystem::path& OverlayDataDir(const OverlayState& ov) noexcept;
[[nodiscard]] runtime::PadDeviceState ActivePadState(const OverlayState& ov);

void PushToast(OverlayState& ov, std::string text, Color4 accent = kAccent);
void PollDragonTierTransition(OverlayState& ov);
void SyncEffectiveAudio(const OverlayState& ov);
void ApplyOverlayRuntimeSettings(const OverlayState& ov);
inline constexpr std::array<std::string_view, 5> kPreviewPresetLabels = {
    "Vanilla", "Crisp HD", "2D HD", "Modern HD", "Diorama",
};

void StartLivePreview(OverlayState& ov);
void FinishLivePreview(OverlayState& ov, bool apply);
[[nodiscard]] bool HasUnsavedDisplayDraft(const OverlayState& ov) noexcept;
[[nodiscard]] bool RequestExitLivePreview(OverlayState& ov, std::function<void()> on_done = {});
void SetCompareMode(OverlayState& ov, ui::CompareMode mode);
void CycleCompareMode(OverlayState& ov);
void SetCompareSplitX(OverlayState& ov, float split_x) noexcept;
void ApplyPreviewPreset(OverlayState& ov, int preset_index);
void CyclePreviewPreset(OverlayState& ov, int delta);
[[nodiscard]] int DetectPreviewPresetIndex(const runtime::Settings& settings) noexcept;
void SaveCurrentSettings(OverlayState& ov);
void SaveCurrentKeybindings(OverlayState& ov);
void SyncOverlayInputLayer(const OverlayState& ov);
void SetMode(OverlayState& ov, OverlayMode next);
void OpenMenuOnTab(OverlayState& ov, std::string_view tab_id);
void EnsureMenuHost(OverlayState& ov);
void CloseAllMenus(OverlayState& ov);
void CloseMenuTool(OverlayState& ov);
[[nodiscard]] runtime::TitleMenu ReadTitleMenu(const OverlayState& ov);
void DrawTitleSettings(OverlayState& ov, const UIFrame& frame, bool accept_input = true);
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
[[nodiscard]] runtime::RewindBuffer* ActiveRewind(const OverlayState& ov) noexcept;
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
    CycleMetricsHUD,
    ToggleNoEncounters,
    ToggleFastRun,
    RestoreParty,
    GrantMaxZenny,
    CycleLevelingSpeed,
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
[[nodiscard]] bool BindingAvailable(const OverlayState& ov, runtime::InputAction action) noexcept;
[[nodiscard]] bool CommandDisabledInVanilla(OverlayCommand cmd) noexcept;
void DispatchCommand(OverlayState& ov, OverlayCommand cmd);

void AppendSaveSharing(PageBuilder& builder, OverlayState& ov);
void PollSaveSharing(OverlayState& ov);
void EditSaveShare(OverlayState& ov);
void RegisterSaveSharing(runtime::ConsoleRegistry& reg, OverlayState& ov);
void DrawMainMenuShell(OverlayState& ov);
void BuildMenuModel(OverlayState& ov, Model& model);
void ApplyMenuChanges(OverlayState& ov);
void RegisterOverlayDynamicChoices(runtime::DynamicChoicesRegistry& registry);
[[nodiscard]] bool IsRadialSetting(const runtime::SettingSpec& spec) noexcept;
void ExecuteSoftReset(OverlayState& ov);
void ExecuteReturnToTitle(OverlayState& ov);
void OpenSoftResetDialog(OverlayState& ov);
void OpenReturnToTitleDialog(OverlayState& ov);

void OpenConsole(OverlayState& ov);
void DrawConsoleMode(OverlayState& ov);
void OpenDevRoom(OverlayState& ov, int room = -1, int tab = -1);
void DrawForcedDevRoomCapture(OverlayState& ov, std::string_view surface);
void DrawDevRoomMode(OverlayState& ov);
[[nodiscard]] bool HandleDevShortcut(OverlayState& ov, const platform::HostEvent& event);
[[nodiscard]] bool HandleDevRoomNpcDialogEvent(OverlayState& ov, const platform::HostEvent& event);
[[nodiscard]] std::string_view ResolveDevRoomInteractLabel(const OverlayState& ov) noexcept;
void DrawDevRoomNpcDialog(OverlayState& ov, const UIFrame& frame, const UITheme& ui_theme);
void OpenPocketGuide(OverlayState& ov);
void DrawPocketGuideMode(OverlayState& ov);
void EnsureSkinAtlasLoaded(OverlayState& ov);
void TickSkinIdleEviction(OverlayState& ov, float dt_sec);
void PlayUISfx(OverlayState& ov, runtime::SkinSfxID id);
[[nodiscard]] UITheme ActiveTheme(const OverlayState& ov);
[[nodiscard]] Device ActiveDevice(const OverlayState& ov);
[[nodiscard]] UIFrame CurrentFrame(const OverlayState& ov);

void DrawRadialMode(OverlayState& ov);
void HandleHotkeys(OverlayState& ov, const runtime::RouterOutput& router);
void UpdateFastForward(OverlayState& ov, const runtime::RouterOutput& router);
void UpdateRadial(OverlayState& ov, const runtime::RouterOutput& router);
void UpdateFastForwardAndRadial(OverlayState& ov, const runtime::RouterOutput& router);

void HandleBootSDLEvent(OverlayState& ov, const platform::HostEvent& event);
[[nodiscard]] RebindKey ToRebindKey(const platform::KeyEventData& key);
void DrawBootCardFrame(OverlayState& ov, std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal);
void DrawDiscPickerFrame(OverlayState& ov);
void DrawDiscPickerFrame(OverlayState& ov, const Canvas& c,
                         const UITheme* theme_override = nullptr);
void OpenDiscPickerDialog(OverlayState& ov, bool folder);
void DismissBootPrompt(OverlayState& ov);
void HandleDiscPickerKeyDown(OverlayState& ov, const platform::KeyEventData& key);
void HandleDiscPickerDrop(OverlayState& ov, const platform::HostEvent& event);
void SetDiscPickerPathInput(OverlayState& ov, bool active);
void HandleDiscPickerPathPad(OverlayState& ov, std::uint16_t fired);
[[nodiscard]] bool TryAcceptPendingBootDisc(OverlayState& ov);
void PopulateDiscPicker(OverlayState& ov, const runtime::Game& game,
                        const runtime::Settings* settings);

void PollModStore(OverlayState& ov);

[[nodiscard]] OverlayBridgePtr InstallOverlayBridge(OverlayState& ov);
void UninstallOverlayBridge(OverlayBridgePtr& bridge);
void FlushPendingSettingsSave(OverlayState& ov, bool force, std::uint64_t now_ns);
void ReleaseGPUResources(OverlayState& ov);
[[nodiscard]] bool EnsureOverlayBackend(OverlayState& ov);
bool DrawOverlayFrame(OverlayState& ov, float dt);
void HandleOverlayHotkeys(OverlayState& ov, runtime::RouterOutput router);
[[nodiscard]] runtime::MetricsTracker* LiveMetricsTracker(const OverlayState& ov);
} // namespace ui::detail
