#include "runtime/game_module_loader.h"

#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace machine
{
namespace
{
std::string PathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

bool ValidateDescriptor(const std::filesystem::path& module_path, const GameModuleHost& host,
                        const GameModuleDescriptor& descriptor, std::string& error_out)
{
    const std::string display_path = PathUtf8(module_path);
    if (descriptor.magic != kGameModuleMagic)
    {
        error_out = std::format(R"(game module "{}" magic mismatch (expected {:#x}, got {:#x}))",
                                display_path, kGameModuleMagic, descriptor.magic);
        return false;
    }
    if (descriptor.abi_version != kGameModuleAbiVersion)
    {
        error_out = std::format(R"(game module "{}" ABI version mismatch (expected {}, got {}))",
                                display_path, kGameModuleAbiVersion, descriptor.abi_version);
        return false;
    }
    if (descriptor.edition == GameModuleEdition::kUnknown || descriptor.edition != host.edition)
    {
        error_out = std::format(R"(game module "{}" edition mismatch (expected {}, got {}))",
                                display_path, GameModuleEditionName(host.edition),
                                GameModuleEditionName(descriptor.edition));
        return false;
    }
    if (descriptor.struct_size != sizeof(GameModuleDescriptor) ||
        descriptor.game_struct_size != sizeof(Game))
    {
        error_out = std::format(R"(game module "{}" layout size mismatch (descriptor={} game={}))",
                                display_path, descriptor.struct_size, descriptor.game_struct_size);
        return false;
    }
    if (descriptor.module_id == nullptr || descriptor.module_id[0] == '\0' ||
        descriptor.game.main == nullptr || descriptor.game.on_boot == nullptr)
    {
        error_out =
            std::format(R"(game module "{}" returned incomplete game descriptor)", display_path);
        return false;
    }
    return true;
}
}

LoadedGameModule::~LoadedGameModule()
{
    if (m_handle != nullptr && m_ops.close != nullptr)
    {
        m_ops.close(m_handle);
    }
}

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept
    : m_handle(other.m_handle), m_ops(other.m_ops), m_descriptor(other.m_descriptor),
      m_path(std::move(other.m_path))
{
    other.m_handle = nullptr;
    other.m_ops = {};
    other.m_descriptor = {};
}

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept
{
    if (this != &other)
    {
        if (m_handle != nullptr && m_ops.close != nullptr)
        {
            m_ops.close(m_handle);
        }
        m_handle = other.m_handle;
        m_ops = other.m_ops;
        m_descriptor = other.m_descriptor;
        m_path = std::move(other.m_path);
        other.m_handle = nullptr;
        other.m_ops = {};
        other.m_descriptor = {};
    }
    return *this;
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

    const std::string filename = core::SharedLibraryFilename(kDefaultGameModuleStem);
#if defined(__ANDROID__)
    // Android packages libgame.so in the APK nativeLibraryDir and resolves bare sonames via bionic.
    (void)executable_path;
    return {filename};
#else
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
bool ResolveDescriptor(const std::filesystem::path& module_path, void* handle,
                       const GameModuleHost& host, const SharedLibraryOps& ops,
                       GameModuleDescriptor& descriptor_out, std::string& error_out)
{
    std::string loader_error;
    const SharedLibraryOps::FunctionPtr raw_symbol =
        ops.find_function(handle, kGameModuleEntrySymbol, loader_error);
    const std::string display_path = PathUtf8(module_path);
    if (raw_symbol == nullptr)
    {
        error_out = std::format(R"(game module "{}" is missing entry symbol "{}": {})",
                                display_path, kGameModuleEntrySymbol, loader_error);
        return false;
    }
    const auto init_fn = reinterpret_cast<GameModuleInitFn>(raw_symbol);
    if (!init_fn(&host, &descriptor_out))
    {
        error_out = std::format(
            R"(game module "{}" rejected host ABI (edition={} magic={:#x} version={} host_size={} game_size={}))",
            display_path, GameModuleEditionName(host.edition), kGameModuleMagic,
            kGameModuleAbiVersion, sizeof(GameModuleHost), sizeof(Game));
        return false;
    }
    return ValidateDescriptor(module_path, host, descriptor_out, error_out);
}
} // namespace

std::optional<LoadedGameModule> LoadedGameModule::Load(const std::filesystem::path& module_path,
                                                       const GameModuleHost& host,
                                                       const SharedLibraryOps& ops,
                                                       std::string& error_out)
{
    error_out.clear();
    if (module_path.empty() || ops.open == nullptr || ops.find_function == nullptr ||
        ops.close == nullptr)
    {
        error_out = module_path.empty() ? "game module path is empty"
                                        : "shared library backend is not configured";
        return std::nullopt;
    }

    std::string loader_error;
    void* const handle = ops.open(module_path, loader_error);
    if (handle == nullptr)
    {
        error_out = std::format(R"(failed to load game module "{}": {})", PathUtf8(module_path),
                                loader_error);
        return std::nullopt;
    }

    GameModuleDescriptor descriptor{};
    if (!ResolveDescriptor(module_path, handle, host, ops, descriptor, error_out))
    {
        ops.close(handle);
        return std::nullopt;
    }

    LoadedGameModule loaded;
    loaded.m_handle = handle;
    loaded.m_ops = ops;
    loaded.m_descriptor = descriptor;
    loaded.m_path = module_path;
    return loaded;
}

std::optional<GameModuleProbeInfo> LoadedGameModule::Probe(const std::filesystem::path& module_path,
                                                           const GameModuleHost& host,
                                                           const SharedLibraryOps& ops,
                                                           std::string& error_out)
{
    auto loaded = Load(module_path, host, ops, error_out);
    if (!loaded)
    {
        return std::nullopt;
    }
    auto copy_or_empty = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    return GameModuleProbeInfo{
        .module_id = copy_or_empty(loaded->ModuleId()),
        .module_version = copy_or_empty(loaded->ModuleVersion()),
        .module_git_commit = copy_or_empty(loaded->ModuleGitCommit()),
        .module_git_commit_full = copy_or_empty(loaded->ModuleGitCommitFull()),
        .decomp_git_commit = copy_or_empty(loaded->DecompGitCommit()),
        .decomp_git_commit_full = copy_or_empty(loaded->DecompGitCommitFull()),
        .abi_version = loaded->AbiVersion(),
        .edition = loaded->Edition(),
        .path = loaded->Path(),
    };
}

}
