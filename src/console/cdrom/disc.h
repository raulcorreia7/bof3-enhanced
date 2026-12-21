#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core
{
class Arena;
}

namespace psx
{
inline constexpr std::uint32_t kRawSectorSize = 2352;
inline constexpr std::uint32_t kSectorSize = 2048;
inline constexpr std::uint32_t kSectorDataOffset = 24; // Mode 2 sync, header and subheader
inline constexpr std::uint32_t kXaSectorSize = 2336;

inline constexpr std::array<std::uint8_t, 12> kSectorSync = {0,    0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                             0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};

struct DiscCacheStats
{
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;

    [[nodiscard]] double HitRatePct() const noexcept
    {
        const std::uint64_t total = hits + misses;
        if (total == 0U)
        {
            return 0.0;
        }
        return (static_cast<double>(hits) * 100.0) / static_cast<double>(total);
    }
};

struct DiscCatalogEntry
{
    std::string_view path;
    std::uint32_t lba;
    std::uint32_t size;
    std::string_view sha1;
    bool raw_xa;
};

struct DiscCatalog
{
    std::string_view serial;
    std::span<const DiscCatalogEntry> files;
};

struct DiscFile
{
    std::uint32_t lba;
    std::uint32_t size;
};

// A read-only, path-addressed snapshot of disc files. Paths are normalized using
// NormalizeDiscPath. Providers expose raw file bytes (including XA subheaders).
struct DiscFileEntry
{
    std::string path;
    std::uint32_t size;
};

class IDiscFileSystem
{
public:
    virtual ~IDiscFileSystem() = default;

    [[nodiscard]] virtual std::vector<DiscFileEntry> Files() const = 0;
    virtual std::size_t ReadAt(std::string_view path, std::uint64_t offset,
                               std::span<std::uint8_t> out) = 0;
    [[nodiscard]] virtual std::string Describe() const = 0;
};

// Checked replacements for disc data also compiled into native overlays.
// Each byte view lives as long as its mounted archive.
struct NativeAsset
{
    std::uint32_t key = 0;
    std::span<const std::uint8_t> bytes{};
};

class IDiscSource
{
public:
    IDiscSource() = default;
    IDiscSource(const IDiscSource&) = delete;
    IDiscSource& operator=(const IDiscSource&) = delete;
    virtual ~IDiscSource() = default;

    virtual std::optional<DiscFile> Find(std::string_view path) = 0;

    // A verified, reduced folder may omit the executables. Their positions
    // are still useful for drive timing, but their bytes must stay unreadable.
    [[nodiscard]] virtual std::string_view DataSerial() const { return {}; }

    virtual std::optional<DiscFile> TimingExtent(std::string_view path) { return Find(path); }

    virtual bool ReadSector(std::uint32_t lba, std::uint8_t* raw) = 0;

    /// Returns a read-only view of @p lba (zero-copy when memory-mapped; uses @p scratch
    /// otherwise).
    virtual std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch)
    {
        return ReadSector(lba, scratch.data()) ? std::span<const std::uint8_t>(scratch)
                                               : std::span<const std::uint8_t>{};
    }

    [[nodiscard]] virtual std::span<const NativeAsset> NativeAssets() const { return {}; }

    virtual void BindSlotLbas(std::span<const std::uint32_t> /*slot_lbas*/) {}

    // Replay selection for an image, a raw data track or a mixed directory.
    [[nodiscard]] virtual std::filesystem::path Cue() const { return {}; }

    [[nodiscard]] virtual std::uint32_t TotalSectors() const { return 0U; }

    [[nodiscard]] virtual DiscCacheStats CacheStats() const { return {}; }

    [[nodiscard]] virtual std::string Describe() const = 0;

    // Optional native-rate signed LE16 samples for a filtered XA audio sector.
    // The disc bytes and physical sector schedule always remain authoritative.
    [[nodiscard]] virtual std::vector<std::uint8_t>
    XaPcm(std::uint32_t /*lba*/, std::span<const std::uint8_t> /*raw*/) const
    {
        return {};
    }

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path);
};

std::unique_ptr<IDiscSource> OpenSectorImage(std::unique_ptr<IDiscSource> source);
std::unique_ptr<IDiscSource> OpenDiscImage(const std::filesystem::path& path, DiscCatalog catalog);
std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue);

// A single raw MODE2/2352 data track, starting at sector zero.
std::unique_ptr<IDiscSource> OpenBinImage(const std::filesystem::path& bin);

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe);

// Adapt a virtual file tree to the legacy sector-based disc interface.
std::unique_ptr<IDiscSource> OpenFileDisc(std::unique_ptr<IDiscFileSystem> files,
                                          std::string_view boot_exe, DiscCatalog catalog = {});

std::unique_ptr<IDiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                               std::string_view boot_exe, DiscCatalog catalog = {},
                                               std::string_view prefix = {});

std::unique_ptr<IDiscSource> OpenMixedTree(const std::filesystem::path& root,
                                           const std::filesystem::path& cue,
                                           std::string_view boot_exe, DiscCatalog catalog);

std::unique_ptr<IDiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                        std::string_view boot_exe, DiscCatalog catalog = {});

// An explicit selection is exclusive. Automatic search never probes a parent directory.
std::unique_ptr<IDiscSource> LocateDisc(const std::filesystem::path& selection,
                                        std::span<const std::filesystem::path> search_dirs,
                                        std::string_view boot_exe, DiscCatalog catalog = {});

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw);

std::string NormalizeDiscPath(std::string_view path);
std::string_view NormalizeDiscPathInto(std::string_view path, core::Arena& arena) noexcept;
[[nodiscard]] std::optional<std::string> SerialInSystemCnf(std::string_view text);

struct DiscVerifyResult
{
    bool ok = false;
    std::optional<std::string> found_serial;
    std::string reason;
};

[[nodiscard]] DiscVerifyResult VerifyDisc(IDiscSource& disc, std::string_view expected_serial,
                                          std::string_view boot_exe);

}
