#include "platform/android/disc_import_abi.h"
#include "platform/android/disc_import_internal.h"
#include "sha1.hpp"
#include "zip.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <istream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>
#include <zipconf.h>
#ifdef _WIN32
  #include <io.h>
#endif

namespace fs = std::filesystem;

namespace
{

#if defined(O_CLOEXEC)
constexpr int kOpenReadFlags = O_RDONLY | O_CLOEXEC;
#elif defined(_WIN32)
constexpr int kOpenReadFlags = O_RDONLY | O_BINARY;
#else
constexpr int kOpenReadFlags = O_RDONLY;
#endif

int OpenReadFd(const fs::path& path)
{
#ifdef _WIN32
    return ::_wopen(path.c_str(), kOpenReadFlags);
#else
    return ::open(path.c_str(), kOpenReadFlags);
#endif
}

std::ptrdiff_t ReadFd(int fd, void* dst, std::size_t count) noexcept
{
#if defined(_WIN32)
    constexpr std::size_t kMaxWinRead = static_cast<std::size_t>(std::numeric_limits<int>::max());
    const auto clamped = static_cast<unsigned int>(std::min<std::size_t>(count, kMaxWinRead));
    return ::read(fd, dst, clamped);
#else
    return ::read(fd, dst, count);
#endif
}

} // namespace

namespace
{

constexpr std::string_view kDiscDir = "disc";
constexpr std::string_view kStagingDir = "disc-import";
constexpr std::string_view kBackupDir = "disc-backup";
constexpr std::string_view kZipTempDir = "disc-zip-tmp";
constexpr std::string_view kSavesDir = "saves";
constexpr std::string_view kModsDir = "mods";

constexpr std::size_t kMaxZipEntries = 256UZ;
constexpr std::uint64_t kMaxZipBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCueBytes = 1024UZ * 1024UZ;
constexpr std::size_t kReadChunkBytes = 8192UZ;
constexpr std::size_t kCopyBufferBytes = 128UZ * 1024UZ;
constexpr std::size_t kZipBufferBytes = 64UZ * 1024UZ;
constexpr std::uint64_t kProgressStepBytes = 512ULL * 1024ULL;
constexpr std::uint64_t kBytesPerMb = 1024ULL * 1024ULL;
constexpr std::size_t kHexSha1Len = 40UZ;

constexpr std::array<std::string_view, 4> kSingleImageExts = {".iso", ".img", ".bin", ".bfs"};

constexpr std::array<platform::RedumpTrackSpec, 3> kDefaultRedumpUsTracks = {{
    {"Breath of Fire III (USA).cue", 218ULL, "046ea122a7720d758492ddc2545eb9e78d788461"},
    {"Breath of Fire III (USA) (Track 1).bin", 442938048ULL,
     "5745d9dde965ed0ec673ba071deb762355fa3e1a"},
    {"Breath of Fire III (USA) (Track 2).bin", 37396800ULL,
     "d9f92af296360772e62caa4cb276de3fa74f5538"},
}};

std::span<const platform::RedumpTrackSpec> s_active_tracks = kDefaultRedumpUsTracks;

struct ProgressCtx
{
    AndroidDiscProgressFn on_progress = nullptr;
    AndroidDiscCancelFn is_cancelled = nullptr;
    void* user = nullptr;

    [[nodiscard]] bool Cancelled() const noexcept
    {
        return is_cancelled != nullptr && is_cancelled(user) != 0;
    }

    void Report(int32_t track_idx, int32_t track_count, const std::string& label,
                std::uint64_t done, std::uint64_t total) const noexcept
    {
        if (on_progress == nullptr)
        {
            return;
        }
        on_progress(track_idx, track_count, label.c_str(), static_cast<int64_t>(done),
                    static_cast<int64_t>(total), user);
    }
};

struct ErrorOut
{
    int32_t code = ANDROID_DISC_OK;
    std::string message;

    void Fail(std::string msg, int32_t err_code = ANDROID_DISC_ERR)
    {
        code = err_code;
        message = std::move(msg);
    }
};

class FdGuard
{
public:
    FdGuard() noexcept = default;

    FdGuard(int fd, bool owns) noexcept : m_fd(fd), m_owns(owns && fd >= 0) {}

    ~FdGuard() noexcept { Reset(); }

    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;

    FdGuard(FdGuard&& other) noexcept : m_fd(other.m_fd), m_owns(other.m_owns)
    {
        other.m_fd = -1;
        other.m_owns = false;
    }

    FdGuard& operator=(FdGuard&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_fd = other.m_fd;
            m_owns = other.m_owns;
            other.m_fd = -1;
            other.m_owns = false;
        }
        return *this;
    }

    [[nodiscard]] int Get() const noexcept { return m_fd; }

    void Reset() noexcept
    {
        if (m_owns && m_fd >= 0)
        {
            ::close(m_fd);
        }
        m_fd = -1;
        m_owns = false;
    }

private:
    int m_fd = -1;
    bool m_owns = false;
};

struct OwnedEntry
{
    std::string name;
    std::string parent_id;
    int32_t depth = 0;
    FdGuard fd;
};

struct SpanStreamBuf final : std::streambuf
{
    explicit SpanStreamBuf(std::span<const char> data) noexcept
    {
        char* begin = const_cast<char*>(data.data());
        setg(begin, begin, begin + data.size());
    }
};

struct StatusSpec
{
    bool installed = false;
    bool redump_exact = false;
    std::string_view format_label = "None";
    std::string_view primary_name = {};
    int32_t present_tracks = 0;
    int32_t total_tracks = 0;
    std::uint64_t installed_bytes = 0ULL;
    std::uint64_t expected_bytes = 0ULL;
    std::string_view summary = {};
};

void CopyCString(char* dst, std::size_t cap, std::string_view src) noexcept
{
    if (dst == nullptr || cap == 0UZ)
    {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1UZ);
    if (n > 0UZ)
    {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

std::string ToLowerAscii(std::string_view input)
{
    std::string out(input);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view TrimAscii(std::string_view s) noexcept
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0)
    {
        s.remove_prefix(1UZ);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0)
    {
        s.remove_suffix(1UZ);
    }
    return s;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0UZ; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
        {
            return false;
        }
    }
    return true;
}

bool EndsWithIgnoreCase(std::string_view name, std::string_view suffix) noexcept
{
    return name.size() >= suffix.size() &&
           EqualsIgnoreCase(name.substr(name.size() - suffix.size()), suffix);
}

bool IsCueFile(std::string_view name) noexcept
{
    return EndsWithIgnoreCase(name, ".cue");
}

bool IsZipFile(std::string_view name) noexcept
{
    return EndsWithIgnoreCase(name, ".zip");
}

int SingleImageRank(std::string_view name) noexcept
{
    for (std::size_t i = 0UZ; i < kSingleImageExts.size(); ++i)
    {
        if (EndsWithIgnoreCase(name, kSingleImageExts[i]))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool IsSupportedSingleImage(std::string_view name) noexcept
{
    return SingleImageRank(name) >= 0;
}

std::string_view SingleImageFormat(std::string_view name) noexcept
{
    if (EndsWithIgnoreCase(name, ".iso"))
    {
        return "ISO";
    }
    if (EndsWithIgnoreCase(name, ".img"))
    {
        return "IMG";
    }
    if (EndsWithIgnoreCase(name, ".bfs"))
    {
        return "BFS";
    }
    return "BIN";
}

std::string FormatSizeText(std::uint64_t bytes)
{
    if (bytes < kBytesPerMb)
    {
        return std::to_string(bytes) + " B";
    }
    const auto mb = static_cast<std::uint64_t>(
        std::llround(static_cast<double>(bytes) / static_cast<double>(kBytesPerMb)));
    return std::to_string(mb) + " MB";
}

std::uint64_t ExpectedRedumpBytes() noexcept
{
    std::uint64_t total = 0ULL;
    for (const auto& track : s_active_tracks)
    {
        total += track.size;
    }
    return total;
}

bool HasDrivePrefix(std::string_view normalized) noexcept
{
    const bool is_alpha =
        (normalized.size() >= 2UZ) && ((normalized[0] >= 'a' && normalized[0] <= 'z') ||
                                       (normalized[0] >= 'A' && normalized[0] <= 'Z'));
    return is_alpha && normalized[1] == ':';
}

std::string ReplaceBackslashes(std::string_view raw)
{
    std::string out(raw);
    std::ranges::replace(out, '\\', '/');
    return out;
}

std::optional<std::string> SafeCueLeafName(std::string_view raw_ref)
{
    if (raw_ref.find('\0') != std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::string normalized = ReplaceBackslashes(TrimAscii(raw_ref));
    if (normalized.empty() || HasDrivePrefix(normalized))
    {
        return std::nullopt;
    }
    std::string_view remaining = normalized;
    std::string_view last;
    while (!remaining.empty())
    {
        const std::size_t slash = remaining.find('/');
        const std::string_view part =
            slash == std::string_view::npos ? remaining : remaining.substr(0UZ, slash);
        if (part == "..")
        {
            return std::nullopt;
        }
        last = part;
        if (slash == std::string_view::npos)
        {
            break;
        }
        remaining.remove_prefix(slash + 1UZ);
    }
    const std::string_view leaf = TrimAscii(last);
    if (leaf.empty() || leaf == "." || leaf == "..")
    {
        return std::nullopt;
    }
    return std::string(leaf);
}

std::optional<std::string> ExtractCueFileToken(std::string_view line)
{
    constexpr std::size_t kFileKeywordLen = 4UZ;
    if (line.size() <= kFileKeywordLen ||
        !EqualsIgnoreCase(line.substr(0UZ, kFileKeywordLen), "FILE"))
    {
        return std::nullopt;
    }
    const char sep = line[kFileKeywordLen];
    if (sep != ' ' && sep != '\t')
    {
        return std::nullopt;
    }
    const std::string_view rest = TrimAscii(line.substr(kFileKeywordLen));
    if (rest.empty())
    {
        return std::nullopt;
    }
    if (rest.front() == '"')
    {
        const std::size_t end_q = rest.find('"', 1UZ);
        return (end_q == std::string_view::npos || end_q <= 1UZ)
                   ? std::nullopt
                   : std::optional<std::string>(rest.substr(1UZ, end_q - 1UZ));
    }
    const std::size_t end_tok = rest.find_first_of(" \t");
    return std::string(end_tok == std::string_view::npos ? rest : rest.substr(0UZ, end_tok));
}

void RecordCueLine(std::string_view line, std::set<std::string>& seen_lower,
                   std::vector<std::string>& out)
{
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1UZ);
    }
    const auto raw_ref = ExtractCueFileToken(TrimAscii(line));
    if (!raw_ref)
    {
        return;
    }
    const auto leaf = SafeCueLeafName(*raw_ref);
    if (leaf && seen_lower.insert(ToLowerAscii(*leaf)).second)
    {
        out.push_back(*leaf);
    }
}

std::vector<std::string> ParseCueTrackFiles(std::string_view content)
{
    constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";
    if (content.starts_with(kUtf8Bom))
    {
        content.remove_prefix(kUtf8Bom.size());
    }
    std::vector<std::string> out;
    std::set<std::string> seen_lower;
    while (!content.empty())
    {
        const std::size_t nl = content.find('\n');
        RecordCueLine(nl == std::string_view::npos ? content : content.substr(0UZ, nl), seen_lower,
                      out);
        if (nl == std::string_view::npos)
        {
            break;
        }
        content.remove_prefix(nl + 1UZ);
    }
    return out;
}

std::optional<std::string> ReadFileBounded(const fs::path& path, std::size_t max_bytes)
{
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
    {
        return std::nullopt;
    }
    std::string data;
    std::array<char, kReadChunkBytes> buf{};
    while (in)
    {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0UZ)
        {
            break;
        }
        if (data.size() + got > max_bytes)
        {
            return std::nullopt;
        }
        data.append(buf.data(), got);
    }
    return data;
}

std::map<std::string, fs::path> IndexDirectoryFiles(const fs::path& dir)
{
    std::map<std::string, fs::path> result;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        if (it->is_regular_file(ec))
        {
            result.try_emplace(ToLowerAscii(it->path().filename().string()), it->path());
        }
    }
    return result;
}

std::optional<fs::path> PickPreferredCue(std::vector<fs::path>& cues)
{
    std::ranges::sort(
        cues, [](const fs::path& a, const fs::path& b)
        { return ToLowerAscii(a.filename().string()) < ToLowerAscii(b.filename().string()); });
    for (const fs::path& cue : cues)
    {
        if (EqualsIgnoreCase(cue.filename().string(), s_active_tracks[0].name))
        {
            return cue;
        }
    }
    return cues.front();
}

std::optional<fs::path> PickPreferredImage(std::vector<fs::path>& images)
{
    std::ranges::sort(images,
                      [](const fs::path& a, const fs::path& b)
                      {
                          const std::string na = a.filename().string();
                          const std::string nb = b.filename().string();
                          const int ra = SingleImageRank(na);
                          const int rb = SingleImageRank(nb);
                          return ra != rb ? ra < rb : ToLowerAscii(na) < ToLowerAscii(nb);
                      });
    return images.front();
}

std::optional<fs::path> FindPrimaryDiscFile(const fs::path& dir)
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return std::nullopt;
    }
    std::vector<fs::path> cues;
    std::vector<fs::path> images;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        if (!it->is_regular_file(ec))
        {
            continue;
        }
        const std::string name = it->path().filename().string();
        if (IsCueFile(name))
        {
            cues.push_back(it->path());
        }
        else if (IsSupportedSingleImage(name))
        {
            images.push_back(it->path());
        }
    }
    if (!cues.empty())
    {
        return PickPreferredCue(cues);
    }
    if (!images.empty())
    {
        return PickPreferredImage(images);
    }
    return std::nullopt;
}

int32_t CountFilesWithExts(const fs::path& dir, std::span<const std::string_view> exts)
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return 0;
    }
    int32_t count = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        if (!it->is_regular_file(ec))
        {
            continue;
        }
        const std::string name = it->path().filename().string();
        if (std::ranges::any_of(exts, [&](std::string_view ext)
                                { return EndsWithIgnoreCase(name, ext); }))
        {
            ++count;
        }
    }
    return count;
}

void FillStatus(AndroidDiscStatus& out, const StatusSpec& spec) noexcept
{
    out.installed = spec.installed ? 1 : 0;
    out.redump_exact = spec.redump_exact ? 1 : 0;
    out.present_tracks = spec.present_tracks;
    out.total_tracks = spec.total_tracks;
    out.installed_bytes = static_cast<int64_t>(spec.installed_bytes);
    out.expected_bytes = static_cast<int64_t>(spec.expected_bytes);
    CopyCString(out.format_label, sizeof(out.format_label), spec.format_label);
    CopyCString(out.primary_name, sizeof(out.primary_name), spec.primary_name);
    CopyCString(out.summary, sizeof(out.summary), spec.summary);
}

std::pair<std::size_t, std::uint64_t>
CountCueRefs(const fs::path& dir, const std::vector<std::string>& refs, std::uint64_t cue_size)
{
    const auto by_lower = IndexDirectoryFiles(dir);
    std::size_t found = 0UZ;
    std::uint64_t total = cue_size;
    std::error_code ec;
    for (const std::string& ref : refs)
    {
        const auto it = by_lower.find(ToLowerAscii(ref));
        if (it == by_lower.end())
        {
            continue;
        }
        const auto sz = fs::file_size(it->second, ec);
        if (!ec && sz > 0ULL)
        {
            ++found;
            total += sz;
        }
    }
    return {found, total};
}

void InspectCustomCue(const fs::path& dir, const fs::path& cue_path, AndroidDiscStatus& out)
{
    const std::string cue_name = cue_path.filename().string();
    std::error_code ec;
    const auto cue_size = fs::file_size(cue_path, ec);
    const auto content = ec ? std::nullopt : ReadFileBounded(cue_path, kMaxCueBytes);
    if (ec || !content)
    {
        FillStatus(out, {.format_label = "CUE + BIN",
                         .primary_name = cue_name,
                         .present_tracks = 1,
                         .total_tracks = 1,
                         .installed_bytes = ec ? 0ULL : cue_size,
                         .expected_bytes = ec ? 0ULL : cue_size,
                         .summary = "Could not read CUE sheet: " + cue_name});
        return;
    }
    const auto refs = ParseCueTrackFiles(*content);
    if (refs.empty() || cue_size == 0ULL)
    {
        FillStatus(out, {.format_label = "CUE + BIN",
                         .primary_name = cue_name,
                         .present_tracks = 1,
                         .total_tracks = 1,
                         .installed_bytes = cue_size,
                         .expected_bytes = cue_size,
                         .summary = "CUE sheet lists no FILE tracks: " + cue_name});
        return;
    }
    const auto [found, total_bytes] = CountCueRefs(dir, refs, cue_size);
    const auto cue_total = static_cast<int32_t>(refs.size() + 1UZ);
    const auto cue_present = static_cast<int32_t>(found + 1UZ);
    const bool ok = found == refs.size();
    const std::string summary =
        ok ? (cue_name + " (" + std::to_string(refs.size()) +
              (refs.size() == 1UZ ? " track, " : " tracks, ") + FormatSizeText(total_bytes) + ")")
           : ("Incomplete CUE disc (" + std::to_string(found) + "/" + std::to_string(refs.size()) +
              " referenced tracks present).");
    FillStatus(out, {.installed = ok,
                     .format_label = "CUE + BIN",
                     .primary_name = cue_name,
                     .present_tracks = cue_present,
                     .total_tracks = cue_total,
                     .installed_bytes = total_bytes,
                     .expected_bytes = total_bytes,
                     .summary = summary});
}

struct RedumpScan
{
    int32_t present = 0;
    int32_t exact = 0;
    std::uint64_t bytes = 0ULL;
};

RedumpScan ScanRedumpTracks(const fs::path& dir)
{
    RedumpScan scan;
    std::error_code ec;
    for (const auto& track : s_active_tracks)
    {
        const fs::path path = dir / track.name;
        if (!fs::is_regular_file(path, ec))
        {
            continue;
        }
        ++scan.present;
        const auto len = fs::file_size(path, ec);
        if (!ec)
        {
            scan.bytes += len;
            if (len == track.size)
            {
                ++scan.exact;
            }
        }
    }
    return scan;
}

void FillRedumpStatus(AndroidDiscStatus& out, const RedumpScan& scan, int32_t total_tracks,
                      std::uint64_t expected)
{
    const bool ok = scan.exact == total_tracks;
    const std::string summary =
        ok ? (std::to_string(total_tracks) + "/" + std::to_string(total_tracks) +
              " Redump US tracks ready (" + FormatSizeText(scan.bytes) + ")")
           : ("Incomplete or damaged disc (" + std::to_string(scan.exact) + "/" +
              std::to_string(total_tracks) + " tracks match size).");
    FillStatus(out, {.installed = ok,
                     .redump_exact = ok,
                     .format_label = "Redump US",
                     .primary_name = s_active_tracks[0].name,
                     .present_tracks = scan.present,
                     .total_tracks = total_tracks,
                     .installed_bytes = scan.bytes,
                     .expected_bytes = expected,
                     .summary = summary});
}

void InspectSingleImageFile(const fs::path& path, AndroidDiscStatus& out)
{
    std::error_code ec;
    const std::string name = path.filename().string();
    const auto len = fs::file_size(path, ec);
    const bool ok = !ec && len > 0ULL;
    FillStatus(out, {.installed = ok,
                     .format_label = SingleImageFormat(name),
                     .primary_name = name,
                     .present_tracks = 1,
                     .total_tracks = 1,
                     .installed_bytes = ok ? len : 0ULL,
                     .expected_bytes = ok ? len : 0ULL,
                     .summary = ok ? (name + " (" + FormatSizeText(len) + ")")
                                   : ("Installed image is empty: " + name)});
}

void InspectImpl(const fs::path& files_dir, AndroidDiscStatus& out)
{
    std::memset(&out, 0, sizeof(out));
    constexpr std::array<std::string_view, 2> kSaveExts = {".mcr", ".sav"};
    constexpr std::array<std::string_view, 1> kModExts = {".pk4"};
    out.save_count = CountFilesWithExts(files_dir / kSavesDir, kSaveExts);
    out.mod_count = CountFilesWithExts(files_dir / kModsDir, kModExts);

    const auto total_tracks = static_cast<int32_t>(s_active_tracks.size());
    const std::uint64_t expected = ExpectedRedumpBytes();
    const fs::path dir = files_dir / kDiscDir;
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        FillStatus(out, {.total_tracks = total_tracks,
                         .expected_bytes = expected,
                         .summary = "No disc image installed yet."});
        return;
    }
    const RedumpScan scan = ScanRedumpTracks(dir);
    if (scan.exact == total_tracks || scan.present == total_tracks)
    {
        FillRedumpStatus(out, scan, total_tracks, expected);
        return;
    }
    if (const auto primary = FindPrimaryDiscFile(dir))
    {
        if (IsCueFile(primary->filename().string()))
        {
            InspectCustomCue(dir, *primary, out);
            return;
        }
        InspectSingleImageFile(*primary, out);
        return;
    }
    if (scan.present > 0)
    {
        FillRedumpStatus(out, scan, total_tracks, expected);
        return;
    }
    FillStatus(out, {.total_tracks = total_tracks,
                     .expected_bytes = expected,
                     .summary = "No disc image installed yet."});
}

bool CheckCancelled(const ProgressCtx& progress, ErrorOut& err)
{
    if (progress.Cancelled())
    {
        err.Fail("Import cancelled.", ANDROID_DISC_CANCELLED);
        return true;
    }
    return false;
}

void RemoveTree(const fs::path& path) noexcept
{
    std::error_code ec;
    fs::remove_all(path, ec);
}

bool PrepareStaging(const fs::path& files_dir, fs::path& out_staging, ErrorOut& err)
{
    out_staging = files_dir / kStagingDir;
    RemoveTree(out_staging);
    std::error_code ec;
    fs::create_directories(out_staging, ec);
    if (ec || !fs::is_directory(out_staging, ec))
    {
        err.Fail("Cannot create the import folder.");
        return false;
    }
    return true;
}

bool SwapStagingIntoPlace(const fs::path& files_dir, const fs::path& staging, ErrorOut& err)
{
    const fs::path target = files_dir / kDiscDir;
    const fs::path backup = files_dir / kBackupDir;
    RemoveTree(backup);
    std::error_code ec;
    const bool backed_up = fs::exists(target, ec);
    if (backed_up)
    {
        fs::rename(target, backup, ec);
        if (ec)
        {
            err.Fail("Cannot replace the existing disc folder.");
            return false;
        }
    }
    fs::rename(staging, target, ec);
    if (ec)
    {
        if (backed_up)
        {
            std::error_code restore_ec;
            fs::rename(backup, target, restore_ec);
        }
        err.Fail("Cannot finish the import.");
        return false;
    }
    RemoveTree(backup);
    return true;
}

bool WriteAllBytes(std::ofstream& out, const char* data, std::size_t count)
{
    out.write(data, static_cast<std::streamsize>(count));
    return out.good();
}

void FeedSha1(SHA1& sha1, std::span<const char> chunk)
{
    SpanStreamBuf buf(chunk);
    std::istream stream(&buf);
    sha1.update(stream);
}

bool CheckTrackDigest(const platform::RedumpTrackSpec& track, int fd, std::uint64_t read_total,
                      SHA1& sha1, ErrorOut& err)
{
    const std::string track_name(track.name);
    if (read_total != track.size)
    {
        err.Fail("Wrong size for " + track_name + " (expected " + std::to_string(track.size) +
                 " bytes, got " + std::to_string(read_total) + " bytes).");
        return false;
    }
    char extra = 0;
    if (::read(fd, &extra, 1) > 0)
    {
        err.Fail("Wrong size for " + track_name + " (file is larger than expected " +
                 std::to_string(track.size) + " bytes).");
        return false;
    }
    const std::string digest = sha1.final();
    if (digest.size() != kHexSha1Len || !EqualsIgnoreCase(digest, track.sha1_hex))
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
    const auto got = ReadFd(fd, buffer.data(), want);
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

bool VerifyFdAgainstTrack(const platform::RedumpTrackSpec& track, int fd, std::ofstream* output,
                          int32_t track_idx, int32_t track_count, std::uint64_t base_done,
                          std::uint64_t total_bytes, const ProgressCtx& progress, ErrorOut& err)
{
    if (fd < 0)
    {
        err.Fail("Missing " + std::string(track.name));
        return false;
    }
    (void)::lseek(fd, 0, SEEK_SET);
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

bool CopyFdStreamLoop(int fd, std::ofstream& out, int32_t idx, int32_t count,
                      const std::string& label, const ProgressCtx& progress,
                      std::uint64_t& out_copied, ErrorOut& err)
{
    std::vector<char> buffer(kCopyBufferBytes);
    std::uint64_t next_report = 0ULL;
    while (true)
    {
        if (CheckCancelled(progress, err))
        {
            return false;
        }
        const auto got = ReadFd(fd, buffer.data(), buffer.size());
        if (got < 0)
        {
            err.Fail("Read failed for " + label);
            return false;
        }
        if (got == 0)
        {
            return true;
        }
        const auto bytes = static_cast<std::size_t>(got);
        if (!WriteAllBytes(out, buffer.data(), bytes))
        {
            err.Fail("Write failed for " + label);
            return false;
        }
        out_copied += bytes;
        if (out_copied >= next_report)
        {
            progress.Report(idx, count, label, out_copied, out_copied);
            next_report = out_copied + kProgressStepBytes;
        }
    }
}

bool CopyFdNonEmpty(int fd, const fs::path& dest, int32_t idx, int32_t count,
                    const std::string& label, const ProgressCtx& progress,
                    std::uint64_t& out_copied, ErrorOut& err)
{
    out_copied = 0ULL;
    if (fd < 0)
    {
        err.Fail("Cannot open " + label);
        return false;
    }
    (void)::lseek(fd, 0, SEEK_SET);
    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        err.Fail("Cannot write " + label);
        return false;
    }
    progress.Report(idx, count, label, 0ULL, 0ULL);
    if (!CopyFdStreamLoop(fd, out, idx, count, label, progress, out_copied, err))
    {
        return false;
    }
    out.flush();
    progress.Report(idx, count, label, out_copied, out_copied);
    if (!out.good())
    {
        err.Fail("Flush failed for " + label);
        return false;
    }
    if (out_copied == 0ULL)
    {
        err.Fail("Disc file is empty: " + label);
        return false;
    }
    return true;
}

std::optional<std::string> ReadFdBounded(int fd, std::size_t max_bytes, const std::string& label,
                                         ErrorOut& err)
{
    if (fd < 0)
    {
        err.Fail("Cannot open " + label);
        return std::nullopt;
    }
    (void)::lseek(fd, 0, SEEK_SET);
    std::string out;
    std::array<char, kReadChunkBytes> buf{};
    while (true)
    {
        const auto got = ReadFd(fd, buf.data(), buf.size());
        if (got < 0)
        {
            err.Fail("Read failed for " + label);
            return std::nullopt;
        }
        if (got == 0)
        {
            return out;
        }
        const auto bytes = static_cast<std::size_t>(got);
        if (out.size() + bytes > max_bytes)
        {
            err.Fail("File is too large: " + label);
            return std::nullopt;
        }
        out.append(buf.data(), bytes);
    }
}

std::map<std::string, std::size_t> MatchRedumpGroup(const std::vector<OwnedEntry>& entries,
                                                    std::span<const std::size_t> indices)
{
    std::map<std::string, std::size_t> exact;
    std::map<std::string, std::size_t> lower;
    for (const std::size_t idx : indices)
    {
        for (const auto& track : s_active_tracks)
        {
            if (entries[idx].name == track.name)
            {
                exact.try_emplace(std::string(track.name), idx);
            }
            else if (EqualsIgnoreCase(entries[idx].name, track.name))
            {
                lower.try_emplace(std::string(track.name), idx);
            }
        }
    }
    for (const auto& [k, v] : exact)
    {
        lower.insert_or_assign(k, v);
    }
    return lower;
}

std::map<std::string, std::size_t> MatchRedumpEntries(const std::vector<OwnedEntry>& entries)
{
    std::map<std::string, std::vector<std::size_t>> by_parent;
    std::vector<std::size_t> all;
    all.reserve(entries.size());
    for (std::size_t i = 0UZ; i < entries.size(); ++i)
    {
        by_parent[entries[i].parent_id].push_back(i);
        all.push_back(i);
    }
    for (const auto& [_, group] : by_parent)
    {
        auto matched = MatchRedumpGroup(entries, group);
        if (matched.size() == s_active_tracks.size())
        {
            return matched;
        }
    }
    return MatchRedumpGroup(entries, all);
}

bool WriteVerifiedTrack(const fs::path& staging, const platform::RedumpTrackSpec& track,
                        const std::vector<OwnedEntry>& entries,
                        const std::map<std::string, std::size_t>& matched, int32_t track_idx,
                        int32_t track_count, std::uint64_t done_before,
                        std::uint64_t expected_total, const ProgressCtx& progress, ErrorOut& err)
{
    const auto it = matched.find(std::string(track.name));
    if (it == matched.end())
    {
        err.Fail("Missing " + std::string(track.name));
        return false;
    }
    std::ofstream out(staging / track.name, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        err.Fail("Cannot write " + std::string(track.name));
        return false;
    }
    const bool ok = VerifyFdAgainstTrack(track, entries[it->second].fd.Get(), &out, track_idx,
                                         track_count, done_before, expected_total, progress, err);
    out.flush();
    if (!ok)
    {
        return false;
    }
    if (!out.good())
    {
        err.Fail("Flush failed for " + std::string(track.name));
        return false;
    }
    return true;
}

bool InstallRedumpSet(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                      const std::map<std::string, std::size_t>& matched,
                      const ProgressCtx& progress, ErrorOut& err)
{
    fs::path staging;
    if (!PrepareStaging(files_dir, staging, err))
    {
        return false;
    }
    const std::uint64_t expected_total = ExpectedRedumpBytes();
    const auto track_count = static_cast<int32_t>(s_active_tracks.size());
    std::uint64_t done_before = 0ULL;
    for (std::size_t i = 0UZ; i < s_active_tracks.size(); ++i)
    {
        const auto& track = s_active_tracks[i];
        if (CheckCancelled(progress, err) ||
            !WriteVerifiedTrack(staging, track, entries, matched, static_cast<int32_t>(i + 1UZ),
                                track_count, done_before, expected_total, progress, err))
        {
            RemoveTree(staging);
            return false;
        }
        done_before += track.size;
    }
    if (CheckCancelled(progress, err) || !SwapStagingIntoPlace(files_dir, staging, err))
    {
        RemoveTree(staging);
        return false;
    }
    return true;
}

struct PlannedCueTrack
{
    std::size_t entry_idx = 0UZ;
    std::string target_name;
};

std::optional<std::vector<PlannedCueTrack>> ResolveCueTracks(const OwnedEntry& cue,
                                                             const std::vector<std::string>& refs,
                                                             const std::vector<OwnedEntry>& all)
{
    std::unordered_map<std::string, std::size_t> same_dir;
    std::unordered_map<std::string, std::size_t> anywhere;
    for (std::size_t i = 0UZ; i < all.size(); ++i)
    {
        const std::string lower = ToLowerAscii(all[i].name);
        anywhere.try_emplace(lower, i);
        if (all[i].parent_id == cue.parent_id)
        {
            same_dir.try_emplace(lower, i);
        }
    }
    std::vector<PlannedCueTrack> planned;
    planned.reserve(refs.size());
    for (const std::string& ref : refs)
    {
        const std::string lower = ToLowerAscii(ref);
        auto it = same_dir.find(lower);
        if (it == same_dir.end())
        {
            it = anywhere.find(lower);
            if (it == anywhere.end())
            {
                return std::nullopt;
            }
        }
        planned.push_back(PlannedCueTrack{.entry_idx = it->second, .target_name = ref});
    }
    return planned;
}

bool InstallCustomCue(const fs::path& files_dir, const OwnedEntry& cue,
                      const std::string& cue_bytes, const std::vector<PlannedCueTrack>& tracks,
                      const std::vector<OwnedEntry>& all, const ProgressCtx& progress,
                      ErrorOut& err)
{
    const auto cue_leaf = SafeCueLeafName(cue.name);
    if (!cue_leaf)
    {
        err.Fail("Invalid filename: " + cue.name);
        return false;
    }
    fs::path staging;
    if (!PrepareStaging(files_dir, staging, err))
    {
        return false;
    }
    std::ofstream cue_out(staging / *cue_leaf, std::ios::binary | std::ios::trunc);
    if (!cue_out.is_open() || !WriteAllBytes(cue_out, cue_bytes.data(), cue_bytes.size()))
    {
        RemoveTree(staging);
        err.Fail("Cannot write " + *cue_leaf);
        return false;
    }
    cue_out.flush();
    const auto total_files = static_cast<int32_t>(tracks.size() + 1UZ);
    progress.Report(1, total_files, *cue_leaf, cue_bytes.size(), cue_bytes.size());
    for (std::size_t i = 0UZ; i < tracks.size(); ++i)
    {
        std::uint64_t copied = 0ULL;
        const auto& planned = tracks[i];
        if (CheckCancelled(progress, err) ||
            !CopyFdNonEmpty(all[planned.entry_idx].fd.Get(), staging / planned.target_name,
                            static_cast<int32_t>(i + 2UZ), total_files, planned.target_name,
                            progress, copied, err))
        {
            RemoveTree(staging);
            return false;
        }
    }
    if (CheckCancelled(progress, err) || !SwapStagingIntoPlace(files_dir, staging, err))
    {
        RemoveTree(staging);
        return false;
    }
    return true;
}

void KeepFirstError(ErrorOut& first_err, std::string msg)
{
    if (first_err.code == ANDROID_DISC_OK)
    {
        first_err.Fail(std::move(msg));
    }
}

bool TrySingleCueEntry(const fs::path& files_dir, const OwnedEntry& cue,
                       const std::vector<OwnedEntry>& entries, const ProgressCtx& progress,
                       ErrorOut& first_err, bool& out_installed)
{
    ErrorOut cue_err;
    const auto cue_bytes = ReadFdBounded(cue.fd.Get(), kMaxCueBytes, cue.name, cue_err);
    if (!cue_bytes)
    {
        KeepFirstError(first_err, cue_err.message);
        return true;
    }
    if (cue_bytes->empty())
    {
        KeepFirstError(first_err, "CUE sheet is empty: " + cue.name);
        return true;
    }
    const auto refs = ParseCueTrackFiles(*cue_bytes);
    if (refs.empty())
    {
        KeepFirstError(first_err, "CUE sheet lists no FILE tracks: " + cue.name);
        return true;
    }
    const auto resolved = ResolveCueTracks(cue, refs, entries);
    if (!resolved)
    {
        KeepFirstError(first_err, "Missing track file(s) referenced by " + cue.name);
        return true;
    }
    if (!InstallCustomCue(files_dir, cue, *cue_bytes, *resolved, entries, progress, first_err))
    {
        return false;
    }
    out_installed = true;
    return true;
}

bool TryInstallFromCues(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                        const ProgressCtx& progress, ErrorOut& first_err, bool& out_installed)
{
    out_installed = false;
    std::vector<std::size_t> cues;
    for (std::size_t i = 0UZ; i < entries.size(); ++i)
    {
        if (IsCueFile(entries[i].name))
        {
            cues.push_back(i);
        }
    }
    std::ranges::sort(cues,
                      [&](std::size_t a, std::size_t b)
                      {
                          return entries[a].depth != entries[b].depth
                                     ? entries[a].depth < entries[b].depth
                                     : ToLowerAscii(entries[a].name) <
                                           ToLowerAscii(entries[b].name);
                      });
    for (const std::size_t cue_idx : cues)
    {
        if (CheckCancelled(progress, first_err) ||
            !TrySingleCueEntry(files_dir, entries[cue_idx], entries, progress, first_err,
                               out_installed))
        {
            return false;
        }
        if (out_installed)
        {
            return true;
        }
    }
    return true;
}

std::optional<std::size_t> SelectBestSingleImage(const std::vector<OwnedEntry>& entries)
{
    std::optional<std::size_t> best;
    int best_rank = std::numeric_limits<int>::max();
    for (std::size_t i = 0UZ; i < entries.size(); ++i)
    {
        const int rank = SingleImageRank(entries[i].name);
        if (rank < 0)
        {
            continue;
        }
        const bool better = !best || entries[i].depth < entries[*best].depth ||
                            (entries[i].depth == entries[*best].depth && rank < best_rank) ||
                            (entries[i].depth == entries[*best].depth && rank == best_rank &&
                             ToLowerAscii(entries[i].name) < ToLowerAscii(entries[*best].name));
        if (better)
        {
            best = i;
            best_rank = rank;
        }
    }
    return best;
}

std::optional<std::size_t> SelectBestZip(const std::vector<OwnedEntry>& entries)
{
    std::optional<std::size_t> best;
    for (std::size_t i = 0UZ; i < entries.size(); ++i)
    {
        if (!IsZipFile(entries[i].name))
        {
            continue;
        }
        const bool better = !best || entries[i].depth < entries[*best].depth ||
                            (entries[i].depth == entries[*best].depth &&
                             ToLowerAscii(entries[i].name) < ToLowerAscii(entries[*best].name));
        if (better)
        {
            best = i;
        }
    }
    return best;
}

bool InstallSingleImage(const fs::path& files_dir, const OwnedEntry& image,
                        const ProgressCtx& progress, ErrorOut& err)
{
    const auto leaf = SafeCueLeafName(image.name);
    if (!leaf)
    {
        err.Fail("Invalid filename: " + image.name);
        return false;
    }
    fs::path staging;
    if (!PrepareStaging(files_dir, staging, err))
    {
        return false;
    }
    std::uint64_t copied = 0ULL;
    if (!CopyFdNonEmpty(image.fd.Get(), staging / *leaf, 1, 1, *leaf, progress, copied, err) ||
        CheckCancelled(progress, err) || !SwapStagingIntoPlace(files_dir, staging, err))
    {
        RemoveTree(staging);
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
    (void)::lseek(fd, 0, SEEK_SET);
    const int open_fd = ::dup(fd);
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
        ::close(open_fd);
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

struct TempDirGuard
{
    fs::path dir;

    ~TempDirGuard() noexcept { RemoveTree(dir); }
};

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
    const int file_fd = OpenReadFd(dest);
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

bool InstallUniversal(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                      bool allow_zip, const ProgressCtx& progress, ErrorOut& err);

bool InstallFromZipEntry(const fs::path& files_dir, const OwnedEntry& zip_entry,
                         const ProgressCtx& progress, ErrorOut& err)
{
    const fs::path extract_dir = files_dir / kZipTempDir;
    RemoveTree(extract_dir);
    std::error_code ec;
    fs::create_directories(extract_dir, ec);
    if (ec || !fs::is_directory(extract_dir, ec))
    {
        err.Fail("Cannot create temporary archive folder.");
        return false;
    }
    const TempDirGuard temp_guard{extract_dir};
    const fs::path extract_canon = fs::weakly_canonical(extract_dir, ec);
    if (ec)
    {
        err.Fail("Cannot resolve temporary archive folder.");
        return false;
    }
    const std::unique_ptr<zip_t, ZipCloser> archive(OpenZipDupFd(zip_entry.fd.Get(), err));
    if (!archive)
    {
        return false;
    }
    std::vector<OwnedEntry> extracted;
    if (!ExtractAllArchiveEntries(archive.get(), extract_canon, extracted, progress, err))
    {
        return false;
    }
    return InstallUniversal(files_dir, extracted, false, progress, err);
}

bool TryInstallFallback(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                        bool allow_zip, const ProgressCtx& progress, ErrorOut& err, bool& handled)
{
    handled = false;
    if (const auto best_img = SelectBestSingleImage(entries))
    {
        ErrorOut img_err;
        handled = true;
        if (!InstallSingleImage(files_dir, entries[*best_img], progress, img_err))
        {
            err = std::move(img_err);
            return false;
        }
        return true;
    }
    if (allow_zip)
    {
        if (const auto best_zip = SelectBestZip(entries))
        {
            ErrorOut zip_err;
            handled = true;
            if (!InstallFromZipEntry(files_dir, entries[*best_zip], progress, zip_err))
            {
                err = std::move(zip_err);
                return false;
            }
            return true;
        }
    }
    return true;
}

bool InstallUniversal(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                      bool allow_zip, const ProgressCtx& progress, ErrorOut& err)
{
    if (CheckCancelled(progress, err))
    {
        return false;
    }
    if (entries.empty())
    {
        err.Fail("No supported disc files were found.");
        return false;
    }
    const auto redump_matches = MatchRedumpEntries(entries);
    if (redump_matches.size() == s_active_tracks.size())
    {
        return InstallRedumpSet(files_dir, entries, redump_matches, progress, err);
    }
    bool installed = false;
    if (!TryInstallFromCues(files_dir, entries, progress, err, installed) || installed)
    {
        return installed;
    }
    bool handled = false;
    const bool fallback_ok =
        TryInstallFallback(files_dir, entries, allow_zip, progress, err, handled);
    if (!fallback_ok || handled)
    {
        return fallback_ok;
    }
    KeepFirstError(err, "No supported disc image found (.cue+.bin, .iso, .img, .bin, .bfs, .zip).");
    return false;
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
    const std::uint64_t expected_total = ExpectedRedumpBytes();
    std::uint64_t done_before = 0ULL;
    const auto track_count = static_cast<int32_t>(s_active_tracks.size());
    for (std::size_t i = 0UZ; i < s_active_tracks.size(); ++i)
    {
        if (CheckCancelled(progress, err))
        {
            return false;
        }
        const auto& track = s_active_tracks[i];
        const fs::path path = dir / track.name;
        const FdGuard fd(OpenReadFd(path), true);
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

bool CollectCustomCueFiles(const fs::path& dir, const fs::path& cue_path,
                           std::vector<fs::path>& files, std::uint64_t& total, ErrorOut& err)
{
    const std::string cue_name = cue_path.filename().string();
    const auto content = ReadFileBounded(cue_path, kMaxCueBytes);
    if (!content || content->empty())
    {
        err.Fail("CUE sheet is empty: " + cue_name);
        return false;
    }
    const auto refs = ParseCueTrackFiles(*content);
    if (refs.empty())
    {
        err.Fail("CUE sheet lists no FILE tracks: " + cue_name);
        return false;
    }
    const auto by_lower = IndexDirectoryFiles(dir);
    files = {cue_path};
    std::error_code ec;
    total = fs::file_size(cue_path, ec);
    for (const std::string& ref : refs)
    {
        const auto it = by_lower.find(ToLowerAscii(ref));
        if (it == by_lower.end() || !fs::is_regular_file(it->second, ec))
        {
            err.Fail("Missing track referenced by CUE: " + ref);
            return false;
        }
        const auto len = fs::file_size(it->second, ec);
        if (ec || len == 0ULL)
        {
            err.Fail("Track file is empty: " + it->second.filename().string());
            return false;
        }
        files.push_back(it->second);
        total += len;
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

bool VerifyInstalledDir(const fs::path& dir, const ProgressCtx& progress, ErrorOut& err)
{
    const RedumpScan scan = ScanRedumpTracks(dir);
    if (std::cmp_equal(scan.present, s_active_tracks.size()))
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

std::vector<OwnedEntry> CollectOwnedEntries(const AndroidDiscFdEntry* entries, size_t entry_count)
{
    std::vector<OwnedEntry> owned;
    if (entries == nullptr)
    {
        return owned;
    }
    owned.reserve(entry_count);
    for (size_t i = 0UZ; i < entry_count; ++i)
    {
        const AndroidDiscFdEntry& raw = entries[i];
        FdGuard guard(raw.fd, raw.take_ownership != 0);
        if (raw.name == nullptr || raw.name[0] == '\0' || guard.Get() < 0)
        {
            continue;
        }
        owned.push_back(OwnedEntry{
            .name = raw.name,
            .parent_id = raw.parent_id != nullptr ? std::string(raw.parent_id) : std::string{},
            .depth = raw.depth,
            .fd = std::move(guard),
        });
    }
    return owned;
}

int32_t FinalizeResult(bool ok, const ErrorOut& err, char* err_buf, size_t err_cap)
{
    if (ok)
    {
        return ANDROID_DISC_OK;
    }
    CopyCString(err_buf, err_cap, err.message);
    return err.code == ANDROID_DISC_OK ? ANDROID_DISC_ERR : err.code;
}

} // namespace

namespace platform
{

std::span<const RedumpTrackSpec> DefaultRedumpTracks() noexcept
{
    return kDefaultRedumpUsTracks;
}

ScopedRedumpTracksForTest::ScopedRedumpTracksForTest(
    std::span<const RedumpTrackSpec> tracks) noexcept
    : m_previous(s_active_tracks)
{
    s_active_tracks = tracks;
}

ScopedRedumpTracksForTest::~ScopedRedumpTracksForTest() noexcept
{
    s_active_tracks = m_previous;
}

} // namespace platform

extern "C"
{
    int32_t android_disc_inspect(const char* files_dir, AndroidDiscStatus* out_status)
    {
        if (files_dir == nullptr || out_status == nullptr)
        {
            return ANDROID_DISC_ERR;
        }
        InspectImpl(fs::path(files_dir), *out_status);
        return ANDROID_DISC_OK;
    }

    int32_t android_disc_primary_path(const char* files_dir, char* out_path, size_t out_cap)
    {
        if (files_dir == nullptr || out_path == nullptr || out_cap == 0UZ)
        {
            return ANDROID_DISC_ERR;
        }
        const fs::path dir = fs::path(files_dir) / kDiscDir;
        const fs::path redump_cue = dir / s_active_tracks[0].name;
        std::error_code ec;
        fs::path chosen = redump_cue;
        if (!fs::is_regular_file(redump_cue, ec))
        {
            if (const auto custom = FindPrimaryDiscFile(dir))
            {
                chosen = *custom;
            }
        }
        const std::string result = chosen.string();
        if (result.size() >= out_cap)
        {
            return ANDROID_DISC_ERR;
        }
        CopyCString(out_path, out_cap, result);
        return ANDROID_DISC_OK;
    }

    int32_t android_disc_verify(const char* files_dir, AndroidDiscProgressFn on_progress,
                                AndroidDiscCancelFn is_cancelled, void* user,
                                AndroidDiscStatus* out_status, char* err_buf, size_t err_cap)
    {
        if (files_dir == nullptr)
        {
            CopyCString(err_buf, err_cap, "Invalid storage path.");
            return ANDROID_DISC_ERR;
        }
        const fs::path root(files_dir);
        const fs::path dir = root / kDiscDir;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            CopyCString(err_buf, err_cap, "No disc image is installed.");
            return ANDROID_DISC_ERR;
        }
        const ProgressCtx progress{
            .on_progress = on_progress, .is_cancelled = is_cancelled, .user = user};
        ErrorOut err;
        const bool ok = VerifyInstalledDir(dir, progress, err);
        if (out_status != nullptr)
        {
            InspectImpl(root, *out_status);
        }
        return FinalizeResult(ok, err, err_buf, err_cap);
    }

    int32_t android_disc_import_fds(const char* files_dir, const AndroidDiscFdEntry* entries,
                                    size_t entry_count, AndroidDiscProgressFn on_progress,
                                    AndroidDiscCancelFn is_cancelled, void* user,
                                    AndroidDiscStatus* out_status, char* err_buf, size_t err_cap)
    {
        const std::vector<OwnedEntry> owned = CollectOwnedEntries(entries, entry_count);
        if (files_dir == nullptr)
        {
            CopyCString(err_buf, err_cap, "Invalid storage path.");
            return ANDROID_DISC_ERR;
        }
        const fs::path root(files_dir);
        const ProgressCtx progress{
            .on_progress = on_progress, .is_cancelled = is_cancelled, .user = user};
        ErrorOut err;
        const bool ok = InstallUniversal(root, owned, true, progress, err);
        if (out_status != nullptr)
        {
            InspectImpl(root, *out_status);
        }
        return FinalizeResult(ok, err, err_buf, err_cap);
    }

    int32_t android_disc_clear(const char* files_dir, char* err_buf, size_t err_cap)
    {
        if (files_dir == nullptr)
        {
            CopyCString(err_buf, err_cap, "Invalid storage path.");
            return ANDROID_DISC_ERR;
        }
        const fs::path root(files_dir);
        for (const std::string_view dir_name : {kDiscDir, kStagingDir, kBackupDir, kZipTempDir})
        {
            std::error_code ec;
            fs::remove_all(root / dir_name, ec);
            if (ec)
            {
                CopyCString(err_buf, err_cap, "Cannot remove disc files.");
                return ANDROID_DISC_ERR;
            }
        }
        return ANDROID_DISC_OK;
    }

    const char* android_disc_sanitize_renderer(const char* mode)
    {
        if (mode == nullptr)
        {
            return "auto";
        }
        const std::string_view norm = TrimAscii(mode);
        if (EqualsIgnoreCase(norm, "vulkan"))
        {
            return "vulkan";
        }
        if (EqualsIgnoreCase(norm, "opengles") || EqualsIgnoreCase(norm, "gles") ||
            EqualsIgnoreCase(norm, "opengl"))
        {
            return "opengles";
        }
        if (EqualsIgnoreCase(norm, "software"))
        {
            return "software";
        }
        return "auto";
    }

    const char* android_disc_default_renderer(int32_t /*has_vulkan*/)
    {
        return "auto";
    }

    int32_t android_disc_is_candidate(const char* name)
    {
        if (name == nullptr || name[0] == '\0')
        {
            return 0;
        }
        const std::string_view sv(name);
        if (IsCueFile(sv) || IsSupportedSingleImage(sv) || IsZipFile(sv))
        {
            return 1;
        }
        const bool is_redump = std::ranges::any_of(s_active_tracks, [&](const auto& track)
                                                   { return EqualsIgnoreCase(sv, track.name); });
        return is_redump ? 1 : 0;
    }

    int32_t android_disc_track_count(void)
    {
        return static_cast<int32_t>(s_active_tracks.size());
    }

    void android_disc_format_size(int64_t bytes, char* out_buf, size_t out_cap)
    {
        if (out_buf == nullptr || out_cap == 0UZ)
        {
            return;
        }
        const std::uint64_t safe_bytes = bytes > 0 ? static_cast<std::uint64_t>(bytes) : 0ULL;
        CopyCString(out_buf, out_cap, FormatSizeText(safe_bytes));
    }

} // extern "C"
