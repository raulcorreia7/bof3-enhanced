#include "runtime/game_module_loader.h"

#include "base/fs/fs.h"
#include "base/os/os.h"
#include "runtime/dynamic_module.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace runtime
{
namespace
{

std::expected<void, GameModuleError> ValidateDescriptor(const std::filesystem::path& module_path,
                                                        const GameModuleHost& host,
                                                        const GameModuleDescriptor& descriptor)
{
    const std::string display_path = core::PathUTF8(module_path);
    if (descriptor.magic != kGameModuleMagic)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::MagicMismatch,
            .message = std::format(R"(game module "{}" magic mismatch (expected {:#x}, got {:#x}))",
                                   display_path, kGameModuleMagic, descriptor.magic),
        });
    }
    if (descriptor.abi_version != kGameModuleABIVersion)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::ABIVersionMismatch,
            .message = std::format(R"(game module "{}" ABI version mismatch (expected {}, got {}))",
                                   display_path, kGameModuleABIVersion, descriptor.abi_version),
        });
    }
    if (descriptor.edition == GameModuleEdition::kUnknown || descriptor.edition != host.edition)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::EditionMismatch,
            .message = std::format(R"(game module "{}" edition mismatch (expected {}, got {}))",
                                   display_path, GameModuleEditionName(host.edition),
                                   GameModuleEditionName(descriptor.edition)),
        });
    }
    if (descriptor.struct_size != sizeof(GameModuleDescriptor) ||
        descriptor.game_struct_size != sizeof(Game))
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::StructSizeMismatch,
            .message =
                std::format(R"(game module "{}" layout size mismatch (descriptor={} game={}))",
                            display_path, descriptor.struct_size, descriptor.game_struct_size),
        });
    }
    if (descriptor.module_id == nullptr || descriptor.module_id[0] == '\0' ||
        descriptor.game.main == nullptr || descriptor.game.on_boot == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::InvalidDescriptor,
            .message = std::format(R"(game module "{}" returned incomplete game descriptor)",
                                   display_path),
        });
    }
    return {};
}

std::string FormatGameModuleErrorMessage(std::string msg)
{
    constexpr std::string_view kLoadPrefix = "failed to load module ";
    constexpr std::string_view kEmptyMsg = "module path is empty";
    if (msg.starts_with(kLoadPrefix))
    {
        return "failed to load game module " + msg.substr(kLoadPrefix.size());
    }
    if (msg == kEmptyMsg)
    {
        return "game module path is empty";
    }
    return msg;
}

GameModuleError MapModuleError(const ModuleError& err)
{
    GameModuleErrorCode code = GameModuleErrorCode::OpenFailed;
    switch (err.code)
    {
    case ModuleErrorCode::InvalidArgument:
        code = GameModuleErrorCode::InvalidArgument;
        break;
    case ModuleErrorCode::OpenFailed:
    case ModuleErrorCode::InitFailed:
        code = GameModuleErrorCode::OpenFailed;
        break;
    case ModuleErrorCode::MissingEntrySymbol:
        code = GameModuleErrorCode::MissingEntrySymbol;
        break;
    case ModuleErrorCode::HostABIRejected:
        code = GameModuleErrorCode::HostABIRejected;
        break;
    case ModuleErrorCode::MagicMismatch:
        code = GameModuleErrorCode::MagicMismatch;
        break;
    case ModuleErrorCode::ABIVersionMismatch:
        code = GameModuleErrorCode::ABIVersionMismatch;
        break;
    case ModuleErrorCode::EditionMismatch:
        code = GameModuleErrorCode::EditionMismatch;
        break;
    case ModuleErrorCode::StructSizeMismatch:
        code = GameModuleErrorCode::StructSizeMismatch;
        break;
    case ModuleErrorCode::InvalidDescriptor:
        code = GameModuleErrorCode::InvalidDescriptor;
        break;
    }
    return {.code = code, .message = FormatGameModuleErrorMessage(err.message)};
}

std::expected<void, GameModuleError> ResolveDescriptor(const std::filesystem::path& module_path,
                                                       const DynamicLibrary& lib,
                                                       const GameModuleHost& host,
                                                       GameModuleDescriptor& descriptor_out)
{
    std::string loader_error;
    const auto init_fn = lib.FindSymbol<GameModuleInitFn>(kGameModuleEntrySymbol, loader_error);
    const std::string display_path = core::PathUTF8(module_path);
    if (init_fn == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::MissingEntrySymbol,
            .message = std::format(R"(game module "{}" is missing entry symbol "{}": {})",
                                   display_path, kGameModuleEntrySymbol, loader_error),
        });
    }
    if (!init_fn(&host, &descriptor_out))
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::HostABIRejected,
            .message = std::format(
                R"(game module "{}" rejected host ABI (edition={} magic={:#x} version={} host_size={} game_size={}))",
                display_path, GameModuleEditionName(host.edition), kGameModuleMagic,
                kGameModuleABIVersion, sizeof(GameModuleHost), sizeof(Game)),
        });
    }
    return ValidateDescriptor(module_path, host, descriptor_out);
}

} // namespace

LoadedGameModule::LoadedGameModule(LoadedDynamicModule<GameModuleDescriptor> inner) noexcept
    : m_inner(std::move(inner))
{
}

LoadedGameModule::LoadedGameModule(const LoadedDynamicModule<GameModuleDescriptor>* view) noexcept
    : m_view(view)
{
}

LoadedGameModule::~LoadedGameModule() = default;

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept = default;

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept = default;

std::string DefaultGameModuleFilename(bool android_soname)
{
    const std::string filename = core::SharedLibraryFilename(kDefaultGameModuleStem);
    return android_soname ? ("lib" + filename) : filename;
}

std::filesystem::path LoadedGameModule::ResolvePath(const std::filesystem::path& executable_path)
{
    return ResolvePath(executable_path, {});
}

std::filesystem::path LoadedGameModule::ResolvePath(const std::filesystem::path& executable_path,
                                                    const std::filesystem::path& cli_override)
{
    if (!cli_override.empty())
    {
        return cli_override;
    }
    const char* override_path = core::GetEnv("GAME_MODULE_PATH");
    if (override_path != nullptr && override_path[0] != '\0')
    {
        return {override_path};
    }

#if defined(__ANDROID__)
    (void)executable_path;
    return {DefaultGameModuleFilename(true)};
#else
    const std::string filename = DefaultGameModuleFilename(false);
    if (!executable_path.empty())
    {
        std::error_code ec;
        const std::filesystem::path resolved = std::filesystem::canonical(executable_path, ec);
        const std::filesystem::path& base = ec ? executable_path : resolved;
        const std::filesystem::path exe_dir = base.parent_path();
        if (!exe_dir.empty())
        {
            return exe_dir / filename;
        }
    }
    return {filename};
#endif
}

std::expected<LoadedGameModule, GameModuleError>
LoadedGameModule::Load(const std::filesystem::path& module_path, const GameModuleHost& host,
                       const SharedLibraryOps& ops)
{
    auto lib = DynamicLibrary::Open(module_path, ops);
    if (!lib)
    {
        return std::unexpected(MapModuleError(lib.error()));
    }
    GameModuleDescriptor descriptor{};
    auto resolved = ResolveDescriptor(module_path, *lib, host, descriptor);
    if (!resolved)
    {
        return std::unexpected(std::move(resolved.error()));
    }
    LoadedDynamicModule<GameModuleDescriptor> inner;
    inner.library = std::move(*lib);
    inner.descriptor = descriptor;
    return LoadedGameModule(std::move(inner));
}

std::optional<LoadedGameModule> LoadedGameModule::Load(const std::filesystem::path& module_path,
                                                       const GameModuleHost& host,
                                                       const SharedLibraryOps& ops,
                                                       std::string& error_out)
{
    auto loaded = Load(module_path, host, ops);
    if (!loaded)
    {
        error_out = std::move(loaded.error().message);
        return std::nullopt;
    }
    error_out.clear();
    return std::move(*loaded);
}

std::optional<LoadedGameModule>
LoadedGameModule::LoadShadowCopy(const std::filesystem::path& source_path,
                                 const GameModuleHost& host, const SharedLibraryOps& ops,
                                 std::string& error_out, std::uint64_t generation)
{
    auto lib = DynamicLibrary::OpenShadowCopy(source_path, "game-reload", ops, generation);
    if (!lib)
    {
        error_out = FormatGameModuleErrorMessage(std::move(lib.error().message));
        return std::nullopt;
    }
    GameModuleDescriptor descriptor{};
    auto resolved = ResolveDescriptor(lib->Path(), *lib, host, descriptor);
    if (!resolved)
    {
        error_out = std::move(resolved.error().message);
        return std::nullopt;
    }
    LoadedDynamicModule<GameModuleDescriptor> inner;
    inner.library = std::move(*lib);
    inner.descriptor = descriptor;
    return LoadedGameModule(std::move(inner));
}

std::expected<GameModuleProbeInfo, GameModuleError>
LoadedGameModule::Probe(const std::filesystem::path& module_path, const GameModuleHost& host,
                        const SharedLibraryOps& ops)
{
    auto loaded = Load(module_path, host, ops);
    if (!loaded)
    {
        return std::unexpected(std::move(loaded.error()));
    }
    auto copy_or_empty = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    return GameModuleProbeInfo{
        .module_id = copy_or_empty(loaded->ModuleID()),
        .module_version = copy_or_empty(loaded->ModuleVersion()),
        .module_git_commit = copy_or_empty(loaded->ModuleGitCommit()),
        .module_git_commit_full = copy_or_empty(loaded->ModuleGitCommitFull()),
        .decomp_git_commit = copy_or_empty(loaded->DecompGitCommit()),
        .decomp_git_commit_full = copy_or_empty(loaded->DecompGitCommitFull()),
        .abi_version = loaded->ABIVersion(),
        .edition = loaded->Edition(),
        .path = loaded->Path(),
    };
}

std::optional<GameModuleProbeInfo> LoadedGameModule::Probe(const std::filesystem::path& module_path,
                                                           const GameModuleHost& host,
                                                           const SharedLibraryOps& ops,
                                                           std::string& error_out)
{
    auto probed = Probe(module_path, host, ops);
    if (!probed)
    {
        error_out = std::move(probed.error().message);
        return std::nullopt;
    }
    error_out.clear();
    return std::move(*probed);
}

namespace
{
ModuleErrorCode ToModuleErrorCode(GameModuleErrorCode code) noexcept
{
    switch (code)
    {
    case GameModuleErrorCode::InvalidArgument:
        return ModuleErrorCode::InvalidArgument;
    case GameModuleErrorCode::OpenFailed:
        return ModuleErrorCode::OpenFailed;
    case GameModuleErrorCode::MissingEntrySymbol:
        return ModuleErrorCode::MissingEntrySymbol;
    case GameModuleErrorCode::HostABIRejected:
        return ModuleErrorCode::HostABIRejected;
    case GameModuleErrorCode::MagicMismatch:
        return ModuleErrorCode::MagicMismatch;
    case GameModuleErrorCode::ABIVersionMismatch:
        return ModuleErrorCode::ABIVersionMismatch;
    case GameModuleErrorCode::EditionMismatch:
        return ModuleErrorCode::EditionMismatch;
    case GameModuleErrorCode::StructSizeMismatch:
        return ModuleErrorCode::StructSizeMismatch;
    case GameModuleErrorCode::InvalidDescriptor:
        return ModuleErrorCode::InvalidDescriptor;
    }
    return ModuleErrorCode::OpenFailed;
}

std::expected<void, ModuleError> ValidateGameDescriptor(const std::filesystem::path& module_path,
                                                        const GameModuleHost& host,
                                                        const GameModuleDescriptor& descriptor)
{
    auto valid = ValidateDescriptor(module_path, host, descriptor);
    if (!valid)
    {
        return std::unexpected(ModuleError{
            .code = ToModuleErrorCode(valid.error().code),
            .message = std::move(valid.error().message),
        });
    }
    return {};
}
} // namespace

GameModuleSlot::GameModuleSlot(std::unique_ptr<InnerSlot> slot) : m_slot(std::move(slot))
{
    if (m_slot != nullptr && m_slot->ActiveModule() != nullptr)
    {
        m_active = std::unique_ptr<LoadedGameModule>(new LoadedGameModule(m_slot->ActiveModule()));
    }
}

std::unique_ptr<GameModuleSlot> GameModuleSlot::Create(std::filesystem::path source_path,
                                                       GameModuleHost host, SharedLibraryOps ops,
                                                       std::string& error_out, bool shadow_copy)
{
    auto slot = InnerSlot::Create(std::move(source_path), "game-reload", kGameModuleEntrySymbol,
                                  host, ops, &ValidateGameDescriptor, error_out, shadow_copy);
    if (!slot)
    {
        error_out = FormatGameModuleErrorMessage(std::move(error_out));
        return nullptr;
    }
    return std::unique_ptr<GameModuleSlot>(new GameModuleSlot(std::move(slot)));
}

std::unique_ptr<LoadedGameModule> GameModuleSlot::LoadReloadCandidate(std::string& error_out) const
{
    auto loaded = m_slot->LoadReloadCandidate(error_out);
    if (!loaded)
    {
        error_out = FormatGameModuleErrorMessage(std::move(error_out));
        return nullptr;
    }
    return std::unique_ptr<LoadedGameModule>(new LoadedGameModule(std::move(*loaded)));
}

std::unique_ptr<LoadedGameModule>
GameModuleSlot::SwapActive(std::unique_ptr<LoadedGameModule> next) noexcept
{
    if (!next)
    {
        return nullptr;
    }
    auto previous =
        m_slot->SwapActive(std::make_unique<InnerSlot::Loaded>(std::move(next->m_inner)));
    m_active = std::unique_ptr<LoadedGameModule>(new LoadedGameModule(m_slot->ActiveModule()));
    return previous ? std::unique_ptr<LoadedGameModule>(new LoadedGameModule(std::move(*previous)))
                    : nullptr;
}

void GameModuleSlot::Rollback(std::unique_ptr<LoadedGameModule> previous) noexcept
{
    if (!previous)
    {
        return;
    }
    m_slot->Rollback(std::make_unique<InnerSlot::Loaded>(std::move(previous->m_inner)));
    m_active = std::unique_ptr<LoadedGameModule>(new LoadedGameModule(m_slot->ActiveModule()));
}

bool GameModuleSlot::TryReload(std::string& error_out)
{
    std::unique_ptr<LoadedGameModule> next = LoadReloadCandidate(error_out);
    if (!next)
    {
        return false;
    }
    (void)SwapActive(std::move(next));
    return true;
}

} // namespace runtime
