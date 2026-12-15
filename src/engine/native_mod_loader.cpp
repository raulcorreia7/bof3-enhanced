#include "engine/native_mod_loader.h"

#include "base/fs.h"
#include "base/os.h"
#include "engine/asset_source.h"
#include "features/mods/v1/manifest.h"
#include "runtime/game_module_loader.h"
#include <picosha2.h>

#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace engine
{
namespace
{
constexpr std::size_t kMaxNativeBinaryBytes = 64UZ * 1024UZ * 1024UZ;

std::string PathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

std::optional<std::filesystem::path> ResolveSafeLibraryPath(const std::filesystem::path& mod_root,
                                                            std::string_view relative_lib,
                                                            std::string& error_out)
{
    const auto normalized = AssetSource::NormalizePath(relative_lib);
    if (!normalized)
    {
        error_out = std::format("unsafe native library path \"{}\"", relative_lib);
        return std::nullopt;
    }
    std::error_code ec;
    const auto root_canon = std::filesystem::canonical(mod_root, ec);
    if (ec || !std::filesystem::is_directory(root_canon, ec))
    {
        error_out = std::format("native mod root \"{}\" is not a valid directory",
                                PathUtf8(mod_root));
        return std::nullopt;
    }
    const std::filesystem::path joined = root_canon / *normalized;
    const auto link_status = core::LinkStatus(joined, ec);
    if (ec || std::filesystem::is_symlink(link_status) ||
        !std::filesystem::is_regular_file(link_status))
    {
        error_out = std::format("native library \"{}\" is missing, a symlink, or not a file",
                                PathUtf8(joined));
        return std::nullopt;
    }
    const auto resolved = std::filesystem::canonical(joined, ec);
    if (ec)
    {
        error_out = std::format("cannot resolve native library \"{}\"", PathUtf8(joined));
        return std::nullopt;
    }
    const auto rel = resolved.lexically_relative(root_canon).generic_string();
    if (rel != *normalized)
    {
        error_out = std::format("native library \"{}\" escapes mod directory", relative_lib);
        return std::nullopt;
    }
    return resolved;
}

bool ValidateDescriptor(const std::filesystem::path& path, const NativeModDescriptor& descriptor,
                        std::string& error_out)
{
    const std::string display = PathUtf8(path);
    if (descriptor.magic != kNativeModMagic)
    {
        error_out = std::format("native mod \"{}\" magic mismatch (expected {:#x}, got {:#x})",
                                display, kNativeModMagic, descriptor.magic);
        return false;
    }
    if (descriptor.abi_version != kNativeModAbiVersion)
    {
        error_out = std::format("native mod \"{}\" ABI version mismatch (expected {}, got {})",
                                display, kNativeModAbiVersion, descriptor.abi_version);
        return false;
    }
    if (descriptor.struct_size != sizeof(NativeModDescriptor))
    {
        error_out = std::format("native mod \"{}\" descriptor size mismatch", display);
        return false;
    }
    if (descriptor.plugin_name == nullptr || descriptor.plugin_name[0] == '\0')
    {
        error_out = std::format("native mod \"{}\" returned empty plugin_name", display);
        return false;
    }
    return true;
}
bool VerifyLibrarySha256(const std::filesystem::path& library_path,
                         const std::optional<std::string>& expected_sha256, std::string& error_out)
{
    if (!expected_sha256)
    {
        return true;
    }
    std::string read_err;
    const auto bytes = core::ReadFileBytes(library_path, &read_err, kMaxNativeBinaryBytes);
    if (!bytes)
    {
        error_out = std::format(R"(cannot hash native library "{}": {})", PathUtf8(library_path),
                                read_err);
        return false;
    }
    if (picosha2::hash256_hex_string(*bytes) != *expected_sha256)
    {
        error_out = std::format(R"(native library "{}" SHA-256 mismatch)", PathUtf8(library_path));
        return false;
    }
    return true;
}

bool InitializeNativePlugin(const std::filesystem::path& library_path, std::string_view mod_id,
                            std::string_view entry_symbol, void* handle,
                            const machine::SharedLibraryOps& ops,
                            NativeModDescriptor& descriptor_out, std::string& error_out)
{
    std::string loader_error;
    const std::string sym_name(entry_symbol);
    const machine::SharedLibraryOps::FunctionPtr raw_symbol =
        ops.find_function(handle, sym_name.c_str(), loader_error);
    if (raw_symbol == nullptr)
    {
        error_out = std::format(R"(native mod "{}" is missing entry symbol "{}": {})",
                                PathUtf8(library_path), entry_symbol, loader_error);
        return false;
    }

    const std::string mod_id_str(mod_id);
    const NativeModHost host{
        .mod_id = mod_id_str.c_str(),
    };
    const auto init_fn = reinterpret_cast<NativeModInitFn>(raw_symbol);
    if (!init_fn(&host, &descriptor_out))
    {
        error_out = std::format(R"(native mod "{}" rejected host ABI)", PathUtf8(library_path));
        return false;
    }
    return ValidateDescriptor(library_path, descriptor_out, error_out);
}
} // namespace

LoadedNativeMod::~LoadedNativeMod()
{
    Release();
}

LoadedNativeMod::LoadedNativeMod(LoadedNativeMod&& other) noexcept
    : m_handle(other.m_handle), m_ops(other.m_ops), m_descriptor(other.m_descriptor),
      m_path(std::move(other.m_path))
{
    other.m_handle = nullptr;
    other.m_ops = {};
    other.m_descriptor = {};
}

LoadedNativeMod& LoadedNativeMod::operator=(LoadedNativeMod&& other) noexcept
{
    if (this != &other)
    {
        Release();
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

void LoadedNativeMod::Release() noexcept
{
    if (m_descriptor.on_shutdown != nullptr)
    {
        m_descriptor.on_shutdown();
        m_descriptor.on_shutdown = nullptr;
    }
    if (m_handle != nullptr && m_ops.close != nullptr)
    {
        m_ops.close(m_handle);
        m_handle = nullptr;
    }
}

bool LoadedNativeMod::IsAllowed(const NativeModPolicy& policy, std::string& reason_out) noexcept
{
    if (policy.vanilla)
    {
        reason_out = "native mods are disabled in --vanilla mode";
        return false;
    }
    if (!policy.allow_native_mods)
    {
        reason_out = "native mod blocked: pass --allow-native-mods to explicitly opt in";
        return false;
    }
    if (policy.from_untrusted_pack)
    {
        reason_out = "untrusted .pk4 packs cannot auto-load native binaries";
        return false;
    }
    reason_out.clear();
    return true;
}

std::optional<LoadedNativeMod> LoadedNativeMod::Load(const std::filesystem::path& mod_root,
                                                     std::string_view mod_id,
                                                     const modding::v1::NativePluginSpec& spec,
                                                     const NativeModPolicy& policy,
                                                     const machine::SharedLibraryOps& ops,
                                                     std::string& error_out)
{
    error_out.clear();
    if (!IsAllowed(policy, error_out))
    {
        return std::nullopt;
    }
    if (ops.open == nullptr || ops.find_function == nullptr || ops.close == nullptr)
    {
        error_out = "shared library backend is not configured";
        return std::nullopt;
    }

    const auto library_path = ResolveSafeLibraryPath(mod_root, spec.library, error_out);
    if (!library_path || !VerifyLibrarySha256(*library_path, spec.sha256, error_out))
    {
        return std::nullopt;
    }

    std::string loader_error;
    void* const handle = ops.open(*library_path, loader_error);
    if (handle == nullptr)
    {
        error_out = std::format(R"(failed to load native mod "{}": {})", PathUtf8(*library_path),
                                loader_error);
        return std::nullopt;
    }

    NativeModDescriptor descriptor{};
    if (!InitializeNativePlugin(*library_path, mod_id, spec.entry, handle, ops, descriptor,
                                error_out))
    {
        ops.close(handle);
        return std::nullopt;
    }

    LoadedNativeMod loaded;
    loaded.m_handle = handle;
    loaded.m_ops = ops;
    loaded.m_descriptor = descriptor;
    loaded.m_path = *library_path;
    return loaded;
}

} // namespace engine
