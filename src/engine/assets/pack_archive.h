#pragma once

#include "engine/core/fs/fs.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
inline constexpr std::string_view kPackExtension = core::fs::kPackExtension;
inline constexpr std::string_view kLegacyPackExtension = core::fs::kLegacyPackExtension;

using core::fs::HasPackSuffix;
using core::fs::IsPackExtension;
using core::fs::IsPackFilePath;
using core::fs::IsPrimaryPackExtension;

struct PackLimits
{
    static constexpr std::size_t kDefaultMaxEntries = 65536UZ;
    static constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    static constexpr std::uint64_t kDefaultMaxFileBytes = 64ULL * kMiB;
    static constexpr std::uint64_t kDefaultMaxTotalBytes = 1024ULL * kMiB;
    static constexpr std::uint64_t kDefaultMaxRatio = 1000ULL;

    std::size_t max_entries = kDefaultMaxEntries;
    std::uint64_t max_file_size = kDefaultMaxFileBytes; // uncompressed, per entry
    std::uint64_t max_total_size = kDefaultMaxTotalBytes; // uncompressed, whole archive
    std::uint64_t max_ratio = kDefaultMaxRatio; // uncompressed / compressed, per entry
};

inline constexpr std::size_t kModArchiveMaxEntries = 8192UZ;
inline constexpr std::uint64_t kModArchiveMaxTotalBytes = 256ULL * PackLimits::kMiB;
inline constexpr PackLimits kModArchiveLimits{
    .max_entries = kModArchiveMaxEntries,
    .max_total_size = kModArchiveMaxTotalBytes,
};

enum class PackEntry : std::uint8_t
{
    Missing,
    File,
    Directory,
    Hidden, // a file at an ancestor path hides everything below it
};

// Read-only PK4 (zip) archive. Open checks the central directory once: a malformed archive, an
// entry past a limit, an encrypted entry, an unsafe name or two names for one path fail it. Paths
// are case-insensitive, take '/' or '\' and may carry an ISO 9660 version (";1").
class PackArchive
{
public:
    PackArchive(const PackArchive&) = delete;
    PackArchive& operator=(const PackArchive&) = delete;
    ~PackArchive();

    [[nodiscard]] static std::unique_ptr<const PackArchive> Open(const std::filesystem::path& path,
                                                                 const PackLimits& limits = {});

    [[nodiscard]] std::vector<std::string_view> Files() const;
    [[nodiscard]] PackEntry Find(std::string_view path) const;
    // Size of a file; nullopt for a directory, a missing file or an invalid path.
    [[nodiscard]] std::optional<std::uint64_t> FileSize(std::string_view path) const;
    [[nodiscard]] std::optional<std::vector<std::byte>> ReadAll(std::string_view path,
                                                                std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> Read(std::string_view path, std::uint64_t offset,
                                                  std::span<std::byte> out) const;

private:
    friend class PackSet;
    struct State;
    explicit PackArchive(std::unique_ptr<State> state);
    std::unique_ptr<State> m_state;
};

// Ordered packs; the last added that claims a path decides it.
class PackSet
{
public:
    PackSet();
    ~PackSet();

    PackSet(const PackSet&) = delete;
    PackSet& operator=(const PackSet&) = delete;

    void Add(std::unique_ptr<const PackArchive> pack);

    // A media subsystem can retain just the validated archives it consumes.
    [[nodiscard]] std::span<const std::shared_ptr<const PackArchive>> Archives() const noexcept
    {
        return m_packs;
    }

    // Related assets such as a texture and its masks must come from the same archive.
    [[nodiscard]] const PackArchive* Resolve(std::string_view path) const;
    [[nodiscard]] PackEntry Find(std::string_view path) const;
    [[nodiscard]] std::optional<std::uint64_t> FileSize(std::string_view path) const;
    [[nodiscard]] std::optional<std::vector<std::byte>> ReadAll(std::string_view path,
                                                                std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> Read(std::string_view path, std::uint64_t offset,
                                                  std::span<std::byte> out) const;
    [[nodiscard]] std::vector<std::string> Enumerate(std::string_view directory = {}) const;

private:
    struct IndexState;
    void EnsureIndex() const;
    template <typename FastFn, typename SlowFn>
    auto WithResolvedFile(std::string_view path, FastFn&& fast_fn, SlowFn&& slow_fn) const;

    std::vector<std::shared_ptr<const PackArchive>> m_packs;
    mutable std::unique_ptr<IndexState> m_index_state;
};
} // namespace runtime
