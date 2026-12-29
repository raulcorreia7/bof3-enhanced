#pragma once

#include "compat/psx/cdrom/disc_catalog.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/module_abi.h"
#include "sdk/runtime/save_codec.h"
#include "sdk/runtime/text_output.h"
#include "sdk/runtime/ui_skin.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace modding
{
struct ScriptBridge;
}

namespace runtime
{
class ISimSetup;
class OverlayRegistry;

struct BattleHealth
{
    std::uint32_t current = 0;
    std::uint32_t maximum = 0;
};

enum class ScenePhase : std::uint8_t
{
    BootOrFrontend = 0,
    AttractDemo,
    Credits,
    Loading,
    InGameMenu,
    DevRoom,
    Gameplay,
};

struct SceneState
{
    std::int32_t scenario_id = 0;
    bool has_position = false;
    bool has_battle = false;
    ScenePhase phase = ScenePhase::BootOrFrontend;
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

/// Pure C/POD asset range resolver callback (single function pointer, zero STL across DSO).
struct AssetResolverApi
{
    using Fn = bool (*)(const char* path, std::size_t path_len, std::size_t entry,
                        const std::uint8_t* archive, std::size_t archive_size,
                        std::uint32_t* out_offset, std::uint32_t* out_size) noexcept;

    Fn fn = nullptr;

    constexpr AssetResolverApi() noexcept = default;

    constexpr AssetResolverApi(std::nullptr_t) noexcept : fn(nullptr) {}

    constexpr AssetResolverApi(Fn f) noexcept : fn(f) {}

    template <typename Callable>
        requires(std::is_convertible_v<Callable, Fn> &&
                 !std::is_same_v<std::remove_cvref_t<Callable>, AssetResolverApi>)
    constexpr AssetResolverApi(Callable c) noexcept : fn(static_cast<Fn>(c))
    {
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return fn != nullptr; }

    [[nodiscard]] constexpr bool operator==(std::nullptr_t) const noexcept { return fn == nullptr; }

    [[nodiscard]] bool operator()(std::string_view path, std::size_t entry,
                                  std::span<const std::uint8_t> archive, std::uint32_t& offset,
                                  std::uint32_t& size) const noexcept
    {
        return fn != nullptr &&
               fn(path.data(), path.size(), entry, archive.data(), archive.size(), &offset, &size);
    }
};

/// Pure C/POD asset payload validator callback (single function pointer, zero STL across DSO).
struct AssetValidatorApi
{
    using Fn = bool (*)(const std::uint8_t* original, std::size_t original_size,
                        const std::uint8_t* replacement, std::size_t replacement_size) noexcept;

    Fn fn = nullptr;

    constexpr AssetValidatorApi() noexcept = default;

    constexpr AssetValidatorApi(std::nullptr_t) noexcept : fn(nullptr) {}

    constexpr AssetValidatorApi(Fn f) noexcept : fn(f) {}

    template <typename Callable>
        requires(std::is_convertible_v<Callable, Fn> &&
                 !std::is_same_v<std::remove_cvref_t<Callable>, AssetValidatorApi>)
    constexpr AssetValidatorApi(Callable c) noexcept : fn(static_cast<Fn>(c))
    {
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return fn != nullptr; }

    [[nodiscard]] constexpr bool operator==(std::nullptr_t) const noexcept { return fn == nullptr; }

    [[nodiscard]] bool operator()(std::span<const std::uint8_t> original,
                                  std::span<const std::uint8_t> replacement) const noexcept
    {
        return fn != nullptr &&
               fn(original.data(), original.size(), replacement.data(), replacement.size());
    }
};

using CheckedAssetAppendNativeFn = bool (*)(void* user, std::uint32_t key,
                                            const std::uint8_t* bytes, std::size_t size) noexcept;

/// Pure C/POD checked asset resolver callback; caller owns CheckedAsset::native storage.
struct CheckedAssetResolverApi
{
    using Fn = bool (*)(psx::IDiscSource* disc, const char* path, std::size_t path_len,
                        std::size_t entry, const std::uint8_t* archive, std::size_t archive_size,
                        const std::uint8_t* replacement, std::size_t replacement_size,
                        std::uint32_t* out_offset, std::uint32_t* out_size,
                        CheckedAssetAppendNativeFn append_native, void* native_user) noexcept;

    Fn fn = nullptr;

    constexpr CheckedAssetResolverApi() noexcept = default;

    constexpr CheckedAssetResolverApi(std::nullptr_t) noexcept : fn(nullptr) {}

    constexpr CheckedAssetResolverApi(Fn f) noexcept : fn(f) {}

    template <typename Callable>
        requires(std::is_convertible_v<Callable, Fn> &&
                 !std::is_same_v<std::remove_cvref_t<Callable>, CheckedAssetResolverApi>)
    constexpr CheckedAssetResolverApi(Callable c) noexcept : fn(static_cast<Fn>(c))
    {
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return fn != nullptr; }

    [[nodiscard]] constexpr bool operator==(std::nullptr_t) const noexcept { return fn == nullptr; }

    [[nodiscard]] bool operator()(psx::IDiscSource& disc, std::string_view path, std::size_t entry,
                                  std::span<const std::uint8_t> archive,
                                  std::span<const std::uint8_t> replacement,
                                  CheckedAsset& result) const
    {
        if (fn == nullptr)
        {
            return false;
        }
        auto append = [](void* user, std::uint32_t key, const std::uint8_t* bytes,
                         std::size_t size) noexcept -> bool
        {
            auto* dst = static_cast<std::vector<psx::NativeAsset>*>(user);
            if (dst == nullptr || (size > 0U && bytes == nullptr))
            {
                return false;
            }
            dst->push_back(psx::NativeAsset{.key = key, .bytes = {bytes, size}});
            return true;
        };
        return fn(&disc, path.data(), path.size(), entry, archive.data(), archive.size(),
                  replacement.data(), replacement.size(), &result.offset, &result.size, append,
                  &result.native);
    }
};

struct Game
{
    const char* title = "";
    const char* short_name = "";
    const char* serial = "";
    const char* region = "";
    const char* boot_exe = "";
    psx::DiscCatalog catalog{};
    const char* config_name = "";
    bool is_pal = false;
    bool has_resume_sites = false;
    const char* logo_exe_path = "";
    const char* logo_movie_path = "";
    std::uint32_t logo_movie_sectors = 0;
    const char* battle_image_prefix = "";
    const char* boss_image_prefix = "";
    const char* area_image_prefix = "";

    AbiSpan<const ProgramImage> overlays{};
    AbiSpan<const StateRegion> resident_state{};
    AbiSpan<const StatePointerSpan> resident_pointers{};
    bool (*on_boot)(psx::IDiscSource& disc, OverlayRegistry& overlays) = nullptr;
    void (*main)() = nullptr;
    std::int32_t (*resume_game_loop)() = nullptr;
    bool (*open_card_save)() = nullptr;
    CardSaveReadiness (*card_save_readiness)() = nullptr;
    ISimSetup* sim_setup = nullptr;
    const SaveSlotCodecApi* save_codec = nullptr;
    const UISkinProviderApi* ui_skin = nullptr;
    Gameplay gameplay{};
    DevRoom dev_room{};
    std::uint16_t (*read_area)() = nullptr;
    TitleMenu (*read_title_menu)() = nullptr;
    bool (*read_title_settings_art)(std::uint32_t* rgba, std::size_t count) noexcept = nullptr;
    void (*title_menu_action)(TitleMenuAction action) = nullptr;
    void (*show_title_settings)(TitleSettingsRow row) = nullptr;
    void (*on_frame_boundary)() = nullptr;
    void (*set_item_rollback_fix)(bool enabled) = nullptr;
    bool (*has_text)(const TextOutputApi* output) noexcept = nullptr;
    void (*connect_text)(psx::IDiscSource* disc, psx::DiscCatalog catalog,
                         const TextOutputApi* output) noexcept = nullptr;
    void (*apply_text_fixes)(bool enabled) = nullptr;
    bool (*loading_title)() = nullptr;
    bool (*is_loading_transition)() = nullptr;
    BattleHealth (*read_battle_health)() = nullptr;
    SceneState (*read_scene_state)() = nullptr;
    // Return the permitted byte range within a verified disc file.
    AssetResolverApi resolve_asset{};
    const modding::ScriptBridge* scripts = nullptr;
    void (*set_vanilla_mode)(bool vanilla) noexcept = nullptr;
    const NativeHookSeamOps* native_hooks = nullptr;
    // A same-size replacement may still violate a title's binary format invariants.
    AssetValidatorApi validate_asset{};
    // Only the source-hash checked manifest may alter title-specific data tables.
    CheckedAssetResolverApi resolve_checked_asset{};
};

static_assert(std::is_standard_layout_v<BattleHealth> &&
              std::is_trivially_copyable_v<BattleHealth>);
static_assert(std::is_standard_layout_v<SceneState> && std::is_trivially_copyable_v<SceneState>);
static_assert(std::is_standard_layout_v<TitleMenu> && std::is_trivially_copyable_v<TitleMenu>);
static_assert(std::is_standard_layout_v<NativeHookSeamOps> &&
              std::is_trivially_copyable_v<NativeHookSeamOps>);
static_assert(std::is_standard_layout_v<AssetResolverApi> &&
              std::is_trivially_copyable_v<AssetResolverApi>);
static_assert(std::is_standard_layout_v<AssetValidatorApi> &&
              std::is_trivially_copyable_v<AssetValidatorApi>);
static_assert(std::is_standard_layout_v<CheckedAssetResolverApi> &&
              std::is_trivially_copyable_v<CheckedAssetResolverApi>);
static_assert(std::is_standard_layout_v<Game> && std::is_trivially_copyable_v<Game>);

} // namespace runtime
