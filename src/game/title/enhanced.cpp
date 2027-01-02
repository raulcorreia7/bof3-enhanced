#include "game/title/enhanced.h"

#include "game/descriptor.h"
#ifdef GAME_SCRIPT_BRIDGE
  #include "game/mods/mod_host_adapter.h"
#endif
#include "game/emi.h"
#include "game/field/field_assets.h"
#include "game/hooks.h"
#include "game/qol/auto_battle.h"
#include "game/qol/desert_directions.h"
#include "game/save_codec.h"
#ifdef ENHANCED_WITH_SIM
  #include "game/sim/sim_setup.h"
#endif
#include "game/text/text_service.h"
#include "game/title/title_menu.h"
#include "game/ui_skin.h"

#include "psx/cdrom/disc.h"
#include "psx/pad/pad_bits.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/images.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace bof3
{
namespace
{
void ApplyTitleMenuAction(runtime::TitleMenuAction action)
{
    switch (action)
    {
    case runtime::TitleMenuAction::Move:
        TitleMenuApplyAction(TITLE_MOVE);
        break;
    case runtime::TitleMenuAction::SelectFirst:
        TitleMenuApplyAction(TITLE_SELECT_FIRST);
        break;
    case runtime::TitleMenuAction::SelectLast:
        TitleMenuApplyAction(TITLE_SELECT_LAST);
        break;
    case runtime::TitleMenuAction::Confirm:
        TitleMenuApplyAction(TITLE_CONFIRM);
        break;
    case runtime::TitleMenuAction::Cancel:
        TitleMenuApplyAction(TITLE_CANCEL);
        break;
    }
}

void ShowTitleSettingsRow(runtime::TitleSettingsRow row)
{
    switch (row)
    {
    case runtime::TitleSettingsRow::Hidden:
        TitleMenuShowSettings(TITLE_SETTINGS_HIDDEN);
        break;
    case runtime::TitleSettingsRow::Idle:
        TitleMenuShowSettings(TITLE_SETTINGS_IDLE);
        break;
    case runtime::TitleSettingsRow::Lit:
        TitleMenuShowSettings(TITLE_SETTINGS_LIT);
        break;
    case runtime::TitleSettingsRow::IdleLocalized:
        TitleMenuShowSettings(TITLE_SETTINGS_IDLE_LOCALIZED);
        break;
    case runtime::TitleSettingsRow::LitLocalized:
        TitleMenuShowSettings(TITLE_SETTINGS_LIT_LOCALIZED);
        break;
    }
}

void ConnectTitleMenu(runtime::Game& game)
{
    game.read_title_menu = []
    {
        const TitleMenuState menu = TitleMenuRead();
        return runtime::TitleMenu{
            .ready = menu.ready,
            .first_choice_selected = menu.first_choice_selected,
            .last_choice_selected = menu.last_choice_selected,
            .native_sprite_active = menu.native_sprite_active,
            .confirm_buttons = psx::detail::FromPsyqMask(menu.confirm_buttons),
            .cancel_buttons = psx::detail::FromPsyqMask(menu.cancel_buttons),
            .next_choice_y = menu.next_choice_y,
            .opacity = menu.opacity,
            .brightness = menu.brightness,
        };
    };
    game.read_title_settings_art = [](std::uint32_t* rgba, std::size_t count) noexcept
    { return TitleMenuReadSettingsArt(rgba, count); };
    game.title_menu_action = &ApplyTitleMenuAction;
    game.show_title_settings = &ShowTitleSettingsRow;

    std::size_t state_size = 0;
    void* const state = TitleMenuSettingsState(&state_size);
    const runtime::StateRegion region{.ptr = state, .size = state_size};
    AppendResidentState(game, {&region, 1U});
}

bool BootEnhanced(psx::IDiscSource& disc, runtime::OverlayRegistry& overlays)
{
    LoadMasterLessons(disc);
    return GameDescriptor().on_boot(disc, overlays);
}
}

runtime::Game EnhancedGame()
{
    runtime::Game game = GameDescriptor();
#ifdef GAME_SCRIPT_BRIDGE
    game.scripts = &ScriptServices();
#endif
    game.resolve_asset = &ResolveEmiAssetAbi;
    game.validate_asset = &ValidateEmiAssetAbi;
    game.resolve_checked_asset = &ResolveFieldAssetAbi;
    game.save_codec = &SaveSlotCodec();
    game.has_text = &HasText;
    game.connect_text = [](psx::IDiscSource* disc, psx::DiscCatalog catalog,
                           const runtime::TextOutputApi* output) noexcept
    { ConnectText(disc, catalog, output, DecodeTextFrames); };
    game.apply_text_fixes = &ApplyDesertDirections;
    game.ui_skin = &UISkinProvider();
    ConnectTitleMenu(game);
#ifdef ENHANCED_WITH_SIM
    game.sim_setup = SimSetupAdapter();
  #ifndef NDEBUG
    game.resume_game_loop = []
    {
        PrepareSimPreview();
        return GameDescriptor().resume_game_loop();
    };
  #endif
#endif
    game.gameplay = GameplayServices();
    game.dev_room = DevRoomServices();
    game.on_frame_boundary = []
    {
        if (!HookSystem::IsVanillaMode())
        {
            PrepareWhelpBattle();
        }
        TitleMenuDrawSettings();
        DevRoomTick();
#if defined(ENHANCED_WITH_SIM) && !defined(NDEBUG)
        ObserveSimPreview();
#endif
    };
    game.on_boot = &BootEnhanced;
    return game;
}

} // namespace bof3
