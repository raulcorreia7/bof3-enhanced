#include "game/title/enhanced.h"

#include "game/descriptor.h"
#ifdef GAME_SCRIPT_BRIDGE
  #include "game/mod_host_adapter.h"
#endif
#include "game/emi.h"
#include "game/field_assets.h"
#include "game/hooks.h"
#include "game/qol/auto_battle.h"
#include "game/qol/desert_directions.h"
#include "game/save_codec.h"
#ifdef ENHANCED_WITH_SIM
  #include "game/sim_setup.h"
#endif
#ifdef PORT_TEXT_HOOKS
  #include "game/text/text_service.h"
#endif
#include "console/pad_bits.h"
#include "game/title/title_menu.h"
#include "game/ui_skin.h"

#include "runtime/game.h"
#include "runtime/images.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace game
{
namespace
{
void ApplyTitleMenuAction(machine::TitleMenuAction action)
{
    switch (action)
    {
    case machine::TitleMenuAction::Move:
        Bof3ApplyTitleMenuAction(TITLE_MOVE);
        break;
    case machine::TitleMenuAction::SelectFirst:
        Bof3ApplyTitleMenuAction(TITLE_SELECT_FIRST);
        break;
    case machine::TitleMenuAction::SelectLast:
        Bof3ApplyTitleMenuAction(TITLE_SELECT_LAST);
        break;
    case machine::TitleMenuAction::Confirm:
        Bof3ApplyTitleMenuAction(TITLE_CONFIRM);
        break;
    case machine::TitleMenuAction::Cancel:
        Bof3ApplyTitleMenuAction(TITLE_CANCEL);
        break;
    }
}

void ShowTitleSettingsRow(machine::TitleSettingsRow row)
{
    switch (row)
    {
    case machine::TitleSettingsRow::Hidden:
        Bof3ShowTitleSettings(TITLE_SETTINGS_HIDDEN);
        break;
    case machine::TitleSettingsRow::Idle:
        Bof3ShowTitleSettings(TITLE_SETTINGS_IDLE);
        break;
    case machine::TitleSettingsRow::Lit:
        Bof3ShowTitleSettings(TITLE_SETTINGS_LIT);
        break;
    case machine::TitleSettingsRow::IdleLocalized:
        Bof3ShowTitleSettings(TITLE_SETTINGS_IDLE_LOCALIZED);
        break;
    case machine::TitleSettingsRow::LitLocalized:
        Bof3ShowTitleSettings(TITLE_SETTINGS_LIT_LOCALIZED);
        break;
    }
}

void ConnectTitleMenu(machine::Game& game)
{
    game.read_title_menu = []
    {
        const Bof3TitleMenu menu = Bof3ReadTitleMenu();
        return machine::TitleMenu{
            .ready = menu.ready,
            .first_choice_selected = menu.first_choice_selected,
            .last_choice_selected = menu.last_choice_selected,
            .native_sprite_active = menu.native_sprite_active,
            .confirm_buttons = psx::PadBit::FromPsyqMask(menu.confirm_buttons),
            .cancel_buttons = psx::PadBit::FromPsyqMask(menu.cancel_buttons),
            .next_choice_y = menu.next_choice_y,
            .opacity = menu.opacity,
            .brightness = menu.brightness,
        };
    };
    game.read_title_settings_art = [](std::span<std::uint32_t> rgba)
    { return Bof3ReadTitleSettingsArt(rgba.data(), rgba.size()); };
    game.title_menu_action = &ApplyTitleMenuAction;
    game.show_title_settings = &ShowTitleSettingsRow;

    std::size_t state_size = 0;
    void* const state = Bof3TitleSettingsState(&state_size);
    const machine::StateRegion region{.ptr = state, .size = state_size};
    AppendResidentState(game, {&region, 1U});
}

bool BootEnhanced(psx::IDiscSource& disc, machine::OverlayRegistry& overlays)
{
    LoadMasterLessons(disc);
    return GameDescriptor().on_boot(disc, overlays);
}
}

machine::Game EnhancedGame()
{
    machine::Game game = GameDescriptor();
#ifdef GAME_SCRIPT_BRIDGE
    game.scripts = &ScriptServices();
#endif
    game.resolve_asset = &ResolveEmiAsset;
    game.validate_asset = &ValidateEmiAsset;
    game.resolve_checked_asset = &ResolveFieldAsset;
    game.save_codec = &Bof3SaveSlotCodec();
#ifdef PORT_TEXT_HOOKS
    game.has_text = &HasText;
    game.connect_text = &ConnectText;
#endif
    game.apply_text_fixes = &ApplyDesertDirections;
    game.ui_skin = &Bof3UISkinProvider();
    ConnectTitleMenu(game);
#ifdef ENHANCED_WITH_SIM
    game.sim_setup = SimSetupAdapter();
#endif
    game.gameplay = GameplayServices();
    game.dev_room = DevRoomServices();
    game.on_frame_boundary = []
    {
        if (!IsVanillaMode())
        {
            Bof3PrepareWhelpBattle();
        }
        Bof3DrawTitleSettings();
        Bof3DevRoomTick();
    };
    game.on_boot = &BootEnhanced;
    return game;
}

} // namespace game
