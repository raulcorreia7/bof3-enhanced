#ifndef BOF3_GAME_FEEDBACK_QUEUE_H
#define BOF3_GAME_FEEDBACK_QUEUE_H

#ifdef __cplusplus
  #include <cstdarg>
  #include <cstdint>
#else
  #include <stdarg.h>
  #include <stdint.h>
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    enum Bof3FeedbackCategory
    {
        BOF3_FB_CAT_COMBAT = 0,
        BOF3_FB_CAT_FIELD = 1,
        BOF3_FB_CAT_MINIGAME = 2,
        BOF3_FB_CAT_MENU_UI = 3,
        BOF3_FB_CAT_MOD = 4
    };

    enum Bof3FeedbackMask
    {
        BOF3_FB_MASK_COMBAT = 1u << BOF3_FB_CAT_COMBAT,
        BOF3_FB_MASK_FIELD = 1u << BOF3_FB_CAT_FIELD,
        BOF3_FB_MASK_MINIGAME = 1u << BOF3_FB_CAT_MINIGAME,
        BOF3_FB_MASK_MENU_UI = 1u << BOF3_FB_CAT_MENU_UI,
        BOF3_FB_MASK_MOD = 1u << BOF3_FB_CAT_MOD
    };

    enum Bof3FeedbackCueId
    {
        /* Existing Luau-aligned core (9) */
        BOF3_FB_CUE_LIGHT_HIT = 0,
        BOF3_FB_CUE_HEAVY_HIT,
        BOF3_FB_CUE_CRIT,
        BOF3_FB_CUE_SPELL_CAST,
        BOF3_FB_CUE_DRAGON_SHIFT,
        BOF3_FB_CUE_BOSS_ROAR,
        BOF3_FB_CUE_FISHING_BITE,
        BOF3_FB_CUE_CHEST_OPEN,
        BOF3_FB_CUE_HEARTBEAT,

        /* Battle */
        BOF3_FB_CUE_OUTGOING_HIT,
        BOF3_FB_CUE_OUTGOING_CRIT,
        BOF3_FB_CUE_INCOMING_HIT,
        BOF3_FB_CUE_INCOMING_CRIT,
        BOF3_FB_CUE_PARTY_KO,
        BOF3_FB_CUE_HEAL,
        BOF3_FB_CUE_REVIVE,
        BOF3_FB_CUE_STATUS_INFLICT,
        BOF3_FB_CUE_STATUS_RECOVER,
        BOF3_FB_CUE_POISON_TICK,
        BOF3_FB_CUE_PREEMPTIVE,
        BOF3_FB_CUE_ENEMY_DEFEAT,
        BOF3_FB_CUE_VICTORY,
        BOF3_FB_CUE_DEFEAT,
        BOF3_FB_CUE_ESCAPE_SUCCESS,
        BOF3_FB_CUE_ESCAPE_FAIL,
        BOF3_FB_CUE_LEVEL_UP,
        BOF3_FB_CUE_BATTLE_START,

        /* Field & World */
        BOF3_FB_CUE_ENCOUNTER,
        BOF3_FB_CUE_FLOOR_DAMAGE,
        BOF3_FB_CUE_DESERT_WATER_LOW,
        BOF3_FB_CUE_INTERACT,
        BOF3_FB_CUE_PARTY_REST,
        BOF3_FB_CUE_KEY_ITEM,
        BOF3_FB_CUE_AREA_TRANSITION,

        /* Minigames */
        BOF3_FB_CUE_FISHING_CAST,
        BOF3_FB_CUE_FISHING_SPLASH,
        BOF3_FB_CUE_FISHING_REEL_SLOW,
        BOF3_FB_CUE_FISHING_REEL_FAST,
        BOF3_FB_CUE_FISHING_TENSION_WARN,
        BOF3_FB_CUE_FISHING_TENSION_TIGHT,
        BOF3_FB_CUE_FISHING_TENSION_SLACK,
        BOF3_FB_CUE_FISHING_LINE_SNAP,
        BOF3_FB_CUE_FISHING_CATCH,
        BOF3_FB_CUE_FISHING_RECORD_CATCH,
        BOF3_FB_CUE_FISHING_TRADE,
        BOF3_FB_CUE_DISH_SCORE,
        BOF3_FB_CUE_WOODCHOP_PASS,
        BOF3_FB_CUE_WOODCHOP_FAIL,
        BOF3_FB_CUE_CASINO_PAYOUT,
        BOF3_FB_CUE_FAIRY_NEWS,

        /* Menu / UI / Common SE */
        BOF3_FB_CUE_UI_CURSOR_MOVE,
        BOF3_FB_CUE_UI_CURSOR_TAB,
        BOF3_FB_CUE_UI_PANEL_OPEN,
        BOF3_FB_CUE_UI_CONFIRM,
        BOF3_FB_CUE_UI_PRIMARY_CONFIRM,
        BOF3_FB_CUE_UI_TITLE_CONFIRM,
        BOF3_FB_CUE_UI_CANCEL,
        BOF3_FB_CUE_UI_ERROR,
        BOF3_FB_CUE_UI_EQUIP,
        BOF3_FB_CUE_UI_SAVE,
        BOF3_FB_CUE_UI_LOAD,
        BOF3_FB_CUE_UI_ITEM_USE,
        BOF3_FB_CUE_UI_SKILL_LEARN,
        BOF3_FB_CUE_UI_MASTER_ENROLL,
        BOF3_FB_CUE_UI_MASTER_QUIT,
        BOF3_FB_CUE_UI_SORT,

        BOF3_FB_CUE_COUNT
    };

    typedef struct Bof3FeedbackEvent
    {
        uint16_t cue;
        uint8_t category;
        uint8_t reserved;
        float intensity;
    } Bof3FeedbackEvent;

    void Bof3FeedbackSetEnabled(uint32_t mask);
    uint32_t Bof3FeedbackEnabledMask(void);
    void Bof3FeedbackPush(uint16_t cue, uint8_t category, float intensity);
    int Bof3FeedbackPoll(Bof3FeedbackEvent* out);
    void Bof3FeedbackReset(void);

    void Bof3FeedbackBattleReset(void);
    void Bof3FeedbackBattleValue(int id, int64_t value, va_list context);
    void Bof3FeedbackBattleEvent(int id, va_list context);

    void Bof3FeedbackFieldReset(void);
    void Bof3FeedbackFieldValue(int id, int64_t value, va_list context);
    void Bof3FeedbackFieldEvent(int id, va_list context);

    void Bof3FeedbackMinigameValue(int id, int64_t value, va_list context);
    void Bof3FeedbackMinigameEvent(int id, va_list context);

    void Bof3FeedbackUiEvent(int id, va_list context);

#ifdef __cplusplus
}
#endif

#endif
