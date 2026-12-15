#pragma once

#include "features/mods/v1/manifest.h"
#include "runtime/game.h"
#include "runtime/game_module_loader.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace engine
{

inline constexpr std::uint32_t kNativeModMagic = 0x424F4E4DU; // "BONM"
inline constexpr std::uint32_t kNativeModAbiVersion = 1U;

struct NativeModHost
{
    std::uint32_t magic = kNativeModMagic;
    std::uint32_t abi_version = kNativeModAbiVersion;
    std::uint32_t struct_size = sizeof(NativeModHost);
    const char* mod_id = nullptr;
    const machine::NativeHookSeamOps* hooks = nullptr;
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
         const modding::v1::NativePluginSpec& spec, const NativeModPolicy& policy,
         const machine::SharedLibraryOps& ops, std::string& error_out,
         const machine::NativeHookSeamOps* hooks = nullptr);

    [[nodiscard]] static std::optional<LoadedNativeMod>
    LoadFromPk4(const std::filesystem::path& archive_path, const std::filesystem::path& cache_root,
                std::string_view mod_id, const modding::v1::NativePluginSpec& spec,
                const NativeModPolicy& policy, const machine::SharedLibraryOps& ops,
                std::string& error_out, const machine::NativeHookSeamOps* hooks = nullptr);

    [[nodiscard]] const char* PluginName() const noexcept { return m_descriptor.plugin_name; }

    [[nodiscard]] const char* PluginVersion() const noexcept { return m_descriptor.plugin_version; }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

private:
    void Release() noexcept;

    void* m_handle = nullptr;
    machine::SharedLibraryOps m_ops{};
    NativeModDescriptor m_descriptor{};
    std::filesystem::path m_path;
};

} // namespace engine
