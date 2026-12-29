#include "engine/modding/native_mod_loader.h"

#include "engine/assets/asset_source.h"
#include "engine/assets/pack_archive.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/core/text/strings.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/script/manifest.h"
#include "engine/platform/os/os.h"
#include "engine/runtime/game_module_loader.h"
#include "sdk/runtime/game.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace modding
{
namespace
{

std::optional<std::filesystem::path> ResolveSafeLibraryPath(const std::filesystem::path& mod_root,
                                                            std::string_view relative_lib,
                                                            std::string& error_out)
{
    const auto normalized = runtime::AssetSource::NormalizePath(relative_lib);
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
                                core::fs::PathUTF8(mod_root));
        return std::nullopt;
    }
    const std::filesystem::path joined = root_canon / *normalized;
    const auto link_status = core::os::LinkStatus(joined, ec);
    if (ec || std::filesystem::is_symlink(link_status) ||
        !std::filesystem::is_regular_file(link_status))
    {
        error_out = std::format("native library \"{}\" is missing, a symlink, or not a file",
                                core::fs::PathUTF8(joined));
        return std::nullopt;
    }
    auto resolved = std::filesystem::canonical(joined, ec);
    if (ec)
    {
        error_out = std::format("cannot resolve native library \"{}\"", core::fs::PathUTF8(joined));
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
    const std::string display = core::fs::PathUTF8(path);
    if (descriptor.magic != kNativeModMagic)
    {
        error_out = std::format("native mod \"{}\" magic mismatch (expected {:#x}, got {:#x})",
                                display, kNativeModMagic, descriptor.magic);
        return false;
    }
    if (descriptor.abi_version != kNativeModABIVersion)
    {
        error_out = std::format("native mod \"{}\" ABI version mismatch (expected {}, got {})",
                                display, kNativeModABIVersion, descriptor.abi_version);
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

bool VerifyLibrarySHA256(const std::filesystem::path& library_path,
                         const std::optional<std::string>& expected_sha256, std::string& error_out)
{
    if (!expected_sha256)
    {
        return true;
    }
    const auto bytes = core::fs::MappedFile::Open(library_path, true);
    if (!bytes.IsOpen())
    {
        error_out = std::format(R"(cannot map native library "{}" for verification)",
                                core::fs::PathUTF8(library_path));
        return false;
    }
    if (core::hash::Sha256::Hex(bytes.Bytes()) != *expected_sha256)
    {
        error_out = std::format(R"(native library "{}" SHA-256 mismatch)",
                                core::fs::PathUTF8(library_path));
        return false;
    }
    return true;
}

#ifdef ENHANCED_PK4
bool NativeAssetSize(const void* context, const char* path, std::uint64_t* size) noexcept
{
    if (!context || !path || !size)
    {
        return false;
    }
    const auto result = PackAssetSize(*static_cast<const ModPack*>(context), path);
    if (!result)
    {
        return false;
    }
    *size = *result;
    return true;
}

bool NativeReadAsset(const void* context, const char* path, std::uint64_t offset, void* buffer,
                     std::size_t capacity, std::size_t* bytes_read) noexcept
{
    if (!context || !path || !bytes_read || (!buffer && capacity != 0))
    {
        return false;
    }
    const auto result = ReadPackAssetAt(*static_cast<const ModPack*>(context), path, offset,
                                        {static_cast<std::byte*>(buffer), capacity});
    if (!result)
    {
        return false;
    }
    *bytes_read = *result;
    return true;
}
#endif

bool InitializeNativePlugin(const std::filesystem::path& library_path, std::string_view mod_id,
                            std::string_view entry_symbol, void* handle,
                            const runtime::SharedLibraryOps& ops,
                            const runtime::NativeHookSeamOps* hooks, const ModPack* assets,
                            NativeModDescriptor& descriptor_out, std::string& error_out)
{
    std::string loader_error;
    const std::string sym_name(entry_symbol);
    const runtime::SharedLibraryOps::FunctionPtr raw_symbol =
        ops.find_function(handle, sym_name.c_str(), loader_error);
    if (raw_symbol == nullptr)
    {
        error_out = std::format(R"(native mod "{}" is missing entry symbol "{}": {})",
                                core::fs::PathUTF8(library_path), entry_symbol, loader_error);
        return false;
    }

    const std::string mod_id_str(mod_id);
    const NativeModHost host{
        .mod_id = mod_id_str.c_str(),
        .hooks = hooks,
        .asset_context = assets,
#ifdef ENHANCED_PK4
        .asset_size = NativeAssetSize,
        .read_asset = NativeReadAsset,
#endif
    };
    const auto init_fn = reinterpret_cast<NativeModInitFn>(raw_symbol);
    if (!init_fn(&host, &descriptor_out))
    {
        error_out =
            std::format(R"(native mod "{}" rejected host ABI)", core::fs::PathUTF8(library_path));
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
    : m_assets(std::move(other.m_assets)), m_handle(other.m_handle), m_ops(other.m_ops),
      m_descriptor(other.m_descriptor), m_path(std::move(other.m_path))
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
        m_assets = std::move(other.m_assets);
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
        reason_out = "untrusted pack archives cannot auto-load native binaries";
        return false;
    }
    reason_out.clear();
    return true;
}

std::optional<LoadedNativeMod>
LoadedNativeMod::Load(const std::filesystem::path& mod_root, std::string_view mod_id,
                      const modding::NativePluginSpec& spec, const NativeModPolicy& policy,
                      const runtime::SharedLibraryOps& ops, std::string& error_out,
                      const runtime::NativeHookSeamOps* hooks)
{
    return LoadImpl(mod_root, mod_id, spec, policy, ops, error_out, hooks, {});
}

std::optional<LoadedNativeMod> LoadedNativeMod::LoadImpl(
    const std::filesystem::path& mod_root, std::string_view mod_id, const NativePluginSpec& spec,
    const NativeModPolicy& policy, const runtime::SharedLibraryOps& ops, std::string& error_out,
    const runtime::NativeHookSeamOps* hooks, const std::filesystem::path& archive)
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
    if (!library_path || !VerifyLibrarySHA256(*library_path, spec.sha256, error_out))
    {
        return std::nullopt;
    }

    std::string loader_error;
    void* const handle = ops.open(*library_path, loader_error);
    if (handle == nullptr)
    {
        error_out = std::format(R"(failed to load native mod "{}": {})",
                                core::fs::PathUTF8(*library_path), loader_error);
        return std::nullopt;
    }

    LoadedNativeMod loaded;
    loaded.m_assets = std::make_shared<ModPack>();
    loaded.m_assets->source_path = archive.empty() ? mod_root : archive;
    loaded.m_assets->from_archive = !archive.empty();
    NativeModDescriptor descriptor{};
    if (!InitializeNativePlugin(*library_path, mod_id, spec.entry, handle, ops, hooks,
                                loaded.m_assets.get(), descriptor, error_out))
    {
        ops.close(handle);
        return std::nullopt;
    }

    loaded.m_handle = handle;
    loaded.m_ops = ops;
    loaded.m_descriptor = descriptor;
    loaded.m_path = *library_path;
    return loaded;
}

std::string_view CurrentNativePlatform() noexcept
{
    return core::kPlatformTriple.empty() ? "unknown" : core::kPlatformTriple;
}

std::string_view CurrentNativeExtension() noexcept
{
    return core::os::SharedLibraryExtension();
}

std::string DefaultPk4NativeEntryPath(std::string_view platform)
{
    return std::format("native/{}/mod.{}", platform, CurrentNativeExtension());
}

namespace
{
#ifdef ENHANCED_PK4
constexpr std::size_t kNativeSHA256HexLen = 64U;

bool HasAllowedNativeExtension(std::string_view entry) noexcept
{
    return entry.ends_with(".so") || entry.ends_with(".dll") || entry.ends_with(".dylib");
}

bool RejectSymlink(const std::filesystem::path& path, std::string& error_out)
{
    std::error_code ec;
    const auto st = core::os::LinkStatus(path, ec);
    if (!ec && std::filesystem::is_symlink(st))
    {
        error_out =
            std::format(R"(refusing symlink in native cache: "{}")", core::fs::PathUTF8(path));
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
        error_out = std::format(R"(cannot restrict permissions on "{}": {})",
                                core::fs::PathUTF8(path), ec.message());
        return false;
    }
    return true;
}
#endif

std::optional<std::string> ResolvePlatformSha(const modding::NativePluginSpec& spec)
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
    if (request.cache_root.empty() ||
        !core::string::IsHexDigest(request.expected_sha256, kNativeSHA256HexLen, false))
    {
        error_out = "pack archive native extraction requires a cache directory and pinned SHA-256";
        return std::nullopt;
    }
    auto normalized = runtime::AssetSource::NormalizePath(request.entry_path);
    if (!normalized || !normalized->starts_with("native/") ||
        !HasAllowedNativeExtension(*normalized))
    {
        error_out = std::format(R"(unsafe pack archive native entry "{}")", request.entry_path);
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
    if (!std::filesystem::is_regular_file(core::os::LinkStatus(target, ec)) || ec ||
        !VerifyLibrarySHA256(target, expected, error_out))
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
    const auto archive = runtime::PackArchive::Open(request.archive_path);
    if (!archive)
    {
        error_out = std::format(R"(cannot open pack archive "{}")",
                                core::fs::PathUTF8(request.archive_path));
        return std::nullopt;
    }
    auto bytes = archive->ReadAll(normalized);
    if (!bytes || bytes->empty())
    {
        error_out = std::format(R"(missing native binary "{}" in "{}")", normalized,
                                core::fs::PathUTF8(request.archive_path));
        return std::nullopt;
    }
    if (core::hash::Sha256::Hex(*bytes) != request.expected_sha256)
    {
        error_out = std::format(R"(pack archive native binary "{}" SHA-256 mismatch)", normalized);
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
    return core::fs::WriteFileAtomic(target, data, &error_out) &&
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
    error_out = "pack archive support is disabled in this build";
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
                             const modding::NativePluginSpec& spec, const NativeModPolicy& policy,
                             const runtime::SharedLibraryOps& ops, std::string& error_out,
                             const runtime::NativeHookSeamOps* hooks)
{
    const auto sha = ResolvePlatformSha(spec);
    if (!sha)
    {
        error_out = "pack archive native mod requires a pinned SHA-256 digest for this platform";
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
    modding::NativePluginSpec extracted_spec{
        .library = extracted->filename().string(),
        .entry = spec.entry,
        .sha256 = sha,
        .platforms = {},
    };
    return LoadImpl(extracted->parent_path(), mod_id, extracted_spec, policy, ops, error_out, hooks,
                    archive_path);
}

} // namespace runtime
