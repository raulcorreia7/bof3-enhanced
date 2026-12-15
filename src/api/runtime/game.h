#pragma once

#include "console/cdrom/disc.h"

#include "runtime/gameplay.h"
#include "runtime/images.h"
#include "runtime/save_codec.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace modding::v1
{
struct ScriptBridge;
}

namespace machine
{
class IUiSkinProvider;
class TextOutput;
class OverlayRegistry;

struct BattleHealth
{
    std::uint32_t current = 0;
    std::uint32_t maximum = 0;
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
    const IUiSkinProvider* ui_skin = nullptr;
    Gameplay gameplay{};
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
    BattleHealth (*read_battle_health)() = nullptr;
    // Return the permitted byte range within a verified disc file.
    bool (*resolve_asset)(std::string_view path, std::size_t entry,
                          std::span<const std::uint8_t> archive, std::uint32_t& offset,
                          std::uint32_t& size) = nullptr;
    const modding::v1::ScriptBridge* scripts = nullptr;
};

} // namespace machine
