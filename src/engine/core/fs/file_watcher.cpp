#include "engine/core/fs/file_watcher.h"

#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/file_watcher_os.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core::fs
{
namespace
{

constexpr std::uint8_t kFieldSeparator = 0x1FU;
constexpr std::uint8_t kRecordSeparator = 0x1EU;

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
        std::string lower = string::LowerAscii(ext);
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
    return hash::Fnv1a64UpdateByte(hash, byte);
}

[[nodiscard]] std::uint64_t HashU64(std::uint64_t hash, std::uint64_t value) noexcept
{
    return hash::Fnv1a64UpdateLe64(hash, value);
}

[[nodiscard]] std::uint64_t HashText(std::uint64_t hash, std::string_view text) noexcept
{
    if (text.empty())
    {
        return hash;
    }
    return hash::Fnv1a64Update(hash, text);
}

struct ProbeResult
{
    std::uint64_t fingerprint = 0U;
    bool missing = true;
};

[[nodiscard]] std::uint64_t HashSignature(std::uint64_t hash,
                                          const core::os::RawFileSignature& sig) noexcept
{
    hash = HashText(hash, sig.rel_path);
    hash = HashByte(hash, kFieldSeparator);
    hash = HashU64(hash, sig.size);
    hash = HashByte(hash, kFieldSeparator);
    hash = HashU64(hash, sig.mtime);
    return HashByte(hash, kRecordSeparator);
}

[[nodiscard]] ProbeResult DigestScan(core::os::NativeScanResult& scan, bool sort_entries)
{
    if (scan.missing)
    {
        return ProbeResult{.fingerprint = 0U, .missing = true};
    }
    if (sort_entries)
    {
        std::ranges::sort(
            scan.files, [](const core::os::RawFileSignature& a, const core::os::RawFileSignature& b)
            { return a.rel_path < b.rel_path; });
    }
    std::uint64_t hash = hash::kFnv1a64OffsetBasis;
    for (const core::os::RawFileSignature& sig : scan.files)
    {
        hash = HashSignature(hash, sig);
    }
    return ProbeResult{.fingerprint = hash, .missing = false};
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

struct FileWatcher::Impl
{
    struct InternalEntry
    {
        WatchEntry entry;
        core::os::NativeFileWatch native;
        std::uint64_t pending_since_ms = 0U;
        bool is_directory = false;
        bool forced = false;
    };

    std::vector<InternalEntry> entries;
    std::uint64_t next_id = 1U;
};

FileWatcher::FileWatcher() : m_impl(std::make_unique<Impl>()) {}

FileWatcher::~FileWatcher() = default;

FileWatcher::FileWatcher(FileWatcher&&) noexcept = default;

FileWatcher& FileWatcher::operator=(FileWatcher&&) noexcept = default;

std::uint64_t FileWatcher::AddFile(std::string label, std::filesystem::path path,
                                   std::uint32_t debounce_ms)
{
    Impl::InternalEntry item{};
    item.entry.id = m_impl->next_id++;
    item.entry.label = std::move(label);
    item.entry.path = std::move(path);
    item.entry.debounce_ms = debounce_ms;
    item.is_directory = false;
    core::os::NativeScanResult scan = item.native.AttachAndScanFile(item.entry.path);
    const ProbeResult initial = DigestScan(scan, false);
    item.entry.fingerprint = initial.fingerprint;
    item.entry.missing = initial.missing;
    const std::uint64_t id = item.entry.id;
    m_impl->entries.push_back(std::move(item));
    return id;
}

std::uint64_t FileWatcher::AddDirectory(std::string label, std::filesystem::path dir,
                                        const std::vector<std::string>& extensions, bool recursive,
                                        std::uint32_t debounce_ms)
{
    Impl::InternalEntry item{};
    item.entry.id = m_impl->next_id++;
    item.entry.label = std::move(label);
    item.entry.path = std::move(dir);
    item.entry.extensions = NormalizeExtensions(extensions);
    item.entry.recursive = recursive;
    item.entry.debounce_ms = debounce_ms;
    item.is_directory = true;
    core::os::NativeScanResult scan =
        item.native.AttachAndScanDirectory(item.entry.path, item.entry.extensions, recursive);
    const ProbeResult initial = DigestScan(scan, true);
    item.entry.fingerprint = initial.fingerprint;
    item.entry.missing = initial.missing;
    const std::uint64_t id = item.entry.id;
    m_impl->entries.push_back(std::move(item));
    return id;
}

bool FileWatcher::Remove(std::uint64_t id)
{
    const auto it = std::ranges::find_if(m_impl->entries, [id](const Impl::InternalEntry& item)
                                         { return item.entry.id == id; });
    if (it == m_impl->entries.end())
    {
        return false;
    }
    m_impl->entries.erase(it);
    return true;
}

void FileWatcher::Clear()
{
    m_impl->entries.clear();
}

bool FileWatcher::ForceTrigger(std::uint64_t id)
{
    for (Impl::InternalEntry& item : m_impl->entries)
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
    for (Impl::InternalEntry& item : m_impl->entries)
    {
        bool needs_rewatch = false;
        const bool dirty =
            item.native.CheckDirty(item.entry.path, item.entry.extensions, item.is_directory,
                                   item.entry.recursive, needs_rewatch);
        ProbeResult probe{.fingerprint = item.entry.fingerprint, .missing = item.entry.missing};
        if (dirty || item.forced)
        {
            core::os::NativeScanResult scan;
            if (needs_rewatch)
            {
                scan = item.is_directory ? item.native.AttachAndScanDirectory(item.entry.path,
                                                                              item.entry.extensions,
                                                                              item.entry.recursive)
                                         : item.native.AttachAndScanFile(item.entry.path);
            }
            else if (item.is_directory)
            {
                scan = item.native.ScanDirectory(item.entry.path, item.entry.extensions,
                                                 item.entry.recursive);
            }
            else
            {
                scan = item.native.ScanFile(item.entry.path);
            }
            probe = DigestScan(scan, item.is_directory);
        }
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
    out.reserve(m_impl->entries.size());
    for (const Impl::InternalEntry& item : m_impl->entries)
    {
        out.push_back(item.entry);
    }
    return out;
}

std::size_t FileWatcher::Count() const noexcept
{
    return m_impl->entries.size();
}

} // namespace core::fs
