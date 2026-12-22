#include "game/ability.h"
#include "game/game.h"

#include "audio/se.h"
#include "battle/records.h"
#include "feedback_queue.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "sys/sched.h" // NOLINT(misc-include-cleaner)

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>

namespace
{

enum SeIndex : std::uint8_t
{
    kSeCursorMove = 0U,
    kSeCursorTab = 1U,
    kSePanelOpen = 2U,
    kSeConfirm = 3U,
    kSePrimaryConfirm = 4U,
    kSeTitleConfirm = 5U,
    kSeCancel = 6U,
    kSeError = 7U,
    kSeCount = 8U,
};

constexpr float kFishingTensionQuiet = 0.8F;

struct SeCue
{
    std::uint16_t cue;
    float intensity;
};

constexpr std::array<SeCue, kSeCount> kCommonSeCues{{
    {FB_CUE_UI_CURSOR_MOVE, 1.0F},
    {FB_CUE_UI_CURSOR_TAB, 1.0F},
    {FB_CUE_UI_PANEL_OPEN, 1.0F},
    {FB_CUE_UI_CONFIRM, 1.0F},
    {FB_CUE_UI_PRIMARY_CONFIRM, 1.0F},
    {FB_CUE_UI_TITLE_CONFIRM, 1.0F},
    {FB_CUE_UI_CANCEL, 1.0F},
    {FB_CUE_UI_ERROR, 1.0F},
}};

constexpr std::array<SeCue, kSeCount> kFishingSeCues{{
    {FB_CUE_FISHING_CAST, 1.0F},
    {FB_CUE_FISHING_SPLASH, 1.0F},
    {FB_CUE_FISHING_REEL_SLOW, 1.0F},
    {FB_CUE_FISHING_REEL_SLOW, kFishingTensionQuiet},
    {FB_CUE_FISHING_LINE_SNAP, 1.0F},
    {FB_CUE_FISHING_REEL_FAST, 1.0F},
    {FB_CUE_FISHING_BITE, 1.0F},
    {FB_CUE_FISHING_TENSION_WARN, 1.0F},
}};

template <std::size_t N>
void DispatchSeTable(const std::array<SeCue, N>& table, unsigned idx, std::uint8_t category)
{
    if (idx >= table.size())
    {
        return;
    }
    const SeCue& entry = table[idx];
    Bof3FeedbackPush(entry.cue, category, entry.intensity);
}

void DispatchSePlay(int se_id)
{
    const auto unsigned_id = static_cast<unsigned>(se_id);
    const unsigned idx = EMI_SE_ID_INDEX(unsigned_id);
    switch (EMI_SE_ID_BANK(unsigned_id))
    {
    case SND_BANK_COMMON:
        if (idx == kSeCursorTab && g_GameMode == GAME_MODE_BATTLE &&
            g_Battle.action_type == BATTLE_ACTION_ABILITY &&
            g_Battle.action_id == ABILITY_SUPER_COMBO)
        {
            return;
        }
        DispatchSeTable(kCommonSeCues, idx, FB_CAT_MENU_UI);
        break;
    case SND_BANK_AREA:
        if (g_GameMode == GAME_MODE_FISHING)
        {
            DispatchSeTable(kFishingSeCues, idx, FB_CAT_MINIGAME);
        }
        break;
    default:
        break;
    }
}

} // namespace

void Bof3FeedbackUiEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_MENU_OPEN:
        Bof3FeedbackPush(FB_CUE_UI_PANEL_OPEN, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_MENU_CLOSED:
        Bof3FeedbackPush(FB_CUE_UI_CANCEL, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_GAME_SAVED:
        Bof3FeedbackPush(FB_CUE_UI_SAVE, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_GAME_LOADED:
        Bof3FeedbackPush(FB_CUE_UI_LOAD, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_ITEM_USE:
        Bof3FeedbackPush(FB_CUE_UI_ITEM_USE, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_EQUIP:
    case HOOK_EQUIP_BOUGHT:
        Bof3FeedbackPush(FB_CUE_UI_EQUIP, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_SKILL_LEARNED:
        Bof3FeedbackPush(FB_CUE_UI_SKILL_LEARN, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_MASTER_ENROLL:
        Bof3FeedbackPush(FB_CUE_UI_MASTER_ENROLL, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_MASTER_QUIT:
        Bof3FeedbackPush(FB_CUE_UI_MASTER_QUIT, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_SORT_SELECTED:
        Bof3FeedbackPush(FB_CUE_UI_SORT, FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_SE_PLAY:
        DispatchSePlay(va_arg(context, int));
        break;
    default:
        break;
    }
}
