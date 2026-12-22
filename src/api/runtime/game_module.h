#pragma once

#include "console/cdrom/disc.h"

#include "runtime/game.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// ABI contract: the engine executable and its game module (game.so / game.dylib / game.dll) are
// built as a matched pair by the same toolchain, C++ standard library, and CRT (dynamic CRT on
// MSVC, shared ucrt/msvcrt heap on MinGW) so standard types in machine::Game callbacks (save codec,
// UI skin, text exporter) share layout and heap ownership.
namespace psx
{
struct FieldCameraSnapshot;
}

namespace machine
{

inline constexpr std::uint32_t kGameModuleMagic = 0x474D4F44U;
inline constexpr std::uint32_t kGameModuleAbiVersion = 1U;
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
    std::uint32_t abi_version = kGameModuleAbiVersion;
    GameModuleEdition edition = GameModuleEdition::kUnknown;
    std::size_t struct_size = sizeof(GameModuleHost);
    std::size_t game_struct_size = sizeof(Game);
    FieldCameraHost field_camera{};
};

using GameTextExporter = bool (*)(psx::IDiscSource&, psx::DiscCatalog, const std::filesystem::path&,
                                  std::string&);

struct GameModuleDescriptor
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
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

using GameModuleInitFn = bool (*)(const GameModuleHost* host, GameModuleDescriptor* out);

}
