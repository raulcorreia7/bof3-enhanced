#ifndef GAME_MOD_API_V1_H
#define GAME_MOD_API_V1_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define MOD_HOST_VERSION 1u
#define MOD_API_VERSION 1u
#define MOD_HOOK_MAX_ARGS 8
#define MOD_HOOK_NO_ARG 0xFFu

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
        uint32_t version;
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

    typedef struct ModApiV1
    {
        uint32_t version;
        uint32_t size;
    } ModApiV1;

#ifdef __cplusplus
}
#endif

#endif
