#include "engine/core/text/strings.h"
#include "engine/platform/android/disc_import_abi.h"
#include "engine/platform/android/disc_import_internal.h"
#include "engine/platform/os/os.h"
#include "sha1.hpp"
#include "zip.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <istream>
#include <memory>
#include <optional>
#include <span>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <zipconf.h>

namespace fs = std::filesystem;

namespace platform::detail
{

namespace
{

constexpr std::size_t kMaxZipEntries = 256UZ;
constexpr std::uint64_t kMaxZipBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kZipBufferBytes = 64UZ * 1024UZ;
constexpr std::size_t kHexSha1Len = 40UZ;

std::ptrdiff_t ReadChars(int fd, std::span<char> dst) noexcept
{
    return core::os::ReadBytesRaw(
        fd, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(dst.data()), dst.size()));
}

struct SpanStreamBuf final : std::streambuf
{
    explicit SpanStreamBuf(std::span<const char> data) noexcept
    {
        char* begin = const_cast<char*>(data.data());
        setg(begin, begin, begin + data.size());
    }
};

void FeedSha1(SHA1& sha1, std::span<const char> chunk)
{
    SpanStreamBuf buf(chunk);
    std::istream stream(&buf);
    sha1.update(stream);
}

bool CheckTrackDigest(const RedumpTrackSpec& track, int fd, std::uint64_t read_total, SHA1& sha1,
                      ErrorOut& err)
{
    const std::string track_name(track.name);
    if (read_total != track.size)
    {
        err.Fail("Wrong size for " + track_name + " (expected " + std::to_string(track.size) +
                 " bytes, got " + std::to_string(read_total) + " bytes).");
        return false;
    }
    std::uint8_t extra = 0U;
    if (core::os::ReadBytesRaw(fd, std::span<std::uint8_t>(&extra, 1UZ)) > 0)
    {
        err.Fail("Wrong size for " + track_name + " (file is larger than expected " +
                 std::to_string(track.size) + " bytes).");
        return false;
    }
    const std::string digest = sha1.final();
    if (digest.size() != kHexSha1Len ||
        !core::string::EqualsIgnoreCaseAscii(digest, track.sha1_hex))
    {
        err.Fail("Checksum mismatch for " + track_name +
                 ". Please select the Redump US disc image.");
        return false;
    }
    return true;
}

bool StreamTrackChunk(int fd, std::vector<char>& buffer, std::size_t want, SHA1& sha1,
                      std::ofstream* output, const std::string& track_name, std::size_t& out_count,
                      ErrorOut& err)
{
    const auto got = ReadChars(fd, std::span<char>(buffer.data(), want));
    if (got < 0)
    {
        err.Fail("Read failed for " + track_name);
        return false;
    }
    out_count = static_cast<std::size_t>(got);
    if (out_count == 0UZ)
    {
        return true;
    }
    FeedSha1(sha1, std::span<const char>(buffer.data(), out_count));
    if (output != nullptr && !WriteAllBytes(*output, buffer.data(), out_count))
    {
        err.Fail("Write failed for " + track_name);
        return false;
    }
    return true;
}

bool IsInsideCanonicalRoot(const fs::path& candidate, const fs::path& root_canon)
{
    auto root_it = root_canon.begin();
    auto cand_it = candidate.begin();
    for (; root_it != root_canon.end(); ++root_it, ++cand_it)
    {
        if (cand_it == candidate.end() || *cand_it != *root_it)
        {
            return false;
        }
    }
    return cand_it != candidate.end();
}

void AppendSegment(std::string& rel, std::string_view part)
{
    if (part.empty() || part == ".")
    {
        return;
    }
    if (!rel.empty())
    {
        rel.push_back('/');
    }
    rel.append(part);
}

std::optional<std::string> JoinCleanPathSegments(std::string_view normalized,
                                                 std::string_view raw_name, ErrorOut& err)
{
    std::string rel;
    std::string_view remaining = normalized;
    while (!remaining.empty())
    {
        const std::size_t slash = remaining.find('/');
        const std::string_view part =
            slash == std::string_view::npos ? remaining : remaining.substr(0UZ, slash);
        if (part == "..")
        {
            err.Fail("Rejected unsafe path in zip archive: " + std::string(raw_name));
            return std::nullopt;
        }
        AppendSegment(rel, part);
        if (slash == std::string_view::npos)
        {
            break;
        }
        remaining.remove_prefix(slash + 1UZ);
    }
    return rel;
}

std::optional<std::string> ValidateZipEntryPath(std::string_view raw_name, ErrorOut& err)
{
    if (raw_name.empty() || raw_name.find('\0') != std::string_view::npos)
    {
        err.Fail("Rejected unsafe path in zip archive.");
        return std::nullopt;
    }
    const std::string normalized = ReplaceBackslashes(raw_name);
    if (normalized.front() == '/' || HasDrivePrefix(normalized))
    {
        err.Fail("Rejected unsafe path in zip archive: " + std::string(raw_name));
        return std::nullopt;
    }
    return JoinCleanPathSegments(normalized, raw_name, err);
}

int32_t CountDepth(std::string_view parent_rel) noexcept
{
    return parent_rel.empty() ? 0 : static_cast<int32_t>(std::ranges::count(parent_rel, '/') + 1);
}

struct ZipCloser
{
    void operator()(zip_t* archive) const noexcept
    {
        if (archive != nullptr)
        {
            (void)zip_close(archive);
        }
    }
};

struct ZipFileCloser
{
    void operator()(zip_file_t* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)zip_fclose(file);
        }
    }
};

zip_t* OpenZipDupFd(int fd, ErrorOut& err)
{
    core::os::RewindFdRaw(fd);
    const int open_fd = core::os::DupFdRaw(fd);
    if (open_fd < 0)
    {
        err.Fail("Cannot open zip archive descriptor.");
        return nullptr;
    }
    int zip_err = 0;
    zip_t* archive = zip_fdopen(open_fd, ZIP_RDONLY, &zip_err);
    if (archive == nullptr)
    {
        // zip_fdopen does NOT close open_fd on failure.
        core::os::CloseFileRaw(open_fd);
        err.Fail("Cannot read zip archive.");
        return nullptr;
    }
    return archive;
}

bool WriteZipChunk(std::ofstream& out, const char* data, std::size_t count,
                   const std::string& label, std::uint64_t& total_extracted,
                   std::uint64_t& entry_bytes, const ProgressCtx& progress, ErrorOut& err)
{
    if (total_extracted > kMaxZipBytes || count > kMaxZipBytes - total_extracted)
    {
        err.Fail("Archive exceeds maximum supported size.");
        return false;
    }
    total_extracted += count;
    entry_bytes += count;
    if (!WriteAllBytes(out, data, count))
    {
        err.Fail("Write failed for extracted file: " + label);
        return false;
    }
    if ((entry_bytes % kProgressStepBytes) < count)
    {
        progress.Report(1, 1, label, total_extracted, total_extracted);
    }
    return true;
}

bool StreamZipToFile(zip_file_t* zf, std::ofstream& out, const std::string& label,
                     std::uint64_t& total_extracted, const ProgressCtx& progress, ErrorOut& err)
{
    std::vector<char> buffer(kZipBufferBytes);
    std::uint64_t entry_bytes = 0ULL;
    while (true)
    {
        if (CheckCancelled(progress, err))
        {
            return false;
        }
        const zip_int64_t got = zip_fread(zf, buffer.data(), buffer.size());
        if (got < 0)
        {
            err.Fail("Corrupt zip entry: " + label);
            return false;
        }
        if (got == 0)
        {
            return true;
        }
        if (!WriteZipChunk(out, buffer.data(), static_cast<std::size_t>(got), label,
                           total_extracted, entry_bytes, progress, err))
        {
            return false;
        }
    }
}

bool ExtractZipEntry(zip_t* archive, zip_uint64_t index, const fs::path& dest,
                     const std::string& label, std::uint64_t& total_extracted,
                     const ProgressCtx& progress, ErrorOut& err)
{
    std::unique_ptr<zip_file_t, ZipFileCloser> zf(zip_fopen_index(archive, index, 0));
    if (!zf)
    {
        err.Fail("Cannot open archive entry: " + label);
        return false;
    }
    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        err.Fail("Cannot write extracted file: " + label);
        return false;
    }
    if (!StreamZipToFile(zf.get(), out, label, total_extracted, progress, err))
    {
        return false;
    }
    out.flush();
    if (!out.good())
    {
        err.Fail("Flush failed for extracted file: " + label);
        return false;
    }
    return true;
}

bool IsMacOsJunk(std::string_view safe_rel) noexcept
{
    const std::size_t slash = safe_rel.find('/');
    const std::string_view first =
        slash == std::string_view::npos ? safe_rel : safe_rel.substr(0UZ, slash);
    return first == "__MACOSX";
}

bool RecordExtractedEntry(const fs::path& dest, std::string_view safe_rel, const std::string& leaf,
                          std::vector<OwnedEntry>& extracted, ErrorOut& err)
{
    const std::size_t last_slash = safe_rel.rfind('/');
    const std::string parent_rel = last_slash == std::string_view::npos
                                       ? std::string{}
                                       : std::string(safe_rel.substr(0UZ, last_slash));
    const int32_t depth = CountDepth(parent_rel);
    if (depth > ANDROID_DISC_MAX_SCAN_DEPTH || IsZipFile(leaf))
    {
        return true;
    }
    const int file_fd = core::os::OpenReadFileRaw(dest);
    if (file_fd < 0)
    {
        err.Fail("Cannot reopen extracted file: " + leaf);
        return false;
    }
    extracted.push_back(OwnedEntry{
        .name = leaf, .parent_id = parent_rel, .depth = depth, .fd = FdGuard(file_fd, true)});
    return true;
}

bool ExtractSingleArchiveItem(zip_t* archive, zip_uint64_t idx, const fs::path& extract_canon,
                              std::uint64_t& total_extracted, std::vector<OwnedEntry>& extracted,
                              const ProgressCtx& progress, ErrorOut& err)
{
    zip_stat_t st{};
    if (zip_stat_index(archive, idx, 0, &st) != 0 || st.name == nullptr)
    {
        err.Fail("Cannot read archive entry metadata.");
        return false;
    }
    const std::string_view raw_name(st.name);
    const auto safe_rel = ValidateZipEntryPath(raw_name, err);
    if (!safe_rel)
    {
        return false;
    }
    if (safe_rel->empty() || raw_name.ends_with('/') || raw_name.ends_with('\\') ||
        IsMacOsJunk(*safe_rel))
    {
        return true;
    }
    std::error_code ec;
    const fs::path dest = fs::weakly_canonical(extract_canon / *safe_rel, ec);
    if (ec || !IsInsideCanonicalRoot(dest, extract_canon))
    {
        err.Fail("Rejected unsafe path in zip archive: " + std::string(raw_name));
        return false;
    }
    fs::create_directories(dest.parent_path(), ec);
    if (ec)
    {
        err.Fail("Cannot create folder for archive entry.");
        return false;
    }
    const std::string leaf = dest.filename().string();
    return ExtractZipEntry(archive, idx, dest, leaf, total_extracted, progress, err) &&
           RecordExtractedEntry(dest, *safe_rel, leaf, extracted, err);
}

bool ExtractAllArchiveEntries(zip_t* archive, const fs::path& extract_canon,
                              std::vector<OwnedEntry>& extracted, const ProgressCtx& progress,
                              ErrorOut& err)
{
    const zip_int64_t num_entries = zip_get_num_entries(archive, 0);
    if (num_entries < 0)
    {
        err.Fail("Cannot inspect zip archive entries.");
        return false;
    }
    if (std::cmp_greater(num_entries, kMaxZipEntries))
    {
        err.Fail("Archive contains too many entries.");
        return false;
    }
    std::uint64_t total_extracted = 0ULL;
    for (zip_int64_t i = 0; i < num_entries; ++i)
    {
        if (CheckCancelled(progress, err) ||
            !ExtractSingleArchiveItem(archive, static_cast<zip_uint64_t>(i), extract_canon,
                                      total_extracted, extracted, progress, err))
        {
            return false;
        }
    }
    if (extracted.empty())
    {
        err.Fail("ZIP archive contains no supported disc files.");
        return false;
    }
    return true;
}

bool VerifySingleFile(const fs::path& path, int32_t idx, int32_t count, std::uint64_t base_done,
                      std::uint64_t total_bytes, const ProgressCtx& progress, ErrorOut& err)
{
    const std::string name = path.filename().string();
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) == 0ULL || ec)
    {
        err.Fail("Disc file is missing or empty: " + name);
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
    {
        err.Fail("Cannot open disc file: " + name);
        return false;
    }
    std::vector<char> buffer(kCopyBufferBytes);
    std::uint64_t read_total = 0ULL;
    std::uint64_t next_report = 0ULL;
    progress.Report(idx, count, name, base_done, total_bytes);
    while (in)
    {
        if (CheckCancelled(progress, err))
        {
            return false;
        }
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::uint64_t>(in.gcount());
        if (got == 0ULL)
        {
            break;
        }
        read_total += got;
        if (read_total >= next_report)
        {
            progress.Report(idx, count, name, base_done + read_total, total_bytes);
            next_report = read_total + kProgressStepBytes;
        }
    }
    if (read_total == 0ULL)
    {
        err.Fail("Disc file is empty: " + name);
        return false;
    }
    progress.Report(idx, count, name, base_done + read_total, total_bytes);
    return true;
}

bool VerifyRedumpTracks(const fs::path& dir, const ProgressCtx& progress, ErrorOut& err)
{
    const auto active_tracks = ActiveRedumpTracks();
    const std::uint64_t expected_total = ExpectedRedumpBytes();
    std::uint64_t done_before = 0ULL;
    const auto track_count = static_cast<int32_t>(active_tracks.size());
    for (std::size_t i = 0UZ; i < active_tracks.size(); ++i)
    {
        if (CheckCancelled(progress, err))
        {
            return false;
        }
        const auto& track = active_tracks[i];
        const fs::path path = dir / track.name;
        const FdGuard fd(core::os::OpenReadFileRaw(path), true);
        if (fd.Get() < 0)
        {
            err.Fail("Missing " + std::string(track.name));
            return false;
        }
        if (!VerifyFdAgainstTrack(track, fd.Get(), nullptr, static_cast<int32_t>(i + 1UZ),
                                  track_count, done_before, expected_total, progress, err))
        {
            return false;
        }
        done_before += track.size;
    }
    return true;
}

bool VerifyCustomCue(const fs::path& dir, const fs::path& cue_path, const ProgressCtx& progress,
                     ErrorOut& err)
{
    std::vector<fs::path> files;
    std::uint64_t total = 0ULL;
    if (!CollectCustomCueFiles(dir, cue_path, files, total, err))
    {
        return false;
    }
    std::error_code ec;
    std::uint64_t done = 0ULL;
    for (std::size_t i = 0UZ; i < files.size(); ++i)
    {
        if (!VerifySingleFile(files[i], static_cast<int32_t>(i + 1UZ),
                              static_cast<int32_t>(files.size()), done, total, progress, err))
        {
            return false;
        }
        done += fs::file_size(files[i], ec);
    }
    return true;
}

} // namespace

bool VerifyFdAgainstTrack(const RedumpTrackSpec& track, int fd, std::ofstream* output,
                          int32_t track_idx, int32_t track_count, std::uint64_t base_done,
                          std::uint64_t total_bytes, const ProgressCtx& progress, ErrorOut& err)
{
    if (fd < 0)
    {
        err.Fail("Missing " + std::string(track.name));
        return false;
    }
    core::os::RewindFdRaw(fd);
    SHA1 sha1;
    std::vector<char> buffer(kCopyBufferBytes);
    std::uint64_t read_total = 0ULL;
    std::uint64_t next_report = 0ULL;
    const std::string track_name(track.name);
    progress.Report(track_idx, track_count, track_name, base_done, total_bytes);
    while (read_total < track.size)
    {
        if (CheckCancelled(progress, err))
        {
            return false;
        }
        const auto want = static_cast<std::size_t>(
            std::min<std::uint64_t>(track.size - read_total, buffer.size()));
        std::size_t count = 0UZ;
        if (!StreamTrackChunk(fd, buffer, want, sha1, output, track_name, count, err))
        {
            return false;
        }
        if (count == 0UZ)
        {
            break;
        }
        read_total += count;
        if (read_total >= next_report || read_total == track.size)
        {
            progress.Report(track_idx, track_count, track_name, base_done + read_total,
                            total_bytes);
            next_report = read_total + kProgressStepBytes;
        }
    }
    return CheckTrackDigest(track, fd, read_total, sha1, err);
}

bool ExtractZipArchiveToDir(int zip_fd, const fs::path& extract_canon,
                            std::vector<OwnedEntry>& extracted, const ProgressCtx& progress,
                            ErrorOut& err)
{
    const std::unique_ptr<zip_t, ZipCloser> archive(OpenZipDupFd(zip_fd, err));
    if (!archive)
    {
        return false;
    }
    return ExtractAllArchiveEntries(archive.get(), extract_canon, extracted, progress, err);
}

bool VerifyInstalledDir(const fs::path& dir, const ProgressCtx& progress, ErrorOut& err)
{
    const RedumpScan scan = ScanRedumpTracks(dir);
    if (std::cmp_equal(scan.present, ActiveRedumpTracks().size()))
    {
        return VerifyRedumpTracks(dir, progress, err);
    }
    if (const auto primary = FindPrimaryDiscFile(dir))
    {
        std::error_code ec;
        if (IsCueFile(primary->filename().string()))
        {
            return VerifyCustomCue(dir, *primary, progress, err);
        }
        const auto len = fs::file_size(*primary, ec);
        return VerifySingleFile(*primary, 1, 1, 0ULL, ec ? 0ULL : len, progress, err);
    }
    if (scan.present > 0)
    {
        return VerifyRedumpTracks(dir, progress, err);
    }
    err.Fail("No disc image is installed.");
    return false;
}

} // namespace platform::detail
