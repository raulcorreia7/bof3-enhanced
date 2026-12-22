#include "base/fs.h"
#include "base/os.h"
#include "updater/component_updater.h"
#include "updater/update.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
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

namespace engine
{
namespace
{
constexpr std::size_t kMaxArchiveFileBytes = 160UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxExtractedBytes = 1024UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxExtractedFileBytes = 512UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxArchiveEntries = 4096UZ;
constexpr std::size_t kMaxPathChars = 512UZ;
constexpr std::size_t kMaxCompressionRatio = 1000UZ;
constexpr std::size_t kTarBlockBytes = 512UZ;
constexpr int kBaseEight = 8;
constexpr int kBaseTen = 10;
constexpr std::size_t kPaxMinLine = 3U;
constexpr std::size_t kMaxPaxLengthDigits = 8U;
constexpr std::size_t kTarPrefixOffset = 345U;
constexpr std::size_t kTarPrefixLength = 155U;
constexpr std::size_t kTarMagicOffset = 257U;
constexpr unsigned char kMinPrintableAscii = 0x20U;
constexpr std::size_t kReservedDeviceStemLength = 4U;
constexpr std::size_t kReservedDevicePrefixLength = 3U;
constexpr std::size_t kTarMagicLength = 5U;
constexpr std::size_t kTarNameOffset = 0U;
constexpr std::size_t kTarNameLength = 100U;
constexpr std::size_t kTarModeOffset = 100U;
constexpr std::size_t kTarModeLength = 8U;
constexpr std::size_t kTarSizeOffset = 124U;
constexpr std::size_t kTarSizeLength = 12U;
constexpr std::size_t kTarTypeOffset = 156U;
constexpr std::uint32_t kUnixSymlinkMode = 0xA000U;
constexpr std::uint32_t kFileTypeMask = 0xF000U;
constexpr std::uint32_t kExecBits = 0x49U;
constexpr unsigned kUnixModeShift = 16U;
constexpr std::string_view kPaxPathPrefix = "path=";
constexpr std::size_t kGzipOutChunk = 16UZ * 1024UZ;
constexpr int kGzipWindowBits = 16 + MAX_WBITS;

struct ArchiveEntry
{
    std::string path;
    zip_uint64_t index = 0U;
    std::size_t size = 0U;
    bool directory = false;
    bool executable = false;
};

std::string PathUtf8(const std::filesystem::path& path)
{
    const auto utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

bool HasUnsafePathChars(std::string_view raw) noexcept
{
    if (raw.empty() || raw.size() > kMaxPathChars || raw.front() == '/' ||
        raw.find('\\') != std::string_view::npos || raw.find('\0') != std::string_view::npos ||
        raw.find(':') != std::string_view::npos ||
        raw.find_first_of("<>\"|?*") != std::string_view::npos)
    {
        return true;
    }
    return std::ranges::any_of(raw, [](char c)
                               { return static_cast<unsigned char>(c) < kMinPrintableAscii; });
}

bool EqualsIgnoreCase(std::string_view text, std::string_view upper) noexcept
{
    if (text.size() != upper.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        char c = text[i];
        if (c >= 'a' && c <= 'z')
        {
            c = static_cast<char>(c - 'a' + 'A');
        }
        if (c != upper[i])
        {
            return false;
        }
    }
    return true;
}

bool IsWindowsReservedName(std::string_view part) noexcept
{
    const std::string_view stem = part.substr(0U, part.find('.'));
    static constexpr std::array<std::string_view, 6> kReserved = {
        "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$",
    };
    if (std::ranges::any_of(kReserved,
                            [stem](std::string_view name) { return EqualsIgnoreCase(stem, name); }))
    {
        return true;
    }
    return stem.size() == kReservedDeviceStemLength &&
           (EqualsIgnoreCase(stem.substr(0U, kReservedDevicePrefixLength), "COM") ||
            EqualsIgnoreCase(stem.substr(0U, kReservedDevicePrefixLength), "LPT")) &&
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

void MarkExecutable(const std::filesystem::path& path)
{
#if CORE_PLATFORM_WINDOWS
    (void)path;
#else
    std::error_code ec;
    const auto current = std::filesystem::status(path, ec).permissions();
    if (ec)
    {
        return;
    }
    std::filesystem::permissions(path,
                                 current | std::filesystem::perms::owner_exec |
                                     std::filesystem::perms::group_exec |
                                     std::filesystem::perms::others_exec,
                                 std::filesystem::perm_options::replace, ec);
#endif
}

bool WriteExtractedFile(const std::filesystem::path& dest, std::string_view relative,
                        std::span<const std::byte> bytes, bool executable, std::string& error)
{
    const std::filesystem::path target = dest / std::filesystem::path(relative);
    const auto data = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    if (!core::WriteFileAtomic(target, data, &error))
    {
        if (error.empty())
        {
            error = std::format("could not write extracted file {}", relative);
        }
        return false;
    }
    if (executable)
    {
        MarkExecutable(target);
    }
    return true;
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
    std::vector<std::byte> bytes(entry.size);
    std::size_t done = 0U;
    while (done < bytes.size())
    {
        const zip_int64_t got = zip_fread(file, bytes.data() + done, bytes.size() - done);
        if (got <= 0 || static_cast<std::size_t>(got) > bytes.size() - done)
        {
            zip_fclose(file);
            error = "could not read archive entry";
            return false;
        }
        done += static_cast<std::size_t>(got);
    }
    zip_fclose(file);
    return WriteExtractedFile(dest, entry.path, bytes, entry.executable, error);
}

bool ExtractZip(const std::filesystem::path& archive_path, const std::filesystem::path& dest,
                std::string& error)
{
    const std::string text = PathUtf8(archive_path);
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

bool InflateGzip(std::span<const std::byte> input, std::vector<std::byte>& out, std::string& error)
{
    if (input.empty())
    {
        error = "update archive is empty";
        return false;
    }
    z_stream stream{};
    if (inflateInit2(&stream, kGzipWindowBits) != Z_OK)
    {
        error = "could not initialize gzip decoder";
        return false;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<std::byte*>(input.data()));
    stream.avail_in = static_cast<uInt>(std::min<std::size_t>(input.size(), UINT_MAX));
    std::array<std::byte, kGzipOutChunk> chunk{};
    bool ok = false;
    for (;;)
    {
        stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        const int rc = inflate(&stream, Z_NO_FLUSH);
        const std::size_t produced = chunk.size() - stream.avail_out;
        if (out.size() > kMaxExtractedBytes - produced)
        {
            error = "update archive expands beyond the safe extraction limit";
            break;
        }
        out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
        if (rc == Z_STREAM_END)
        {
            ok = true;
            break;
        }
        if (rc != Z_OK || (stream.avail_in == 0U && stream.avail_out == chunk.size()))
        {
            error = "update archive is not a valid gzip stream";
            break;
        }
    }
    inflateEnd(&stream);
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

std::optional<std::string> ParsePaxPath(std::string_view data)
{
    std::size_t pos = 0U;
    while (pos + kPaxMinLine <= data.size())
    {
        const std::size_t space = data.find(' ', pos);
        if (space == std::string_view::npos || space - pos > kMaxPaxLengthDigits)
        {
            return std::nullopt;
        }
        std::size_t len = 0U;
        const auto [ptr, ec] =
            std::from_chars(data.data() + pos, data.data() + space, len, kBaseTen);
        if (ec != std::errc{} || ptr != data.data() + space || len < kPaxMinLine ||
            pos + len > data.size() || data[pos + len - 1U] != '\n')
        {
            return std::nullopt;
        }
        const std::string_view line = data.substr(space + 1U, len - (space - pos) - 2U);
        if (line.starts_with(kPaxPathPrefix))
        {
            return std::string(line.substr(kPaxPathPrefix.size()));
        }
        pos += len;
    }
    return std::nullopt;
}

struct TarPermissions
{
    bool directory = false;
    bool executable = false;
};

std::optional<TarPermissions> ParseTarEntry(std::string_view block, std::string& name,
                                            std::size_t& size)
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
    const auto parsed_size = ParseOctal(block.substr(kTarSizeOffset, kTarSizeLength));
    const auto parsed_mode = ParseOctal(block.substr(kTarModeOffset, kTarModeLength));
    if (!parsed_size || !parsed_mode)
    {
        return std::nullopt;
    }
    const std::string prefix = block.substr(kTarMagicOffset, kTarMagicLength) == "ustar"
                                   ? TarTextField(block, kTarPrefixOffset, kTarPrefixLength)
                                   : std::string{};
    name = TarTextField(block, kTarNameOffset, kTarNameLength);
    if (!prefix.empty())
    {
        name = prefix + "/" + name;
    }
    if (directory && !name.ends_with('/'))
    {
        name.push_back('/');
    }
    size = *parsed_size;
    return TarPermissions{.directory = directory, .executable = (*parsed_mode & kExecBits) != 0U};
}

struct TarState
{
    std::size_t entries = 0U;
    std::size_t total = 0U;
    std::string long_name;
};

struct TarRawEntry
{
    char type = 0;
    std::string_view data{};
    std::size_t size = 0U;
    std::size_t next = 0U;
};

enum class TarExtendOutcome : std::uint8_t
{
    NotExtension = 0,
    Handled,
    Error,
};

bool ReadTarRawEntry(std::string_view tar, std::size_t pos, TarRawEntry& out, bool& end,
                     std::string& error)
{
    end = false;
    if (pos + kTarBlockBytes > tar.size())
    {
        end = true;
        return true;
    }
    const std::string_view block = tar.substr(pos, kTarBlockBytes);
    if (std::ranges::all_of(block, [](char c) { return c == '\0'; }))
    {
        end = true;
        return true;
    }
    const auto parsed_size = ParseOctal(block.substr(kTarSizeOffset, kTarSizeLength));
    if (!parsed_size || *parsed_size > kMaxExtractedBytes ||
        tar.size() - pos - kTarBlockBytes < *parsed_size)
    {
        error = "update archive is truncated or malformed";
        return false;
    }
    const std::size_t data_pos = pos + kTarBlockBytes;
    const std::size_t padded_blocks = (*parsed_size + kTarBlockBytes - 1U) / kTarBlockBytes;
    out.type = block[kTarTypeOffset];
    out.size = *parsed_size;
    out.data = tar.substr(data_pos, *parsed_size);
    out.next = data_pos + (padded_blocks * kTarBlockBytes);
    return true;
}

TarExtendOutcome HandleTarExtension(const TarRawEntry& raw, TarState& state, std::string& error)
{
    if (raw.type == 'L')
    {
        state.long_name = TarTextField(raw.data, 0U, raw.data.size());
        return TarExtendOutcome::Handled;
    }
    if (raw.type == 'x')
    {
        const auto pax_path = ParsePaxPath(raw.data);
        if (!pax_path)
        {
            error = "update archive has an invalid PAX path record";
            return TarExtendOutcome::Error;
        }
        state.long_name = *pax_path;
        return TarExtendOutcome::Handled;
    }
    return raw.type == 'g' ? TarExtendOutcome::Handled : TarExtendOutcome::NotExtension;
}

bool ExtractTarEntry(std::string_view block, const TarRawEntry& raw, TarState& state,
                     const std::filesystem::path& dest, std::string& error)
{
    std::string name;
    std::size_t size = 0U;
    const auto entry = ParseTarEntry(block, name, size);
    if (!entry || size != raw.size)
    {
        error = "update archive has an unsupported entry type";
        return false;
    }
    const std::string raw_path = state.long_name.empty() ? name : state.long_name;
    state.long_name.clear();
    if (++state.entries > kMaxArchiveEntries || size > kMaxExtractedFileBytes ||
        size > kMaxExtractedBytes - state.total)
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
    state.total += size;
    if (entry->directory)
    {
        return CreateExtractDir(dest, *safe, error);
    }
    const auto bytes = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(raw.data.data()), raw.data.size());
    const bool executable = entry->executable || *safe == ReleaseExecutableName();
    return WriteExtractedFile(dest, *safe, bytes, executable, error);
}

bool InflateTarArchive(const std::filesystem::path& archive_path, std::vector<std::byte>& tar,
                       std::string& error)
{
    const auto archive_bytes = core::ReadFileBytes(archive_path, &error, kMaxArchiveFileBytes);
    if (!archive_bytes)
    {
        if (error.empty())
        {
            error = "could not read update archive";
        }
        return false;
    }
    const auto input = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(archive_bytes->data()), archive_bytes->size());
    return InflateGzip(input, tar, error);
}

enum class TarStepOutcome : std::uint8_t
{
    Continue = 0,
    Stop,
    Error,
};

TarStepOutcome StepTar(std::string_view view, std::size_t& pos, TarState& state,
                       const std::filesystem::path& dest, std::string& error)
{
    TarRawEntry raw;
    bool end = false;
    if (!ReadTarRawEntry(view, pos, raw, end, error))
    {
        return TarStepOutcome::Error;
    }
    if (end)
    {
        return TarStepOutcome::Stop;
    }
    const TarExtendOutcome outcome = HandleTarExtension(raw, state, error);
    if (outcome == TarExtendOutcome::Error)
    {
        return TarStepOutcome::Error;
    }
    if (outcome == TarExtendOutcome::NotExtension &&
        !ExtractTarEntry(view.substr(pos, kTarBlockBytes), raw, state, dest, error))
    {
        return TarStepOutcome::Error;
    }
    pos = raw.next;
    return TarStepOutcome::Continue;
}

bool ExtractTarGzip(const std::filesystem::path& archive_path, const std::filesystem::path& dest,
                    std::string& error)
{
    std::vector<std::byte> tar;
    if (!InflateTarArchive(archive_path, tar, error))
    {
        return false;
    }
    const std::string_view view(reinterpret_cast<const char*>(tar.data()), tar.size());
    TarState state;
    std::size_t pos = 0U;
    while (pos < tar.size())
    {
        const TarStepOutcome outcome = StepTar(view, pos, state, dest, error);
        if (outcome == TarStepOutcome::Error)
        {
            return false;
        }
        if (outcome == TarStepOutcome::Stop)
        {
            break;
        }
    }
    if (!state.long_name.empty())
    {
        error = "update archive ends with an incomplete long-name entry";
        return false;
    }
    return true;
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
    const std::string archive_name = archive_path.filename().string();
    std::string lower_name;
    lower_name.reserve(archive_name.size());
    std::ranges::transform(archive_name, std::back_inserter(lower_name),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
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

UpdateExtractResult ExtractContentArchive(const std::filesystem::path& archive_path,
                                          const std::filesystem::path& dest_dir)
{
    return ExtractArchiveImpl(archive_path, dest_dir, false);
}
} // namespace engine
