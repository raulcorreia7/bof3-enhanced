#ifndef GAME_MOD_API_H
#define GAME_MOD_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define MOD_ABI_MAGIC 0x4D4F4441u
#define MOD_HOST_VERSION 1u
#define MOD_HOST_MIN_ABI_VERSION 1u
#define MOD_API_VERSION 1u
#define MOD_API_MIN_ABI_VERSION 1u
#define MOD_HOOK_MAX_ARGS 8
#define MOD_HOOK_NO_ARG 0xFFu

    enum ModEdition
    {
        MOD_EDITION_UNKNOWN = 0u,
        MOD_EDITION_ENHANCED = 1u,
        MOD_EDITION_CLASSIC = 2u
    };

    enum ModStatus
    {
        MOD_STATUS_OK = 0,
        MOD_STATUS_NULL_ARGUMENT = 1,
        MOD_STATUS_MAGIC_MISMATCH = 2,
        MOD_STATUS_ABI_MISMATCH = 3,
        MOD_STATUS_EDITION_MISMATCH = 4,
        MOD_STATUS_SIZE_MISMATCH = 5
    };

    enum ModArgType
    {
        MOD_ARG_INT,
        MOD_ARG_BOOL,
        MOD_ARG_SOURCE,
        MOD_ARG_STAT,
        MOD_ARG_BATTLER,
        MOD_ARG_CHARACTER,
        MOD_ARG_CATEGORY,
        MOD_ARG_ITEM,
        MOD_ARG_ABILITY,
        MOD_ARG_ELEMENT,
        MOD_ARG_ENEMY_TYPE,
        MOD_ARG_MASTER,
        MOD_ARG_AREA,
        MOD_ARG_FLAG,
        MOD_ARG_FLAGS,
        MOD_ARG_OPCODE,
        MOD_ARG_TRACK
    };

    enum ModHookKind
    {
        MOD_HOOK_VALUE,
        MOD_HOOK_EVENT,
        MOD_HOOK_FIX,
        MOD_HOOK_FEATURE,
        MOD_HOOK_FUNC
    };

    enum ModHookTier
    {
        MOD_TIER_STABLE,
        MOD_TIER_EXPERIMENTAL,
        MOD_TIER_INTERNAL
    };

    typedef struct ModHook
    {
        const char* api;
        const char* arg_names[MOD_HOOK_MAX_ARGS];
        int64_t range_min;
        int64_t range_max;
        uint16_t id;
        uint16_t since;
        uint8_t kind;
        uint8_t tier;
        uint8_t cancel;
        uint8_t has_range;
        uint8_t argc;
        uint8_t range_max_arg;
        uint8_t arg_types[MOD_HOOK_MAX_ARGS];
    } ModHook;

    enum ModApply
    {
        MOD_APPLY_BOOT,
        MOD_APPLY_AREA_LOAD
    };

    typedef struct ModTable
    {
        const char* api;
        const char* symbol;
        uint16_t row;
        uint8_t apply;
    } ModTable;

    typedef struct ModRowOverride
    {
        const void* bytes;
        uint16_t index;
        uint16_t size;
    } ModRowOverride;

    typedef void (*ModOverlayFn)(void);

    typedef struct ModHost
    {
        uint32_t magic;
        uint32_t version;
        uint32_t min_abi_version;
        uint32_t edition;
        uint32_t size;
        void* context;
        int64_t (*filter)(void* context, const ModHook* hook, int64_t value, const int64_t* args,
                          int64_t min, int64_t max);
        int (*notify)(void* context, const ModHook* hook, const int64_t* args);
        void (*reject)(void* context, const ModHook* hook, int64_t result);
        uint32_t (*rows)(void* context, uint16_t row, const ModRowOverride** out);
        void (*reject_rows)(void* context, uint16_t row);
        int (*func_call)(void* context, const ModHook* hook, int32_t* out_ret, const int64_t* args);
        int (*toggle)(void* context, const ModHook* hook);
        void* (*table_base)(void* context, const char* name, const volatile void* default_base);
        int64_t (*cap)(void* context, const char* name, int64_t default_val);
        ModOverlayFn (*overlay_dispatch)(void* context, int overlay_id, ModOverlayFn fn);
        int (*script_opcode)(void* context, void* ctx, int op);
        int (*emi_load_entry)(void* context, uint32_t load_arg, uint32_t first_word,
                              uint32_t bytes_left);
    } ModHost;

    typedef struct ModApi
    {
        uint32_t magic;
        uint32_t version;
        uint32_t min_abi_version;
        uint32_t edition;
        uint32_t size;
    } ModApi;

    static inline enum ModStatus ModAbiHeaderValidate(uint32_t magic, uint32_t version,
                                                      uint32_t min_abi_version,
                                                      uint32_t expected_version,
                                                      uint32_t expected_min_abi_version,
                                                      uint32_t edition, uint32_t expected_edition,
                                                      uint32_t size, uint32_t min_size)
    {
        if (magic != MOD_ABI_MAGIC)
        {
            return MOD_STATUS_MAGIC_MISMATCH;
        }
        if (version != expected_version || min_abi_version < expected_min_abi_version ||
            min_abi_version > version)
        {
            return MOD_STATUS_ABI_MISMATCH;
        }
        if ((edition != MOD_EDITION_ENHANCED && edition != MOD_EDITION_CLASSIC) ||
            (expected_edition != MOD_EDITION_UNKNOWN && edition != expected_edition))
        {
            return MOD_STATUS_EDITION_MISMATCH;
        }
        if (size < min_size)
        {
            return MOD_STATUS_SIZE_MISMATCH;
        }
        return MOD_STATUS_OK;
    }

    static inline enum ModStatus ModHostValidate(const ModHost* host, uint32_t expected_edition)
    {
        if (!host)
        {
            return MOD_STATUS_NULL_ARGUMENT;
        }
        return ModAbiHeaderValidate(host->magic, host->version, host->min_abi_version,
                                    MOD_HOST_VERSION, MOD_HOST_MIN_ABI_VERSION, host->edition,
                                    expected_edition, host->size, (uint32_t)sizeof(ModHost));
    }

    static inline enum ModStatus ModApiValidate(const ModApi* api, uint32_t expected_edition)
    {
        if (!api)
        {
            return MOD_STATUS_NULL_ARGUMENT;
        }
        return ModAbiHeaderValidate(api->magic, api->version, api->min_abi_version, MOD_API_VERSION,
                                    MOD_API_MIN_ABI_VERSION, api->edition, expected_edition,
                                    api->size, (uint32_t)sizeof(ModApi));
    }

#ifdef __cplusplus
}
#endif

#endif
