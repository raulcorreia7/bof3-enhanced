#include "engine/asset_source.h"

#include "console/cdrom/disc.h"

#ifndef ENGINE_HAS_PHYSFS
  #include "base/endian.h"
  #include "base/fs.h"
  #include "base/raii.h"
#endif
#include "base/hash.h"
#include "base/os.h"
#include "base/strings.h"
#include "engine/asset_cache.h"
#include "runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#ifndef ENGINE_HAS_PHYSFS
  #include <cstdio>
#endif
#include <filesystem>
#include <format>
#ifndef ENGINE_HAS_PHYSFS
  #include <functional>
#endif
#include <iterator>
#include <limits>
#ifndef ENGINE_HAS_PHYSFS
  #include <map>
#endif
#include <memory>
#include <mutex>
#include <optional>
#ifdef ENGINE_HAS_PHYSFS
  #include <physfs.h>
#elifdef ENHANCED_PK4
  #include <zip.h>
#endif
#include <set>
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
constexpr std::size_t kMaxPathBytes = 4096U;
constexpr std::size_t kMaxComponentBytes = 255U;
#if defined(ENGINE_HAS_PHYSFS) || defined(ENHANCED_PK4)
constexpr std::size_t kReadChunkBytes = 16UZ * 1024UZ;
#endif

std::string PathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

bool IsSeparator(char c) noexcept
{
    return c == '/' || c == '\\';
}

bool IsForbiddenChar(char c) noexcept
{
    constexpr unsigned char kDelete = 0x7FU;
    const auto byte = static_cast<unsigned char>(c);
    return byte < ' ' || byte == kDelete || c == ':' || c == ';';
}

std::string_view StripIsoVersion(std::string_view name) noexcept
{
    const auto mark = name.rfind(';');
    if (mark == std::string_view::npos || mark + 1U == name.size())
    {
        return name;
    }
    const std::string_view digits = name.substr(mark + 1U);
    if (!std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; }))
    {
        return name;
    }
    name = name.substr(0U, mark);
    if (name.size() > 1U && name.ends_with('.'))
    {
        name.remove_suffix(1U);
    }
    return name;
}

bool ValidComponent(std::string_view component) noexcept
{
    return !component.empty() && component != "." && component != ".." &&
           component.size() <= kMaxComponentBytes &&
           std::ranges::none_of(component, IsForbiddenChar);
}

#ifdef ENGINE_HAS_PHYSFS
std::string LastPhysFsError()
{
    const PHYSFS_ErrorCode code = PHYSFS_getLastErrorCode();
    const char* msg = PHYSFS_getErrorByCode(code);
    return msg != nullptr ? std::string(msg) : std::string("unknown PhysFS error");
}

struct PhysFsRuntime
{
    std::mutex mutex;
    bool initialized = false;
    std::uint64_t next_instance_id = 1U;
    AndroidInitContext android_ctx{};

    bool EnsureInitializedLocked(std::string* error_out)
    {
        if (initialized)
        {
            return true;
        }
  #ifdef __ANDROID__
        PHYSFS_AndroidInit android_init{};
        const char* init_arg = nullptr;
        if (android_ctx.jni_env != nullptr && android_ctx.activity != nullptr)
        {
            android_init.jnienv = android_ctx.jni_env;
            android_init.context = android_ctx.activity;
            init_arg = reinterpret_cast<const char*>(&android_init);
        }
        if (PHYSFS_isInit() == 0 && PHYSFS_init(init_arg) == 0)
  #else
        if (PHYSFS_isInit() == 0 && PHYSFS_init(nullptr) == 0)
  #endif
        {
            if (error_out != nullptr)
            {
                *error_out = "PhysFS initialization failed: " + LastPhysFsError();
            }
            return false;
        }
        PHYSFS_permitSymbolicLinks(0);
        initialized = true;
        return true;
    }
};

PhysFsRuntime& Runtime()
{
    static PhysFsRuntime s_runtime;
    return s_runtime;
}

struct PhysFsFileCloser
{
    void operator()(PHYSFS_File* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)PHYSFS_close(file);
        }
    }
};

using UniquePhysFsFile = std::unique_ptr<PHYSFS_File, PhysFsFileCloser>;

struct PhysFsListCloser
{
    void operator()(char** list) const noexcept
    {
        if (list != nullptr)
        {
            PHYSFS_freeList(static_cast<void*>(list));
        }
    }
};

using UniquePhysFsList = std::unique_ptr<char*, PhysFsListCloser>;
#else
struct FallbackEntry
{
    std::uint64_t size = 0U;
    std::uint64_t data_offset = 0U;
    std::uint64_t zip_index = 0U;
};

  #ifdef ENHANCED_PK4
struct LibzipCloser
{
    void operator()(zip_t* archive) const noexcept
    {
        if (archive != nullptr)
        {
            (void)zip_close(archive);
        }
    }
};

using UniqueZipArchive = std::unique_ptr<zip_t, LibzipCloser>;

struct LibzipFileCloser
{
    void operator()(zip_file_t* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)zip_fclose(file);
        }
    }
};

using UniqueZipFile = std::unique_ptr<zip_file_t, LibzipFileCloser>;
  #endif

struct FallbackMount
{
    enum class Kind : std::uint8_t
    {
        Directory,
        Zip,
    };

    Kind kind = Kind::Directory;
    std::filesystem::path root;
  #ifdef ENHANCED_PK4
    UniqueZipArchive zip_handle;
  #endif
    std::map<std::string, FallbackEntry, std::less<>> entries;
};

  #ifndef ENHANCED_PK4
constexpr std::uint32_t kZipLocalSig = 0x04034B50U;
constexpr std::uint32_t kZipCentralSig = 0x02014B50U;
constexpr std::uint32_t kZipEocdSig = 0x06054B50U;
constexpr std::size_t kZipEocdMinSize = 22U;
constexpr std::size_t kZipMaxTailRead = 65557U;
constexpr std::size_t kZipCentralFixedSize = 46U;
constexpr std::size_t kZipLocalFixedSize = 30U;
  #endif

std::optional<std::filesystem::path> ResolveNoSymlinkChild(const std::filesystem::path& root,
                                                           std::string_view normalized)
{
    std::filesystem::path cur = root;
    std::string_view rem = normalized;
    std::error_code ec;
    while (!rem.empty())
    {
        const std::size_t slash = rem.find('/');
        const std::string_view part = slash == std::string_view::npos ? rem : rem.substr(0U, slash);
        cur /= part;
        const auto st = core::LinkStatus(cur, ec);
        if (ec || std::filesystem::is_symlink(st))
        {
            return std::nullopt;
        }
        if (slash == std::string_view::npos)
        {
            break;
        }
        rem.remove_prefix(slash + 1U);
    }
    return cur;
}

  #ifndef ENHANCED_PK4
struct ZipEocd
{
    std::uint16_t count = 0U;
    std::uint32_t cd_size = 0U;
    std::uint32_t cd_off = 0U;
};

std::optional<ZipEocd> ReadZipEocd(std::FILE* file, std::uint64_t file_size)
{
    const auto tail_len =
        static_cast<std::size_t>(std::min<std::uint64_t>(file_size, kZipMaxTailRead));
    if (!core::SeekFile(file, static_cast<std::int64_t>(file_size - tail_len)))
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> tail(tail_len);
    if (std::fread(tail.data(), 1U, tail_len, file) != tail_len)
    {
        return std::nullopt;
    }
    constexpr std::size_t kEocdCountOff = 10U;
    constexpr std::size_t kEocdCdSizeOff = 12U;
    constexpr std::size_t kEocdCdOff = 16U;
    for (std::size_t pos = tail_len - kZipEocdMinSize + 1U; pos-- > 0U;)
    {
        if (core::ReadLe32(tail.data() + pos) == kZipEocdSig)
        {
            const ZipEocd eocd{
                .count = core::ReadLe16(tail.data() + pos + kEocdCountOff),
                .cd_size = core::ReadLe32(tail.data() + pos + kEocdCdSizeOff),
                .cd_off = core::ReadLe32(tail.data() + pos + kEocdCdOff),
            };
            if (static_cast<std::uint64_t>(eocd.cd_off) + eocd.cd_size <= file_size)
            {
                return eocd;
            }
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<std::uint64_t> ResolveLocalDataOffset(std::FILE* file, std::uint64_t file_size,
                                                    std::uint32_t local_off,
                                                    std::uint32_t uncomp_size)
{
    if (static_cast<std::uint64_t>(local_off) + kZipLocalFixedSize > file_size ||
        !core::SeekFile(file, static_cast<std::int64_t>(local_off)))
    {
        return std::nullopt;
    }
    std::array<std::uint8_t, kZipLocalFixedSize> lh{};
    if (std::fread(lh.data(), 1U, lh.size(), file) != lh.size() ||
        core::ReadLe32(lh.data()) != kZipLocalSig)
    {
        return std::nullopt;
    }
    constexpr std::size_t kLhNameOff = 26U;
    constexpr std::size_t kLhExtraOff = 28U;
    const std::uint64_t data_off = static_cast<std::uint64_t>(local_off) + kZipLocalFixedSize +
                                   core::ReadLe16(lh.data() + kLhNameOff) +
                                   core::ReadLe16(lh.data() + kLhExtraOff);
    if (data_off + uncomp_size > file_size)
    {
        return std::nullopt;
    }
    return data_off;
}

bool ParseCentralRecord(std::FILE* file, std::uint64_t file_size, std::span<const std::uint8_t> cd,
                        std::size_t& cur,
                        std::map<std::string, FallbackEntry, std::less<>>& entries_out)
{
    if (cur + kZipCentralFixedSize > cd.size() || core::ReadLe32(cd.data() + cur) != kZipCentralSig)
    {
        return false;
    }
    constexpr std::size_t kMethodOff = 10U;
    constexpr std::size_t kUncompOff = 24U;
    constexpr std::size_t kNameLenOff = 28U;
    constexpr std::size_t kExtraLenOff = 30U;
    constexpr std::size_t kCommentLenOff = 32U;
    constexpr std::size_t kLocalOff = 42U;
    const std::uint16_t method = core::ReadLe16(cd.data() + cur + kMethodOff);
    const std::uint32_t uncomp_size = core::ReadLe32(cd.data() + cur + kUncompOff);
    const std::uint16_t name_len = core::ReadLe16(cd.data() + cur + kNameLenOff);
    const std::uint16_t extra_len = core::ReadLe16(cd.data() + cur + kExtraLenOff);
    const std::uint16_t comment_len = core::ReadLe16(cd.data() + cur + kCommentLenOff);
    const std::uint32_t local_off = core::ReadLe32(cd.data() + cur + kLocalOff);
    const std::size_t name_start = cur + kZipCentralFixedSize;
    if (name_start + name_len + extra_len + comment_len > cd.size())
    {
        return false;
    }
    const std::string_view raw_name(reinterpret_cast<const char*>(cd.data() + name_start),
                                    name_len);
    cur = name_start + name_len + extra_len + comment_len;
    if (method != 0U || raw_name.empty() || raw_name.back() == '/')
    {
        return true;
    }
    const auto norm = AssetSource::NormalizePath(raw_name);
    if (!norm)
    {
        return true;
    }
    const auto data_off = ResolveLocalDataOffset(file, file_size, local_off, uncomp_size);
    if (!data_off)
    {
        return false;
    }
    entries_out[*norm] = FallbackEntry{.size = uncomp_size, .data_offset = *data_off};
    return true;
}

bool ParseStoredZipEntries(const std::filesystem::path& path,
                           std::map<std::string, FallbackEntry, std::less<>>& entries_out)
{
    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(path, ec);
    const core::UniqueFile file =
        (!ec && file_size >= kZipEocdMinSize) ? core::OpenFile(path, "rb") : core::UniqueFile{};
    const auto eocd = file ? ReadZipEocd(file.get(), file_size) : std::nullopt;
    if (!eocd || !core::SeekFile(file.get(), static_cast<std::int64_t>(eocd->cd_off)))
    {
        return false;
    }
    std::vector<std::uint8_t> cd(eocd->cd_size);
    if (eocd->cd_size > 0U && std::fread(cd.data(), 1U, eocd->cd_size, file.get()) != eocd->cd_size)
    {
        return false;
    }
    std::size_t cur = 0U;
    for (std::uint16_t i = 0U; i < eocd->count; ++i)
    {
        if (!ParseCentralRecord(file.get(), file_size, cd, cur, entries_out))
        {
            return false;
        }
    }
    return true;
}
  #endif

bool OpenFallbackZipMount(const std::filesystem::path& path, FallbackMount& out)
{
    out.kind = FallbackMount::Kind::Zip;
    out.root = path;
  #ifdef ENHANCED_PK4
    int zip_err = 0;
    UniqueZipArchive archive(zip_open(PathUtf8(path).c_str(), ZIP_RDONLY, &zip_err));
    if (!archive)
    {
        return false;
    }
    const zip_int64_t num_entries = zip_get_num_entries(archive.get(), 0);
    if (num_entries < 0)
    {
        return false;
    }
    for (zip_uint64_t i = 0U; i < static_cast<zip_uint64_t>(num_entries); ++i)
    {
        zip_stat_t st{};
        if (zip_stat_index(archive.get(), i, ZIP_FL_ENC_RAW, &st) != 0 ||
            (st.valid & (ZIP_STAT_NAME | ZIP_STAT_SIZE)) != (ZIP_STAT_NAME | ZIP_STAT_SIZE) ||
            st.name == nullptr)
        {
            continue;
        }
        const std::string_view raw_name(st.name);
        if (raw_name.empty() || raw_name.back() == '/')
        {
            continue;
        }
        if (const auto norm = AssetSource::NormalizePath(raw_name))
        {
            out.entries[*norm] = FallbackEntry{.size = st.size, .zip_index = i};
        }
    }
    out.zip_handle = std::move(archive);
    return true;
  #else
    return ParseStoredZipEntries(path, out.entries);
  #endif
}

std::optional<std::vector<std::uint8_t>>
ReadFallbackFileBounded(const std::filesystem::path& file_path, std::uint64_t effective_limit)
{
    std::error_code ec;
    const std::uint64_t sz = std::filesystem::file_size(file_path, ec);
    if (ec || sz > effective_limit)
    {
        return std::nullopt;
    }
    const core::UniqueFile file = core::OpenFile(file_path, "rb");
    if (!file)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(sz));
    if (sz > 0U && std::fread(out.data(), 1U, out.size(), file.get()) != out.size())
    {
        return std::nullopt;
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> ReadFallbackZipEntry(const FallbackMount& mount,
                                                              const FallbackEntry& entry,
                                                              std::uint64_t effective_limit)
{
    if (entry.size > effective_limit)
    {
        return std::nullopt;
    }
  #ifdef ENHANCED_PK4
    if (!mount.zip_handle)
    {
        return std::nullopt;
    }
    const UniqueZipFile zf(zip_fopen_index(mount.zip_handle.get(), entry.zip_index, 0));
    if (!zf)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> result;
    result.reserve(static_cast<std::size_t>(entry.size));
    std::array<std::uint8_t, kReadChunkBytes> chunk{};
    for (;;)
    {
        const zip_int64_t got = zip_fread(zf.get(), chunk.data(), chunk.size());
        if (got < 0)
        {
            return std::nullopt;
        }
        if (got == 0)
        {
            return result;
        }
        const auto count = static_cast<std::size_t>(got);
        if (count > effective_limit - result.size())
        {
            return std::nullopt;
        }
        result.insert(result.end(), chunk.begin(),
                      chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
  #else
    const core::UniqueFile file = core::OpenFile(mount.root, "rb");
    if (!file || !core::SeekFile(file.get(), static_cast<std::int64_t>(entry.data_offset)))
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(entry.size));
    if (!out.empty() && std::fread(out.data(), 1U, out.size(), file.get()) != out.size())
    {
        return std::nullopt;
    }
    return out;
  #endif
}
#endif

bool IsPk4File(const std::filesystem::path& path)
{
    return core::LowerAscii(path.extension().string()) == ".pk4";
}

class VfsEmiDiscDecorator final : public psx::IDiscSource
{
public:
    VfsEmiDiscDecorator(std::unique_ptr<psx::IDiscSource> source, const machine::Game& game,
                        std::shared_ptr<const AssetSource> vfs)
        : m_source(std::move(source)), m_resolve_asset(game.resolve_asset),
          m_validate_asset(game.validate_asset), m_vfs(std::move(vfs))
    {
        if (!m_vfs->Exists("media/xa/pcm16-v1"))
        {
            return;
        }
        for (const auto& item : game.catalog.files)
        {
            if (item.raw_xa && item.path.ends_with(".STR"))
            {
                if (const auto file = m_source->Find(item.path))
                {
                    m_streams.push_back(
                        {file->lba, item.size / psx::kXaSectorSize, core::LowerAscii(item.path)});
                }
            }
        }
    }

    [[nodiscard]] std::vector<std::uint8_t> XaPcm(std::uint32_t lba,
                                                  std::span<const std::uint8_t> raw) const override
    {
        if (m_streams.empty() || raw.size() != psx::kRawSectorSize)
        {
            return {};
        }
        for (const auto& stream : m_streams)
        {
            if (lba < stream.first || lba - stream.first >= stream.count)
            {
                continue;
            }
            // Relative sector identity survives remapped discs. Matching the entire
            // XA payload keeps different channels and disc versions independent.
            constexpr std::size_t kMaxPcmBytes = 4032U * sizeof(std::int16_t);
            const auto key =
                std::format("media/xa/{}/{:08x}-{:016x}.s16le", stream.path, lba - stream.first,
                            core::Fnv1a64(raw.last(psx::kXaSectorSize)));
            if (auto bytes = m_vfs->ReadAll(key, kMaxPcmBytes))
            {
                return std::move(*bytes);
            }
            break;
        }
        return {};
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        const auto file = m_source->Find(path);
        if (file && m_resolve_asset != nullptr && m_vfs != nullptr)
        {
            const std::string canonical = psx::NormalizeDiscPath(path);
            if (canonical.starts_with("BIN/") && canonical.ends_with(".EMI"))
            {
                CacheArchiveOverrides(canonical, *file);
            }
        }
        return file;
    }

    std::optional<psx::DiscFile> TimingExtent(std::string_view path) override
    {
        return m_source->TimingExtent(path);
    }

    [[nodiscard]] std::string_view DataSerial() const override { return m_source->DataSerial(); }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_source->Cue(); }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_source->TotalSectors(); }

    [[nodiscard]] psx::DiscCacheStats CacheStats() const override { return m_source->CacheStats(); }

    [[nodiscard]] std::string Describe() const override { return m_source->Describe(); }

    [[nodiscard]] std::span<const psx::NativeAsset> NativeAssets() const override
    {
        return m_source->NativeAssets();
    }

    void BindSlotLbas(std::span<const std::uint32_t> slots) override
    {
        m_source->BindSlotLbas(slots);
        m_ranges.clear();
        m_scanned_archives.clear();
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, psx::kRawSectorSize> scratch) override
    {
        const auto data = m_source->SectorView(lba, scratch);
        const auto payload = OverridePayload(lba);
        if (payload.empty())
        {
            return data;
        }
        if (data.size() != scratch.size())
        {
            return {};
        }
        if (data.data() != scratch.data())
        {
            std::ranges::copy(data, scratch.begin());
        }
        std::ranges::copy(payload, scratch.subspan(psx::kSectorDataOffset).begin());
        return scratch;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (raw == nullptr || !m_source->ReadSector(lba, raw))
        {
            return false;
        }
        const auto payload = OverridePayload(lba);
        if (!payload.empty())
        {
            std::ranges::copy(payload, raw + psx::kSectorDataOffset);
        }
        return true;
    }

private:
    struct XaStream
    {
        std::uint32_t first;
        std::uint32_t count;
        std::string path;
    };

    struct OverrideRange
    {
        std::uint64_t first_sector = 0U;
        std::vector<std::uint8_t> bytes;
    };

    static std::optional<std::size_t> ParseEntryIndex(std::string_view name)
    {
        if (name.empty())
        {
            return std::nullopt;
        }
        std::size_t entry_idx = 0U;
        constexpr std::size_t kDecimalBase = 10U;
        for (const char c : name)
        {
            if (c < '0' || c > '9')
            {
                return std::nullopt;
            }
            entry_idx = (entry_idx * kDecimalBase) + static_cast<std::size_t>(c - '0');
        }
        return entry_idx;
    }

    void TryCacheEntryOverride(const std::string& canonical, const psx::DiscFile& file,
                               std::span<const std::uint8_t> archive_data, std::string_view name)
    {
        const auto entry_idx = ParseEntryIndex(name);
        if (!entry_idx)
        {
            return;
        }
        std::uint32_t offset = 0U;
        std::uint32_t size = 0U;
        if (!m_resolve_asset(canonical, *entry_idx, archive_data, offset, size) ||
            offset % psx::kSectorSize != 0U || offset > archive_data.size() || size == 0U ||
            size > archive_data.size() - offset)
        {
            return;
        }
        auto replacement = m_vfs->FindEmiOverride(canonical, *entry_idx, size);
        if (!replacement || replacement->size() != size ||
            (m_validate_asset &&
             !m_validate_asset(archive_data.subspan(offset, size), *replacement)))
        {
            return;
        }
        const std::uint64_t first_sector =
            static_cast<std::uint64_t>(file.lba) + (offset / psx::kSectorSize);
        m_ranges.push_back(
            OverrideRange{.first_sector = first_sector, .bytes = std::move(*replacement)});
    }

    void CacheArchiveOverrides(const std::string& canonical, const psx::DiscFile& file)
    {
        constexpr std::uint32_t kMaxArchiveBytes = 8U * 1024U * 1024U;
        if (!m_scanned_archives.insert(canonical).second || file.size == 0U ||
            file.size > kMaxArchiveBytes)
        {
            return;
        }
        const auto entries = m_vfs->Enumerate("emi/" + core::LowerAscii(canonical));
        if (entries.empty())
        {
            return;
        }
        const auto archive_data = m_source->ReadFile(canonical);
        if (!archive_data)
        {
            return;
        }
        for (const std::string& name : entries)
        {
            TryCacheEntryOverride(canonical, file, *archive_data, name);
        }
        std::ranges::sort(m_ranges, {}, &OverrideRange::first_sector);
    }

    [[nodiscard]] std::span<const std::uint8_t> OverridePayload(std::uint32_t lba) const
    {
        if (m_ranges.empty())
        {
            return {};
        }
        const auto next = std::ranges::upper_bound(m_ranges, lba, {}, &OverrideRange::first_sector);
        if (next == m_ranges.begin())
        {
            return {};
        }
        const auto& range = *std::prev(next);
        const std::uint64_t offset = (lba - range.first_sector) * psx::kSectorSize;
        if (offset >= range.bytes.size())
        {
            return {};
        }
        const auto tail = std::span(range.bytes).subspan(static_cast<std::size_t>(offset));
        return tail.first(std::min<std::size_t>(psx::kSectorSize, tail.size()));
    }

    std::unique_ptr<psx::IDiscSource> m_source;
    decltype(machine::Game::resolve_asset) m_resolve_asset = nullptr;
    decltype(machine::Game::validate_asset) m_validate_asset = nullptr;
    std::shared_ptr<const AssetSource> m_vfs;
    std::set<std::string> m_scanned_archives;
    std::vector<OverrideRange> m_ranges;
    std::vector<XaStream> m_streams;
};

} // namespace

struct AssetSource::State
{
    AssetLimits limits;
#ifdef ENGINE_HAS_PHYSFS
    std::string mount_root;
    std::vector<std::string> mounted_paths;
#else
    mutable std::mutex mutex;
    std::vector<FallbackMount> mounts;
#endif
    std::shared_ptr<BoundedByteLruCache> cache;

    explicit State(AssetLimits lim) : limits(lim)
    {
#ifdef ENGINE_HAS_PHYSFS
        const std::scoped_lock lock(Runtime().mutex);
        const std::uint64_t id = Runtime().next_instance_id++;
        mount_root = std::format("/vfs_{}", id);
#endif
    }

    ~State() { UnmountAll(); }

    State(const State&) = delete;
    State& operator=(const State&) = delete;

    void UnmountAll()
    {
#ifdef ENGINE_HAS_PHYSFS
        const std::scoped_lock lock(Runtime().mutex);
        if (!Runtime().initialized)
        {
            mounted_paths.clear();
            return;
        }
        for (const std::string& path : mounted_paths)
        {
            (void)PHYSFS_unmount(path.c_str());
        }
        mounted_paths.clear();
#else
        const std::scoped_lock lock(mutex);
        mounts.clear();
#endif
        if (cache)
        {
            cache->Clear();
        }
    }

#ifdef ENGINE_HAS_PHYSFS
    [[nodiscard]] std::string FullVfsPath(std::string_view normalized) const
    {
        if (normalized.empty())
        {
            return mount_root;
        }
        return mount_root + "/" + std::string(normalized);
    }
#endif
};

void AssetSource::SetAndroidInitContext(AndroidInitContext context) noexcept
{
#ifdef ENGINE_HAS_PHYSFS
    const std::scoped_lock lock(Runtime().mutex);
    Runtime().android_ctx = context;
#else
    (void)context;
#endif
}

AssetSource::AssetSource(AssetLimits limits) : m_state(std::make_unique<State>(limits)) {}

AssetSource::~AssetSource() = default;

AssetSource::AssetSource(AssetSource&& other) noexcept = default;
AssetSource& AssetSource::operator=(AssetSource&& other) noexcept = default;

std::optional<std::string> AssetSource::NormalizePath(std::string_view path)
{
    if (path.empty() || path.size() > kMaxPathBytes || IsSeparator(path.front()) ||
        IsSeparator(path.back()))
    {
        return std::nullopt;
    }

    std::vector<std::string_view> components;
    std::string_view remaining = path;
    while (!remaining.empty())
    {
        const std::string_view::const_iterator sep = std::ranges::find_if(remaining, IsSeparator);
        const auto len = static_cast<std::size_t>(sep - remaining.begin());
        const std::string_view part = remaining.substr(0U, len);
        remaining.remove_prefix(
            std::min<std::size_t>(static_cast<std::size_t>(remaining.size()), len + 1U));
        if (part.empty() || part == "." || part == "..")
        {
            return std::nullopt;
        }
        components.push_back(part);
    }
    if (components.empty())
    {
        return std::nullopt;
    }

    components.back() = StripIsoVersion(components.back());
    std::string out;
    out.reserve(path.size());
    for (const std::string_view part : components)
    {
        if (!ValidComponent(part))
        {
            return std::nullopt;
        }
        if (!out.empty())
        {
            out.push_back('/');
        }
        out.append(part);
    }
    return out;
}

std::optional<std::string> AssetSource::EmiOverridePath(std::string_view archive, std::size_t entry)
{
    const auto normalized = NormalizePath(archive);
    if (!normalized)
    {
        return std::nullopt;
    }
    return std::format("emi/{}/{}", core::LowerAscii(*normalized), entry);
}

namespace
{
void SetError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
}

std::optional<std::string> ResolveMountUtf8(const std::filesystem::path& path,
                                            std::string* error_out)
{
    std::error_code ec;
    const auto status = core::LinkStatus(path, ec);
    if (ec || std::filesystem::is_symlink(status) ||
        (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status)))
    {
        SetError(error_out,
                 std::format(R"(cannot mount "{}": missing, symlink, or unsupported type)",
                             PathUtf8(path)));
        return std::nullopt;
    }
    const std::filesystem::path canonical = std::filesystem::canonical(path, ec);
    if (ec)
    {
        SetError(error_out, std::format(R"(cannot resolve mount path "{}")", PathUtf8(path)));
        return std::nullopt;
    }
    return PathUtf8(canonical);
}

std::set<std::filesystem::path> CollectLocalePacks(const std::filesystem::path& dir)
{
    std::set<std::filesystem::path> locale_packs;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto entry_status = core::LinkStatus(it->path(), ec);
        const std::string name = core::LowerAscii(it->path().filename().string());
        if (!ec && std::filesystem::is_regular_file(entry_status) &&
            name.starts_with("bof3-locale-") && name.ends_with(".pk4"))
        {
            locale_packs.insert(it->path());
        }
    }
    return locale_packs;
}

#ifdef ENGINE_HAS_PHYSFS
std::optional<std::vector<std::uint8_t>>
ReadBoundedPhysFs(PHYSFS_File* handle, PHYSFS_sint64 hinted_size, std::uint64_t effective_limit)
{
    std::vector<std::uint8_t> result;
    if (hinted_size > 0)
    {
        result.reserve(static_cast<std::size_t>(hinted_size));
    }
    std::array<std::uint8_t, kReadChunkBytes> chunk{};
    for (;;)
    {
        const PHYSFS_sint64 got = PHYSFS_readBytes(handle, chunk.data(), chunk.size());
        if (got < 0)
        {
            return std::nullopt;
        }
        if (got == 0)
        {
            return result;
        }
        const auto count = static_cast<std::size_t>(got);
        if (count > effective_limit - result.size())
        {
            // Decompressed payload exceeded the configured byte bound (zip-bomb guard).
            return std::nullopt;
        }
        result.insert(result.end(), chunk.begin(),
                      chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
}
#endif
} // namespace

namespace
{
#ifndef ENGINE_HAS_PHYSFS
bool FallbackMountHasFile(const FallbackMount& mount, std::string_view normalized)
{
    if (mount.kind != FallbackMount::Kind::Directory)
    {
        return mount.entries.contains(normalized);
    }
    const auto full = ResolveNoSymlinkChild(mount.root, normalized);
    std::error_code ec;
    return full && std::filesystem::is_regular_file(core::LinkStatus(*full, ec)) && !ec;
}

std::optional<std::uint64_t> FallbackMountFileSize(const FallbackMount& mount,
                                                   std::string_view normalized)
{
    if (mount.kind != FallbackMount::Kind::Directory)
    {
        const auto it = mount.entries.find(normalized);
        return it != mount.entries.end() ? std::optional<std::uint64_t>(it->second.size)
                                         : std::nullopt;
    }
    const auto full = ResolveNoSymlinkChild(mount.root, normalized);
    std::error_code ec;
    if (!full || !std::filesystem::is_regular_file(core::LinkStatus(*full, ec)) || ec)
    {
        return std::nullopt;
    }
    const std::uint64_t sz = std::filesystem::file_size(*full, ec);
    return ec ? std::nullopt : std::optional<std::uint64_t>(sz);
}

std::optional<std::vector<std::uint8_t>> FallbackMountRead(const FallbackMount& mount,
                                                           std::string_view normalized,
                                                           std::uint64_t effective_limit,
                                                           bool& found)
{
    if (mount.kind == FallbackMount::Kind::Directory)
    {
        const auto full = ResolveNoSymlinkChild(mount.root, normalized);
        std::error_code ec;
        if (full && std::filesystem::is_regular_file(core::LinkStatus(*full, ec)) && !ec)
        {
            found = true;
            return ReadFallbackFileBounded(*full, effective_limit);
        }
        return std::nullopt;
    }
    if (const auto it = mount.entries.find(normalized); it != mount.entries.end())
    {
        found = true;
        return ReadFallbackZipEntry(mount, it->second, effective_limit);
    }
    return std::nullopt;
}

void EnumerateFallbackDir(const std::filesystem::path& root, std::string_view prefix,
                          std::set<std::string>& names)
{
    const auto dir = prefix.empty() ? std::optional<std::filesystem::path>(root)
                                    : ResolveNoSymlinkChild(root, prefix);
    std::error_code ec;
    if (!dir || !std::filesystem::is_directory(core::LinkStatus(*dir, ec)) || ec)
    {
        return;
    }
    for (std::filesystem::directory_iterator it(*dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto st = core::LinkStatus(it->path(), ec);
        if (!ec && !std::filesystem::is_symlink(st))
        {
            names.insert(PathUtf8(it->path().filename()));
        }
    }
}

void EnumerateFallbackZip(const FallbackMount& mount, std::string_view prefix,
                          std::set<std::string>& names)
{
    const std::string match_prefix = prefix.empty() ? std::string{} : (std::string(prefix) + "/");
    for (const auto& [key, entry] : mount.entries)
    {
        (void)entry;
        if (!match_prefix.empty() && !key.starts_with(match_prefix))
        {
            continue;
        }
        const std::string_view rest = std::string_view(key).substr(match_prefix.size());
        const std::size_t slash = rest.find('/');
        names.emplace(slash == std::string_view::npos ? rest : rest.substr(0U, slash));
    }
}
#endif
} // namespace

#ifdef ENGINE_HAS_PHYSFS
bool AssetSource::Mount(const std::filesystem::path& path, MountPriority priority,
                        std::string* error_out)
{
    if (!m_state || path.empty())
    {
        SetError(error_out, "mount path is empty");
        return false;
    }
    const auto utf8 = ResolveMountUtf8(path, error_out);
    if (!utf8)
    {
        return false;
    }
    const std::scoped_lock lock(Runtime().mutex);
    if (m_state->mounted_paths.size() >= m_state->limits.max_mounts)
    {
        SetError(error_out, "mount limit exceeded");
        return false;
    }
    if (!Runtime().EnsureInitializedLocked(error_out))
    {
        return false;
    }
    const int append_flag = priority == MountPriority::Append ? 1 : 0;
    if (PHYSFS_mount(utf8->c_str(), m_state->mount_root.c_str(), append_flag) == 0)
    {
        SetError(error_out,
                 std::format(R"(PhysFS failed to mount "{}": {})", *utf8, LastPhysFsError()));
        return false;
    }
    m_state->mounted_paths.push_back(*utf8);
    return true;
}
#else
bool AssetSource::Mount(const std::filesystem::path& path, MountPriority priority,
                        std::string* error_out)
{
    if (!m_state || path.empty())
    {
        SetError(error_out, "mount path is empty");
        return false;
    }
    const auto utf8 = ResolveMountUtf8(path, error_out);
    std::error_code ec;
    const std::filesystem::path canonical =
        utf8 ? std::filesystem::canonical(path, ec) : std::filesystem::path{};
    if (!utf8 || ec)
    {
        return false;
    }
    FallbackMount mount{};
    if (std::filesystem::is_directory(canonical, ec) && !ec)
    {
        mount.kind = FallbackMount::Kind::Directory;
        mount.root = canonical;
    }
    else if (!OpenFallbackZipMount(canonical, mount))
    {
        SetError(error_out, std::format(R"(failed to open archive "{}")", *utf8));
        return false;
    }
    const std::scoped_lock lock(m_state->mutex);
    if (m_state->mounts.size() >= m_state->limits.max_mounts)
    {
        SetError(error_out, "mount limit exceeded");
        return false;
    }
    const auto pos =
        priority == MountPriority::Append ? m_state->mounts.end() : m_state->mounts.begin();
    m_state->mounts.insert(pos, std::move(mount));
    return true;
}
#endif

std::size_t AssetSource::MountEnabledPacks(std::span<const std::filesystem::path> enabled_packs,
                                           std::string* error_out)
{
    std::size_t mounted = 0U;
    for (const auto& pack : enabled_packs)
    {
        if (!pack.empty() && Mount(pack, MountPriority::Prepend, error_out))
        {
            ++mounted;
        }
    }
    return mounted;
}

std::size_t AssetSource::MountModsDirectory(const std::filesystem::path& mods_dir,
                                            std::string* error_out)
{
    std::error_code ec;
    const auto status = core::LinkStatus(mods_dir, ec);
    if (ec || !std::filesystem::is_directory(status))
    {
        return 0U;
    }

    std::set<std::filesystem::path> packs;
    for (std::filesystem::directory_iterator it(mods_dir, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto entry_status = core::LinkStatus(it->path(), ec);
        if (!ec && std::filesystem::is_regular_file(entry_status) && IsPk4File(it->path()))
        {
            packs.insert(it->path());
        }
    }

    std::size_t mounted = 0U;
    // Mount .pk4 packs in sorted order so later packs override earlier ones.
    for (const auto& pack : packs)
    {
        if (Mount(pack, MountPriority::Prepend, error_out))
        {
            ++mounted;
        }
    }
    // Mount the loose mods directory at highest priority so loose files override packed ones.
    if (Mount(mods_dir, MountPriority::Prepend, error_out))
    {
        ++mounted;
    }
    return mounted;
}

bool AssetSource::MountLanguages(const std::filesystem::path& languages_path,
                                 std::string* error_out)
{
    std::error_code ec;
    const auto status = core::LinkStatus(languages_path, ec);
    if (ec || std::filesystem::is_symlink(status))
    {
        return false;
    }
    if (std::filesystem::is_regular_file(status))
    {
        return Mount(languages_path, MountPriority::Append, error_out);
    }
    if (!std::filesystem::is_directory(status))
    {
        return false;
    }

    bool any = false;
    const auto bundled = languages_path / "languages.pk4";
    if (std::filesystem::is_regular_file(core::LinkStatus(bundled, ec)) && !ec)
    {
        any = Mount(bundled, MountPriority::Append, error_out) || any;
    }
    for (const auto& pack : CollectLocalePacks(languages_path))
    {
        any = Mount(pack, MountPriority::Append, error_out) || any;
    }
    any = Mount(languages_path, MountPriority::Append, error_out) || any;
    return any;
}

void AssetSource::UnmountAll()
{
    if (m_state)
    {
        m_state->UnmountAll();
    }
}

std::size_t AssetSource::MountCount() const noexcept
{
    if (!m_state)
    {
        return 0U;
    }
#ifdef ENGINE_HAS_PHYSFS
    return m_state->mounted_paths.size();
#else
    const std::scoped_lock lock(m_state->mutex);
    return m_state->mounts.size();
#endif
}

#ifdef ENGINE_HAS_PHYSFS
bool AssetSource::Exists(std::string_view path) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return false;
    }
    const std::string vfs_path = m_state->FullVfsPath(*normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return false;
    }
    PHYSFS_Stat stat{};
    return PHYSFS_stat(vfs_path.c_str(), &stat) != 0 && stat.filetype == PHYSFS_FILETYPE_REGULAR;
}

std::optional<std::uint64_t> AssetSource::FileSize(std::string_view path) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return std::nullopt;
    }
    const std::string vfs_path = m_state->FullVfsPath(*normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }
    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        stat.filesize < 0)
    {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(stat.filesize);
}
#else
bool AssetSource::Exists(std::string_view path) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return false;
    }
    const std::scoped_lock lock(m_state->mutex);
    return std::ranges::any_of(m_state->mounts, [&](const FallbackMount& mount)
                               { return FallbackMountHasFile(mount, *normalized); });
}

std::optional<std::uint64_t> AssetSource::FileSize(std::string_view path) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return std::nullopt;
    }
    const std::scoped_lock lock(m_state->mutex);
    for (const auto& mount : m_state->mounts)
    {
        if (const auto sz = FallbackMountFileSize(mount, *normalized))
        {
            return sz;
        }
    }
    return std::nullopt;
}
#endif

namespace
{
#ifdef ENGINE_HAS_PHYSFS
std::optional<std::vector<std::uint8_t>> ReadPhysFsEntry(const std::string& vfs_path,
                                                         std::uint64_t effective_limit)
{
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }
    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        std::cmp_greater(stat.filesize, effective_limit))
    {
        return std::nullopt;
    }
    const UniquePhysFsFile handle(PHYSFS_openRead(vfs_path.c_str()));
    if (!handle)
    {
        return std::nullopt;
    }
    return ReadBoundedPhysFs(handle.get(), stat.filesize, effective_limit);
}
#else
std::optional<std::vector<std::uint8_t>> ReadFallbackEntry(const std::vector<FallbackMount>& mounts,
                                                           std::mutex& mutex,
                                                           std::string_view normalized,
                                                           std::uint64_t effective_limit)
{
    const std::scoped_lock lock(mutex);
    for (const auto& mount : mounts)
    {
        bool found = false;
        auto data = FallbackMountRead(mount, normalized, effective_limit, found);
        if (found)
        {
            return data;
        }
    }
    return std::nullopt;
}
#endif
} // namespace

std::optional<std::vector<std::uint8_t>> AssetSource::ReadAll(std::string_view path,
                                                              std::size_t max_bytes) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return std::nullopt;
    }
    const std::uint64_t effective_limit =
        max_bytes == 0U ? m_state->limits.max_file_size
                        : std::min<std::uint64_t>(max_bytes, m_state->limits.max_file_size);
    if (effective_limit > std::numeric_limits<std::size_t>::max())
    {
        return std::nullopt;
    }
    const bool use_cache = m_state->cache && m_state->cache->IsEnabled();
    if (use_cache)
    {
        if (const auto cached = m_state->cache->Get(*normalized);
            cached && cached->size() <= effective_limit)
        {
            return *cached;
        }
    }

#ifdef ENGINE_HAS_PHYSFS
    auto result = ReadPhysFsEntry(m_state->FullVfsPath(*normalized), effective_limit);
#else
    auto result = ReadFallbackEntry(m_state->mounts, m_state->mutex, *normalized, effective_limit);
#endif
    if (result && use_cache)
    {
        (void)m_state->cache->Put(*normalized, *result);
    }
    return result;
}

void AssetSource::SetCache(std::shared_ptr<BoundedByteLruCache> cache)
{
    if (m_state)
    {
        m_state->cache = std::move(cache);
    }
}

std::shared_ptr<BoundedByteLruCache> AssetSource::Cache() const noexcept
{
    return m_state ? m_state->cache : nullptr;
}

#ifdef ENGINE_HAS_PHYSFS
std::optional<std::size_t> AssetSource::ReadAt(std::string_view path, std::uint64_t offset,
                                               std::span<std::uint8_t> out) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized || offset > m_state->limits.max_file_size ||
        out.size() > m_state->limits.max_file_size)
    {
        return std::nullopt;
    }
    const std::string vfs_path = m_state->FullVfsPath(*normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }
    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        stat.filesize < 0 || std::cmp_greater(stat.filesize, m_state->limits.max_file_size) ||
        std::cmp_greater(offset, stat.filesize))
    {
        return std::nullopt;
    }
    if (out.empty())
    {
        return 0U;
    }
    const UniquePhysFsFile handle(PHYSFS_openRead(vfs_path.c_str()));
    if (!handle || PHYSFS_seek(handle.get(), offset) == 0)
    {
        return std::nullopt;
    }
    const std::size_t to_read = std::min<std::size_t>(
        out.size(), static_cast<std::size_t>(static_cast<std::uint64_t>(stat.filesize) - offset));
    const PHYSFS_sint64 got = PHYSFS_readBytes(handle.get(), out.data(), to_read);
    return got < 0 ? std::nullopt : std::optional<std::size_t>(static_cast<std::size_t>(got));
}

std::vector<std::string> AssetSource::Enumerate(std::string_view directory) const
{
    if (!m_state)
    {
        return {};
    }
    std::string dir_path = m_state->mount_root;
    if (!directory.empty())
    {
        const auto normalized = NormalizePath(directory);
        if (!normalized)
        {
            return {};
        }
        dir_path = m_state->FullVfsPath(*normalized);
    }
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return {};
    }
    const UniquePhysFsList list(PHYSFS_enumerateFiles(dir_path.c_str()));
    if (!list)
    {
        return {};
    }
    std::vector<std::string> entries;
    for (char** item = list.get(); *item != nullptr; ++item)
    {
        entries.emplace_back(*item);
    }
    std::ranges::sort(entries);
    return entries;
}
#else
std::optional<std::size_t> AssetSource::ReadAt(std::string_view path, std::uint64_t offset,
                                               std::span<std::uint8_t> out) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized || offset > m_state->limits.max_file_size ||
        out.size() > m_state->limits.max_file_size)
    {
        return std::nullopt;
    }
    const auto all = ReadAll(*normalized);
    if (!all || offset > all->size())
    {
        return std::nullopt;
    }
    const std::size_t to_copy =
        std::min<std::size_t>(out.size(), all->size() - static_cast<std::size_t>(offset));
    if (to_copy > 0U)
    {
        std::ranges::copy_n(all->begin() + static_cast<std::ptrdiff_t>(offset),
                            static_cast<std::ptrdiff_t>(to_copy), out.begin());
    }
    return to_copy;
}

std::vector<std::string> AssetSource::Enumerate(std::string_view directory) const
{
    if (!m_state)
    {
        return {};
    }
    std::string prefix;
    if (!directory.empty())
    {
        const auto normalized = NormalizePath(directory);
        if (!normalized)
        {
            return {};
        }
        prefix = *normalized;
    }
    std::set<std::string> names;
    const std::scoped_lock lock(m_state->mutex);
    for (const auto& mount : m_state->mounts)
    {
        if (mount.kind == FallbackMount::Kind::Directory)
        {
            EnumerateFallbackDir(mount.root, prefix, names);
        }
        else
        {
            EnumerateFallbackZip(mount, prefix, names);
        }
    }
    return {names.begin(), names.end()};
}
#endif

std::optional<std::vector<std::uint8_t>> AssetSource::FindEmiOverride(std::string_view archive,
                                                                      std::size_t entry,
                                                                      std::size_t max_bytes) const
{
    const auto key = EmiOverridePath(archive, entry);
    if (!key)
    {
        return std::nullopt;
    }
    if (auto bytes = ReadAll(*key, max_bytes))
    {
        return bytes;
    }
    const auto exact_archive = NormalizePath(archive);
    if (exact_archive)
    {
        const std::string exact_key = std::format("emi/{}/{}", *exact_archive, entry);
        if (exact_key != *key)
        {
            return ReadAll(exact_key, max_bytes);
        }
    }
    return std::nullopt;
}

std::unique_ptr<psx::IDiscSource> WrapDiscWithEmiOverrides(std::unique_ptr<psx::IDiscSource> disc,
                                                           const machine::Game& game,
                                                           std::shared_ptr<const AssetSource> vfs,
                                                           bool vanilla)
{
    if (vanilla || !disc || !vfs || game.resolve_asset == nullptr)
    {
        return disc;
    }
    return std::make_unique<VfsEmiDiscDecorator>(std::move(disc), game, std::move(vfs));
}

} // namespace engine
