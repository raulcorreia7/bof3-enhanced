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
            Bof3FeedbackPush(BOF3_FB_CUE_UI_CURSOR_MOVE, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 1u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_CURSOR_TAB, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 2u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_PANEL_OPEN, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 3u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_CONFIRM, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 4u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_PRIMARY_CONFIRM, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 5u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_TITLE_CONFIRM, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 6u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_CANCEL, BOF3_FB_CAT_MENU_UI, 1.0f);
            break;
        case 7u:
            Bof3FeedbackPush(BOF3_FB_CUE_UI_ERROR, BOF3_FB_CAT_MENU_UI, 1.0f);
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
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_CAST, BOF3_FB_CAT_MINIGAME, 1.0f);
            break;
        case 1u:
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_SPLASH, BOF3_FB_CAT_MINIGAME, 1.0f);
            break;
        case 2u:
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_REEL_SLOW, BOF3_FB_CAT_MINIGAME, 1.0f);
            break;
        case 3u:
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_REEL_SLOW, BOF3_FB_CAT_MINIGAME, 0.8f);
            break;
        case 4u:
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_LINE_SNAP, BOF3_FB_CAT_MINIGAME, 1.0f);
            break;
        case 5u:
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_REEL_FAST, BOF3_FB_CAT_MINIGAME, 1.0f);
            break;
        case 7u:
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_TENSION_WARN, BOF3_FB_CAT_MINIGAME, 1.0f);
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
        Bof3FeedbackPush(BOF3_FB_CUE_UI_PANEL_OPEN, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_MENU_CLOSED:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_CANCEL, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_GAME_SAVED:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_SAVE, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_GAME_LOADED:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_LOAD, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_ITEM_USE:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_ITEM_USE, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_EQUIP:
    case HOOK_EQUIP_BOUGHT:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_EQUIP, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_SKILL_LEARNED:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_SKILL_LEARN, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_MASTER_ENROLL:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_MASTER_ENROLL, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_MASTER_QUIT:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_MASTER_QUIT, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_SORT_SELECTED:
        Bof3FeedbackPush(BOF3_FB_CUE_UI_SORT, BOF3_FB_CAT_MENU_UI, 1.0f);
        break;
    case HOOK_SE_PLAY:
        DispatchSePlay(va_arg(context, int));
        break;
    default:
        break;
    }
}
