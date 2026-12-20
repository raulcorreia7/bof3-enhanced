#include "game/game.h"

#include "audio/se.h"
#include "feedback_queue.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "sys/sched.h" // NOLINT(misc-include-cleaner)

#include <cstdarg>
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
};

constexpr float kFishingTensionQuiet = 0.8F;

void DispatchCommonSe(unsigned idx)
{
    switch (idx)
    {
    case kSeCursorMove:
        Bof3FeedbackPush(FB_CUE_UI_CURSOR_MOVE, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSeCursorTab:
        Bof3FeedbackPush(FB_CUE_UI_CURSOR_TAB, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSePanelOpen:
        Bof3FeedbackPush(FB_CUE_UI_PANEL_OPEN, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSeConfirm:
        Bof3FeedbackPush(FB_CUE_UI_CONFIRM, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSePrimaryConfirm:
        Bof3FeedbackPush(FB_CUE_UI_PRIMARY_CONFIRM, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSeTitleConfirm:
        Bof3FeedbackPush(FB_CUE_UI_TITLE_CONFIRM, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSeCancel:
        Bof3FeedbackPush(FB_CUE_UI_CANCEL, FB_CAT_MENU_UI, 1.0F);
        break;
    case kSeError:
        Bof3FeedbackPush(FB_CUE_UI_ERROR, FB_CAT_MENU_UI, 1.0F);
        break;
    default:
        break;
    }
}

void DispatchFishingSe(unsigned idx)
{
    switch (idx)
    {
    case kSeCursorMove:
        Bof3FeedbackPush(FB_CUE_FISHING_CAST, FB_CAT_MINIGAME, 1.0F);
        break;
    case kSeCursorTab:
        Bof3FeedbackPush(FB_CUE_FISHING_SPLASH, FB_CAT_MINIGAME, 1.0F);
        break;
    case kSePanelOpen:
        Bof3FeedbackPush(FB_CUE_FISHING_REEL_SLOW, FB_CAT_MINIGAME, 1.0F);
        break;
    case kSeConfirm:
        Bof3FeedbackPush(FB_CUE_FISHING_REEL_SLOW, FB_CAT_MINIGAME, kFishingTensionQuiet);
        break;
    case kSePrimaryConfirm:
        Bof3FeedbackPush(FB_CUE_FISHING_LINE_SNAP, FB_CAT_MINIGAME, 1.0F);
        break;
    case kSeTitleConfirm:
        Bof3FeedbackPush(FB_CUE_FISHING_REEL_FAST, FB_CAT_MINIGAME, 1.0F);
        break;
    case kSeError:
        Bof3FeedbackPush(FB_CUE_FISHING_TENSION_WARN, FB_CAT_MINIGAME, 1.0F);
        break;
    default:
        break;
    }
}

void DispatchSePlay(int se_id)
{
    const auto unsigned_id = static_cast<unsigned>(se_id);
    const unsigned bank = EMI_SE_ID_BANK(unsigned_id);
    const unsigned idx = EMI_SE_ID_INDEX(unsigned_id);

    if (bank == SND_BANK_COMMON)
    {
        DispatchCommonSe(idx);
        return;
    }
    if (bank == SND_BANK_AREA && g_GameMode == GAME_MODE_FISHING)
    {
        DispatchFishingSe(idx);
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
