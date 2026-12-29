#pragma once

#include "sdk/runtime/game.h"
#include "sdk/runtime/module_abi.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace modding
{

struct NativePluginSpec;
struct ModPack;

inline constexpr std::uint32_t kNativeModMagic = 0x424F4E4DU; // "BONM"
inline constexpr std::uint32_t kNativeModABIVersion = 1U;

struct NativeModHost
{
    std::uint32_t magic = kNativeModMagic;
    std::uint32_t abi_version = kNativeModABIVersion;
    std::uint32_t struct_size = sizeof(NativeModHost);
    const char* mod_id = nullptr;
    const runtime::NativeHookSeamOps* hooks = nullptr;

    // Check struct_size before using this extension. Context remains valid through on_shutdown.
    const void* asset_context = nullptr;
    bool (*asset_size)(const void*, const char* path, std::uint64_t* size) noexcept = nullptr;
    bool (*read_asset)(const void*, const char* path, std::uint64_t offset, void* buffer,
                       std::size_t capacity, std::size_t* bytes_read) noexcept = nullptr;
};

struct NativeModDescriptor
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::uint32_t struct_size = 0U;
    const char* plugin_name = nullptr;
    const char* plugin_version = nullptr;
    void (*on_shutdown)() noexcept = nullptr;
};

using NativeModInitFn = bool (*)(const NativeModHost* host, NativeModDescriptor* descriptor_out);

struct NativeModPolicy
{
    bool allow_native_mods = false;
    bool vanilla = false;
    bool from_untrusted_pack = false;
    bool hardcore = false;
};

struct NativeExtractRequest
{
    std::filesystem::path archive_path{};
    std::filesystem::path cache_root{};
    std::string_view mod_id{};
    std::string_view entry_path{};
    std::string_view expected_sha256{};
};

[[nodiscard]] std::string_view CurrentNativePlatform() noexcept;
[[nodiscard]] std::string_view CurrentNativeExtension() noexcept;
[[nodiscard]] std::string
DefaultPk4NativeEntryPath(std::string_view platform = CurrentNativePlatform());

[[nodiscard]] std::optional<std::filesystem::path>
ExtractNativeModFromPk4(const NativeExtractRequest& request, const NativeModPolicy& policy,
                        std::string& error_out);

class LoadedNativeMod
{
public:
    LoadedNativeMod() = default;
    ~LoadedNativeMod();

    LoadedNativeMod(const LoadedNativeMod&) = delete;
    LoadedNativeMod& operator=(const LoadedNativeMod&) = delete;

    LoadedNativeMod(LoadedNativeMod&& other) noexcept;
    LoadedNativeMod& operator=(LoadedNativeMod&& other) noexcept;

    // Strict trust gate: untrusted/default Mod Store .pk4 packs NEVER auto-load native binaries,
    // and native plugins require explicit --allow-native-mods (and are always blocked in
    // --vanilla).
    [[nodiscard]] static bool IsAllowed(const NativeModPolicy& policy,
                                        std::string& reason_out) noexcept;

    [[nodiscard]] static std::optional<LoadedNativeMod>
    Load(const std::filesystem::path& mod_root, std::string_view mod_id,
         const modding::NativePluginSpec& spec, const NativeModPolicy& policy,
         const runtime::SharedLibraryOps& ops, std::string& error_out,
         const runtime::NativeHookSeamOps* hooks = nullptr);

    [[nodiscard]] static std::optional<LoadedNativeMod>
    LoadFromPk4(const std::filesystem::path& archive_path, const std::filesystem::path& cache_root,
                std::string_view mod_id, const modding::NativePluginSpec& spec,
                const NativeModPolicy& policy, const runtime::SharedLibraryOps& ops,
                std::string& error_out, const runtime::NativeHookSeamOps* hooks = nullptr);

    [[nodiscard]] const char* PluginName() const noexcept { return m_descriptor.plugin_name; }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

private:
    static std::optional<LoadedNativeMod>
    LoadImpl(const std::filesystem::path& mod_root, std::string_view mod_id,
             const NativePluginSpec& spec, const NativeModPolicy& policy,
             const runtime::SharedLibraryOps& ops, std::string& error_out,
             const runtime::NativeHookSeamOps* hooks, const std::filesystem::path& archive);
    void Release() noexcept;
    std::shared_ptr<ModPack> m_assets;

    void* m_handle = nullptr;
    runtime::SharedLibraryOps m_ops{};
    NativeModDescriptor m_descriptor{};
    std::filesystem::path m_path;
};

} // namespace modding
