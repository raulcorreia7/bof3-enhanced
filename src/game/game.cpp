#include "game/data_tables.h"
#include "game/descriptor.h"
#include "game/disc_catalog.h"
#include "game/emi.h"
#include "game/field_assets.h"
#include "game/hooks.h"
#include "game/mod_dispatch.h"
#include "game/mod_hook_table.h"
#include "game/native_runtime.h"

#include "mod/mod_api_v1.h"
#ifdef PORT_TEXT_HOOKS
  #include "game/text/text_service.h"
#endif
#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/cdrom/cd.h"
#include "console/gpu/precision.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/kernel/vsync.h"
#include "console/psyq/precision.h"

#include "base/log.h"
#include "runtime/game.h"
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
    void (*Bof3BootDrawSyncCallback())();
    std::int32_t (*Bof3BootExceptionHandler())();
    void (*Bof3XaSyncCallback())(unsigned char, unsigned char*);
    void NativeTextSource(std::uint32_t* file, std::uint32_t* entry);
    void SYS_Main(void);
    const void* Bof3WorldEnd(const void* root, FieldEnvironment* environment);
    void Bof3MenuClip(const void* root, const void** begin, const void** end);
    void RecordSurface(const void*, const PreciseVertex*);
    const PreciseVertex* LookupSurface(const void*);
    bool Bof3RaisedSurface(std::uint64_t name);
    std::size_t Bof3CaptureOwners(std::uint8_t* out);
    void Bof3RestoreOwners(const std::uint8_t* data, std::size_t bytes);
    std::uint64_t Bof3SpriteStepKey(const void* packet, bool* mirror);
    std::uint16_t Bof3ItemIconKey(const void* packet);
    std::uint64_t Bof3FieldOwner(const void* packet, const std::int16_t** anchor);
#ifdef ENHANCED_RETROACHIEVEMENTS
    std::uint16_t Bof3ObservedArea(void);
#endif
    int Bof3NativeHasResumeSites(void);
    std::int32_t Bof3ResumeGameLoop(void);
    int Bof3OpenCardSave(void);
    int Bof3CardSaveReadiness(void);
    int Bof3IsTitleLoad(std::uint8_t site);
    void Bof3BattleHealth(std::uint32_t* current, std::uint32_t* maximum);
}

// NOLINTEND(readability-identifier-naming)

namespace game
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
    psx::RegisterAllowedDrawSyncCallback(Bof3BootDrawSyncCallback());
    psx::EventKernel::RegisterAllowedEventHandler(Bof3BootExceptionHandler());
    psx::CdDrive::RegisterAllowedCallback(&CD_OnReady);
    psx::CdDrive::RegisterAllowedCallback(
        reinterpret_cast<psx::CdDrive::CallbackFn>(reinterpret_cast<void (*)()>(&CD_OnSync)));
    psx::CdDrive::RegisterAllowedCallback(Bof3XaSyncCallback());
}

game::EmiLoaderBindings BuildEmiBindings() noexcept
{
    return game::EmiLoaderBindings{
        .exe_image_name = "exe/slus_004_22",
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = kDiscCatalog.size(),
        .step = NativeEmiStepPtr(),
#ifdef PORT_TEXT_HOOKS
        .on_transfer =
            [](std::uint32_t base, std::uint32_t size)
        {
            std::uint32_t file = 0;
            std::uint32_t entry = 0;
            NativeTextSource(&file, &entry);
            TextTransfer(base, size, file, entry);
        },
#endif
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
    SetHookTableBase("area_loads", table);
    return true;
}

bool OnBoot(psx::IDiscSource& disc, machine::OverlayRegistry& overlays)
{
    if (!psx::TryBindDefaultArenas(s_psx_arenas, s_psx_scratchpad) ||
        !psx::ActiveArenas()->TryReset())
    {
        return false;
    }
    ClearAllHookFixes();
    ClearAllHookFeatures();
    ClearAllHookFuncs();
    ClearAllUnblockHooks();
    game::ReapplyModHost();
    s_psx_scratchpad.fill(0U);
    psx::ResetGuestRam();
    psx::ClearResidentRegions();
    RegisterBootCallbacks();
    for (const machine::StateRegion& region : NativeStateRegions())
    {
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(region.ResolvedPtr()),
                                    region.ResolvedSize());
    }
    NativeResetAll();
    for (const ModTable& table : game::kModTables)
    {
        if (table.apply == MOD_APPLY_BOOT)
        {
            DataTables_Apply(game::InstalledModHost(), DataTables_Find(table.row));
        }
    }
    psx::SetOrderingTableClip(&Bof3MenuClip);
    psx::SetOrderingTableWorldEnd(&Bof3WorldEnd);
    psx::SetProjectionHooks({&RecordSurface, &LookupSurface});
    const psx::SceneOwnerHooks owners{
        .raised = &Bof3RaisedSurface,
        .capture = &Bof3CaptureOwners,
        .restore = &Bof3RestoreOwners,
        .item_key = &Bof3ItemIconKey,
        .sprite_key = &Bof3SpriteStepKey,
    };
    psx::SetPrimitiveOwner(&Bof3FieldOwner, owners);
    overlays.SetSlotHooks(NativeSlotHooks());
    return game::InstallEmiLoader(overlays, disc, BuildEmiBindings()) && InstallFieldAssets(disc);
}

void RunMain()
{
    SYS_Main();
}

} // namespace

machine::CardSaveReadiness ReadCardSaveReadiness()
{
    const auto sites = psx::CurrentResumeSites();
    if (!sites || !psx::IsGameLoopSites(*sites))
    {
        return machine::CardSaveReadiness::Unavailable;
    }
    return static_cast<machine::CardSaveReadiness>(Bof3CardSaveReadiness());
}

bool OpenCardSave()
{
    const auto sites = psx::CurrentResumeSites();
    return sites && psx::IsGameLoopSites(*sites) && Bof3OpenCardSave() != 0;
}

const machine::Game& GameDescriptor()
{
    // NOLINTNEXTLINE(readability-identifier-naming)
    static const machine::Game kGame{
        .title = "Breath of Fire III",
        .short_name = "BOF III",
        .serial = kSerial,
        .region = "USA",
        .boot_exe = "SLUS_004.22",
        .catalog = {kSerial, kDiscCatalog},
        .config_name = "bof3",
        .is_pal = false,
        .has_resume_sites = Bof3NativeHasResumeSites() != 0,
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
        .resume_game_loop = &Bof3ResumeGameLoop,
        .open_card_save = &OpenCardSave,
        .card_save_readiness = &ReadCardSaveReadiness,

#ifdef ENHANCED_RETROACHIEVEMENTS
        .read_area = &Bof3ObservedArea,
#endif
        .set_item_rollback_fix = &SetItemRollbackFix,
        .loading_title =
            []()
        {
            const auto sites = psx::CurrentResumeSites();
            return sites && std::ranges::any_of(*sites, Bof3IsTitleLoad);
        },
        .read_battle_health =
            []()
        {
            machine::BattleHealth health;
            Bof3BattleHealth(&health.current, &health.maximum);
            return health;
        },
        .set_vanilla_mode = &SetVanillaMode,
        .native_hooks = &NativeHookBindings(),
    };
    return kGame;
}

} // namespace game
