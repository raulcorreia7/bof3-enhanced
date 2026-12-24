#include "runtime/game_module_loader.h"

#include "base/fs.h"
#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#include <atomic>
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
std::atomic<std::uint64_t> s_shadow_seq{0U};

std::filesystem::path MakeShadowCopyPath(const std::filesystem::path& source_path,
                                         std::uint64_t generation, std::string& error_out)
{
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "game-reload";
    if (ec)
    {
        error_out = "failed to resolve temp directory for game module shadow copy";
        return {};
    }
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
        error_out = std::format(R"(failed to create shadow copy directory "{}": {})",
                                core::PathUTF8(dir), ec.message());
        return {};
    }
    const std::int64_t stamp = core::WallClockSecondsPlatform();
    const std::uint64_t seq = s_shadow_seq.fetch_add(1U, std::memory_order_relaxed);
    const std::string filename =
        std::format("{}.reload-{}-{}-{}{}", core::PathUTF8(source_path.stem()), stamp, generation,
                    seq, core::PathUTF8(source_path.extension()));
    return dir / filename;
}

void RemoveShadowFileQuietly(const std::filesystem::path& path) noexcept
{
    if (path.empty())
    {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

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
}

void LoadedGameModule::Release() noexcept
{
    if (m_handle != nullptr && m_descriptor.on_shutdown != nullptr)
    {
        m_descriptor.on_shutdown();
    }
    if (m_handle != nullptr && m_ops.close != nullptr)
    {
        m_ops.close(m_handle);
    }
    if (m_is_shadow_copy)
    {
        RemoveShadowFileQuietly(m_path);
    }
    m_handle = nullptr;
    m_ops = {};
    m_descriptor = {};
    m_is_shadow_copy = false;
}

LoadedGameModule::~LoadedGameModule()
{
    Release();
}

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept
    : m_handle(other.m_handle), m_ops(other.m_ops), m_descriptor(other.m_descriptor),
      m_path(std::move(other.m_path)), m_source_path(std::move(other.m_source_path)),
      m_is_shadow_copy(other.m_is_shadow_copy)
{
    other.m_handle = nullptr;
    other.m_ops = {};
    other.m_descriptor = {};
    other.m_is_shadow_copy = false;
}

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept
{
    if (this != &other)
    {
        Release();
        m_handle = other.m_handle;
        m_ops = other.m_ops;
        m_descriptor = other.m_descriptor;
        m_path = std::move(other.m_path);
        m_source_path = std::move(other.m_source_path);
        m_is_shadow_copy = other.m_is_shadow_copy;
        other.m_handle = nullptr;
        other.m_ops = {};
        other.m_descriptor = {};
        other.m_is_shadow_copy = false;
    }
    return *this;
}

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
    // Android packages libgame.so in the APK nativeLibraryDir and resolves bare sonames via bionic.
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

namespace
{
std::expected<void, GameModuleError> ResolveDescriptor(const std::filesystem::path& module_path,
                                                       void* handle, const GameModuleHost& host,
                                                       const SharedLibraryOps& ops,
                                                       GameModuleDescriptor& descriptor_out)
{
    std::string loader_error;
    const SharedLibraryOps::FunctionPtr raw_symbol =
        ops.find_function(handle, kGameModuleEntrySymbol, loader_error);
    const std::string display_path = core::PathUTF8(module_path);
    if (raw_symbol == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::MissingEntrySymbol,
            .message = std::format(R"(game module "{}" is missing entry symbol "{}": {})",
                                   display_path, kGameModuleEntrySymbol, loader_error),
        });
    }
    const auto init_fn = reinterpret_cast<GameModuleInitFn>(raw_symbol);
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

std::expected<LoadedGameModule, GameModuleError>
LoadedGameModule::Load(const std::filesystem::path& module_path, const GameModuleHost& host,
                       const SharedLibraryOps& ops)
{
    if (module_path.empty() || ops.open == nullptr || ops.find_function == nullptr ||
        ops.close == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::InvalidArgument,
            .message = module_path.empty() ? "game module path is empty"
                                           : "shared library backend is not configured",
        });
    }

    std::string loader_error;
    void* const handle = ops.open(module_path, loader_error);
    if (handle == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::OpenFailed,
            .message = std::format(R"(failed to load game module "{}": {})",
                                   core::PathUTF8(module_path), loader_error),
        });
    }

    GameModuleDescriptor descriptor{};
    auto resolved = ResolveDescriptor(module_path, handle, host, ops, descriptor);
    if (!resolved)
    {
        ops.close(handle);
        return std::unexpected(std::move(resolved.error()));
    }

    LoadedGameModule loaded;
    loaded.m_handle = handle;
    loaded.m_ops = ops;
    loaded.m_descriptor = descriptor;
    loaded.m_path = module_path;
    loaded.m_source_path = loaded.m_path;
    return loaded;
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
    error_out.clear();
    if (source_path.empty())
    {
        error_out = "game module path is empty";
        return std::nullopt;
    }
    const std::filesystem::path shadow_path =
        MakeShadowCopyPath(source_path, generation, error_out);
    if (shadow_path.empty())
    {
        return std::nullopt;
    }
    std::error_code copy_ec;
    std::filesystem::copy_file(source_path, shadow_path,
                               std::filesystem::copy_options::overwrite_existing, copy_ec);
    if (copy_ec)
    {
        error_out = std::format(R"(failed to load game module "{}": {})",
                                core::PathUTF8(source_path), copy_ec.message());
        return std::nullopt;
    }
    auto loaded = Load(shadow_path, host, ops, error_out);
    if (!loaded)
    {
        RemoveShadowFileQuietly(shadow_path);
        return std::nullopt;
    }
    loaded->m_source_path = source_path;
    loaded->m_is_shadow_copy = true;
    return loaded;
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

GameModuleSlot::GameModuleSlot(std::filesystem::path source_path, GameModuleHost host,
                               SharedLibraryOps ops, std::unique_ptr<LoadedGameModule> initial,
                               std::uint64_t generation) noexcept
    : m_source_path(std::move(source_path)), m_host(host), m_ops(ops), m_active(std::move(initial)),
      m_generation(generation)
{
}

std::unique_ptr<GameModuleSlot> GameModuleSlot::Create(std::filesystem::path source_path,
                                                       GameModuleHost host, SharedLibraryOps ops,
                                                       std::string& error_out, bool shadow_copy)
{
    constexpr std::uint64_t kInitialGeneration = 1U;
    std::optional<LoadedGameModule> loaded =
        shadow_copy ? LoadedGameModule::LoadShadowCopy(source_path, host, ops, error_out,
                                                       kInitialGeneration)
                    : LoadedGameModule::Load(source_path, host, ops, error_out);
    if (!loaded)
    {
        return nullptr;
    }
    auto active = std::make_unique<LoadedGameModule>(std::move(*loaded));
    return std::unique_ptr<GameModuleSlot>(new GameModuleSlot(
        std::move(source_path), host, ops, std::move(active), kInitialGeneration));
}

std::unique_ptr<LoadedGameModule> GameModuleSlot::LoadReloadCandidate(std::string& error_out) const
{
    auto loaded = LoadedGameModule::LoadShadowCopy(m_source_path, m_host, m_ops, error_out,
                                                   m_generation + 1U);
    if (!loaded)
    {
        return nullptr;
    }
    return std::make_unique<LoadedGameModule>(std::move(*loaded));
}

void GameModuleSlot::SwapActive(std::unique_ptr<LoadedGameModule> next) noexcept
{
    if (!next)
    {
        return;
    }
    m_active = std::move(next);
    ++m_generation;
}

bool GameModuleSlot::TryReload(std::string& error_out)
{
    std::unique_ptr<LoadedGameModule> next = LoadReloadCandidate(error_out);
    if (!next)
    {
        return false;
    }
    SwapActive(std::move(next));
    return true;
}

}
