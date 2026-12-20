#include "engine/native_mod_loader.h"

#include "base/fs.h"
#include "base/os.h"
#include "engine/asset_source.h"
#include "engine/pack_archive.h"
#include "features/mods/v1/manifest.h"
#include "runtime/game.h"
#include "runtime/game_module_loader.h"
#include <picosha2.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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
        error_out =
            std::format("native mod root \"{}\" is not a valid directory", PathUtf8(mod_root));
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
    auto resolved = std::filesystem::canonical(joined, ec);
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
        error_out =
            std::format(R"(cannot hash native library "{}": {})", PathUtf8(library_path), read_err);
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
                            const machine::NativeHookSeamOps* hooks,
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
        .hooks = hooks,
    };
    const auto init_fn = reinterpret_cast<NativeModInitFn>(raw_symbol);
    if (!init_fn(&host, &descriptor_out))
    {
        error_out = std::format(R"(native mod "{}" rejected host ABI)", PathUtf8(library_path));
        return false;
    }
    if (!ValidateDescriptor(library_path, descriptor_out, error_out))
    {
        // init_fn succeeded, so the plugin may already hold hooks and heap state that only
        // on_shutdown releases; the caller closes the library right after this returns.
        if (descriptor_out.on_shutdown != nullptr)
        {
            descriptor_out.on_shutdown();
            descriptor_out.on_shutdown = nullptr;
        }
        return false;
    }
    return true;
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
    if (policy.hardcore)
    {
        reason_out = "native mods are disabled in Hardcore mode";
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

std::optional<LoadedNativeMod>
LoadedNativeMod::Load(const std::filesystem::path& mod_root, std::string_view mod_id,
                      const modding::v1::NativePluginSpec& spec, const NativeModPolicy& policy,
                      const machine::SharedLibraryOps& ops, std::string& error_out,
                      const machine::NativeHookSeamOps* hooks)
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
    if (!InitializeNativePlugin(*library_path, mod_id, spec.entry, handle, ops, hooks, descriptor,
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

std::string_view CurrentNativePlatform() noexcept
{
#if CORE_PLATFORM_WINDOWS && CORE_ARCH_X64
    return "windows-x64";
#elif CORE_PLATFORM_WINDOWS && CORE_ARCH_ARM64
    return "windows-arm64";
#elif CORE_PLATFORM_MACOS && CORE_ARCH_ARM64
    return "macos-arm64";
#elif CORE_PLATFORM_MACOS && CORE_ARCH_X64
    return "macos-x64";
#elif CORE_PLATFORM_LINUX && CORE_ARCH_ARM64
    return "linux-arm64";
#elif CORE_PLATFORM_LINUX && CORE_ARCH_X64
    return "linux-x64";
#else
    return "unknown";
#endif
}

std::string_view CurrentNativeExtension() noexcept
{
    return core::SharedLibraryExtension();
}

std::string DefaultPk4NativeEntryPath(std::string_view platform)
{
    return std::format("native/{}/mod.{}", platform, CurrentNativeExtension());
}

namespace
{
#ifdef ENHANCED_PK4
constexpr std::size_t kNativeSha256HexLen = 64U;

bool IsValidNativeSha256(std::string_view sha) noexcept
{
    return sha.size() == kNativeSha256HexLen &&
           std::ranges::all_of(sha, [](char ch) noexcept
                               { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); });
}

bool HasAllowedNativeExtension(std::string_view entry) noexcept
{
    return entry.ends_with(".so") || entry.ends_with(".dll") || entry.ends_with(".dylib");
}

bool RejectSymlink(const std::filesystem::path& path, std::string& error_out)
{
    std::error_code ec;
    const auto st = core::LinkStatus(path, ec);
    if (!ec && std::filesystem::is_symlink(st))
    {
        error_out = std::format(R"(refusing symlink in native cache: "{}")", PathUtf8(path));
        return false;
    }
    return true;
}

bool ApplyOwnerOnlyPerms(const std::filesystem::path& path, std::string& error_out)
{
    std::error_code ec;
    std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, ec);
    if (ec)
    {
        error_out =
            std::format(R"(cannot restrict permissions on "{}": {})", PathUtf8(path), ec.message());
        return false;
    }
    return true;
}
#endif

std::optional<std::string> ResolvePlatformSha(const modding::v1::NativePluginSpec& spec)
{
    const auto it = spec.platforms.find(CurrentNativePlatform());
    if (it != spec.platforms.end())
    {
        return it->second;
    }
    return spec.sha256;
}
#ifdef ENHANCED_PK4
std::optional<std::string> ValidateNativeEntry(const NativeExtractRequest& request,
                                               std::string& error_out)
{
    if (request.cache_root.empty() || !IsValidNativeSha256(request.expected_sha256))
    {
        error_out = "PK4 native extraction requires a cache directory and pinned SHA-256";
        return std::nullopt;
    }
    auto normalized = AssetSource::NormalizePath(request.entry_path);
    if (!normalized || !normalized->starts_with("native/") ||
        !HasAllowedNativeExtension(*normalized))
    {
        error_out = std::format(R"(unsafe PK4 native entry "{}")", request.entry_path);
        return std::nullopt;
    }
    return normalized;
}

bool TryReuseCachedNative(const std::filesystem::path& cache_dir,
                          const std::filesystem::path& target, std::string_view expected_sha256,
                          std::string& error_out, bool& reused)
{
    reused = false;
    std::error_code ec;
    const std::optional<std::string> expected(expected_sha256);
    if (!std::filesystem::is_regular_file(core::LinkStatus(target, ec)) || ec ||
        !VerifyLibrarySha256(target, expected, error_out))
    {
        error_out.clear();
        return true;
    }
    if (!ApplyOwnerOnlyPerms(cache_dir, error_out) || !ApplyOwnerOnlyPerms(target, error_out))
    {
        return false;
    }
    reused = true;
    return true;
}

std::optional<std::vector<std::byte>> ReadVerifiedPk4Native(const NativeExtractRequest& request,
                                                            std::string_view normalized,
                                                            std::string& error_out)
{
    const auto archive = PackArchive::Open(request.archive_path);
    if (!archive)
    {
        error_out = std::format(R"(cannot open PK4 archive "{}")", PathUtf8(request.archive_path));
        return std::nullopt;
    }
    auto bytes = archive->ReadAll(normalized, kMaxNativeBinaryBytes);
    if (!bytes || bytes->empty())
    {
        error_out = std::format(R"(missing native binary "{}" in "{}")", normalized,
                                PathUtf8(request.archive_path));
        return std::nullopt;
    }
    const auto* raw = reinterpret_cast<const unsigned char*>(bytes->data());
    if (picosha2::hash256_hex_string(raw, raw + bytes->size()) != request.expected_sha256)
    {
        error_out = std::format(R"(PK4 native binary "{}" SHA-256 mismatch)", normalized);
        return std::nullopt;
    }
    return bytes;
}

bool WriteVerifiedNativeCache(const std::filesystem::path& cache_root,
                              const std::filesystem::path& cache_dir,
                              const std::filesystem::path& target, std::span<const std::byte> bytes,
                              std::string& error_out)
{
    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);
    if (ec)
    {
        error_out = std::format("cannot create native cache directory: {}", ec.message());
        return false;
    }
    if (!ApplyOwnerOnlyPerms(cache_root, error_out) || !ApplyOwnerOnlyPerms(cache_dir, error_out))
    {
        return false;
    }
    const std::span<const std::uint8_t> data(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                             bytes.size());
    return core::WriteFileAtomic(target, data, &error_out) &&
           ApplyOwnerOnlyPerms(target, error_out);
}
#endif
} // namespace

std::optional<std::filesystem::path> ExtractNativeModFromPk4(const NativeExtractRequest& request,
                                                             const NativeModPolicy& policy,
                                                             std::string& error_out)
{
    error_out.clear();
    if (!LoadedNativeMod::IsAllowed(policy, error_out))
    {
        return std::nullopt;
    }
#ifndef ENHANCED_PK4
    (void)request;
    error_out = "PK4 support is disabled in this build";
    return std::nullopt;
#else
    const auto normalized = ValidateNativeEntry(request, error_out);
    if (!normalized)
    {
        return std::nullopt;
    }
    const std::filesystem::path cache_dir = request.cache_root / request.expected_sha256;
    const std::filesystem::path ext = std::filesystem::path(*normalized).extension();
    std::filesystem::path target = cache_dir / ("mod" + ext.string());
    if (!RejectSymlink(request.cache_root, error_out) || !RejectSymlink(cache_dir, error_out) ||
        !RejectSymlink(target, error_out))
    {
        return std::nullopt;
    }
    bool reused = false;
    if (!TryReuseCachedNative(cache_dir, target, request.expected_sha256, error_out, reused))
    {
        return std::nullopt;
    }
    if (reused)
    {
        return target;
    }
    const auto bytes = ReadVerifiedPk4Native(request, *normalized, error_out);
    if (!bytes ||
        !WriteVerifiedNativeCache(request.cache_root, cache_dir, target, *bytes, error_out))
    {
        return std::nullopt;
    }
    return target;
#endif
}

std::optional<LoadedNativeMod>
LoadedNativeMod::LoadFromPk4(const std::filesystem::path& archive_path,
                             const std::filesystem::path& cache_root, std::string_view mod_id,
                             const modding::v1::NativePluginSpec& spec,
                             const NativeModPolicy& policy, const machine::SharedLibraryOps& ops,
                             std::string& error_out, const machine::NativeHookSeamOps* hooks)
{
    const auto sha = ResolvePlatformSha(spec);
    if (!sha)
    {
        error_out = "PK4 native mod requires a pinned SHA-256 digest for this platform";
        return std::nullopt;
    }
    const std::string entry = spec.library.empty() ? DefaultPk4NativeEntryPath() : spec.library;
    const auto extracted = ExtractNativeModFromPk4({.archive_path = archive_path,
                                                    .cache_root = cache_root,
                                                    .mod_id = mod_id,
                                                    .entry_path = entry,
                                                    .expected_sha256 = *sha},
                                                   policy, error_out);
    if (!extracted)
    {
        return std::nullopt;
    }
    modding::v1::NativePluginSpec extracted_spec{
        .library = extracted->filename().string(),
        .entry = spec.entry,
        .sha256 = sha,
        .platforms = {},
    };
    return Load(extracted->parent_path(), mod_id, extracted_spec, policy, ops, error_out, hooks);
}

} // namespace engine
