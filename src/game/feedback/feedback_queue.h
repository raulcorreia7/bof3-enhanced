#ifndef GAME_FEEDBACK_QUEUE_H
#define GAME_FEEDBACK_QUEUE_H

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

#define FB_EVENT_ABI_VERSION 2U

    enum Bof3FeedbackCategory
    {
        FB_CAT_COMBAT = 0,
        FB_CAT_FIELD = 1,
        FB_CAT_MINIGAME = 2,
        FB_CAT_MENU_UI = 3,
        FB_CAT_MOD = 4
    };

    enum Bof3FeedbackCueID
    {
        /* Core battle/field cues */
        FB_CUE_SPELL_CAST = 0,
        FB_CUE_DRAGON_SHIFT,
        FB_CUE_BOSS_ROAR,
        FB_CUE_FISHING_BITE,
        FB_CUE_CHEST_OPEN,
        FB_CUE_HEARTBEAT,

        /* Battle */
        FB_CUE_OUTGOING_HIT,
        FB_CUE_OUTGOING_CRIT,
        FB_CUE_INCOMING_HIT,
        FB_CUE_INCOMING_CRIT,
        FB_CUE_PARTY_KO,
        FB_CUE_HEAL,
        FB_CUE_REVIVE,
        FB_CUE_STATUS_INFLICT,
        FB_CUE_STATUS_RECOVER,
        FB_CUE_POISON_TICK,
        FB_CUE_PREEMPTIVE,
        FB_CUE_ENEMY_DEFEAT,
        FB_CUE_VICTORY,
        FB_CUE_DEFEAT,
        FB_CUE_ESCAPE_SUCCESS,
        FB_CUE_ESCAPE_FAIL,
        FB_CUE_LEVEL_UP,
        FB_CUE_BATTLE_START,

        /* Field & World */
        FB_CUE_ENCOUNTER,
        FB_CUE_FLOOR_DAMAGE,
        FB_CUE_DESERT_WATER_LOW,
        FB_CUE_INTERACT,
        FB_CUE_PARTY_REST,
        FB_CUE_KEY_ITEM,
        FB_CUE_AREA_TRANSITION,

        /* Minigames */
        FB_CUE_FISHING_CAST,
        FB_CUE_FISHING_SPLASH,
        FB_CUE_FISHING_REEL_SLOW,
        FB_CUE_FISHING_REEL_FAST,
        FB_CUE_FISHING_TENSION_WARN,
        FB_CUE_FISHING_TENSION_TIGHT,
        FB_CUE_FISHING_TENSION_SLACK,
        FB_CUE_FISHING_LINE_SNAP,
        FB_CUE_FISHING_CATCH,
        FB_CUE_FISHING_RECORD_CATCH,
        FB_CUE_FISHING_TRADE,
        FB_CUE_DISH_SCORE,
        FB_CUE_WOODCHOP_PASS,
        FB_CUE_WOODCHOP_FAIL,
        FB_CUE_CASINO_PAYOUT,
        FB_CUE_FAIRY_NEWS,

        /* Menu / UI / Common SE */
        FB_CUE_UI_CURSOR_MOVE,
        FB_CUE_UI_CURSOR_TAB,
        FB_CUE_UI_PANEL_OPEN,
        FB_CUE_UI_CONFIRM,
        FB_CUE_UI_PRIMARY_CONFIRM,
        FB_CUE_UI_TITLE_CONFIRM,
        FB_CUE_UI_CANCEL,
        FB_CUE_UI_ERROR,
        FB_CUE_UI_EQUIP,
        FB_CUE_UI_SAVE,
        FB_CUE_UI_LOAD,
        FB_CUE_UI_ITEM_USE,
        FB_CUE_UI_SKILL_LEARN,
        FB_CUE_UI_MASTER_ENROLL,
        FB_CUE_UI_MASTER_QUIT,
        FB_CUE_UI_SORT,

        /* Rich combat, field, and minigame cues (ABI v2) */
        FB_CUE_PARRY_BLOCK,
        FB_CUE_MISS,
        FB_CUE_SPELL_IMPACT,
        FB_CUE_DRAGON_REVERT,
        FB_CUE_SUPER_COMBO_STEP,
        FB_CUE_FIELD_FOOTSTEP,
        FB_CUE_FIELD_DASH,
        FB_CUE_DOOR_WARP,
        FB_CUE_CAMP_INN,
        FB_CUE_FISHING_NIBBLE,

        FB_CUE_COUNT
    };

    enum Bof3FeedbackAbilityCategory
    {
        FB_ABILITY_CAT_UNKNOWN = 0,
        FB_ABILITY_CAT_PHYSICAL = 1,
        FB_ABILITY_CAT_OFFENSIVE = 2,
        FB_ABILITY_CAT_SUPPORT = 3,
        FB_ABILITY_CAT_STATUS = 4,
        FB_ABILITY_CAT_HEAL = 5,
        FB_ABILITY_CAT_BREATH = 6,
        FB_ABILITY_CAT_DRAGON = 7
    };

    enum Bof3FeedbackSurfaceType
    {
        FB_SURFACE_UNKNOWN = 0,
        FB_SURFACE_STONE = 1,
        FB_SURFACE_GRASS = 2,
        FB_SURFACE_WOOD = 3,
        FB_SURFACE_WATER = 4,
        FB_SURFACE_SAND = 5,
        FB_SURFACE_METAL = 6,
        FB_SURFACE_SNOW = 7
    };

    enum Bof3FeedbackFlavor
    {
        FB_FLAVOR_DEFAULT = 0,
        FB_FLAVOR_FIRE = 1,
        FB_FLAVOR_FROST = 2,
        FB_FLAVOR_ELECTRIC = 3,
        FB_FLAVOR_EARTH = 4,
        FB_FLAVOR_WIND = 5,
        FB_FLAVOR_HOLY = 6,
        FB_FLAVOR_PSIONIC = 7,
        FB_FLAVOR_BREATH = 8,
        FB_FLAVOR_HEAVY_VISUAL = 9
    };

    enum Bof3FeedbackStyleFlags
    {
        FB_STYLE_FLAVOR_MASK = 0x0F,
        FB_FLAG_BOSS = 0x10,
        FB_FLAG_SEVERE = 0x20
    };

#define FB_COORD_UNSET ((int16_t)-32768)
#define FB_MAX_WIDESCREEN_EXTRA_COLS 368
#define FB_VALID_MIN_SCREEN_X ((int16_t)-(FB_MAX_WIDESCREEN_EXTRA_COLS + 64))
#define FB_VALID_MAX_SCREEN_X ((int16_t)(320 + FB_MAX_WIDESCREEN_EXTRA_COLS + 64))
#define FB_VALID_MAX_SCREEN_Y ((int16_t)260)

    typedef struct Bof3FeedbackEvent
    {
        uint16_t cue;
        uint8_t category;
        uint8_t style;
        float intensity;
        uint16_t abi_version;
        uint16_t spell_id;
        uint16_t element_mask;
        uint8_t ability_category;
        uint8_t power;
        uint8_t combo_step;
        uint8_t actor_slot;
        uint8_t surface_type;
        uint8_t aoe;
        uint8_t boss_flag;
        float damage_ratio;
        int16_t screen_x;
        int16_t screen_y;
        int16_t origin_x;
        int16_t origin_y;
        uint16_t status_mask;
        uint32_t form_genes;
    } Bof3FeedbackEvent;

    void Bof3FeedbackSetEnabled(uint32_t mask);
    uint32_t Bof3FeedbackEnabledMask(void);
    void Bof3FeedbackPushSuppress(void);
    void Bof3FeedbackPopSuppress(void);
    void Bof3FeedbackPush(uint16_t cue, uint8_t category, float intensity);
    void Bof3FeedbackPushStyled(uint16_t cue, uint8_t category, float intensity, uint8_t style);
    void Bof3FeedbackPushRich(const Bof3FeedbackEvent* ev);
    int Bof3FeedbackPoll(Bof3FeedbackEvent* out);
    void Bof3FeedbackReset(void);

    void Bof3FeedbackBattleReset(void);
    void Bof3FeedbackBattlePoll(void);
    void Bof3FeedbackFieldPoll(void);
    void Bof3FeedbackBattleValue(int id, int64_t value, va_list context);
    void Bof3FeedbackBattleEvent(int id, va_list context);

    void Bof3FeedbackFieldReset(void);
    void Bof3FeedbackFieldValue(int id, int64_t value, va_list context);
    void Bof3FeedbackFieldEvent(int id, va_list context);

    void Bof3FeedbackMinigameValue(int id, int64_t value, va_list context);
    void Bof3FeedbackMinigameEvent(int id, va_list context);

    void Bof3FeedbackUIEvent(int id, va_list context);

#ifdef __cplusplus
}

void Bof3FeedbackFillLeaderCoords(Bof3FeedbackEvent& ev) noexcept;

namespace bof3
{
class ScopedFeedbackSuppress
{
public:
    explicit ScopedFeedbackSuppress(bool engage = true) noexcept
    {
        if (engage)
        {
            Engage();
        }
    }

    ~ScopedFeedbackSuppress() noexcept { Release(); }

    void Engage() noexcept
    {
        if (!m_active)
        {
            Bof3FeedbackPushSuppress();
            m_active = true;
        }
    }

    void Release() noexcept
    {
        if (m_active)
        {
            Bof3FeedbackPopSuppress();
            m_active = false;
        }
    }

    [[nodiscard]] bool Active() const noexcept { return m_active; }

    ScopedFeedbackSuppress(const ScopedFeedbackSuppress&) = delete;
    ScopedFeedbackSuppress& operator=(const ScopedFeedbackSuppress&) = delete;

private:
    bool m_active = false;
};
} // namespace bof3
#endif

#endif
