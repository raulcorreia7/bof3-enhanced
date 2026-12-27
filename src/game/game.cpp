#include "runtime/game.h"

#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/gpu/precision.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/kernel/vsync.h"
#include "console/psyq/precision.h"
#include "game/descriptor.h"
#include "game/disc_catalog.h"
#include "game/emi.h"
#include "game/field/field_assets.h"
#include "game/field/world_state.h"
#include "game/hooks.h"
#include "game/mod_hook_table.h"
#include "game/mods/data_tables.h"
#include "game/mods/mod_dispatch.h"
#include "game/native_runtime.h"
#include "game/text/text_service.h"

#include "base/log/log.h"
#include "mod/mod_api.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const std::uint32_t g_EmiSlotLbas[];
    void CD_OnReady(unsigned char status, unsigned char* result);
    void CD_OnSync(int status, unsigned char* result);
    void (*BootDrawSyncCallback())();
    std::int32_t (*BootExceptionHandler())();
    void (*XaSyncCallback())(unsigned char, unsigned char*);
    void NativeTextSource(std::uint32_t* file, std::uint32_t* entry);
    void SYS_Main(void);
    const void* WorldEnd(const void* root, FieldEnvironment* environment);
    bool QueryOrderingTableBuckets(const void* root, psx::OrderingTableBuckets* out);
    void MenuClip(const void* root, const void** begin, const void** end);
    void RecordSurface(const void*, const PreciseVertex*);
    const PreciseVertex* LookupSurface(const void*);
    bool RaisedSurface(std::uint64_t name);
    std::uint8_t BattleCombatantRole(std::uint64_t name);
    std::size_t CaptureOwners(std::uint8_t* out);
    void RestoreOwners(const std::uint8_t* data, std::size_t bytes);
    std::uint64_t SpriteStepPacketKey(const void* packet, bool* mirror);
    std::uint16_t ItemIconPacketKey(const void* packet);
    std::uint64_t FieldOwnerLookup(const void* packet, const std::int16_t** anchor);
    void SpriteSubpixelOffset(const void* packet, float* out_x, float* out_y);
    void SpriteWorldPosition(const void* packet, float* out_x, float* out_y, float* out_z,
                             bool* out_valid);
    std::uint16_t ObservedArea(void);
    int NativeIsLoadingTransition(void);
    int NativeReadScenePhase(void);
    int NativeHasResumeSites(void);
    std::int32_t ResumeGameLoop(void);
    int OpenCardSaveNative(void);
    int NativeCardSaveReadiness(void);
    int IsTitleLoad(std::uint8_t site);
    void BattleHealthRead(std::uint32_t* current, std::uint32_t* maximum);
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
namespace
{
constexpr std::string_view kSerial = "SLUS-00422";
constexpr std::uint32_t kLogoMovieSectors = 1155;
// ScratchPad grows to 0x408 bytes on 64-bit hosts; keep 64 bytes of slack past the 1 KiB PS1 size.
constexpr std::size_t kScratchpadHostSlack = 64U;
constexpr std::size_t kScratchpadBackingBytes = psx::kArenaScratchpadBytes + kScratchpadHostSlack;

alignas(psx::kArenaAlign) std::array<std::uint8_t, psx::kArenaTotalBytes> s_psx_arenas{};
alignas(psx::kArenaAlign) std::array<std::uint8_t, kScratchpadBackingBytes> s_psx_scratchpad{};

void RegisterBootCallbacks()
{
    psx::RegisterAllowedDrawSyncCallback(BootDrawSyncCallback());
    psx::EventKernel::RegisterAllowedEventHandler(BootExceptionHandler());
    psx::CdDrive::RegisterAllowedCallback(&CD_OnReady);
    psx::CdDrive::RegisterAllowedCallback(
        reinterpret_cast<psx::CdDrive::CallbackFn>(reinterpret_cast<void (*)()>(&CD_OnSync)));
    psx::CdDrive::RegisterAllowedCallback(XaSyncCallback());
}

bof3::EmiLoaderBindings BuildEmiBindings() noexcept
{
    return bof3::EmiLoaderBindings{
        .exe_image_name = "exe/slus_004_22",
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = kDiscCatalog.size(),
        .step = NativeEmiStepPtr(),
        .on_transfer =
            [](std::uint32_t base, std::uint32_t size)
        {
            std::uint32_t file = 0;
            std::uint32_t entry = 0;
            NativeTextSource(&file, &entry);
            TextTransfer(base, size, file, entry);
        },
    };
}

bool InstallFieldAssets(psx::IDiscSource& disc)
{
    const auto assets = disc.NativeAssets();
    if (assets.empty())
    {
        return true;
    }
    void* table = BuildFieldTable(assets);
    if (!table)
    {
        core::Log::Error("game", "field data does not match the native area tables");
        return false;
    }
    HookSystem::TableBases::Set("area_loads", table);
    return true;
}

bool OnBoot(psx::IDiscSource& disc, runtime::OverlayRegistry& overlays)
{
    if (!psx::TryBindDefaultArenas(s_psx_arenas, s_psx_scratchpad) ||
        !psx::ActiveArenas()->TryReset())
    {
        return false;
    }
    HookSystem::ClearToggles(HookToggleDomain::Fix);
    HookSystem::ClearToggles(HookToggleDomain::Feature);
    HookSystem::ClearFuncs();
    HookSystem::ResetAll();
    bof3::ReapplyModHost();
    s_psx_scratchpad.fill(0U);
    psx::ResetGuestRam();
    psx::ClearResidentRegions();
    RegisterBootCallbacks();
    for (const runtime::StateRegion& region : NativeStateRegions())
    {
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(region.ResolvedPtr()),
                                    region.ResolvedSize());
    }
    NativeResetAll();
    for (const ModTable& table : bof3::kModTables)
    {
        if (table.apply == MOD_APPLY_BOOT)
        {
            DataTables_Apply(bof3::InstalledModHost(), DataTables_Find(table.row));
        }
    }
    psx::SetOrderingTableClip(&MenuClip);
    psx::SetOrderingTableWorldEnd(&WorldEnd);
    psx::SetOrderingTableBuckets(&QueryOrderingTableBuckets);
    psx::SetProjectionHooks({&RecordSurface, &LookupSurface});
    const psx::SceneOwnerHooks owners{
        .raised = &RaisedSurface,
        .battle_role = &BattleCombatantRole,
        .capture = &CaptureOwners,
        .restore = &RestoreOwners,
        .item_key = &ItemIconPacketKey,
        .sprite_key = &SpriteStepPacketKey,
        .sprite_subpixel = &SpriteSubpixelOffset,
        .sprite_world_pos = &SpriteWorldPosition,
    };
    psx::SetPrimitiveOwner(&FieldOwnerLookup, owners);
    overlays.SetSlotHooks(NativeSlotHooks());
    return bof3::InstallEmiLoader(overlays, disc, BuildEmiBindings()) && InstallFieldAssets(disc);
}

void RunMain()
{
    SYS_Main();
}

} // namespace

runtime::CardSaveReadiness ReadCardSaveReadiness()
{
    const auto sites = psx::CurrentResumeSites();
    if (!sites || !psx::IsGameLoopSites(*sites))
    {
        return runtime::CardSaveReadiness::Unavailable;
    }
    return static_cast<runtime::CardSaveReadiness>(NativeCardSaveReadiness());
}

bool OpenCardSave()
{
    const auto sites = psx::CurrentResumeSites();
    return sites && psx::IsGameLoopSites(*sites) && OpenCardSaveNative() != 0;
}

void SetItemRollbackFix(bool enabled) noexcept
{
    HookSystem::SetToggle(HookToggleDomain::Fix, HookToggleLayer::User, kHookFixItemRollback,
                          enabled);
}

bool IsLoadingTitle()
{
    const auto sites = psx::CurrentResumeSites();
    return sites && std::ranges::any_of(*sites, IsTitleLoad);
}

bool IsLoadingTransition()
{
    return NativeIsLoadingTransition() != 0;
}

runtime::BattleHealth ReadBattleHealth()
{
    runtime::BattleHealth health;
    BattleHealthRead(&health.current, &health.maximum);
    return health;
}

runtime::SceneState ReadSceneState()
{
    const WorldState world = ReadWorld();
    return {
        .scenario_id = world.scenario_id,
        .has_position = world.has_position != 0,
        .has_battle = world.has_battle != 0,
        .phase = static_cast<runtime::ScenePhase>(NativeReadScenePhase()),
    };
}

const runtime::Game& GameDescriptor()
{
    // NOLINTNEXTLINE(readability-identifier-naming)
    static const runtime::Game kGame{
        .title = "Breath of Fire III",
        .short_name = "BOF III",
        .serial = kSerial,
        .region = "USA",
        .boot_exe = "SLUS_004.22",
        .catalog = {kSerial, kDiscCatalog},
        .config_name = "bof3",
        .is_pal = false,
        .has_resume_sites = NativeHasResumeSites() != 0,
        .logo_exe_path = "LOGO/LOGO.EXE",
        .logo_movie_path = "LOGO/CAPCOM30.STR",
        .logo_movie_sectors = kLogoMovieSectors,
        .battle_image_prefix = "emi/battle/",
        .boss_image_prefix = "emi/boss/",
        .area_image_prefix = "emi/world",
        .overlays = NativeProgramImages(),
        .resident_state = NativeStateRegions(),
        .resident_pointers = NativePointerSpans(),
        .on_boot = &OnBoot,
        .main = &RunMain,
        .resume_game_loop = &ResumeGameLoop,
        .open_card_save = &OpenCardSave,
        .card_save_readiness = &ReadCardSaveReadiness,
        .read_area = &ObservedArea,
        .set_item_rollback_fix = &SetItemRollbackFix,
        .loading_title = &IsLoadingTitle,
        .is_loading_transition = &IsLoadingTransition,
        .read_battle_health = &ReadBattleHealth,
        .read_scene_state = &ReadSceneState,
        .set_vanilla_mode = &HookSystem::SetVanillaMode,
        .native_hooks = &HookSystem::NativeBindings(),
    };
    return kGame;
}

} // namespace bof3
