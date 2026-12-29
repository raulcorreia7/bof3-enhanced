#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"
#include "engine/updater/update.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <zconf.h>
#include <zip.h>
#include <zipconf.h>
#include <zlib.h>

namespace runtime
{
namespace
{
constexpr std::size_t kMaxArchiveFileBytes = 160UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxExtractedBytes = 1024UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxExtractedFileBytes = 512UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxArchiveEntries = 4096UZ;
constexpr std::size_t kArchiveMaxPathChars = 512UZ;
constexpr std::size_t kMaxCompressionRatio = 1000UZ;
constexpr std::size_t kTarBlockBytes = 512UZ;
constexpr int kBaseEight = 8;
constexpr int kBaseTen = 10;
constexpr std::size_t kPaxMinLine = 3U;
constexpr std::size_t kMaxPaxLengthDigits = 8U;
constexpr std::size_t kTarPrefixOffset = 345U;
constexpr std::size_t kTarPrefixLength = 155U;
constexpr std::size_t kTarMagicOffset = 257U;
constexpr std::size_t kTarUstarMagicLength = 6U;
constexpr std::string_view kTarUstarMagic{"ustar\0", kTarUstarMagicLength};
constexpr unsigned char kArchiveMinPrintableAscii = 0x20U;
constexpr std::size_t kReservedDeviceStemLength = 4U;
constexpr std::size_t kReservedDevicePrefixLength = 3U;
constexpr std::size_t kTarNameOffset = 0U;
constexpr std::size_t kTarNameLength = 100U;
constexpr std::size_t kTarModeOffset = 100U;
constexpr std::size_t kTarModeLength = 8U;
constexpr std::size_t kTarSizeOffset = 124U;
constexpr std::size_t kTarSizeLength = 12U;
constexpr std::size_t kTarChecksumOffset = 148U;
constexpr std::size_t kTarChecksumLength = 8U;
constexpr std::size_t kTarTypeOffset = 156U;
constexpr std::uint32_t kUnixSymlinkMode = 0xA000U;
constexpr std::uint32_t kFileTypeMask = 0xF000U;
constexpr std::uint32_t kExecBits = 0x49U;
constexpr unsigned kUnixModeShift = 16U;
constexpr std::string_view kPaxPathPrefix = "path=";
constexpr unsigned char kGnuBase256Mask = 0x80U;
constexpr unsigned char kGzipMagic0 = 0x1FU;
constexpr unsigned char kGzipMagic1 = 0x8BU;
constexpr std::size_t kMinTarZeroBlocks = 2U;
constexpr std::size_t kMaxTarExtensionBytes = 64UZ * 1024UZ;
constexpr std::size_t kGzipInChunk = 64UZ * 1024UZ;
constexpr std::size_t kGzipOutChunk = 128UZ * 1024UZ;
constexpr int kGzipWindowBits = 16 + MAX_WBITS;

struct ArchiveEntry
{
    std::string path;
    zip_uint64_t index = 0U;
    std::size_t size = 0U;
    bool directory = false;
    bool executable = false;
};

bool HasUnsafePathChars(std::string_view raw) noexcept
{
    if (raw.empty() || raw.size() > kArchiveMaxPathChars || raw.front() == '/' ||
        raw.find('\\') != std::string_view::npos || raw.find('\0') != std::string_view::npos ||
        raw.find(':') != std::string_view::npos ||
        raw.find_first_of("<>\"|?*") != std::string_view::npos)
    {
        return true;
    }
    return std::ranges::any_of(
        raw, [](char c) { return static_cast<unsigned char>(c) < kArchiveMinPrintableAscii; });
}

bool IsWindowsReservedName(std::string_view part) noexcept
{
    const std::string_view stem = part.substr(0U, part.find('.'));
    static constexpr std::array<std::string_view, 6> kReserved = {
        "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$",
    };
    if (std::ranges::any_of(kReserved, [stem](std::string_view name)
                            { return core::string::EqualsIgnoreCaseAscii(stem, name); }))
    {
        return true;
    }
    return stem.size() == kReservedDeviceStemLength &&
           (core::string::EqualsIgnoreCaseAscii(stem.substr(0U, kReservedDevicePrefixLength),
                                                "COM") ||
            core::string::EqualsIgnoreCaseAscii(stem.substr(0U, kReservedDevicePrefixLength),
                                                "LPT")) &&
           stem[kReservedDevicePrefixLength] >= '1' && stem[kReservedDevicePrefixLength] <= '9';
}

bool AppendNormalizedPathPart(std::string& out, std::string_view part)
{
    if (part == ".")
    {
        return true;
    }
    if (part.empty())
    {
        return true;
    }
    if (part == ".." || part.ends_with('.') || part.ends_with(' ') || IsWindowsReservedName(part))
    {
        return false;
    }
    if (!out.empty())
    {
        out.push_back('/');
    }
    out.append(part);
    return true;
}

std::optional<std::string> NormalizeArchivePath(std::string_view raw)
{
    std::string text(raw);
    while (text.size() > 1U && text.ends_with('/'))
    {
        text.pop_back();
    }
    if (HasUnsafePathChars(text))
    {
        return std::nullopt;
    }
    std::string out;
    std::size_t pos = 0U;
    while (pos <= text.size())
    {
        const std::size_t slash = text.find('/', pos);
        const std::size_t count = slash == std::string::npos ? text.size() - pos : slash - pos;
        if (!AppendNormalizedPathPart(out, std::string_view(text).substr(pos, count)))
        {
            return std::nullopt;
        }
        if (slash == std::string::npos)
        {
            break;
        }
        pos = slash + 1U;
    }
    if (out.empty())
    {
        return std::nullopt;
    }
    return out;
}

std::optional<std::size_t> ParseOctal(std::string_view field, int base = kBaseEight)
{
    while (!field.empty() && (field.front() == '\0' || field.front() == ' '))
    {
        field.remove_prefix(1U);
    }
    while (!field.empty() && (field.back() == '\0' || field.back() == ' '))
    {
        field.remove_suffix(1U);
    }
    if (field.empty())
    {
        return 0U;
    }
    std::uint64_t value = 0U;
    const auto [ptr, ec] = std::from_chars(field.data(), field.data() + field.size(), value, base);
    if (ec != std::errc{} || ptr != field.data() + field.size() ||
        value > std::numeric_limits<std::size_t>::max())
    {
        return std::nullopt;
    }
    return static_cast<std::size_t>(value);
}

bool CreateExtractDir(const std::filesystem::path& dest, std::string_view relative,
                      std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(dest / std::filesystem::path(relative), ec);
    if (ec)
    {
        error = std::format("could not create extracted directory {}", relative);
        return false;
    }
    return true;
}

bool CollectZipMeta(zip_t* archive, ArchiveEntry& entry, std::size_t& total, std::string& error)
{
    zip_stat_t status;
    zip_stat_init(&status);
    if (zip_stat_index(archive, entry.index, 0U, &status) != 0)
    {
        error = "archive has an unreadable entry";
        return false;
    }
    const std::string_view raw_name = status.name != nullptr ? std::string_view(status.name) : "";
    if (raw_name.ends_with('/'))
    {
        entry.directory = true;
        return true;
    }
    if (status.encryption_method != ZIP_EM_NONE)
    {
        error = "archive uses unsupported encryption or compression";
        return false;
    }
    const bool dense =
        status.size > 0U &&
        (status.comp_size == 0U || (status.size - 1U) / status.comp_size >= kMaxCompressionRatio);
    if (dense || status.size > kMaxExtractedFileBytes || status.size > kMaxExtractedBytes - total)
    {
        error = "archive expands beyond the safe extraction limit";
        return false;
    }
    const auto safe = NormalizeArchivePath(raw_name);
    if (!safe)
    {
        error = "archive contains an unsafe path";
        return false;
    }
    zip_uint8_t opsys = 0U;
    zip_uint32_t attrs = 0U;
    if (zip_file_get_external_attributes(archive, entry.index, 0U, &opsys, &attrs) == 0 &&
        opsys == ZIP_OPSYS_UNIX && ((attrs >> kUnixModeShift) & kFileTypeMask) == kUnixSymlinkMode)
    {
        error = "archive contains a symbolic link";
        return false;
    }
    entry.path = *safe;
    entry.size = static_cast<std::size_t>(status.size);
    entry.executable =
        ((attrs >> kUnixModeShift) & kExecBits) != 0U || *safe == ReleaseExecutableName();
    total += entry.size;
    return true;
}

bool ExtractZipEntry(zip_t* archive, const ArchiveEntry& entry, const std::filesystem::path& dest,
                     std::string& error)
{
    if (entry.directory)
    {
        return CreateExtractDir(dest, entry.path, error);
    }
    zip_file_t* file = zip_fopen_index(archive, entry.index, 0U);
    if (file == nullptr)
    {
        error = "could not open archive entry";
        return false;
    }
    const std::filesystem::path full_path = dest / entry.path;
    const auto parent = full_path.parent_path();
    if (!parent.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            zip_fclose(file);
            error = "could not create archive directory";
            return false;
        }
    }
    core::memory::UniqueFile out = core::fs::OpenFile(full_path, "wb");
    if (!out)
    {
        zip_fclose(file);
        error = "could not create extracted file";
        return false;
    }
    std::array<std::byte, 32768UZ> buf{};
    std::size_t done = 0U;
    while (done < entry.size)
    {
        const std::size_t want = std::min(buf.size(), entry.size - done);
        const zip_int64_t got = zip_fread(file, buf.data(), want);
        if (got <= 0 || static_cast<std::size_t>(got) > want)
        {
            out.reset();
            std::error_code ec;
            std::filesystem::remove(full_path, ec);
            zip_fclose(file);
            error = "could not read archive entry";
            return false;
        }
        if (std::fwrite(buf.data(), 1U, static_cast<std::size_t>(got), out.get()) !=
            static_cast<std::size_t>(got))
        {
            out.reset();
            std::error_code ec;
            std::filesystem::remove(full_path, ec);
            zip_fclose(file);
            error = "could not write extracted file";
            return false;
        }
        done += static_cast<std::size_t>(got);
    }
    if (std::fflush(out.get()) != 0)
    {
        out.reset();
        std::error_code ec;
        std::filesystem::remove(full_path, ec);
        zip_fclose(file);
        error = "could not flush extracted file";
        return false;
    }
    out.reset();
    zip_fclose(file);
    if (entry.executable)
    {
        MarkExecutable(full_path);
    }
    return true;
}

bool ExtractZip(const std::filesystem::path& archive_path, const std::filesystem::path& dest,
                std::string& error)
{
    const std::string text = core::fs::PathUTF8(archive_path);
    zip_error_t zip_error;
    zip_error_init(&zip_error);
    zip_source_t* source = zip_source_file_create(text.c_str(), 0, -1, &zip_error);
    zip_t* archive = source != nullptr
                         ? zip_open_from_source(source, ZIP_RDONLY | ZIP_CHECKCONS, &zip_error)
                         : nullptr;
    zip_error_fini(&zip_error);
    if (archive == nullptr)
    {
        zip_source_free(source);
        error = "could not open update zip archive";
        return false;
    }
    std::vector<ArchiveEntry> entries;
    std::size_t total = 0U;
    const zip_int64_t count = zip_get_num_entries(archive, 0U);
    if (count < 0 || std::cmp_greater(count, kMaxArchiveEntries))
    {
        zip_discard(archive);
        error = "update zip archive has too many entries";
        return false;
    }
    bool ok = true;
    for (zip_uint64_t i = 0U; ok && std::cmp_less(i, count); ++i)
    {
        ArchiveEntry entry;
        entry.index = i;
        ok = CollectZipMeta(archive, entry, total, error);
        if (ok)
        {
            entries.push_back(std::move(entry));
        }
    }
    for (const ArchiveEntry& entry : entries)
    {
        if (ok && !ExtractZipEntry(archive, entry, dest, error))
        {
            ok = false;
        }
    }
    zip_discard(archive);
    return ok;
}

std::string TarTextField(std::string_view block, std::size_t offset, std::size_t length)
{
    std::string_view field = block.substr(offset, length);
    const std::size_t nul = field.find('\0');
    if (nul != std::string_view::npos)
    {
        field = field.substr(0U, nul);
    }
    return std::string(field);
}

std::optional<std::size_t> ParseTarSize(std::string_view field) noexcept
{
    if (field.empty())
    {
        return std::nullopt;
    }
    const auto first = static_cast<unsigned char>(field.front());
    if ((first & kGnuBase256Mask) != 0U)
    {
        // Support positive GNU base-256 sizes (0x80 prefix); reject negative (0xFF) or overflow.
        if (first != kGnuBase256Mask)
        {
            return std::nullopt;
        }
        std::uint64_t value = 0U;
        for (std::size_t i = 1U; i < field.size(); ++i)
        {
            if (value > (std::numeric_limits<std::uint64_t>::max() >> 8U))
            {
                return std::nullopt;
            }
            value = (value << 8U) | static_cast<unsigned char>(field[i]);
        }
        if (value > std::numeric_limits<std::size_t>::max())
        {
            return std::nullopt;
        }
        return static_cast<std::size_t>(value);
    }
    return ParseOctal(field);
}

std::optional<std::string> ParsePaxPath(std::string_view data)
{
    std::optional<std::string> found;
    std::size_t pos = 0U;
    while (pos < data.size())
    {
        if (pos + kPaxMinLine > data.size())
        {
            return std::nullopt;
        }
        const std::size_t space = data.find(' ', pos);
        if (space == std::string_view::npos || space - pos > kMaxPaxLengthDigits)
        {
            return std::nullopt;
        }
        std::size_t len = 0U;
        const auto [ptr, ec] =
            std::from_chars(data.data() + pos, data.data() + space, len, kBaseTen);
        const std::size_t header_bytes = (space - pos) + 2U;
        if (ec != std::errc{} || ptr != data.data() + space || len < kPaxMinLine ||
            len < header_bytes || len > data.size() - pos || data[pos + len - 1U] != '\n')
        {
            return std::nullopt;
        }
        const std::string_view line = data.substr(space + 1U, len - header_bytes);
        if (line.starts_with(kPaxPathPrefix))
        {
            if (found.has_value())
            {
                return std::nullopt;
            }
            found = std::string(line.substr(kPaxPathPrefix.size()));
        }
        pos += len;
    }
    return found;
}

struct TarPermissions
{
    bool directory = false;
    bool executable = false;
};

std::optional<TarPermissions> ParseTarEntry(std::string_view block, std::string& name)
{
    if (block.size() < kTarBlockBytes)
    {
        return std::nullopt;
    }
    const char type = block[kTarTypeOffset];
    const bool regular = type == '0' || type == '\0';
    const bool directory = type == '5';
    if (!regular && !directory)
    {
        return std::nullopt;
    }
    const auto parsed_mode = ParseOctal(block.substr(kTarModeOffset, kTarModeLength));
    if (!parsed_mode)
    {
        return std::nullopt;
    }
    const std::string prefix = block.substr(kTarMagicOffset, kTarUstarMagicLength) == kTarUstarMagic
                                   ? TarTextField(block, kTarPrefixOffset, kTarPrefixLength)
                                   : std::string{};
    name = TarTextField(block, kTarNameOffset, kTarNameLength);
    if (!prefix.empty() && !name.empty())
    {
        name = prefix + "/" + name;
    }
    if (directory && !name.empty() && !name.ends_with('/'))
    {
        name.push_back('/');
    }
    return TarPermissions{.directory = directory, .executable = (*parsed_mode & kExecBits) != 0U};
}

struct TarState
{
    std::size_t entries = 0U;
    std::size_t total = 0U;
    std::string long_name;
};

bool IsValidTarChecksum(std::string_view block) noexcept
{
    const auto expected = ParseOctal(block.substr(kTarChecksumOffset, kTarChecksumLength));
    if (!expected)
    {
        return false;
    }
    std::uint64_t sum = 0U;
    for (std::size_t i = 0U; i < kTarBlockBytes; ++i)
    {
        const unsigned char byte =
            (i >= kTarChecksumOffset && i < kTarChecksumOffset + kTarChecksumLength)
                ? static_cast<unsigned char>(' ')
                : static_cast<unsigned char>(block[i]);
        sum += byte;
    }
    return sum == *expected;
}

bool CheckArchiveFileSize(const std::filesystem::path& archive_path, std::string& error)
{
    std::error_code ec;
    const auto raw_size = std::filesystem::file_size(archive_path, ec);
    if (ec)
    {
        error = "could not read update archive";
        return false;
    }
    if (raw_size == 0U)
    {
        error = "update archive is empty";
        return false;
    }
    if (raw_size > static_cast<std::uintmax_t>(kMaxArchiveFileBytes))
    {
        error = "update archive exceeds the safe file size limit";
        return false;
    }
    return true;
}

bool HasTrailingFileData(const z_stream& stream, std::FILE* file, std::string& error)
{
    std::array<unsigned char, 2> head{};
    std::size_t count = 0U;
    while (count < head.size() && count < stream.avail_in)
    {
        head[count] = stream.next_in[count];
        ++count;
    }
    while (count < head.size())
    {
        unsigned char extra = 0U;
        const std::size_t got = std::fread(&extra, 1U, 1U, file);
        if (std::ferror(file) != 0)
        {
            error = "could not read update archive";
            return true;
        }
        if (got == 0U)
        {
            break;
        }
        head[count++] = extra;
    }
    if (count == 0U)
    {
        return false;
    }
    if (count == 2U && head[0] == kGzipMagic0 && head[1] == kGzipMagic1)
    {
        error = "update archive contains multiple gzip members";
        return true;
    }
    error = "update archive contains trailing data";
    return true;
}

class TarStreamExtractor
{
public:
    explicit TarStreamExtractor(const std::filesystem::path& dest) noexcept : m_dest(dest) {}

    TarStreamExtractor(const TarStreamExtractor&) = delete;
    TarStreamExtractor& operator=(const TarStreamExtractor&) = delete;
    TarStreamExtractor(TarStreamExtractor&&) = delete;
    TarStreamExtractor& operator=(TarStreamExtractor&&) = delete;

    ~TarStreamExtractor() noexcept { Abort(); }

    bool Consume(std::span<const std::byte> data, std::string& error)
    {
        while (!data.empty())
        {
            switch (m_phase)
            {
            case Phase::Header:
            {
                const std::size_t take = std::min(kTarBlockBytes - m_header_pos, data.size());
                std::memcpy(m_header.data() + m_header_pos, data.data(), take);
                m_header_pos += take;
                data = data.subspan(take);
                if (m_header_pos == kTarBlockBytes)
                {
                    m_header_pos = 0U;
                    if (!HandleHeader(error))
                    {
                        Abort();
                        return false;
                    }
                }
                break;
            }
            case Phase::ExtensionData:
            {
                const std::size_t take = std::min(m_remaining, data.size());
                m_ext_buf.append(reinterpret_cast<const char*>(data.data()), take);
                m_remaining -= take;
                data = data.subspan(take);
                if (m_remaining == 0U)
                {
                    if (!FinishExtension(error))
                    {
                        Abort();
                        return false;
                    }
                    EnterPostPayload();
                }
                break;
            }
            case Phase::SkipData:
            {
                const std::size_t take = std::min(m_remaining, data.size());
                m_remaining -= take;
                data = data.subspan(take);
                if (m_remaining == 0U)
                {
                    EnterPostPayload();
                }
                break;
            }
            case Phase::FileData:
            {
                const std::size_t take = std::min(m_remaining, data.size());
                if (std::fwrite(data.data(), 1U, take, m_current_file.get()) != take)
                {
                    error = std::format("could not write extracted file {}",
                                        core::fs::PathUTF8(m_current_path));
                    Abort();
                    return false;
                }
                m_remaining -= take;
                data = data.subspan(take);
                if (m_remaining == 0U)
                {
                    if (!FinishCurrentFile(error))
                    {
                        Abort();
                        return false;
                    }
                    EnterPostPayload();
                }
                break;
            }
            case Phase::Padding:
            {
                const std::size_t take = std::min(m_padding, data.size());
                m_padding -= take;
                data = data.subspan(take);
                if (m_padding == 0U)
                {
                    m_phase = Phase::Header;
                }
                break;
            }
            case Phase::Trailer:
                if (std::ranges::any_of(data, [](std::byte b) { return b != std::byte{0}; }))
                {
                    error = "update archive contains trailing data";
                    return false;
                }
                {
                    const std::size_t total_trailer = m_trailer_pos + data.size();
                    const std::size_t completed = total_trailer / kTarBlockBytes;
                    m_zero_blocks = std::min(kMinTarZeroBlocks, m_zero_blocks + completed);
                    m_trailer_pos = total_trailer % kTarBlockBytes;
                }
                return true;
            }
        }
        return true;
    }

    bool Finish(std::string& error)
    {
        const bool clean_trailer =
            m_phase == Phase::Trailer && m_zero_blocks >= kMinTarZeroBlocks && m_trailer_pos == 0U;
        const bool clean_block_eof = m_phase == Phase::Header && m_header_pos == 0U;
        if (!clean_trailer && !clean_block_eof)
        {
            Abort();
            error = "update archive is truncated or malformed";
            return false;
        }
        if (!m_state.long_name.empty())
        {
            error = "update archive ends with an incomplete long-name entry";
            return false;
        }
        return true;
    }

private:
    enum class Phase : std::uint8_t
    {
        Header = 0,
        ExtensionData,
        SkipData,
        FileData,
        Padding,
        Trailer,
    };

    void Abort() noexcept
    {
        m_current_file.reset();
        if (!m_current_path.empty())
        {
            std::error_code ec;
            std::filesystem::remove(m_current_path, ec);
            m_current_path.clear();
        }
        m_current_exec = false;
    }

    void EnterPostPayload() noexcept { m_phase = m_padding > 0U ? Phase::Padding : Phase::Header; }

    void EnterPayloadOrPadding(Phase payload_phase) noexcept
    {
        if (m_remaining > 0U)
        {
            m_phase = payload_phase;
        }
        else
        {
            EnterPostPayload();
        }
    }

    bool HandleHeader(std::string& error)
    {
        const std::string_view block(m_header.data(), m_header.size());
        if (std::ranges::all_of(block, [](char c) { return c == '\0'; }))
        {
            m_phase = Phase::Trailer;
            m_zero_blocks = 1U;
            m_trailer_pos = 0U;
            return true;
        }
        if (!IsValidTarChecksum(block))
        {
            error = "update archive has a corrupt tar header";
            return false;
        }
        const auto parsed_size = ParseTarSize(block.substr(kTarSizeOffset, kTarSizeLength));
        if (!parsed_size || *parsed_size > kMaxExtractedBytes)
        {
            error = "update archive is truncated or malformed";
            return false;
        }
        const std::size_t size = *parsed_size;
        m_remaining = size;
        m_padding = (kTarBlockBytes - (size % kTarBlockBytes)) % kTarBlockBytes;
        const char type = block[kTarTypeOffset];
        if (type == 'L' || type == 'x')
        {
            if (size > kMaxTarExtensionBytes)
            {
                error = "update archive has an oversized metadata header";
                return false;
            }
            m_ext_type = type;
            m_ext_buf.clear();
            m_ext_buf.reserve(size);
            if (size == 0U)
            {
                if (!FinishExtension(error))
                {
                    return false;
                }
                EnterPostPayload();
            }
            else
            {
                m_phase = Phase::ExtensionData;
            }
            return true;
        }
        if (type == 'g')
        {
            if (size > kMaxTarExtensionBytes)
            {
                error = "update archive has an oversized metadata header";
                return false;
            }
            EnterPayloadOrPadding(Phase::SkipData);
            return true;
        }
        return StartEntry(block, size, error);
    }

    bool FinishExtension(std::string& error)
    {
        if (m_ext_type == 'L')
        {
            std::string_view long_view(m_ext_buf);
            while (!long_view.empty() && long_view.back() == '\0')
            {
                long_view.remove_suffix(1U);
            }
            if (long_view.find('\0') != std::string_view::npos)
            {
                m_ext_buf.clear();
                error = "update archive contains an unsafe path";
                return false;
            }
            m_state.long_name = std::string(long_view);
            m_ext_buf.clear();
            return true;
        }
        const auto pax_path = ParsePaxPath(m_ext_buf);
        m_ext_buf.clear();
        if (!pax_path)
        {
            error = "update archive has an invalid PAX path record";
            return false;
        }
        m_state.long_name = *pax_path;
        return true;
    }

    bool StartEntry(std::string_view block, std::size_t size, std::string& error)
    {
        std::string name;
        const auto entry = ParseTarEntry(block, name);
        if (!entry)
        {
            error = "update archive has an unsupported entry type";
            return false;
        }
        const std::string raw_path = m_state.long_name.empty() ? name : m_state.long_name;
        m_state.long_name.clear();
        if (++m_state.entries > kMaxArchiveEntries || size > kMaxExtractedFileBytes ||
            size > kMaxExtractedBytes - m_state.total)
        {
            error = "archive expands beyond the safe extraction limit";
            return false;
        }
        const auto safe = NormalizeArchivePath(raw_path);
        if (!safe)
        {
            error = "archive contains an unsafe path";
            return false;
        }
        if (entry->directory)
        {
            if (m_seen_files.contains(*safe))
            {
                error = "archive contains a duplicate or conflicting path";
                return false;
            }
            m_seen_dirs.insert(*safe);
            m_state.total += size;
            if (!CreateExtractDir(m_dest, *safe, error))
            {
                return false;
            }
            EnterPayloadOrPadding(Phase::SkipData);
            return true;
        }
        if (m_seen_files.contains(*safe) || m_seen_dirs.contains(*safe))
        {
            error = "archive contains a duplicate or conflicting path";
            return false;
        }
        m_seen_files.insert(*safe);
        m_state.total += size;
        const std::filesystem::path target = m_dest / std::filesystem::path(*safe);
        if (!core::fs::EnsureParentDir(target, &error))
        {
            return false;
        }
        m_current_file = core::fs::OpenFile(target, "wb");
        if (!m_current_file)
        {
            error = std::format("could not write extracted file {}", *safe);
            return false;
        }
        m_current_path = target;
        m_current_exec = entry->executable || *safe == ReleaseExecutableName();
        if (size == 0U)
        {
            if (!FinishCurrentFile(error))
            {
                return false;
            }
            EnterPostPayload();
            return true;
        }
        m_phase = Phase::FileData;
        return true;
    }

    bool FinishCurrentFile(std::string& error)
    {
        const bool flush_ok = std::fflush(m_current_file.get()) == 0;
        const bool close_ok = std::fclose(m_current_file.release()) == 0;
        if (!flush_ok || !close_ok)
        {
            error = std::format("could not write extracted file {}",
                                core::fs::PathUTF8(m_current_path));
            return false;
        }
        if (m_current_exec)
        {
            MarkExecutable(m_current_path);
        }
        m_current_path.clear();
        m_current_exec = false;
        return true;
    }

    const std::filesystem::path& m_dest;
    Phase m_phase = Phase::Header;
    std::array<char, kTarBlockBytes> m_header{};
    std::size_t m_header_pos = 0U;
    char m_ext_type = 0;
    std::string m_ext_buf;
    std::size_t m_remaining = 0U;
    std::size_t m_padding = 0U;
    std::size_t m_zero_blocks = 0U;
    std::size_t m_trailer_pos = 0U;
    core::memory::UniqueFile m_current_file;
    std::filesystem::path m_current_path;
    bool m_current_exec = false;
    TarState m_state;
    core::memory::StringSet m_seen_files;
    core::memory::StringSet m_seen_dirs;
};

bool ExtractTarGzip(const std::filesystem::path& archive_path, const std::filesystem::path& dest,
                    std::string& error)
{
    if (!CheckArchiveFileSize(archive_path, error))
    {
        return false;
    }
    core::memory::UniqueFile file = core::fs::OpenFile(archive_path, "rb");
    if (!file)
    {
        error = "could not read update archive";
        return false;
    }
    z_stream stream{};
    if (inflateInit2(&stream, kGzipWindowBits) != Z_OK)
    {
        error = "could not initialize gzip decoder";
        return false;
    }
    auto end_stream = core::memory::MakeScopeExit([&stream]() noexcept { inflateEnd(&stream); });
    auto in_buf = std::make_unique<std::array<std::byte, kGzipInChunk>>();
    auto out_buf = std::make_unique<std::array<std::byte, kGzipOutChunk>>();
    TarStreamExtractor extractor(dest);
    std::size_t compressed_read = 0U;
    std::size_t inflated_bytes = 0U;
    bool eof = false;
    for (;;)
    {
        if (stream.avail_in == 0U && !eof)
        {
            const std::size_t got = std::fread(in_buf->data(), 1U, in_buf->size(), file.get());
            if (std::ferror(file.get()) != 0)
            {
                error = "could not read update archive";
                return false;
            }
            if (got == 0U)
            {
                eof = true;
                if (compressed_read == 0U)
                {
                    error = "update archive is empty";
                    return false;
                }
            }
            else
            {
                if (got > kMaxArchiveFileBytes - compressed_read)
                {
                    error = "update archive exceeds the safe file size limit";
                    return false;
                }
                compressed_read += got;
                stream.next_in = reinterpret_cast<Bytef*>(in_buf->data());
                stream.avail_in = static_cast<uInt>(got);
            }
        }
        stream.next_out = reinterpret_cast<Bytef*>(out_buf->data());
        stream.avail_out = static_cast<uInt>(out_buf->size());
        const int rc = inflate(&stream, Z_NO_FLUSH);
        const std::size_t produced = out_buf->size() - stream.avail_out;
        if (produced > kMaxExtractedBytes - inflated_bytes)
        {
            error = "update archive expands beyond the safe extraction limit";
            return false;
        }
        inflated_bytes += produced;
        if (produced > 0U &&
            !extractor.Consume(std::span<const std::byte>(out_buf->data(), produced), error))
        {
            return false;
        }
        if (rc == Z_STREAM_END)
        {
            if (HasTrailingFileData(stream, file.get(), error))
            {
                return false;
            }
            return extractor.Finish(error);
        }
        if (rc != Z_OK || (stream.avail_in == 0U && eof && stream.avail_out == out_buf->size()))
        {
            error = "update archive is not a valid gzip stream";
            return false;
        }
    }
}

std::optional<std::filesystem::path> FindPayloadRoot(const std::filesystem::path& extracted)
{
    const std::filesystem::path expected = ReleaseExecutableName();
    std::error_code ec;
    if (std::filesystem::is_regular_file(extracted / expected, ec))
    {
        return extracted;
    }
    std::vector<std::filesystem::path> top;
    for (std::filesystem::directory_iterator it(extracted, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
    {
        top.push_back(it->path());
    }
    if (ec || top.size() != 1U)
    {
        return std::nullopt;
    }
    if (std::filesystem::is_regular_file(top.front() / expected, ec))
    {
        return top.front();
    }
    return std::nullopt;
}

UpdateExtractResult ExtractFailure(std::string message)
{
    return UpdateExtractResult{.ok = false, .payload_dir = {}, .message = std::move(message)};
}

} // namespace

namespace
{
std::optional<std::filesystem::path> FindContentRoot(const std::filesystem::path& extracted)
{
    std::error_code ec;
    std::vector<std::filesystem::path> top;
    for (std::filesystem::directory_iterator it(extracted, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
    {
        top.push_back(it->path());
    }
    if (ec || top.size() != 1U || !std::filesystem::is_directory(top.front(), ec) || ec)
    {
        return extracted;
    }
    return top.front();
}

enum class ArchiveFormat : std::uint8_t
{
    Unknown,
    Zip,
    TarGzip,
};

[[nodiscard]] ArchiveFormat DetectArchiveFormat(const std::filesystem::path& archive_path)
{
    const std::string lower_name = core::string::LowerAscii(archive_path.filename().string());
    if (lower_name.ends_with(".zip"))
    {
        return ArchiveFormat::Zip;
    }
    if (lower_name.ends_with(".tar.gz") || lower_name.ends_with(".tgz"))
    {
        return ArchiveFormat::TarGzip;
    }
    return ArchiveFormat::Unknown;
}

[[nodiscard]] std::string ExtractionInputError(bool for_game_install)
{
    return for_game_install ? "no update archive or extraction directory"
                            : "no content archive or extraction directory";
}

[[nodiscard]] std::string ExtractionMissingError(bool for_game_install)
{
    return for_game_install ? "update archive is missing" : "content archive is missing";
}

void RemoveExtractionDirectory(const std::filesystem::path& dest_dir)
{
    std::error_code ec;
    std::filesystem::remove_all(dest_dir, ec);
}

[[nodiscard]] bool IsForbiddenBundledMoviePath(std::string_view relative_path) noexcept
{
    std::string normalized = core::string::LowerAscii(relative_path);
    std::ranges::replace(normalized, '\\', '/');
    if (normalized.empty())
    {
        return false;
    }
    const std::size_t slash = normalized.rfind('/');
    const std::string_view name = slash == std::string_view::npos
                                      ? std::string_view(normalized)
                                      : std::string_view(normalized).substr(slash + 1U);
    if ((name.starts_with("opening-60fps") || name.starts_with("bof3-opening-60fps")) &&
        HasPackSuffix(name))
    {
        return true;
    }
    if (name.starts_with("opening-") && name.ends_with(".mpg"))
    {
        return true;
    }
    return normalized.find("media/movies/") != std::string_view::npos &&
           normalized.ends_with(".mpg");
}

[[nodiscard]] std::optional<std::string> FindForbiddenMovieInTree(const std::filesystem::path& root)
{
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec))
    {
        if (ec || !entry.is_regular_file(ec))
        {
            continue;
        }
        const auto rel = std::filesystem::relative(entry.path(), root, ec);
        if (!ec && IsForbiddenBundledMoviePath(rel.generic_string()))
        {
            return std::format("update archive bundles forbidden opening movie '{}'",
                               rel.generic_string());
        }
    }
    return std::nullopt;
}

UpdateExtractResult FinalizeExtractedArchive(const std::filesystem::path& dest_dir,
                                             bool for_game_install)
{
    if (for_game_install)
    {
        const auto root = FindPayloadRoot(dest_dir);
        if (!root)
        {
            RemoveExtractionDirectory(dest_dir);
            return ExtractFailure("update archive does not contain a valid bof3-enhanced install");
        }
        if (auto err = FindForbiddenMovieInTree(*root))
        {
            RemoveExtractionDirectory(dest_dir);
            return ExtractFailure(std::move(*err));
        }
        return UpdateExtractResult{.ok = true, .payload_dir = *root, .message = {}};
    }
    if (const auto root = FindContentRoot(dest_dir))
    {
        return UpdateExtractResult{.ok = true, .payload_dir = *root, .message = {}};
    }
    RemoveExtractionDirectory(dest_dir);
    return ExtractFailure("content archive extraction failed");
}

UpdateExtractResult ExtractArchiveImpl(const std::filesystem::path& archive_path,
                                       const std::filesystem::path& dest_dir, bool for_game_install)
{
    if (archive_path.empty() || dest_dir.empty())
    {
        return ExtractFailure(ExtractionInputError(for_game_install));
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(archive_path, ec))
    {
        return ExtractFailure(ExtractionMissingError(for_game_install));
    }
    const ArchiveFormat format = DetectArchiveFormat(archive_path);
    if (format == ArchiveFormat::Unknown)
    {
        return ExtractFailure("unsupported update archive format");
    }
    std::filesystem::remove_all(dest_dir, ec);
    std::filesystem::create_directories(dest_dir, ec);
    if (ec)
    {
        return ExtractFailure("could not create update extraction directory");
    }
    std::string error;
    const bool extracted = format == ArchiveFormat::Zip
                               ? ExtractZip(archive_path, dest_dir, error)
                               : ExtractTarGzip(archive_path, dest_dir, error);
    if (!extracted)
    {
        RemoveExtractionDirectory(dest_dir);
        return ExtractFailure(error.empty() ? "could not extract update archive"
                                            : std::move(error));
    }
    return FinalizeExtractedArchive(dest_dir, for_game_install);
}
} // namespace

UpdateExtractResult ExtractUpdateArchive(const std::filesystem::path& archive_path,
                                         const std::filesystem::path& dest_dir)
{
    return ExtractArchiveImpl(archive_path, dest_dir, true);
}

UpdateExtractResult ExtractGameModuleArchive(const std::filesystem::path& archive_path,
                                             const std::filesystem::path& dest_dir,
                                             std::string_view module_filename)
{
    const std::string expected_name =
        module_filename.empty() ? DefaultGameModuleFileName() : std::string(module_filename);
    if (expected_name.empty() || expected_name.find('/') != std::string::npos ||
        expected_name.find('\\') != std::string::npos ||
        expected_name.find("..") != std::string::npos)
    {
        return ExtractFailure("invalid expected game module filename");
    }
    const UpdateExtractResult raw = ExtractArchiveImpl(archive_path, dest_dir, false);
    if (!raw.ok)
    {
        return raw;
    }
    if (auto err = FindForbiddenMovieInTree(raw.payload_dir))
    {
        RemoveExtractionDirectory(dest_dir);
        return ExtractFailure(std::move(*err));
    }
    const std::filesystem::path candidate = raw.payload_dir / expected_name;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(candidate, ec);
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
    {
        RemoveExtractionDirectory(dest_dir);
        return ExtractFailure(
            std::format("game module hotfix archive does not contain {}", expected_name));
    }
    const std::uintmax_t size = std::filesystem::file_size(candidate, ec);
    if (ec || size == 0U)
    {
        RemoveExtractionDirectory(dest_dir);
        return ExtractFailure(
            std::format("game module hotfix file {} is empty or unreadable", expected_name));
    }
    MarkExecutable(candidate);
    return raw;
}

UpdateExtractResult ExtractContentArchive(const std::filesystem::path& archive_path,
                                          const std::filesystem::path& dest_dir)
{
    return ExtractArchiveImpl(archive_path, dest_dir, false);
}
} // namespace runtime
