#include "base/file_watcher.h"

#include "base/hash.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace core
{
namespace
{

constexpr unsigned kByteBits = 8U;
constexpr std::uint64_t kByteMask = 0xFFULL;
constexpr std::uint8_t kFieldSeparator = 0x1FU;
constexpr std::uint8_t kRecordSeparator = 0x1EU;

[[nodiscard]] char LowerAsciiChar(char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z')
    {
        return static_cast<char>(ch + ('a' - 'A'));
    }
    return ch;
}

[[nodiscard]] std::string LowerAsciiCopy(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char ch : text)
    {
        out.push_back(LowerAsciiChar(ch));
    }
    return out;
}

[[nodiscard]] std::vector<std::string>
NormalizeExtensions(const std::vector<std::string>& extensions)
{
    std::vector<std::string> out;
    out.reserve(extensions.size());
    for (const std::string& ext : extensions)
    {
        if (ext.empty())
        {
            continue;
        }
        std::string lower = LowerAsciiCopy(ext);
        if (lower.front() != '.')
        {
            lower.insert(lower.begin(), '.');
        }
        out.push_back(std::move(lower));
    }
    return out;
}

[[nodiscard]] std::uint64_t HashByte(std::uint64_t hash, std::uint8_t byte) noexcept
{
    const std::array<std::uint8_t, 1U> buf = {byte};
    return Fnv1a64Update(hash, buf);
}

[[nodiscard]] std::uint64_t HashU64(std::uint64_t hash, std::uint64_t value) noexcept
{
    std::array<std::uint8_t, sizeof(std::uint64_t)> buf{};
    for (std::size_t i = 0U; i < buf.size(); ++i)
    {
        buf[i] = static_cast<std::uint8_t>((value >> (i * kByteBits)) & kByteMask);
    }
    return Fnv1a64Update(hash, buf);
}

[[nodiscard]] std::uint64_t HashText(std::uint64_t hash, std::string_view text) noexcept
{
    for (const char ch : text)
    {
        hash = HashByte(hash, static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
    }
    return hash;
}

struct FileSignature
{
    std::string rel_path;
    std::uint64_t size = 0U;
    std::uint64_t mtime = 0U;
};

struct ProbeResult
{
    std::uint64_t fingerprint = 0U;
    bool missing = true;
};

[[nodiscard]] bool MatchesExtensions(const std::filesystem::path& path,
                                     std::span<const std::string> extensions)
{
    if (extensions.empty())
    {
        return true;
    }
    const std::string ext = LowerAsciiCopy(path.extension().generic_string());
    return std::ranges::find(extensions, ext) != extensions.end();
}

[[nodiscard]] bool ReadFileStat(const std::filesystem::path& path, std::uint64_t& size_out,
                                std::uint64_t& mtime_out)
{
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status))
    {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec)
    {
        return false;
    }
    const auto write_time = std::filesystem::last_write_time(path, ec);
    if (ec)
    {
        return false;
    }
    size_out = static_cast<std::uint64_t>(size);
    mtime_out = static_cast<std::uint64_t>(write_time.time_since_epoch().count());
    return true;
}

[[nodiscard]] std::uint64_t HashSignature(std::uint64_t hash, const FileSignature& sig) noexcept
{
    hash = HashText(hash, sig.rel_path);
    hash = HashByte(hash, kFieldSeparator);
    hash = HashU64(hash, sig.size);
    hash = HashByte(hash, kFieldSeparator);
    hash = HashU64(hash, sig.mtime);
    return HashByte(hash, kRecordSeparator);
}

[[nodiscard]] ProbeResult ProbeFile(const std::filesystem::path& path)
{
    std::uint64_t size = 0U;
    std::uint64_t mtime = 0U;
    if (!ReadFileStat(path, size, mtime))
    {
        return ProbeResult{.fingerprint = 0U, .missing = true};
    }
    const FileSignature sig{.rel_path = path.generic_string(), .size = size, .mtime = mtime};
    return ProbeResult{.fingerprint = HashSignature(kFnv1a64OffsetBasis, sig), .missing = false};
}

void MaybeCollectEntry(const std::filesystem::directory_entry& item,
                       const std::filesystem::path& root, std::span<const std::string> extensions,
                       std::vector<FileSignature>& out)
{
    std::error_code ec;
    if (!item.is_regular_file(ec) || ec)
    {
        return;
    }
    if (!MatchesExtensions(item.path(), extensions))
    {
        return;
    }
    std::uint64_t size = 0U;
    std::uint64_t mtime = 0U;
    if (!ReadFileStat(item.path(), size, mtime))
    {
        return;
    }
    const std::filesystem::path rel = std::filesystem::relative(item.path(), root, ec);
    const std::string key = ec ? item.path().generic_string() : rel.generic_string();
    out.push_back(FileSignature{.rel_path = key, .size = size, .mtime = mtime});
}

template <typename Iterator>
void CollectWithIterator(const std::filesystem::path& dir, std::span<const std::string> extensions,
                         std::vector<FileSignature>& out)
{
    constexpr auto kOpts = std::filesystem::directory_options::skip_permission_denied;
    std::error_code ec;
    for (Iterator it(dir, kOpts, ec); !ec && it != Iterator(); it.increment(ec))
    {
        MaybeCollectEntry(*it, dir, extensions, out);
    }
}

[[nodiscard]] ProbeResult ProbeDirectory(const std::filesystem::path& dir,
                                         std::span<const std::string> extensions, bool recursive)
{
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec || !std::filesystem::is_directory(dir, ec) || ec)
    {
        return ProbeResult{.fingerprint = 0U, .missing = true};
    }
    std::vector<FileSignature> files;
    if (recursive)
    {
        CollectWithIterator<std::filesystem::recursive_directory_iterator>(dir, extensions, files);
    }
    else
    {
        CollectWithIterator<std::filesystem::directory_iterator>(dir, extensions, files);
    }
    std::ranges::sort(files, [](const FileSignature& a, const FileSignature& b)
                      { return a.rel_path < b.rel_path; });
    std::uint64_t hash = kFnv1a64OffsetBasis;
    for (const FileSignature& sig : files)
    {
        hash = HashSignature(hash, sig);
    }
    return ProbeResult{.fingerprint = hash, .missing = false};
}

[[nodiscard]] ProbeResult ProbeWatch(const WatchEntry& entry, bool is_directory)
{
    if (is_directory)
    {
        return ProbeDirectory(entry.path, entry.extensions, entry.recursive);
    }
    return ProbeFile(entry.path);
}

[[nodiscard]] bool ShouldFirePending(const WatchEntry& entry, std::uint64_t pending_since_ms,
                                     std::uint64_t now_ms) noexcept
{
    if (!entry.pending)
    {
        return false;
    }
    return now_ms >= pending_since_ms && (now_ms - pending_since_ms) >= entry.debounce_ms;
}

} // namespace

std::uint64_t FileWatcher::AddFile(std::string label, std::filesystem::path path,
                                   std::uint32_t debounce_ms)
{
    const ProbeResult initial = ProbeFile(path);
    InternalEntry item{};
    item.entry.id = m_next_id++;
    item.entry.label = std::move(label);
    item.entry.path = std::move(path);
    item.entry.debounce_ms = debounce_ms;
    item.entry.fingerprint = initial.fingerprint;
    item.entry.missing = initial.missing;
    item.is_directory = false;
    const std::uint64_t id = item.entry.id;
    m_entries.push_back(std::move(item));
    return id;
}

std::uint64_t FileWatcher::AddDirectory(std::string label, std::filesystem::path dir,
                                        const std::vector<std::string>& extensions, bool recursive,
                                        std::uint32_t debounce_ms)
{
    std::vector<std::string> normalized = NormalizeExtensions(extensions);
    const ProbeResult initial = ProbeDirectory(dir, normalized, recursive);
    InternalEntry item{};
    item.entry.id = m_next_id++;
    item.entry.label = std::move(label);
    item.entry.path = std::move(dir);
    item.entry.extensions = std::move(normalized);
    item.entry.recursive = recursive;
    item.entry.debounce_ms = debounce_ms;
    item.entry.fingerprint = initial.fingerprint;
    item.entry.missing = initial.missing;
    item.is_directory = true;
    const std::uint64_t id = item.entry.id;
    m_entries.push_back(std::move(item));
    return id;
}

bool FileWatcher::Remove(std::uint64_t id)
{
    const auto it = std::ranges::find_if(m_entries, [id](const InternalEntry& item)
                                         { return item.entry.id == id; });
    if (it == m_entries.end())
    {
        return false;
    }
    m_entries.erase(it);
    return true;
}

void FileWatcher::Clear()
{
    m_entries.clear();
}

bool FileWatcher::ForceTrigger(std::uint64_t id)
{
    for (InternalEntry& item : m_entries)
    {
        if (item.entry.id == id)
        {
            item.forced = true;
            item.entry.pending = true;
            return true;
        }
    }
    return false;
}

std::vector<std::uint64_t> FileWatcher::Poll(std::uint64_t now_ms)
{
    std::vector<std::uint64_t> triggered;
    for (InternalEntry& item : m_entries)
    {
        const ProbeResult probe = ProbeWatch(item.entry, item.is_directory);
        if (item.forced)
        {
            item.forced = false;
            item.entry.pending = false;
            item.entry.fingerprint = probe.fingerprint;
            item.entry.missing = probe.missing;
            ++item.entry.change_count;
            triggered.push_back(item.entry.id);
            continue;
        }
        if (probe.fingerprint != item.entry.fingerprint || probe.missing != item.entry.missing)
        {
            item.entry.fingerprint = probe.fingerprint;
            item.entry.missing = probe.missing;
            if (!item.entry.pending)
            {
                item.entry.pending = true;
                item.pending_since_ms = now_ms;
            }
        }
        if (ShouldFirePending(item.entry, item.pending_since_ms, now_ms))
        {
            item.entry.pending = false;
            ++item.entry.change_count;
            triggered.push_back(item.entry.id);
        }
    }
    return triggered;
}

std::vector<WatchEntry> FileWatcher::Snapshot() const
{
    std::vector<WatchEntry> out;
    out.reserve(m_entries.size());
    for (const InternalEntry& item : m_entries)
    {
        out.push_back(item.entry);
    }
    return out;
}

std::size_t FileWatcher::Count() const noexcept
{
    return m_entries.size();
}

} // namespace core
