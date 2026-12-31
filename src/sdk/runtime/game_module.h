#pragma once

#include "compat/psx/gpu/aura_abi.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/module_abi.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

// ABI contract: the engine executable and its game module (game.so / game.dylib / game.dll) cross
// the DSO boundary strictly through flat C/POD structs and caller-owned buffer callbacks gated by
// struct_size, abi_version, and min/max engine ABI compatibility ranges so independent game-module
// hotfixes ship without matched-CRT or engine lockstep.
namespace psx
{
class IDiscSource;
struct FieldCameraSnapshot;
}

namespace runtime
{

inline constexpr std::uint32_t kGameModuleMagic = 0x474D4F44U;
inline constexpr std::uint32_t kGameModuleABIVersion = 5U;
inline constexpr std::uint32_t kGameModuleMinABIVersion = 5U;
inline constexpr const char* kGameModuleEntrySymbol = "EngineGameModuleInit";
inline constexpr std::string_view kDefaultGameModuleStem = "game";

enum class GameModuleEdition : std::uint32_t
{
    kUnknown = 0U,
    kEnhanced = 1U,
    kClassic = 2U,
};

[[nodiscard]] constexpr std::string_view GameModuleEditionName(GameModuleEdition edition) noexcept
{
    switch (edition)
    {
    case GameModuleEdition::kEnhanced:
        return "enhanced";
    case GameModuleEdition::kClassic:
        return "classic";
    case GameModuleEdition::kUnknown:
        break;
    }
    return "unknown";
}

using GameModuleErrorCode = ModuleErrorCode;
using GameModuleError = ModuleError;

[[nodiscard]] constexpr std::string_view GameModuleErrorCodeName(GameModuleErrorCode code) noexcept
{
    return ModuleErrorCodeName(code);
}

struct FieldCameraHost
{
    void (*reset_field_motion)() = nullptr;
    void (*mark_widescreen_world)(std::uint64_t tick) = nullptr;
    bool (*motion_interpolation_enabled)() = nullptr;
    void (*queue_field_motion)(std::uint64_t tick, bool has_pair,
                               const psx::FieldCameraSnapshot* camera) = nullptr;
};

struct GameModuleHost
{
    std::uint32_t magic = kGameModuleMagic;
    std::uint32_t abi_version = kGameModuleABIVersion;
    std::uint32_t min_abi_version = kGameModuleMinABIVersion;
    GameModuleEdition edition = GameModuleEdition::kUnknown;
    std::size_t struct_size = sizeof(GameModuleHost);
    std::size_t game_struct_size = sizeof(Game);
    FieldCameraHost field_camera{};
    void* aura_host = nullptr;
    EngineSubmitAuras submit_auras = nullptr;
    EngineAuraControls aura_controls = nullptr;
};

/// Pure C/POD text exporter callback; report text is written into caller-owned report_out sink.
using GameTextExporter = bool (*)(psx::IDiscSource* disc, const psx::DiscCatalog* catalog,
                                  const char* output_dir_utf8, AbiBufferSink report_out) noexcept;

struct GameModuleDescriptor
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::uint32_t min_engine_abi = 0U;
    std::uint32_t max_engine_abi = 0U;
    GameModuleEdition edition = GameModuleEdition::kUnknown;
    std::size_t struct_size = 0U;
    std::size_t game_struct_size = 0U;
    const char* module_id = nullptr;
    const char* module_version = nullptr;
    Game game{};
    GameTextExporter export_text = nullptr;
    const char* module_git_commit = nullptr;
    const char* module_git_commit_full = nullptr;
    const char* decomp_git_commit = nullptr;
    const char* decomp_git_commit_full = nullptr;
    void (*on_shutdown)() = nullptr;
};

inline constexpr std::size_t kMinGameModuleHostSize = offsetof(GameModuleHost, aura_host);
inline constexpr std::size_t kMinGameModuleDescriptorSize = sizeof(GameModuleDescriptor);
inline constexpr std::size_t kMinGameStructSize = sizeof(Game);

[[nodiscard]] constexpr bool HasGameModuleAuraHost(const GameModuleHost& host) noexcept
{
    return host.struct_size >=
               (offsetof(GameModuleHost, submit_auras) + sizeof(host.submit_auras)) &&
           host.submit_auras != nullptr;
}

using GameModuleInitFn = bool (*)(const GameModuleHost* host, GameModuleDescriptor* out);

[[nodiscard]] constexpr bool
IsGameModuleHostCompatible(const GameModuleHost& host, GameModuleEdition expected_edition,
                           std::uint32_t min_engine_abi, std::uint32_t max_engine_abi,
                           std::size_t min_host_size = kMinGameModuleHostSize,
                           std::size_t min_game_size = kMinGameStructSize) noexcept
{
    if (min_engine_abi == 0U || min_engine_abi > max_engine_abi || host.abi_version == 0U)
    {
        return false;
    }
    const std::uint32_t host_min =
        host.min_abi_version != 0U ? host.min_abi_version : host.abi_version;
    return host.magic == kGameModuleMagic && host.edition == expected_edition &&
           host_min <= host.abi_version && host.abi_version >= min_engine_abi &&
           host.abi_version <= max_engine_abi && host_min <= max_engine_abi &&
           host.struct_size >= min_host_size && host.game_struct_size >= min_game_size;
}

[[nodiscard]] constexpr bool
IsGameModuleABICompatible(const GameModuleHost& host,
                          const GameModuleDescriptor& descriptor) noexcept
{
    if (descriptor.abi_version == 0U || descriptor.min_engine_abi == 0U ||
        descriptor.max_engine_abi == 0U || descriptor.min_engine_abi > descriptor.max_engine_abi)
    {
        return false;
    }
    const std::uint32_t host_min =
        host.min_abi_version != 0U ? host.min_abi_version : host.abi_version;
    if (host.abi_version == 0U || host_min == 0U || host_min > host.abi_version)
    {
        return false;
    }
    const bool engine_accepts_module =
        descriptor.abi_version >= host_min && descriptor.abi_version <= host.abi_version;
    const bool module_accepts_engine = host.abi_version >= descriptor.min_engine_abi &&
                                       host.abi_version <= descriptor.max_engine_abi;
    return engine_accepts_module && module_accepts_engine;
}

static_assert(std::is_standard_layout_v<FieldCameraHost> &&
              std::is_trivially_copyable_v<FieldCameraHost>);
static_assert(std::is_standard_layout_v<GameModuleHost> &&
              std::is_trivially_copyable_v<GameModuleHost>);
static_assert(std::is_standard_layout_v<GameModuleDescriptor> &&
              std::is_trivially_copyable_v<GameModuleDescriptor>);

} // namespace runtime
