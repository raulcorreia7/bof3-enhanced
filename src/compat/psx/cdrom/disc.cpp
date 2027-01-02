#include "compat/psx/cdrom/disc.h"

#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/core/memory/arena.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace psx
{
namespace
{
constexpr std::size_t kReadFileInitialReserveLimit = 1024UZ * 1024U;

struct DiscFolder
{
    bool complete = false;
    bool has_bin = false;
    bool has_extract = false;
    std::optional<std::filesystem::path> cue;
};

DiscFolder InspectFolder(const std::filesystem::path& folder, std::string_view boot_exe)
{
    DiscFolder result;
    bool has_cnf = false;
    bool has_exe = false;
    unsigned cue_count = 0;
    const auto exe = NormalizeDiscPath(boot_exe);
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto name = NormalizeDiscPath(it->path().filename().string());
        has_cnf = has_cnf || name == "SYSTEM.CNF";
        has_exe = has_exe || name == exe;
        result.has_bin = result.has_bin || name == "BIN";
        result.has_extract |= name == "LOGO";
        if (name.ends_with(".CUE") && it->is_regular_file(ec))
        {
            ++cue_count;
            result.cue = it->path();
        }
    }
    if (ec)
    {
        return {};
    }
    result.has_extract = result.has_extract || result.has_bin || has_cnf || has_exe;
    result.complete = !exe.empty() && has_cnf && has_exe;
    if (cue_count > 1U)
    {
        result.cue.reset();
    }
    return result;
}

std::unique_ptr<IDiscSource> OpenBinFolder(const std::filesystem::path& candidate,
                                           std::string_view boot_exe, bool allow_bin,
                                           DiscCatalog catalog)
{
    const auto dir = candidate.has_filename() ? candidate : candidate.parent_path();
    if ((!allow_bin && catalog.files.empty()) ||
        !core::string::EqualsIgnoreCaseAscii(dir.filename().string(), "BIN"))
    {
        return nullptr;
    }
    const auto root = dir.has_parent_path() ? dir.parent_path() : std::filesystem::path(".");
    if (allow_bin && HoldsExtractedDisc(root, boot_exe))
    {
        return OpenExtractedTree(root, boot_exe, catalog);
    }
    return catalog.files.empty() ? nullptr : OpenExtractedTree(dir, boot_exe, catalog, "BIN/");
}

std::unique_ptr<IDiscSource> OpenCandidate(const std::filesystem::path& candidate,
                                           std::string_view boot_exe, bool allow_bin,
                                           DiscCatalog catalog)
{
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec))
    {
        return OpenDiscImage(candidate, catalog);
    }
    if (!std::filesystem::is_directory(candidate, ec))
    {
        return nullptr;
    }

    const auto folder = InspectFolder(candidate, boot_exe);
    if (folder.has_extract && folder.cue && !catalog.files.empty())
    {
        return OpenMixedTree(candidate, *folder.cue, boot_exe, catalog);
    }
    if (folder.complete)
    {
        return OpenExtractedTree(candidate, boot_exe, catalog);
    }
    if (folder.cue)
    {
        return OpenCueImage(*folder.cue);
    }
    if (folder.has_bin && !catalog.files.empty())
    {
        return OpenExtractedTree(candidate, boot_exe, catalog);
    }
    return OpenBinFolder(candidate, boot_exe, allow_bin, catalog);
}

std::unique_ptr<IDiscSource> OpenFirst(std::span<const std::filesystem::path> candidates,
                                       std::string_view boot_exe, bool allow_bin,
                                       DiscCatalog catalog)
{
    for (const auto& candidate : candidates)
    {
        if (candidate.empty())
        {
            continue;
        }
        if (auto source = OpenCandidate(candidate, boot_exe, allow_bin, catalog))
        {
            return source;
        }
    }
    return nullptr;
}

}

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe)
{
    return InspectFolder(folder, boot_exe).complete;
}

bool IDiscSource::ReadSectorsPayload(std::uint32_t start_lba, std::span<std::uint8_t> out)
{
    if (out.empty())
    {
        return true;
    }
    const std::uint64_t sector_count = (out.size() + (kSectorSize - 1U)) / kSectorSize;
    const std::uint64_t max_sectors =
        static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) - start_lba + 1ULL;
    if (sector_count > max_sectors)
    {
        return false;
    }
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    std::size_t offset = 0U;
    std::uint32_t lba = start_lba;
    while (offset < out.size())
    {
        const std::size_t count = std::min<std::size_t>(kSectorSize, out.size() - offset);
        const std::span<const std::uint8_t> view = SectorView(lba, scratch);
        if (view.size() < kSectorDataOffset + count)
        {
            return false;
        }
        std::memcpy(out.data() + offset, view.data() + kSectorDataOffset, count);
        offset += count;
        ++lba;
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> IDiscSource::ReadFile(std::string_view path)
{
    const auto file = Find(path);
    if (!file)
    {
        return std::nullopt;
    }

    const std::uint32_t last_sector = file->size == 0U ? 0U : (file->size - 1U) / kSectorSize;
    if (last_sector > std::numeric_limits<std::uint32_t>::max() - file->lba)
    {
        return std::nullopt;
    }
    if (file->size == 0U)
    {
        return std::vector<std::uint8_t>{};
    }

    const std::size_t initial_chunk =
        std::min<std::size_t>(file->size, kReadFileInitialReserveLimit);
    std::vector<std::uint8_t> data(initial_chunk);
    if (!ReadSectorsPayload(file->lba, data))
    {
        return std::nullopt;
    }
    if (initial_chunk < file->size)
    {
        const std::size_t tail_bytes = static_cast<std::size_t>(file->size) - initial_chunk;
        data.resize(file->size);
        const std::uint32_t tail_lba =
            file->lba + static_cast<std::uint32_t>(initial_chunk / kSectorSize);
        if (!ReadSectorsPayload(tail_lba,
                                std::span<std::uint8_t>(data).subspan(initial_chunk, tail_bytes)))
        {
            return std::nullopt;
        }
    }
    return data;
}

std::unique_ptr<IDiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                        std::string_view boot_exe, DiscCatalog catalog)
{
    return OpenFirst(candidates, boot_exe, true, catalog);
}

std::unique_ptr<IDiscSource> LocateDisc(const std::filesystem::path& selection,
                                        std::span<const std::filesystem::path> search_dirs,
                                        std::string_view boot_exe, DiscCatalog catalog)
{
    return selection.empty() ? OpenFirst(search_dirs, boot_exe, false, catalog)
                             : OpenCandidate(selection, boot_exe, true, catalog);
}

std::string_view NormalizeDiscPathInto(std::string_view path, core::memory::Arena& arena) noexcept
{
    if (const std::size_t version = path.find(';'); version != std::string_view::npos)
    {
        path = path.substr(0, version);
    }
    while (!path.empty() && (path.front() == '/' || path.front() == '\\'))
    {
        path.remove_prefix(1U);
    }
    char* dst = arena.AllocNoZero<char>(path.size() + 1U);
    if (dst == nullptr)
    {
        return {};
    }
    for (std::size_t i = 0; i < path.size(); ++i)
    {
        const char c = path[i];
        dst[i] = c == '\\' ? '/' : core::string::ToUpperAsciiChar(c);
    }
    dst[path.size()] = '\0';
    return {dst, path.size()};
}

std::string NormalizeDiscPath(std::string_view path)
{
    constexpr std::size_t kPathScratchBytes = 512U;
    core::memory::StackArena<kPathScratchBytes> scratch;
    if (const std::string_view normalized = NormalizeDiscPathInto(path, scratch.Get());
        !normalized.empty() || path.empty())
    {
        return std::string(normalized);
    }
    if (const std::size_t version = path.find(';'); version != std::string_view::npos)
    {
        path = path.substr(0, version);
    }

    std::string out;
    out.reserve(path.size());
    for (const char c : path)
    {
        out += c == '\\' ? '/' : core::string::ToUpperAsciiChar(c);
    }

    out.erase(0, out.find_first_not_of('/'));
    return out;
}

namespace
{

bool MatchesSerialChar(char ch, char pattern) noexcept
{
    if (pattern == 'A')
    {
        return core::string::IsAsciiAlpha(ch);
    }
    if (pattern == '0')
    {
        return core::string::IsAsciiDigit(ch);
    }
    return ch == pattern;
}

bool FitsSerialAt(std::string_view text, std::size_t at) noexcept
{
    constexpr std::string_view kShape = "AAAA_000.00";
    if (at + kShape.size() > text.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < kShape.size(); ++i)
    {
        if (!MatchesSerialChar(text[at + i], kShape[i]))
        {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<std::string> SerialInSystemCnf(std::string_view text)
{
    constexpr std::size_t kLetters = 4U;
    constexpr std::size_t kMidDigits = 3U;
    constexpr std::size_t kTailOffset = 9U;
    constexpr std::size_t kTailDigits = 2U;

    for (std::size_t at = 0U; at < text.size(); ++at)
    {
        if (FitsSerialAt(text, at))
        {
            return std::format("{}-{}{}", text.substr(at, kLetters),
                               text.substr(at + kLetters + 1U, kMidDigits),
                               text.substr(at + kTailOffset, kTailDigits));
        }
    }
    return std::nullopt;
}

DiscVerifyResult VerifyDisc(IDiscSource& disc, std::string_view expected_serial,
                            std::string_view boot_exe)
{
    if (const auto serial = disc.DataSerial(); !serial.empty())
    {
        return {.ok = serial == expected_serial,
                .found_serial = std::string(serial),
                .reason = serial == expected_serial ? "" : "data belongs to a different edition"};
    }
    const auto system = disc.ReadFile("SYSTEM.CNF");
    if (!system)
    {
        if (disc.Find("PSP_GAME") || disc.Find("UMD_DATA.BIN"))
        {
            return {.ok = false,
                    .found_serial = std::nullopt,
                    .reason = "PSP UMD detected. This build requires a PlayStation disc."};
        }
        return {.ok = false, .found_serial = std::nullopt, .reason = "SYSTEM.CNF is missing"};
    }
    const auto found =
        SerialInSystemCnf({reinterpret_cast<const char*>(system->data()), system->size()});
    if (found != expected_serial)
    {
        return {.ok = false,
                .found_serial = found,
                .reason = std::format("SYSTEM.CNF does not boot {}", expected_serial)};
    }
    if (!disc.Find(boot_exe))
    {
        return {
            .ok = false, .found_serial = found, .reason = std::format("{} is missing", boot_exe)};
    }
    return {.ok = true, .found_serial = found, .reason = {}};
}

}
