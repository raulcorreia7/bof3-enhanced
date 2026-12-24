#pragma once

#include "base/raii.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/saves/saves.h"
#include "engine/settings/settings_table.h"
#include "features/rewind/rewind.h"
#include "platform/api/events.h"
#include "platform/api/handles.h"
#include "platform/window/host.h"
#include "runtime/machine.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/console.h"
#include "ui/screens/dev_hud.h"
#include "ui/screens/dev_room.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/pocket_guide.h"
#include "ui/screens/text_layer.h"
#include "ui/screens/update_prompt.h"
#include "ui/screens/views.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/hud_layout.h"
#include "ui/toolkit/skin_atlas.h"
#include "ui/toolkit/theme.h"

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

namespace runtime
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
    std::optional<runtime::StartSnapshot> snapshot{};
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

struct OverlayState
{
    OverlayConfig cfg;
    BootPhase boot_phase = BootPhase::Running;
    BootPromptState boot;
    OverlayBackendPhase backend_phase = OverlayBackendPhase::Uninstalled;
    platform::WindowHandle window{};
    platform::GpuDeviceHandle device{};
    platform::TextureFormat target_format = platform::kTextureFormatInvalid;
    ui::Localization localization;
    DynamicChoicesRegistry dynamic_choices;
    std::unique_ptr<TextLayer> text_layer;
    std::uint64_t text_revision = 0;
    std::unique_ptr<ui::Backend> backend;
    ui::Backend* active_backend = nullptr;
    ui::SkinAtlas skin_atlas;
    std::shared_ptr<const ui::WidescreenHUDLayout> hud_layout;
    ui::ConsoleState console;
    ui::DevHUDState dev_hud;
    ui::PocketGuideState pocket_guide;
    ui::DevRoomState dev_room;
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
    float localization_poll_sec = 0.0F;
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
    std::string pending_open_menu;
    std::uint32_t last_xruns = 0U;
    std::uint64_t xrun_until_ns = 0U;
    std::uint16_t last_game_pad = 0;
    ui::detail::UpdatePromptState update_prompt;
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

} // namespace runtime

namespace ui::detail
{

inline constexpr float kHalf = 0.5F;

[[nodiscard]] runtime::OverlayScreenState
ResolveOverlayScreenState(const runtime::OverlayState& ov) noexcept;
[[nodiscard]] runtime::OverlayFocusOwner
ResolveOverlayFocusOwner(const runtime::OverlayState& ov) noexcept;
[[nodiscard]] bool OverlayIsPaused(const runtime::OverlayState& ov) noexcept;
[[nodiscard]] bool IsInteractiveMode(runtime::OverlayMode mode) noexcept;

[[nodiscard]] inline bool AssistsLocked(const runtime::OverlayState& ov) noexcept
{
    return ov.cfg.vanilla || ov.cfg.ra_hardcore || (ov.cfg.is_hardcore && ov.cfg.is_hardcore());
}

[[nodiscard]] const std::filesystem::path& OverlayDataDir(const runtime::OverlayState& ov) noexcept;
[[nodiscard]] runtime::PadDeviceState ActivePadState(const runtime::OverlayState& ov);

void PushToast(runtime::OverlayState& ov, std::string text, ui::Color4 accent = ui::kAccent);
void SyncEffectiveAudio(const runtime::OverlayState& ov);
void SyncEffectiveVsync(const runtime::OverlayState& ov);
void ApplyOverlayRuntimeSettings(const runtime::OverlayState& ov);
void SaveCurrentSettings(runtime::OverlayState& ov);
void SaveCurrentKeybindings(runtime::OverlayState& ov);
void SyncOverlayInputLayer(const runtime::OverlayState& ov);
void SetMode(runtime::OverlayState& ov, runtime::OverlayMode next);
void OpenMenuOnTab(runtime::OverlayState& ov, std::string_view tab_id);
void EnsureMenuHost(runtime::OverlayState& ov);
void CloseAllMenus(runtime::OverlayState& ov);
[[nodiscard]] runtime::TitleMenu ReadTitleMenu(const runtime::OverlayState& ov);
void DrawTitleSettings(runtime::OverlayState& ov, const ui::UIFrame& frame,
                       bool accept_input = true);
void ReleaseTitleSettingsTexture(runtime::OverlayState& ov);
[[nodiscard]] bool HandleTitleSettingsModeChange(runtime::OverlayState& ov,
                                                 runtime::OverlayMode previous);

void ReleaseSlotTextures(runtime::OverlayState& ov);
void RefreshSlotSummaries(runtime::OverlayState& ov);
void RefreshDirtyThumbnails(runtime::OverlayState& ov);
void DoSaveSlot(runtime::OverlayState& ov, int slot);
void DoLoadSlot(runtime::OverlayState& ov, int slot);
[[nodiscard]] bool ProcessPendingSlot(runtime::OverlayState& ov, std::uint64_t now_ns);
void CancelWaitingSlotOperation(runtime::OverlayState& ov, runtime::OverlayMode next);
void RequestCardSave(runtime::OverlayState& ov);
void CancelPendingCardSave(runtime::OverlayState& ov);
void StepPendingCardSave(runtime::OverlayState& ov);
[[nodiscard]] bool ApplyCardSavePad(runtime::OverlayState& ov, std::uint16_t& pad_port1) noexcept;
void DoDeleteSlot(runtime::OverlayState& ov, int slot);
void DoScreenshot(runtime::OverlayState& ov);
void OpenRewindBar(runtime::OverlayState& ov);
void CancelRewindBar(runtime::OverlayState& ov);
void DiscardRewindCancelPreview(runtime::OverlayState& ov);
void ClearRewindHistory(runtime::OverlayState& ov, std::uint64_t current_vsync);
[[nodiscard]] runtime::RewindBarViewData RewindView(runtime::OverlayState& ov);
void ApplyRewindView(runtime::OverlayState& ov, const runtime::RewindBarViewData& bar);
void MaybeCaptureRewindSnapshot(runtime::OverlayState& ov);
[[nodiscard]] core::RewindBuffer* ActiveRewind(const runtime::OverlayState& ov) noexcept;
[[nodiscard]] std::size_t RewindFrameCount(const runtime::OverlayState& ov) noexcept;
[[nodiscard]] float VBlankSpanSeconds(std::uint64_t from, std::uint64_t to) noexcept;
[[nodiscard]] float RewindBufferedSeconds(const runtime::OverlayState& ov) noexcept;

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
[[nodiscard]] bool CommandDisabledInVanilla(OverlayCommand cmd) noexcept;
void DispatchCommand(runtime::OverlayState& ov, OverlayCommand cmd);

void DrawMainMenuShell(runtime::OverlayState& ov);
void BuildMenuModel(runtime::OverlayState& ov, ui::Model& model);
void ApplyMenuChanges(runtime::OverlayState& ov);
[[nodiscard]] bool IsRadialSetting(const runtime::SettingSpec& spec) noexcept;
void ExecuteSoftReset(runtime::OverlayState& ov);
void ExecuteReturnToTitle(runtime::OverlayState& ov);
void OpenSoftResetDialog(runtime::OverlayState& ov);
void OpenReturnToTitleDialog(runtime::OverlayState& ov);

void OpenConsole(runtime::OverlayState& ov);
void DrawConsoleMode(runtime::OverlayState& ov);
void OpenDevRoom(runtime::OverlayState& ov, int room = -1, int tab = -1);
void DrawDevRoomMode(runtime::OverlayState& ov);
[[nodiscard]] bool HandleDevRoomNpcDialogEvent(runtime::OverlayState& ov,
                                               const platform::HostEvent& event);
void DrawDevRoomNpcDialog(runtime::OverlayState& ov, const ui::UIFrame& frame,
                          const ui::UITheme& ui_theme);
void OpenPocketGuide(runtime::OverlayState& ov);
void DrawPocketGuideMode(runtime::OverlayState& ov);
void EnsureSkinAtlasLoaded(runtime::OverlayState& ov);
void TickSkinIdleEviction(runtime::OverlayState& ov, float dt_sec);
void PlayUISfx(runtime::OverlayState& ov, runtime::SkinSfxID id);
[[nodiscard]] ui::UITheme ActiveTheme(const runtime::OverlayState& ov);
[[nodiscard]] ui::Device ActiveDevice(const runtime::OverlayState& ov);
[[nodiscard]] ui::UIFrame CurrentFrame(const runtime::OverlayState& ov);

void DrawRadialMode(runtime::OverlayState& ov);
void HandleHotkeys(runtime::OverlayState& ov, const runtime::RouterOutput& router);
void UpdateFastForward(runtime::OverlayState& ov, const runtime::RouterOutput& router);
void UpdateRadial(runtime::OverlayState& ov, const runtime::RouterOutput& router);
void UpdateFastForwardAndRadial(runtime::OverlayState& ov, const runtime::RouterOutput& router);

void HandleBootSDLEvent(runtime::OverlayState& ov, const platform::HostEvent& event);
[[nodiscard]] runtime::RebindKey ToRebindKey(const platform::KeyEventData& key);
void DrawBootCardFrame(runtime::OverlayState& ov, std::string_view heading,
                       std::string_view subtitle, std::string_view message, bool is_fatal);
void DrawDiscPickerFrame(runtime::OverlayState& ov);
void DrawDiscPickerFrame(runtime::OverlayState& ov, const ui::Canvas& c,
                         const ui::UITheme* theme_override = nullptr);
void OpenDiscPickerDialog(runtime::OverlayState& ov, bool folder);
void DismissBootPrompt(runtime::OverlayState& ov);
void HandleDiscPickerKeyDown(runtime::OverlayState& ov, const platform::KeyEventData& key);
void HandleDiscPickerDrop(runtime::OverlayState& ov, const platform::HostEvent& event);
void SetDiscPickerPathInput(runtime::OverlayState& ov, bool active);
void HandleDiscPickerPathPad(runtime::OverlayState& ov, std::uint16_t fired);
[[nodiscard]] bool TryAcceptPendingBootDisc(runtime::OverlayState& ov);
void PopulateDiscPicker(runtime::OverlayState& ov, const runtime::Game& game,
                        const runtime::Settings* settings);

void PollModStore(runtime::OverlayState& ov);
} // namespace ui::detail
