#pragma once

#include "console/cdrom/disc_catalog.h"

#include "runtime/dev_room.h"
#include "runtime/gameplay.h"
#include "runtime/images.h"
#include "runtime/save_codec.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace modding
{
struct ScriptBridge;
}

namespace runtime
{
class IUISkinProvider;
class TextOutput;
class OverlayRegistry;

struct BattleHealth
{
    std::uint32_t current = 0;
    std::uint32_t maximum = 0;
};

struct SceneState
{
    std::int32_t scenario_id = 0;
    bool has_position = false;
    bool has_battle = false;
};

inline constexpr int kTitleSettingsArtW = 128;
inline constexpr int kTitleSettingsArtH = 16;

struct TitleMenu
{
    bool ready = false;
    bool first_choice_selected = false;
    bool last_choice_selected = false;
    bool native_sprite_active = false;
    std::uint16_t confirm_buttons = 0;
    std::uint16_t cancel_buttons = 0;
    float next_choice_y = 0.0F;
    float opacity = 0.0F;
    float brightness = 1.0F;
};

enum class TitleMenuAction : std::uint8_t
{
    Move,
    SelectFirst,
    SelectLast,
    Confirm,
    Cancel,
};

enum class TitleSettingsRow : std::uint8_t
{
    Hidden,
    Idle,
    Lit,
    IdleLocalized,
    LitLocalized,
};

class ISimSetup
{
public:
    ISimSetup() = default;
    virtual ~ISimSetup() = default;

    ISimSetup(const ISimSetup&) = delete;
    ISimSetup& operator=(const ISimSetup&) = delete;
    ISimSetup(ISimSetup&&) = delete;
    ISimSetup& operator=(ISimSetup&&) = delete;

    virtual bool Load(const std::filesystem::path& path, std::string& error) = 0;
    [[nodiscard]] virtual bool Active() const noexcept = 0;
    virtual bool Apply() = 0;
};

enum class CardSaveReadiness : std::uint8_t
{
    Ready = 0,
    SettleNeutral = 1,
    CloseFieldMenu = 2,
    DeferredBattle = 3,
    DeferredShop = 4,
    DeferredWorldMap = 5,
    DeferredCutscene = 6,
    DeferredMenu = 7,
    DeferredMinigame = 8,
    Unavailable = 9,
};

struct NativeHookSeamOps
{
    using OverlayFn = void (*)();
    using OverlayDispatchFn = OverlayFn (*)(int overlay_id, OverlayFn fn);
    using ScriptOpcodeFn = int (*)(void* ctx, int op);
    using EmiLoadEntryFn = int (*)(std::uint32_t load_arg, std::uint32_t first_word,
                                   std::uint32_t bytes_left);

    void (*set_table_base)(const char* name, void* base) noexcept = nullptr;
    void (*clear_table_base)(const char* name) noexcept = nullptr;
    void (*set_cap)(const char* name, std::int64_t value) noexcept = nullptr;
    void (*clear_cap)(const char* name) noexcept = nullptr;
    void (*set_overlay_dispatch)(OverlayDispatchFn fn) noexcept = nullptr;
    void (*register_overlay_replacement)(int overlay_id, OverlayFn target,
                                         OverlayFn replacement) noexcept = nullptr;
    void (*register_script_opcode)(int op, ScriptOpcodeFn fn) noexcept = nullptr;
    void (*set_script_opcode_handler)(ScriptOpcodeFn fn) noexcept = nullptr;
    void (*set_emi_load_entry)(EmiLoadEntryFn fn) noexcept = nullptr;
};

struct CheckedAsset
{
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    std::vector<psx::NativeAsset> native{};
};

struct Game
{
    std::string_view title{};
    std::string_view short_name{};
    std::string_view serial{};
    std::string_view region{};
    std::string_view boot_exe{};
    psx::DiscCatalog catalog{};
    std::string_view config_name{};
    bool is_pal = false;
    bool has_resume_sites = false;
    std::string_view logo_exe_path{};
    std::string_view logo_movie_path{};
    std::uint32_t logo_movie_sectors = 0;
    std::string_view battle_image_prefix{};
    std::string_view boss_image_prefix{};
    std::string_view area_image_prefix{};

    std::span<const ProgramImage> overlays{};
    std::span<const StateRegion> resident_state{};
    std::span<const StatePointerSpan> resident_pointers{};
    bool (*on_boot)(psx::IDiscSource& disc, OverlayRegistry& overlays) = nullptr;
    void (*main)() = nullptr;
    std::int32_t (*resume_game_loop)() = nullptr;
    bool (*open_card_save)() = nullptr;
    CardSaveReadiness (*card_save_readiness)() = nullptr;
    ISimSetup* sim_setup = nullptr;
    const ISaveSlotCodec* save_codec = nullptr;
    const IUISkinProvider* ui_skin = nullptr;
    Gameplay gameplay{};
    DevRoom dev_room{};
    std::uint16_t (*read_area)() = nullptr;
    TitleMenu (*read_title_menu)() = nullptr;
    bool (*read_title_settings_art)(std::span<std::uint32_t> rgba) = nullptr;
    void (*title_menu_action)(TitleMenuAction action) = nullptr;
    void (*show_title_settings)(TitleSettingsRow row) = nullptr;
    void (*on_frame_boundary)() = nullptr;
    void (*set_item_rollback_fix)(bool enabled) = nullptr;
    bool (*has_text)(const TextOutput&) = nullptr;
    void (*connect_text)(psx::IDiscSource*, psx::DiscCatalog, TextOutput*) = nullptr;
    void (*apply_text_fixes)(bool enabled) = nullptr;
    bool (*loading_title)() = nullptr;
    bool (*is_loading_transition)() = nullptr;
    BattleHealth (*read_battle_health)() = nullptr;
    SceneState (*read_scene_state)() = nullptr;
    // Return the permitted byte range within a verified disc file.
    bool (*resolve_asset)(std::string_view path, std::size_t entry,
                          std::span<const std::uint8_t> archive, std::uint32_t& offset,
                          std::uint32_t& size) = nullptr;
    const modding::ScriptBridge* scripts = nullptr;
    void (*set_vanilla_mode)(bool vanilla) noexcept = nullptr;
    const NativeHookSeamOps* native_hooks = nullptr;
    // A same-size replacement may still violate a title's binary format invariants.
    bool (*validate_asset)(std::span<const std::uint8_t> original,
                           std::span<const std::uint8_t> replacement) = nullptr;
    // Only the source-hash checked manifest may alter title-specific data tables.
    bool (*resolve_checked_asset)(psx::IDiscSource& disc, std::string_view path, std::size_t entry,
                                  std::span<const std::uint8_t> archive,
                                  std::span<const std::uint8_t> replacement,
                                  CheckedAsset& result) = nullptr;
};

} // namespace runtime
