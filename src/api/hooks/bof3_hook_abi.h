#ifndef BOF3_API_HOOKS_HOOK_ABI_H
#define BOF3_API_HOOKS_HOOK_ABI_H

/*
 * Zero-dependency C11 Inversion-of-Control Hook ABI for Breath of Fire III Enhanced.
 *
 * The game core acts strictly as a producer with no knowledge of cheats, Luau
 * scripts, haptics, RetroAchievements, or UI overlays. Every consumer attaches
 * to one priority-ordered bus organized around three primitives:
 *   1. Table/Data Surfaces   - typed views over resident game tables.
 *   2. Read-Only Events      - notifications that cannot alter simulation state.
 *   3. Interceptors          - priority-ordered handlers returning CONTINUE,
 *                              MODIFY, or CANCEL.
 *
 * Layer 1 defines the stable binary contract. Layer 2 defines canonical BOF3
 * domain identifiers and runtime-name aliases.
 */

#ifdef __cplusplus
#  include <cstddef>
#  include <cstdint>
#else
#  include <stddef.h>
#  include <stdint.h>
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    /* NOLINTBEGIN(modernize-use-using,modernize-use-nullptr,modernize-macro-to-enum,modernize-loop-convert,modernize-use-auto,modernize-use-default-member-init,readability-identifier-naming,readability-magic-numbers)
     */

#define BOF3_HOOK_ABI_VERSION 1u
#define BOF3_HOOK_MAX_ARGS 8u
#define BOF3_HOOK_INVALID_HANDLE 0ull

    /* ====================================================================== */
    /* Layer 1: Generic IoC Hook ABI                                          */
    /* ====================================================================== */

    /* Contract class determining whether a hook exposes data, notifies, or intercepts. */
    typedef enum Bof3HookPrimitive
    {
        BOF3_HOOK_PRIMITIVE_ANY = 0u,
        BOF3_HOOK_PRIMITIVE_TABLE = 1u,
        BOF3_HOOK_PRIMITIVE_EVENT = 2u,
        BOF3_HOOK_PRIMITIVE_INTERCEPTOR = 3u
    } Bof3HookPrimitive;

    /* Per-dispatch capability flags advertised by the producer. */
    typedef enum Bof3HookEventFlags
    {
        BOF3_HOOK_FLAG_NONE = 0u,
        BOF3_HOOK_FLAG_TABLE = 1u << 0u,
        BOF3_HOOK_FLAG_EVENT = 1u << 1u,
        BOF3_HOOK_FLAG_INTERCEPTOR = 1u << 2u,
        BOF3_HOOK_FLAG_CANCELABLE = 1u << 3u,
        BOF3_HOOK_FLAG_CUSTOM = 1u << 4u
    } Bof3HookEventFlags;

    /* Disposition returned by an interceptor; ignored for read-only events and observers. */
    typedef enum Bof3HookResult
    {
        BOF3_HOOK_ERROR = -1,
        BOF3_HOOK_CONTINUE = 0,
        BOF3_HOOK_MODIFY = 1,
        BOF3_HOOK_CANCEL = 2
    } Bof3HookResult;

    /*
     * Ascending dispatch order. Lower values execute earlier; handlers at or above
     * BOF3_HOOK_PRIORITY_OBSERVER are guaranteed read-only access to the final value.
     */
    typedef enum Bof3HookPriority
    {
        BOF3_HOOK_PRIORITY_VANILLA_FIX = 100,
        BOF3_HOOK_PRIORITY_DATA_MOD = 200,
        BOF3_HOOK_PRIORITY_BEHAVIOR_MOD = 300,
        BOF3_HOOK_PRIORITY_PLAYER_QOL = 400,
        BOF3_HOOK_PRIORITY_OBSERVER = 900
    } Bof3HookPriority;

    /* Primitive 1: bounded view of a resident game table or data surface. */
    typedef struct Bof3HookTableSurface
    {
        uint32_t abi_version;
        uint32_t struct_size;
        const char* name;
        uint32_t row_size;
        uint32_t row_count;
        void* rows;
        uint8_t read_only;
        uint8_t reserved[3];
    } Bof3HookTableSurface;

    /* Primitives 2 & 3: immutable descriptor identifying one producer-emitted hook. */
    typedef struct Bof3HookEvent
    {
        uint32_t abi_version;
        uint32_t primitive;
        uint32_t domain;
        uint32_t event_id;
        uint32_t flags;
        const char* name;
    } Bof3HookEvent;

    /* Value and positional arguments passed across the ABI without heap ownership transfer. */
    typedef struct Bof3HookPayload
    {
        int64_t value;
        int64_t min_value;
        int64_t max_value;
        int64_t args[BOF3_HOOK_MAX_ARGS];
        uint8_t argc;
        uint8_t has_range;
        uint16_t reserved;
        const void* user_data;
        size_t user_size;
    } Bof3HookPayload;

    typedef Bof3HookResult (*Bof3HookCallbackFn)(const Bof3HookEvent* event,
                                                 Bof3HookPayload* payload, void* userdata);

    /* Consumer subscription record; ties within a priority band break by registration order. */
    typedef struct Bof3HookRegistration
    {
        uint32_t abi_version;
        uint32_t struct_size;
        const char* event_name;
        uint32_t primitive;
        uint32_t domain;
        int32_t priority;
        Bof3HookCallbackFn callback;
        void* userdata;
        uint64_t handle;
    } Bof3HookRegistration;

    typedef Bof3HookResult (*Bof3HookDispatchFn)(void* registry, const Bof3HookEvent* event,
                                                 Bof3HookPayload* payload);
    typedef uint64_t (*Bof3HookRegisterFn)(void* registry,
                                           const Bof3HookRegistration* registration);
    typedef int (*Bof3HookUnregisterFn)(void* registry, uint64_t handle);

    typedef struct Bof3HookRegistryApi
    {
        uint32_t abi_version;
        uint32_t struct_size;
        void* registry;
        Bof3HookRegisterFn register_hook;
        Bof3HookUnregisterFn unregister_hook;
        Bof3HookDispatchFn dispatch;
    } Bof3HookRegistryApi;

    /* ====================================================================== */
    /* Layer 2: Specific BOF3 Domain Hooks                                    */
    /* ====================================================================== */

    typedef enum Bof3HookDomain
    {
        BOF3_HOOK_DOMAIN_GENERIC = 0u,
        BOF3_HOOK_DOMAIN_BATTLE = 1u,
        BOF3_HOOK_DOMAIN_FIELD = 2u,
        BOF3_HOOK_DOMAIN_SHOP = 3u,
        BOF3_HOOK_DOMAIN_MENU = 4u,
        BOF3_HOOK_DOMAIN_DRAGON = 5u,
        BOF3_HOOK_DOMAIN_MASTER = 6u,
        BOF3_HOOK_DOMAIN_FISHING = 7u,
        BOF3_HOOK_DOMAIN_FAIRY = 8u,
        BOF3_HOOK_DOMAIN_AUDIO = 9u,
        BOF3_HOOK_DOMAIN_INPUT = 10u
    } Bof3HookDomain;

/* battle.* */
#define BOF3_HOOK_BATTLE_BEFORE "battle.before"
#define BOF3_HOOK_BATTLE_START "battle.start"
#define BOF3_HOOK_BATTLE_ROUND_START "battle.round_start"
#define BOF3_HOOK_BATTLE_ROUND_END "battle.round_end"
#define BOF3_HOOK_BATTLE_TURN_START "battle.turn_start"
#define BOF3_HOOK_BATTLE_TURN_END "battle.turn_end"
#define BOF3_HOOK_BATTLE_DAMAGE "battle.damage"
#define BOF3_HOOK_BATTLE_HIT_CHANCE "battle.hit_chance"
#define BOF3_HOOK_BATTLE_CRIT_CHANCE "battle.crit_chance"
#define BOF3_HOOK_BATTLE_ABILITY_USE "battle.ability_use"
#define BOF3_HOOK_BATTLE_FORM_CHANGE "battle.form_change"
#define BOF3_HOOK_BATTLE_ENEMY_SPAWN "battle.enemy_spawn"
#define BOF3_HOOK_BATTLE_ENEMIES_READY "battle.enemies_ready"
#define BOF3_HOOK_BATTLE_ENEMY_DEFEATED "battle.enemy_defeated"
#define BOF3_HOOK_BATTLE_ESCAPE_CHANCE "battle.escape_chance"
#define BOF3_HOOK_BATTLE_ESCAPE_RESULT "battle.escape_result"
#define BOF3_HOOK_BATTLE_DROP_CHANCE "battle.drop_chance"
#define BOF3_HOOK_BATTLE_STEAL_CHANCE "battle.steal_chance"
#define BOF3_HOOK_BATTLE_LEARN_CHANCE "battle.learn_chance"
#define BOF3_HOOK_BATTLE_STATUS "battle.status"
#define BOF3_HOOK_BATTLE_END "battle.end"

/* field.* */
#define BOF3_HOOK_FIELD_STEP "field.step"
#define BOF3_HOOK_FIELD_AREA_ENTER "field.area_enter"
#define BOF3_HOOK_FIELD_AREA_LEAVE "field.area_leave"
#define BOF3_HOOK_FIELD_WORLD_MAP_ENTER "field.world_map_enter"
#define BOF3_HOOK_FIELD_INTERACT "field.interact"
#define BOF3_HOOK_FIELD_CHEST_OPEN "field.chest_open"
#define BOF3_HOOK_FIELD_ENCOUNTER "field.encounter"
#define BOF3_HOOK_FIELD_WALK_SPEED "field.walk_speed"
#define BOF3_HOOK_FIELD_FLOOR_DAMAGE "field.floor_damage"
#define BOF3_HOOK_FIELD_DESERT_WATER "field.desert_water"

/* shop.* */
#define BOF3_HOOK_SHOP_OPEN "shop.open"
#define BOF3_HOOK_SHOP_PRICE_BUY "shop.price_buy"
#define BOF3_HOOK_SHOP_PRICE_SELL "shop.price_sell"
#define BOF3_HOOK_SHOP_EQUIP_BOUGHT "shop.equip_bought"

/* menu.* */
#define BOF3_HOOK_MENU_OPENED "menu.opened"
#define BOF3_HOOK_MENU_CLOSED "menu.closed"
#define BOF3_HOOK_MENU_CAN_CAMP "menu.can_camp"
#define BOF3_HOOK_MENU_SKILL_INK_FREE "menu.skill_ink_free"

/* dragon.* */
#define BOF3_HOOK_DRAGON_FORM "dragon.form"
#define BOF3_HOOK_DRAGON_AP_COST "dragon.ap_cost"
#define BOF3_HOOK_DRAGON_GENE_EQUIPPED "dragon.gene_equipped"
#define BOF3_HOOK_DRAGON_SHIFT "dragon.shift"

/* master.* */
#define BOF3_HOOK_MASTER_LEVELS "master.levels"
#define BOF3_HOOK_MASTER_TEACH_AGAIN "master.teach_again"

/* fishing.* */
#define BOF3_HOOK_FISHING_TENSION "fishing.tension"
#define BOF3_HOOK_FISHING_LURE_KEEP "fishing.lure_keep"
#define BOF3_HOOK_FISHING_CATCH "fishing.catch"
#define BOF3_HOOK_FISHING_TRADE "fishing.trade"

/* fairy.* */
#define BOF3_HOOK_FAIRY_TICK "fairy.tick"
#define BOF3_HOOK_FAIRY_ROOM_NEWS "fairy.room_news"

/* audio.* */
#define BOF3_HOOK_AUDIO_BGM_TRACK "audio.bgm_track"
#define BOF3_HOOK_AUDIO_PLAY_SE "audio.play_se"

/* input.* */
#define BOF3_HOOK_INPUT_STATE "input.state"
#define BOF3_HOOK_INPUT_RUMBLE "input.rumble"

    static inline int Bof3HookIsObserver(int32_t priority)
    {
        return priority >= BOF3_HOOK_PRIORITY_OBSERVER;
    }

    static inline int Bof3HookStrEq(const char* lhs, const char* rhs)
    {
        size_t i = 0u;
        if (lhs == NULL || rhs == NULL)
        {
            return 0;
        }
        while (lhs[i] != '\0' && rhs[i] != '\0')
        {
            if (lhs[i] != rhs[i])
            {
                return 0;
            }
            ++i;
        }
        return lhs[i] == rhs[i];
    }

    static inline int Bof3HookHasPrefix(const char* text, const char* prefix)
    {
        size_t i = 0u;
        if (text == NULL || prefix == NULL)
        {
            return 0;
        }
        while (prefix[i] != '\0')
        {
            if (text[i] != prefix[i])
            {
                return 0;
            }
            ++i;
        }
        return 1;
    }

    /* Resolves a Layer 2 domain alias to the canonical producer hook name. */
    static inline const char* Bof3HookToRuntimeName(const char* name)
    {
        static const struct
        {
            const char* alias;
            const char* canonical;
        } kAliases[] = {
            {BOF3_HOOK_DRAGON_FORM, "battle.dragon_form"},
            {BOF3_HOOK_DRAGON_AP_COST, "battle.dragon_ap_cost"},
            {BOF3_HOOK_DRAGON_GENE_EQUIPPED, "battle.gene_equipped"},
            {BOF3_HOOK_DRAGON_SHIFT, "battle.form_change"},
            {BOF3_HOOK_MASTER_LEVELS, "party.master_levels"},
            {BOF3_HOOK_MASTER_TEACH_AGAIN, "party.master_teach_again"},
            {BOF3_HOOK_FISHING_TENSION, "minigame.fishing_tension"},
            {BOF3_HOOK_FISHING_LURE_KEEP, "minigame.fishing_lure_keep"},
            {BOF3_HOOK_FISHING_CATCH, "minigame.fishing_catch"},
            {BOF3_HOOK_FISHING_TRADE, "minigame.fishing_trade"},
            {BOF3_HOOK_FAIRY_TICK, "minigame.fairy_tick"},
            {BOF3_HOOK_FAIRY_ROOM_NEWS, "minigame.fairy_room_news"},
            {BOF3_HOOK_INPUT_STATE, "input"},
        };

        size_t i = 0u;
        for (i = 0u; i < sizeof(kAliases) / sizeof(kAliases[0]); ++i)
        {
            if (Bof3HookStrEq(name, kAliases[i].alias))
            {
                return kAliases[i].canonical;
            }
        }
        return name;
    }

    /* Classifies a canonical hook name or Layer 2 alias into its owning domain. */
    static inline uint32_t Bof3HookDomainFromName(const char* name)
    {
        static const struct
        {
            const char* prefix;
            uint32_t domain;
        } kDomains[] = {
            {"dragon.", BOF3_HOOK_DOMAIN_DRAGON},
            {"battle.dragon_", BOF3_HOOK_DOMAIN_DRAGON},
            {"battle.gene_equipped", BOF3_HOOK_DOMAIN_DRAGON},
            {"battle.form_change", BOF3_HOOK_DOMAIN_DRAGON},
            {"battle.", BOF3_HOOK_DOMAIN_BATTLE},
            {"field.", BOF3_HOOK_DOMAIN_FIELD},
            {"shop.", BOF3_HOOK_DOMAIN_SHOP},
            {"menu.", BOF3_HOOK_DOMAIN_MENU},
            {"master.", BOF3_HOOK_DOMAIN_MASTER},
            {"party.master_", BOF3_HOOK_DOMAIN_MASTER},
            {"fishing.", BOF3_HOOK_DOMAIN_FISHING},
            {"minigame.fishing_", BOF3_HOOK_DOMAIN_FISHING},
            {"fairy.", BOF3_HOOK_DOMAIN_FAIRY},
            {"minigame.fairy_", BOF3_HOOK_DOMAIN_FAIRY},
            {"audio.", BOF3_HOOK_DOMAIN_AUDIO},
            {"input.", BOF3_HOOK_DOMAIN_INPUT},
        };

        size_t i = 0u;
        if (Bof3HookStrEq(name, "input"))
        {
            return BOF3_HOOK_DOMAIN_INPUT;
        }
        for (i = 0u; i < sizeof(kDomains) / sizeof(kDomains[0]); ++i)
        {
            if (Bof3HookHasPrefix(name, kDomains[i].prefix))
            {
                return kDomains[i].domain;
            }
        }
        return BOF3_HOOK_DOMAIN_GENERIC;
    }

    static inline uint32_t Bof3HookPrimitiveFromFlags(uint32_t flags)
    {
        if ((flags & BOF3_HOOK_FLAG_TABLE) != 0u)
        {
            return BOF3_HOOK_PRIMITIVE_TABLE;
        }
        if ((flags & BOF3_HOOK_FLAG_INTERCEPTOR) != 0u || (flags & BOF3_HOOK_FLAG_CANCELABLE) != 0u)
        {
            return BOF3_HOOK_PRIMITIVE_INTERCEPTOR;
        }
        if ((flags & BOF3_HOOK_FLAG_EVENT) != 0u)
        {
            return BOF3_HOOK_PRIMITIVE_EVENT;
        }
        return BOF3_HOOK_PRIMITIVE_ANY;
    }

    static inline Bof3HookEvent Bof3HookMakeEvent(const char* name, uint32_t event_id,
                                                  uint32_t flags)
    {
        Bof3HookEvent ev;
        ev.abi_version = BOF3_HOOK_ABI_VERSION;
        ev.primitive = Bof3HookPrimitiveFromFlags(flags);
        ev.domain = Bof3HookDomainFromName(name);
        ev.event_id = event_id;
        ev.flags = flags;
        ev.name = name;
        return ev;
    }

    static inline Bof3HookPayload Bof3HookMakePayload(int64_t value, uint8_t argc)
    {
        Bof3HookPayload payload;
        uint8_t i = 0u;
        payload.value = value;
        payload.min_value = INT64_MIN;
        payload.max_value = INT64_MAX;
        for (i = 0u; i < BOF3_HOOK_MAX_ARGS; ++i)
        {
            payload.args[i] = 0;
        }
        payload.argc = argc > BOF3_HOOK_MAX_ARGS ? (uint8_t)BOF3_HOOK_MAX_ARGS : argc;
        payload.has_range = 0u;
        payload.reserved = 0u;
        payload.user_data = NULL;
        payload.user_size = 0u;
        return payload;
    }

    static inline Bof3HookTableSurface Bof3HookMakeTableSurface(const char* name, uint32_t row_size,
                                                                uint32_t row_count, void* rows,
                                                                uint8_t read_only)
    {
        Bof3HookTableSurface surface;
        surface.abi_version = BOF3_HOOK_ABI_VERSION;
        surface.struct_size = (uint32_t)sizeof(Bof3HookTableSurface);
        surface.name = name;
        surface.row_size = row_size;
        surface.row_count = row_count;
        surface.rows = rows;
        surface.read_only = read_only;
        surface.reserved[0] = 0u;
        surface.reserved[1] = 0u;
        surface.reserved[2] = 0u;
        return surface;
    }

    static inline Bof3HookRegistration Bof3HookMakeRegistration(const char* event_name,
                                                                int32_t priority,
                                                                Bof3HookCallbackFn callback,
                                                                void* userdata)
    {
        Bof3HookRegistration reg;
        reg.abi_version = BOF3_HOOK_ABI_VERSION;
        reg.struct_size = (uint32_t)sizeof(Bof3HookRegistration);
        reg.event_name = event_name;
        reg.primitive = BOF3_HOOK_PRIMITIVE_ANY;
        reg.domain = Bof3HookDomainFromName(event_name);
        reg.priority = priority;
        reg.callback = callback;
        reg.userdata = userdata;
        reg.handle = BOF3_HOOK_INVALID_HANDLE;
        return reg;
    }

    /* NOLINTEND(modernize-use-using,modernize-use-nullptr,modernize-macro-to-enum,modernize-loop-convert,modernize-use-auto,modernize-use-default-member-init,readability-identifier-naming,readability-magic-numbers)
     */

#ifdef __cplusplus
}
#endif

#endif
