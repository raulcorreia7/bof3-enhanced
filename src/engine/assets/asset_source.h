#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace runtime
{
struct Game;
}

namespace runtime
{

class BoundedByteLruCache;
class PackSet;

struct AndroidInitContext
{
    void* jni_env = nullptr;
    void* activity = nullptr;
};

struct AssetLimits
{
    std::uint64_t max_file_size = std::numeric_limits<std::uint64_t>::max();
    std::size_t max_mounts = std::numeric_limits<std::size_t>::max();
};

enum class MountPriority : std::uint8_t
{
    Prepend,
    Append,
};

class IAssetSource
{
public:
    static constexpr std::size_t kDefaultMaxEmiEntryBytes = 0U;

    virtual ~IAssetSource() = default;

    [[nodiscard]] virtual bool Exists(std::string_view path) const = 0;
    [[nodiscard]] virtual std::optional<std::uint64_t> FileSize(std::string_view path) const = 0;
    [[nodiscard]] virtual std::optional<std::vector<std::uint8_t>>
    ReadAll(std::string_view path, std::size_t max_bytes = 0U) const = 0;
    [[nodiscard]] virtual std::optional<std::size_t>
    ReadAt(std::string_view path, std::uint64_t offset, std::span<std::uint8_t> out) const = 0;
    [[nodiscard]] virtual std::vector<std::string>
    Enumerate(std::string_view directory = {}) const = 0;
    [[nodiscard]] virtual std::optional<std::vector<std::uint8_t>>
    FindEmiOverride(std::string_view archive, std::size_t entry,
                    std::size_t max_bytes = kDefaultMaxEmiEntryBytes) const = 0;
};

class AssetSource final : public IAssetSource
{
public:
    explicit AssetSource(AssetLimits limits = {});
    ~AssetSource() override;

    AssetSource(const AssetSource&) = delete;
    AssetSource& operator=(const AssetSource&) = delete;
    AssetSource(AssetSource&& other) noexcept;
    AssetSource& operator=(AssetSource&& other) noexcept;

    static void SetAndroidInitContext(AndroidInitContext context) noexcept;

    [[nodiscard]] bool MountStream(std::unique_ptr<IAssetSource> source,
                                   MountPriority priority = MountPriority::Prepend);

    [[nodiscard]] bool HasStream() const noexcept;

    [[nodiscard]] bool Mount(const std::filesystem::path& path,
                             MountPriority priority = MountPriority::Prepend,
                             std::string* error_out = nullptr);

#ifdef ENHANCED_PK4
    [[nodiscard]] bool MountPackSet(std::shared_ptr<const PackSet> packs,
                                    MountPriority priority = MountPriority::Prepend,
                                    std::string* error_out = nullptr);
#endif

    [[nodiscard]] std::size_t
    MountEnabledPacks(std::span<const std::filesystem::path> enabled_packs,
                      std::string* error_out = nullptr);

    [[nodiscard]] std::size_t MountModsDirectory(const std::filesystem::path& mods_dir,
                                                 std::string* error_out = nullptr);

    [[nodiscard]] bool MountLanguages(const std::filesystem::path& languages_path,
                                      std::string* error_out = nullptr);

    void UnmountAll();
    [[nodiscard]] std::size_t MountCount() const noexcept;

    void SetCache(std::shared_ptr<BoundedByteLruCache> cache);
    [[nodiscard]] std::shared_ptr<BoundedByteLruCache> Cache() const noexcept;

    [[nodiscard]] static std::optional<std::filesystem::path>
    ResolveLooseFile(const std::filesystem::path& root, std::string_view path);
    [[nodiscard]] static std::optional<std::string> NormalizePath(std::string_view path);

    [[nodiscard]] static std::optional<std::string> EmiOverridePath(std::string_view archive,
                                                                    std::size_t entry);

    [[nodiscard]] bool Exists(std::string_view path) const override;
    [[nodiscard]] std::optional<std::uint64_t> FileSize(std::string_view path) const override;

    [[nodiscard]] std::optional<std::vector<std::uint8_t>>
    ReadAll(std::string_view path, std::size_t max_bytes = 0U) const override;

    [[nodiscard]] std::optional<std::size_t> ReadAt(std::string_view path, std::uint64_t offset,
                                                    std::span<std::uint8_t> out) const override;

    [[nodiscard]] std::vector<std::string>
    Enumerate(std::string_view directory = {}) const override;

    [[nodiscard]] std::optional<std::vector<std::uint8_t>>
    FindEmiOverride(std::string_view archive, std::size_t entry,
                    std::size_t max_bytes = kDefaultMaxEmiEntryBytes) const override;

private:
    friend class BoundedByteLruCache;
    [[nodiscard]] std::optional<std::vector<std::uint8_t>>
    ReadNormalized(const std::string& normalized, std::size_t max_bytes,
                   BoundedByteLruCache* cache) const;

    struct State;
    std::unique_ptr<State> m_state;
};

// Returns disc untouched when vanilla=true so raw 2352-byte PS1 XA/STR sectors stay bit-exact.
[[nodiscard]] std::unique_ptr<psx::IDiscSource>
WrapDiscWithEmiOverrides(std::unique_ptr<psx::IDiscSource> disc, const runtime::Game& game,
                         std::shared_ptr<const AssetSource> vfs, bool vanilla);

// A reloadable host supplies the active descriptor for the lifetime of the disc.
[[nodiscard]] std::unique_ptr<psx::IDiscSource>
WrapDiscWithEmiOverrides(std::unique_ptr<psx::IDiscSource> disc,
                         std::function<const Game&()> current_game,
                         std::shared_ptr<const AssetSource> vfs, bool vanilla);

} // namespace runtime
