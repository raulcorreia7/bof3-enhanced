#ifndef GAME_PORT_H
#define GAME_PORT_H

#include <_abi.h>
#include <_backend.h>
#include <stdint.h>

#ifndef OT_TYPE
  #define OT_TYPE psyq_ot_tag_t
#endif
#ifndef O_TAG
  #define O_TAG psyq_ot_tag_t
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    /* Address translation between PS1 guest addresses and host pointers. */
    void* psx_host_ptr(uint32_t address);
    uint32_t psx_guest_addr(const void* host);
    uint64_t psx_ot_encode_addr(uintptr_t addr);
    void* psx_ot_decode_addr(uint64_t addr);
#define PSX_ADDR(address) psx_host_ptr((uint32_t)(address))
#define PSX_GUEST_ADDR(host) psx_guest_addr((const void*)(host))
#define PSYQ_OT_ENCODE_ADDR(addr) psx_ot_encode_addr((uintptr_t)(addr))
#define PSYQ_OT_DECODE_ADDR(addr) psx_ot_decode_addr((uint64_t)(addr))

    /* Frame, movie, resume, and viewport lifecycle seams. */
    int Port_PlayLogoMovie(void);
    void Port_OnFrameBoundary(void);
    void Port_SetResumeSite(uint8_t site);
    int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
    void Port_OnEmiNextEntry(uint32_t emi_slot, uint8_t entry_slot, uint16_t type,
                             uint32_t load_arg, uint32_t first_word, uint32_t size);
    int Port_FastEmiArchiveLoad(uint32_t emi_id);
    void Port_RunAreaSetupRecords(uint8_t* cursor);
    void Port_UIPanelUpdateBegin(void);
    void Port_UIPanelUpdateEnd(void);
    uint8_t* Port_HookItemRecord(int32_t category, int32_t item_id, uint8_t* record);
    void Port_HookTextDrawBegin(int16_t x, int16_t y, const uint8_t* text);
    int Port_ViewportLeft(void);
    int Port_ViewportRight(void);
    int Port_RingInset(int inset);
    int Port_WorldMapCloudDepth(int otz, int cue);
    void Port_FixedEnemyCard(int32_t* x, int32_t* y);
    int Port_WrapPartyPanel(int16_t* x, int16_t* y, int16_t* last_x, int16_t* last_y);
#define HOOK_LOGO_MOVIE() Port_PlayLogoMovie()
#define HOOK_FRAME_BOUNDARY() Port_OnFrameBoundary()
#define HOOK_RESUME_SITE(site) Port_SetResumeSite((uint8_t)(site))

    /* Mod value, event, toggle, function, table-base, cap, overlay, and opcode seams. */
    int64_t Port_HookValue(int id, int64_t value, ...);
    int Port_HookEvent(int id, ...);
    int Port_HookFix(int id);
    int Port_HookFeature(int id);
    int Port_HookFuncCall(int id, int32_t* out_ret, ...);
    typedef void (*PortOverlayFn)(void);
    void* Port_HookTableBase(const char* name, const volatile void* default_base);
    uint32_t Port_HookTableCount(const char* name, uint32_t default_count);
    int64_t Port_HookCap(const char* name, int64_t default_val);
    PortOverlayFn Port_HookOverlayDispatch(int overlay_id, PortOverlayFn fn);
    int Port_HookScriptOpcode(void* ctx, int op);
#define HOOK_VALUE(id, ...) Port_HookValue((int)(id), __VA_ARGS__)
#define HOOK_EVENT(...) Port_HookEvent(__VA_ARGS__)
#define HOOK_FIX(id) Port_HookFix((int)(id))
#define HOOK_FEATURE(id) Port_HookFeature((int)(id))
#define HOOK_FUNC_CALL(id, ...) Port_HookFuncCall((int)(id), __VA_ARGS__)
#define HOOK_TABLE_BASE(name, default_base) Port_HookTableBase(#name, (default_base))
#define HOOK_TABLE_COUNT(name, default_count) Port_HookTableCount(#name, (uint32_t)(default_count))
    typedef void (*PortBattleInitEnemyFn)(uint8_t enemy_slot, uint16_t enemy_index, int32_t x,
                                          int32_t y);
    void Port_BattlePollSpawn(PortBattleInitEnemyFn spawn_enemy, uint8_t* enemy_count,
                              uint8_t* living_count, uint32_t max_slots);
#define HOOK_CAP(name, default_val) Port_HookCap(#name, (int64_t)(default_val))
#define HOOK_CAP_WIDE(name, default_val) Port_HookCap(#name, (int64_t)(default_val))
#define HOOK_BATTLE_POLL_SPAWN(spawn_enemy, enemy_count, living_count, max_slots)                  \
    Port_BattlePollSpawn((PortBattleInitEnemyFn)(spawn_enemy), (uint8_t*)(enemy_count),            \
                         (uint8_t*)(living_count), (uint32_t)(max_slots))
#define HOOK_OVERLAY_DISPATCH(overlay_id, fn)                                                      \
    Port_HookOverlayDispatch((int)(overlay_id), (PortOverlayFn)(fn))
#define HOOK_SCRIPT_OPCODE(ctx, op) Port_HookScriptOpcode((void*)(ctx), (int)(op))
#define HOOK_EMI_LOAD_ENTRY(load_arg, first_word, sz)                                              \
    Port_ActivateOverlay((uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(sz))
#define HOOK_EMI_NEXT_ENTRY(emi_slot, entry_slot, type, load_arg, first_word, size)                \
    Port_OnEmiNextEntry((uint32_t)(emi_slot), (uint8_t)(entry_slot), (uint16_t)(type),             \
                        (uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(size))
#define HOOK_EMI_ARCHIVE_LOAD(emi_id) Port_FastEmiArchiveLoad((uint32_t)(emi_id))
#define HOOK_AREA_SETUP_RECORDS(cursor) Port_RunAreaSetupRecords((uint8_t*)(cursor))
#define HOOK_UI_PANEL_UPDATE_BEGIN() Port_UIPanelUpdateBegin()
#define HOOK_UI_PANEL_UPDATE_END() Port_UIPanelUpdateEnd()
#define HOOK_ITEM_RECORD(category, item_id, expr)                                                  \
    Port_HookItemRecord((int32_t)(category), (int32_t)(item_id), (uint8_t*)(expr))
#define HOOK_TEXT_DRAW_BEGIN(x, y, text)                                                           \
    Port_HookTextDrawBegin((int16_t)(x), (int16_t)(y), (const uint8_t*)(text))
#ifdef BOF3_PORT
    struct UvRect;
    void Port_HookTextOcclude(int x, int y, int width, int height, uint8_t flags);
    void Port_HookTextSprite(int16_t x, int16_t y, uint8_t id, uint8_t flags,
                             const struct UvRect* tile);
    void Port_HookTextWindowTile(const void* sprite, const void* window);
  #define HOOK_TEXT_OCCLUDE Port_HookTextOcclude
  #define HOOK_TEXT_SPRITE(x, y, id, flags, tile)                                                  \
      Port_HookTextSprite((x), (y), (id), (flags), (tile))
  #define HOOK_TEXT_WINDOW_TILE(sprite, window) Port_HookTextWindowTile((sprite), (window))
#endif
    void Port_BeginFieldDecal(const void* cell, unsigned scroll, unsigned drift);
    void Port_BeginFieldModel(const void* owner);
    void Port_BeginFieldSprite(const void* actor);
    void Port_EndFieldDraw(void);
#if defined(DECOMP_FEATURE_WIDESCREEN) && DECOMP_FEATURE_WIDESCREEN
  #include "field/field_camera.h"
  #define HOOK_FIELD_CAMERA(tick, id, mode, cam, dx, dy, dz)                                       \
      Port_OnFieldCamera((Bof3FieldCamera){(tick), (id), (mode), (cam).x, (cam).y, (cam).height,   \
                                           (cam).angle.vx, (cam).angle.vy, (cam).angle.vz, (dx),   \
                                           (dy), (dz)})
  #define HOOK_FIELD_CAMERA_RESET() Port_ResetFieldCamera()
    void Port_OnPanorama(void);
  #define HOOK_BEGIN_FIELD_SPRITE(actor) Port_BeginFieldSprite(actor)
  #define HOOK_BEGIN_FIELD_MODEL(owner) Port_BeginFieldModel(owner)
  #define HOOK_BEGIN_FIELD_DECAL(quad, scroll, drift)                                              \
      Port_BeginFieldDecal((quad), (unsigned)(scroll), (unsigned)(drift))
  #define HOOK_END_FIELD_DRAW() Port_EndFieldDraw()
  #define HOOK_VIEWPORT_PANORAMA() Port_OnPanorama()
  #define HOOK_VIEWPORT_ENEMY_CARD(x, y) Port_FixedEnemyCard(x, y)
  #define HOOK_VIEWPORT_PARTY_WRAP(x, y, last_x, last_y) Port_WrapPartyPanel(x, y, last_x, last_y)
  #define HOOK_VIEWPORT_LEFT() Port_ViewportLeft()
  #define HOOK_VIEWPORT_RIGHT() Port_ViewportRight()
  #define VIEWPORT_RING_INSET(inset) Port_RingInset(inset)
  #define VIEWPORT_WORLDMAP_CLOUD_DEPTH(otz, cue) Port_WorldMapCloudDepth((otz), (cue))
#endif

#include <platform/mem.h>

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

    void PS1_EnterCriticalSection(void);
    void PS1_ExitCriticalSection(void);
#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection

    PSYQ_DECLARE_FILE_IO_FUNCS();
#ifndef __cplusplus
  #undef open
  #undef close
  #undef read
  #undef write
  #undef lseek
  #define open PsxBackend_Open
  #define close PsxBackend_Close
  #define read PsxBackend_Read
  #define write PsxBackend_Write
  #define lseek PsxBackend_Lseek
#endif

#ifdef __cplusplus
}
#endif

#endif
