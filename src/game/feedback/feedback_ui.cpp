#include "game/game.h"

#include "audio/se.h"
#include "engine/slus/slus.h"
#include "feedback_queue.h"
#include "hooks/mods.h"

static void DispatchSePlay(int se_id)
{
    unsigned bank = EMI_SE_ID_BANK((unsigned)se_id);
    unsigned idx = EMI_SE_ID_INDEX((unsigned)se_id);

    if (bank == SND_BANK_COMMON)
    {
        switch (idx)
        {
        case 0u:
            Bof3FeedbackPush(FB_CUE_UI_CURSOR_MOVE, FB_CAT_MENU_UI, 1.0f);
            break;
        case 1u:
            Bof3FeedbackPush(FB_CUE_UI_CURSOR_TAB, FB_CAT_MENU_UI, 1.0f);
            break;
        case 2u:
            Bof3FeedbackPush(FB_CUE_UI_PANEL_OPEN, FB_CAT_MENU_UI, 1.0f);
            break;
        case 3u:
            Bof3FeedbackPush(FB_CUE_UI_CONFIRM, FB_CAT_MENU_UI, 1.0f);
            break;
        case 4u:
            Bof3FeedbackPush(FB_CUE_UI_PRIMARY_CONFIRM, FB_CAT_MENU_UI, 1.0f);
            break;
        case 5u:
            Bof3FeedbackPush(FB_CUE_UI_TITLE_CONFIRM, FB_CAT_MENU_UI, 1.0f);
            break;
        case 6u:
            Bof3FeedbackPush(FB_CUE_UI_CANCEL, FB_CAT_MENU_UI, 1.0f);
            break;
        case 7u:
            Bof3FeedbackPush(FB_CUE_UI_ERROR, FB_CAT_MENU_UI, 1.0f);
            break;
        default:
            break;
        }
        return;
    }

    if (bank == SND_BANK_AREA && g_GameMode == GAME_MODE_FISHING)
    {
        switch (idx)
        {
        case 0u:
            Bof3FeedbackPush(FB_CUE_FISHING_CAST, FB_CAT_MINIGAME, 1.0f);
            break;
        case 1u:
            Bof3FeedbackPush(FB_CUE_FISHING_SPLASH, FB_CAT_MINIGAME, 1.0f);
            break;
        case 2u:
            Bof3FeedbackPush(FB_CUE_FISHING_REEL_SLOW, FB_CAT_MINIGAME, 1.0f);
            break;
        case 3u:
            Bof3FeedbackPush(FB_CUE_FISHING_REEL_SLOW, FB_CAT_MINIGAME, 0.8f);
            break;
        case 4u:
            Bof3FeedbackPush(FB_CUE_FISHING_LINE_SNAP, FB_CAT_MINIGAME, 1.0f);
            break;
        case 5u:
            Bof3FeedbackPush(FB_CUE_FISHING_REEL_FAST, FB_CAT_MINIGAME, 1.0f);
            break;
        case 7u:
            Bof3FeedbackPush(FB_CUE_FISHING_TENSION_WARN, FB_CAT_MINIGAME, 1.0f);
            break;
        default:
            break;
        }
    }
}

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
