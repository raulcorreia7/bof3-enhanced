#include "compat/psx/cdrom/bcd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/memory.h"
#include "engine/core/memory/raii.h"
#include "engine/core/memory/string_map.h"
#include <sha1.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kLeadIn = 150;
constexpr std::uint8_t kSubmodeData = 0x08;

constexpr std::size_t kHeaderOffset = kSectorSync.size();
constexpr std::size_t kHeaderModeOffset = 3;
constexpr std::size_t kSubheaderOffset = 16;
constexpr std::size_t kSubheaderBytes = 8;

using FileHandle = core::memory::UniqueFile;

template <typename V> using DiscPathMap = core::memory::StringMap<V>;

struct TreeFile
{
    std::string path;
    std::uint32_t lba = 0;
    std::uint32_t size = 0;
    std::uint64_t allocation_end = 0;
};

bool IsXa(const TreeFile& file)
{
    const std::string_view path = file.path;
    return (path.ends_with(".STR") || path.ends_with(".XA")) && file.size % kXaSectorSize == 0;
}

std::uint32_t LogicalSize(const TreeFile& file)
{
    return IsXa(file) ? file.size / kXaSectorSize * kSectorSize : file.size;
}

std::uint64_t EndLba(const TreeFile& file)
{
    if (file.allocation_end)
    {
        return file.allocation_end;
    }
    const std::uint32_t unit = IsXa(file) ? kXaSectorSize : kSectorSize;
    const std::uint64_t size = file.size;
    return file.lba + std::max<std::uint64_t>(1U, (size + unit - 1U) / unit);
}

bool IsDiscContentPath(std::string_view path)
{
    const std::size_t slashes = static_cast<std::size_t>(std::ranges::count(path, '/'));
    if (path.starts_with("BIN/") && slashes == 2)
    {
        return path.ends_with(".EMI") || path.ends_with(".STR") || path.ends_with(".XA");
    }
    if (path.starts_with("LOGO/") && slashes == 1)
    {
        return path.ends_with(".STR") || path.ends_with(".EXE");
    }
    return false;
}

bool IsKnownPath(std::string_view path, std::string_view boot_exe)
{
    return path == "SYSTEM.CNF" || (!boot_exe.empty() && path == boot_exe) ||
           IsDiscContentPath(path);
}

std::pair<std::string_view, std::string_view> SplitDirAndName(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    if (slash == std::string_view::npos)
    {
        return {{}, path};
    }
    return {path.substr(0, slash), path.substr(slash + 1)};
}

std::vector<std::string> CollectSubfiles(const DiscPathMap<std::uint32_t>& index)
{
    std::vector<std::string> subfiles;
    for (const auto& [path, _] : index)
    {
        if (IsDiscContentPath(path))
        {
            subfiles.push_back(path);
        }
    }
    if (subfiles.empty())
    {
        for (const auto& [path, _] : index)
        {
            if (path.find('/') != std::string::npos)
            {
                subfiles.push_back(path);
            }
        }
    }
    std::ranges::sort(subfiles, [](const std::string& a, const std::string& b)
                      { return SplitDirAndName(a) < SplitDirAndName(b); });
    return subfiles;
}

class DirectoryDiscFileSystem final : public IDiscFileSystem
{
public:
    explicit DirectoryDiscFileSystem(std::filesystem::path root) : m_root(std::move(root)) {}

    bool IndexFiles(std::string_view boot_exe, std::string_view prefix)
    {
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(m_root, ec), end; !ec && it != end;
             it.increment(ec))
        {
            const auto& entry = *it;
            // Only descend into disc directories. A search root can be a home
            // or installation directory with a large unrelated file tree.
            if (it.depth() == 0 && prefix.empty() && entry.is_directory(ec))
            {
                const auto name = NormalizeDiscPath(entry.path().filename().string());
                if (name != "BIN" && name != "LOGO")
                {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!IndexFile(entry, boot_exe, prefix))
            {
                return false;
            }
        }
        return !ec;
    }

    [[nodiscard]] std::vector<DiscFileEntry> Files() const override
    {
        std::vector<DiscFileEntry> entries;
        entries.reserve(m_index.size());
        for (const auto& [path, file] : m_index)
        {
            entries.push_back({.path = path, .size = file.size});
        }
        return entries;
    }

    std::size_t ReadAt(std::string_view path, std::uint64_t offset,
                       std::span<std::uint8_t> out) override
    {
        if (m_cached_path != path || !m_cached_file)
        {
            const auto found = m_index.find(std::string(path));
            if (found == m_index.end())
            {
                return 0U;
            }
            m_cached_file = core::fs::OpenFile(found->second.path, "rb");
            if (!m_cached_file)
            {
                m_cached_path.clear();
                return 0U;
            }
            m_cached_path = path;
            m_next_offset = 0U;
        }
        if (m_next_offset != offset &&
            !core::fs::SeekFile(m_cached_file.get(), static_cast<std::int64_t>(offset)))
        {
            m_next_offset.reset();
            return 0U;
        }
        const auto count = std::fread(out.data(), 1U, out.size(), m_cached_file.get());
        if (count != out.size())
        {
            // A seek on the next read clears EOF left by a partial read.
            m_next_offset.reset();
            return count;
        }
        m_next_offset = offset + count;
        return count;
    }

    [[nodiscard]] std::string Describe() const override
    {
        return "extracted disc " + m_root.string();
    }

private:
    bool IndexFile(const std::filesystem::directory_entry& entry, std::string_view boot_exe,
                   std::string_view prefix)
    {
        std::error_code ec;
        const auto relative = entry.path().lexically_relative(m_root).generic_string();
        const auto path = std::string(prefix) + NormalizeDiscPath(relative);
        if (!entry.is_regular_file(ec))
        {
            if (IsKnownPath(path, boot_exe))
            {
                core::Log::Error("disc", "expected a regular extracted file for {}", path);
                return false;
            }
            return true;
        }
        const auto bytes = entry.file_size(ec);
        if (ec || !std::in_range<std::uint32_t>(bytes))
        {
            if (IsKnownPath(path, boot_exe))
            {
                core::Log::Warn("disc", "invalid extracted file size for {}", path);
                return false;
            }
            return true;
        }
        m_index.emplace(path, DiskFile{entry.path(), static_cast<std::uint32_t>(bytes)});
        return true;
    }

    struct DiskFile
    {
        std::filesystem::path path;
        std::uint32_t size;
    };

    std::filesystem::path m_root;
    // Keep aliases visible to the same duplicate check used for virtual providers.
    std::multimap<std::string, DiskFile> m_index;
    std::string m_cached_path;
    FileHandle m_cached_file;
    std::optional<std::uint64_t> m_next_offset;
};

class FileDiscSource final : public IDiscSource
{
public:
    FileDiscSource(std::unique_ptr<IDiscFileSystem> source, std::string_view boot_exe)
        : m_source(std::move(source)), m_boot_exe(NormalizeDiscPath(boot_exe))
    {
    }

    bool Initialize(DiscCatalog catalog, const std::filesystem::path& cue = {})
    {
        for (const DiscFileEntry& entry : m_source->Files())
        {
            const auto [it, inserted] = m_index.emplace(NormalizeDiscPath(entry.path), entry.size);
            const auto& path = it->first;
            if (!inserted && IsKnownPath(path, m_boot_exe))
            {
                core::Log::Warn("disc", "duplicate extracted disc path {}", path);
                return false;
            }
        }
        if (!catalog.files.empty())
        {
            if (!cue.empty())
            {
                BindFallback(cue, catalog);
            }
            return BindCatalog(catalog);
        }
        std::vector<std::pair<std::string_view, std::uint32_t>> sorted_files;
        sorted_files.reserve(m_index.size());
        for (const auto& [path, size] : m_index)
        {
            sorted_files.emplace_back(path, size);
        }
        std::ranges::sort(sorted_files, {}, &std::pair<std::string_view, std::uint32_t>::first);
        std::uint32_t next_lba = 0;
        m_files.reserve(sorted_files.size());
        for (const auto& [path, size] : sorted_files)
        {
            m_files.push_back({.path = std::string(path), .lba = next_lba, .size = size});
            const auto end = EndLba(m_files.back());
            if (!std::in_range<std::uint32_t>(end))
            {
                return false;
            }
            next_lba = static_cast<std::uint32_t>(end);
        }
        RebuildPathIndex();
        return true;
    }

    void BindSlotLbas(std::span<const std::uint32_t> slot_lbas) override
    {
        if (m_catalog_bound)
        {
            return;
        }
        // A failed bind must not serve the synthetic layout or a previous slot table.
        m_files.clear();
        m_path_to_file.clear();
        if (slot_lbas.size() < 2)
        {
            core::Log::Warn(
                "disc", "extracted tree slot table has {} entry (need at least 2 for root files)",
                slot_lbas.size());
            return;
        }
        const std::vector<std::string> subfiles = CollectSubfiles(m_index);
        const std::size_t sub_slots = slot_lbas.size() - 2;
        const std::size_t sub_limit = std::min(subfiles.size(), sub_slots);
        if (subfiles.size() != sub_slots)
        {
            core::Log::Warn("disc",
                            "extracted tree has {} subfiles for {} slot LBAs; binding the first {}",
                            subfiles.size(), sub_slots, sub_limit);
        }
        std::vector<TreeFile> bound;
        bound.reserve(sub_limit + 2);
        for (std::size_t i = 0; i < sub_limit; ++i)
        {
            bound.push_back(
                {.path = subfiles[i], .lba = slot_lbas[i], .size = m_index.at(subfiles[i])});
        }
        BindRoot(bound, m_index, "SYSTEM.CNF", slot_lbas[slot_lbas.size() - 2]);
        if (!m_boot_exe.empty())
        {
            BindRoot(bound, m_index, m_boot_exe, slot_lbas[slot_lbas.size() - 1]);
        }
        std::ranges::sort(bound, {}, &TreeFile::lba);
        std::uint64_t next_lba = 0;
        for (const TreeFile& file : bound)
        {
            const auto end = EndLba(file);
            if (file.lba < next_lba || !std::in_range<std::uint32_t>(end))
            {
                core::Log::Warn("disc", "invalid extracted disc extent for {}", file.path);
                return;
            }
            next_lba = end;
        }
        m_files = std::move(bound);
        RebuildPathIndex();
    }

    [[nodiscard]] std::string_view DataSerial() const override { return m_data_serial; }

    std::optional<DiscFile> TimingExtent(std::string_view path) override
    {
        const auto missing = m_absent.find(NormalizeDiscPath(path));
        return missing == m_absent.end() ? Find(path) : missing->second;
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        const std::string want = NormalizeDiscPath(path);
        const auto it = m_path_to_file.find(want);
        if (it == m_path_to_file.end())
        {
            const auto absent = m_absent.find(want);
            return m_fallback && absent != m_absent.end() ? std::optional{absent->second}
                                                          : std::nullopt;
        }
        const TreeFile& file = m_files[it->second];
        const auto size = LogicalSize(file);
        // Keep the existing limit for SYSTEM.CNF, read in full during disc verification.
        // The boot and logo loaders still round executable sizes up to sectors in 32 bits.
        if (size > std::numeric_limits<std::uint32_t>::max() - (kSectorSize - 1U) &&
            (file.path == "SYSTEM.CNF" || file.path == m_boot_exe || file.path.ends_with(".EXE")))
        {
            return std::nullopt;
        }
        return DiscFile{.lba = file.lba, .size = size};
    }

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path) override
    {
        const std::string want = NormalizeDiscPath(path);
        const auto it = m_path_to_file.find(want);
        if (it == m_path_to_file.end())
        {
            return m_fallback ? m_fallback->ReadFile(path) : std::nullopt;
        }
        const TreeFile& file = m_files[it->second];
        if (IsXa(file))
        {
            return IDiscSource::ReadFile(path);
        }
        const auto size = LogicalSize(file);
        constexpr std::size_t kMaxReadBytes = 128UZ * 1024UZ * 1024UZ;
        if (size == 0U || size > kMaxReadBytes)
        {
            return std::nullopt;
        }
        std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
        if (m_source->ReadAt(file.path, 0U, data) != data.size())
        {
            return std::nullopt;
        }
        return data;
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) override
    {
        const auto next = std::ranges::upper_bound(m_files, lba, {}, &TreeFile::lba);
        if (next == m_files.begin() || lba >= EndLba(*std::prev(next)))
        {
            return m_fallback ? m_fallback->SectorView(lba, scratch)
                              : std::span<const std::uint8_t>{};
        }

        const TreeFile& file = *std::prev(next);
        const std::uint32_t unit = IsXa(file) ? kXaSectorSize : kSectorSize;
        const std::uint64_t offset = static_cast<std::uint64_t>(lba - file.lba) * unit;
        if (offset >= file.size)
        {
            return {};
        }

        std::array<std::uint8_t, kXaSectorSize> payload{};
        const std::size_t want_bytes =
            static_cast<std::size_t>(std::min<std::uint64_t>(file.size - offset, unit));
        const auto bytes = std::span(payload).first(want_bytes);
        if (m_source->ReadAt(file.path, offset, bytes) != bytes.size())
        {
            return {};
        }

        ComposeSector(lba, bytes, scratch.data());
        return scratch;
    }

    bool ReadSectorsPayload(std::uint32_t start_lba, std::span<std::uint8_t> out) override
    {
        if (out.empty())
        {
            return true;
        }
        const auto next = std::ranges::upper_bound(m_files, start_lba, {}, &TreeFile::lba);
        if (next == m_files.begin() || start_lba >= EndLba(*std::prev(next)))
        {
            return m_fallback ? m_fallback->ReadSectorsPayload(start_lba, out) : false;
        }
        const TreeFile& file = *std::prev(next);
        if (!IsXa(file))
        {
            const std::uint64_t offset =
                static_cast<std::uint64_t>(start_lba - file.lba) * kSectorSize;
            const std::uint64_t padded_size =
                ((static_cast<std::uint64_t>(file.size) + (kSectorSize - 1U)) / kSectorSize) *
                kSectorSize;
            if (offset < file.size && offset + out.size() <= padded_size)
            {
                const std::size_t file_bytes = static_cast<std::size_t>(
                    std::min<std::uint64_t>(out.size(), file.size - offset));
                if (m_source->ReadAt(file.path, offset, out.first(file_bytes)) != file_bytes)
                {
                    return false;
                }
                if (file_bytes < out.size())
                {
                    std::memset(out.data() + file_bytes, 0, out.size() - file_bytes);
                }
                return true;
            }
        }
        return IDiscSource::ReadSectorsPayload(start_lba, out);
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (!raw)
        {
            return false;
        }
        const auto view =
            SectorView(lba, std::span<std::uint8_t, kRawSectorSize>(raw, kRawSectorSize));
        if (view.size() != kRawSectorSize)
        {
            return false;
        }
        if (view.data() != raw)
        {
            std::ranges::copy(view, raw);
        }
        return true;
    }

    [[nodiscard]] std::uint32_t TotalSectors() const override
    {
        if (m_fallback)
        {
            return m_fallback->TotalSectors();
        }
        return m_files.empty() ? 0U : static_cast<std::uint32_t>(EndLba(m_files.back()));
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_mixed_root; }

    [[nodiscard]] DiscCacheStats CacheStats() const override
    {
        return m_fallback ? m_fallback->CacheStats() : DiscCacheStats{};
    }

    [[nodiscard]] std::string Describe() const override
    {
        return m_fallback ? m_source->Describe() + " over " + m_fallback->Describe()
                          : m_source->Describe();
    }

private:
    bool Matches(const DiscCatalogEntry& file, std::uint32_t size)
    {
        if (size != file.size)
        {
            return false;
        }
        constexpr std::size_t kChunk = 16'384;
        // The NTSC-U manifest identifies original files by SHA-1.
        SHA1 hash;
        std::string buffer;
        std::size_t offset = 0;
        while (offset < file.size)
        {
            buffer.resize(std::min(kChunk, file.size - offset));
            const std::span bytes{reinterpret_cast<std::uint8_t*>(buffer.data()), buffer.size()};
            if (m_source->ReadAt(file.path, offset, bytes) != bytes.size())
            {
                return false;
            }
            hash.update(buffer);
            offset += bytes.size();
        }
        return hash.final() == file.sha1;
    }

    void BindFallback(const std::filesystem::path& cue, DiscCatalog catalog)
    {
        const auto missing = [&](const DiscCatalogEntry& file)
        { return !m_index.contains(file.path); };
        if (std::ranges::none_of(catalog.files, missing))
        {
            return;
        }
        auto image = OpenDiscImage(cue, catalog);
        if (!image || !VerifyDisc(*image, catalog.serial, m_boot_exe).ok)
        {
            core::Log::Warn("disc", "ignoring invalid fallback image {}", cue.string());
            return;
        }
        for (const auto& file : catalog.files)
        {
            if (!missing(file))
            {
                continue;
            }
            const auto extent = image->Find(file.path);
            const TreeFile data{std::string(file.path), file.lba, file.size};
            if (!extent || extent->lba != file.lba || extent->size != LogicalSize(data) ||
                IsXa(data) != file.raw_xa)
            {
                core::Log::Warn("disc", "ignoring fallback with wrong extent for {}", file.path);
                return;
            }
        }
        m_mixed_root = cue.parent_path();
        m_fallback = std::move(image);
    }

    bool BindMissing(const DiscCatalogEntry& file)
    {
        if (!m_fallback && file.path.starts_with("BIN/"))
        {
            core::Log::Error("disc", "missing gameplay file {}", file.path);
            return false;
        }
        const TreeFile absent{std::string(file.path), file.lba, file.size};
        m_absent.emplace(file.path, DiscFile{file.lba, LogicalSize(absent)});
        return true;
    }

    bool BindFile(const DiscCatalogEntry& file, bool reduced, std::string_view serial)
    {
        const auto found = m_index.find(file.path);
        if (found == m_index.end())
        {
            return BindMissing(file);
        }
        const auto& [path, size] = *found;
        // Full imports can replace data within the original allocation. A
        // raw stream still needs complete XA sectors, including subheaders.
        TreeFile data{.path = path, .lba = file.lba, .size = size};
        const auto allocation_end = EndLba({path, file.lba, file.size});
        if ((m_fallback && size == 0) || IsXa(data) != file.raw_xa ||
            EndLba(data) > allocation_end || (reduced && !Matches(file, size)))
        {
            core::Log::Error("disc", "content mismatch for {} in {}", path, serial);
            return false;
        }
        // A shortened extraction still owns every sector of its original allocation.
        data.allocation_end = allocation_end;
        m_files.push_back(std::move(data));
        return true;
    }

    bool BindCatalog(DiscCatalog catalog)
    {
        // A complete tree retains the usual serial check and may contain local edits.
        // Without boot metadata, only accept the complete, verified gameplay profile.
        const bool reduced = !m_index.contains("SYSTEM.CNF") || !m_index.contains(m_boot_exe);
        m_files.reserve(catalog.files.size());
        for (const auto& file : catalog.files)
        {
            if (!BindFile(file, reduced, catalog.serial))
            {
                return false;
            }
        }
        if (m_fallback)
        {
            core::Log::Info("disc", "{} extracted files over {}", m_files.size(),
                            m_fallback->Describe());
        }
        m_data_serial = reduced && !m_fallback ? catalog.serial : std::string_view{};
        m_catalog_bound = true;
        RebuildPathIndex();
        return true;
    }

    static void BindRoot(std::vector<TreeFile>& bound, const DiscPathMap<std::uint32_t>& index,
                         std::string_view path, std::uint32_t lba)
    {
        const auto found = index.find(path);
        if (found == index.end())
        {
            return;
        }
        bound.push_back({.path = std::string(path), .lba = lba, .size = found->second});
    }

    void RebuildPathIndex()
    {
        m_path_to_file.clear();
        m_path_to_file.reserve(m_files.size());
        for (std::size_t i = 0; i < m_files.size(); ++i)
        {
            m_path_to_file.emplace(m_files[i].path, i);
        }
    }

    std::unique_ptr<IDiscFileSystem> m_source;
    std::unique_ptr<IDiscSource> m_fallback;
    std::filesystem::path m_mixed_root;
    std::string m_boot_exe;
    std::string m_data_serial;
    bool m_catalog_bound = false;
    DiscPathMap<DiscFile> m_absent;
    DiscPathMap<std::uint32_t> m_index;
    std::vector<TreeFile> m_files;
    DiscPathMap<std::size_t> m_path_to_file;
};

}

std::unique_ptr<IDiscSource> OpenFileDisc(std::unique_ptr<IDiscFileSystem> files,
                                          std::string_view boot_exe, DiscCatalog catalog)
{
    if (!files)
    {
        return nullptr;
    }
    auto disc = std::make_unique<FileDiscSource>(std::move(files), boot_exe);
    if (!disc->Initialize(catalog))
    {
        return nullptr;
    }
    return disc;
}

std::unique_ptr<IDiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                               std::string_view boot_exe, DiscCatalog catalog,
                                               std::string_view prefix)
{
    auto files = std::make_unique<DirectoryDiscFileSystem>(root);
    if (!files->IndexFiles(NormalizeDiscPath(boot_exe), prefix))
    {
        return nullptr;
    }
    return OpenFileDisc(std::move(files), boot_exe, catalog);
}

std::unique_ptr<IDiscSource> OpenMixedTree(const std::filesystem::path& root,
                                           const std::filesystem::path& cue,
                                           std::string_view boot_exe, DiscCatalog catalog)
{
    auto files = std::make_unique<DirectoryDiscFileSystem>(root);
    if (!files->IndexFiles(NormalizeDiscPath(boot_exe), {}))
    {
        return nullptr;
    }
    auto disc = std::make_unique<FileDiscSource>(std::move(files), boot_exe);
    if (!disc->Initialize(catalog, cue))
    {
        return nullptr;
    }
    return disc;
}

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw)
{
    core::memory::MemorySet(raw, 0, kRawSectorSize);
    core::memory::MemoryCopy(raw, kSectorSync.data(), kSectorSync.size());

    const std::uint64_t frames = std::uint64_t{lba} + kLeadIn;
    const auto seconds = static_cast<std::uint32_t>(frames / psx::kFramesPerSecond);
    raw[kHeaderOffset + 0] = ToBcd(seconds / psx::kSecondsPerMinute);
    raw[kHeaderOffset + 1] = ToBcd(seconds % psx::kSecondsPerMinute);
    raw[kHeaderOffset + 2] = ToBcd(static_cast<std::uint32_t>(frames % psx::kFramesPerSecond));
    raw[kHeaderOffset + kHeaderModeOffset] = psx::kMode2;

    if (payload.size() == kXaSectorSize)
    {
        core::memory::MemoryCopy(raw + kSubheaderOffset, payload.data(), kXaSectorSize);
        return;
    }

    const std::array<std::uint8_t, kSubheaderBytes> subheader = {0, 0, kSubmodeData, 0,
                                                                 0, 0, kSubmodeData, 0};
    core::memory::MemoryCopy(raw + kSubheaderOffset, subheader.data(), subheader.size());
    core::memory::MemoryCopy(raw + kSectorDataOffset, payload.data(),
                             std::min<std::size_t>(payload.size(), kSectorSize));
}

}
